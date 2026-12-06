# ─────────────────────────────────────────────────────────────────────────────
# One declarative definition serves both uses:
#   • Fresh build (new hardware): `tofu apply` CREATES these guests.
#   • Existing prod: `tofu import` adopts the live guests; `ignore_changes`
#     absorbs the hand-built bits (disks, cloud-init, GPU) so plan shows no
#     destructive diffs. Declared cpu/memory/bios/etc. are matched to live.
#
# Adopt existing PROD (node `mushbrain`, PVE 9). mqtt is VMID 102 on live prod
# (101 was Pi-hole, now retired):
#   tofu import -var-file=environments/prod.tfvars proxmox_virtual_environment_container.mqtt   mushbrain/102
#   tofu import -var-file=environments/prod.tfvars proxmox_virtual_environment_vm.ubuntu        mushbrain/100
# Then: tofu plan -var-file=environments/prod.tfvars  → MUST show no destructive changes.
#
# HAOS (VM 103) ships as a .qcow2.xz Terraform can't decompress — it stays in
# scripts/haos-vm-create.sh:
#   ./scripts/haos-vm-create.sh 103 15.2 BC:24:11:CF:95:10
#
# Hardware-specific bits NOT reproduced by Terraform on new hardware (attach
# manually post-apply): the ubuntu VM's passed-through physical 4TB disk
# (scsi1 /dev/disk/by-id/...) and the GPU (create the resource mapping first).
# ─────────────────────────────────────────────────────────────────────────────

# Pi-hole (LXC 101, 192.168.0.50) was retired 2026-12: DNS and ad blocking moved
# to Unbound on the two OPNsense routers (CARP address 192.168.0.1, opnsense.tf).
# This block makes tofu forget the container WITHOUT destroying it, so an apply
# is safe while it still runs as a fallback. Once nothing uses .50 any more,
# delete it by hand (`pct stop 101 && pct destroy 101` on pve), then delete
# this block once prod has been applied.
removed {
  from = proxmox_virtual_environment_container.pihole

  lifecycle {
    destroy = false
  }
}

# mqtt — LXC 102 on live prod (192.168.0.49).
resource "proxmox_virtual_environment_container" "mqtt" {
  node_name = var.pve_node
  vm_id     = 102
  tags      = ["iac", "mqtt"]

  features {
    nesting = true
  }

  network_interface {
    name   = "eth0"
    bridge = "vmbr0"
  }

  initialization {
    hostname = "mqtt"
    ip_config {
      ipv4 {
        address = var.mqtt_ip
        gateway = var.mqtt_ip == "dhcp" ? null : var.lan_gateway
      }
    }
    dns {
      servers = var.dns_servers
    }
  }

  cpu { cores = 1 }
  memory {
    dedicated = 256
    swap      = 256
  }

  disk {
    datastore_id = var.datastore
    size         = 4
  }

  operating_system {
    template_file_id = var.lxc_template
    type             = "debian"
  }

  unprivileged = true

  lifecycle {
    ignore_changes = [initialization, network_interface, operating_system, console]
  }
}

# The ubuntu application host (VM 100). Prod: 9 vCPU, 12 GB RAM (no balloon),
# OVMF/q35, NVIDIA GPU passthrough for Frigate, boot disk + 32 GB data disk +
# (manually attached) physical media disk.
resource "proxmox_virtual_environment_download_file" "ubuntu_cloud_img" {
  # Boot-disk source for the ubuntu VM on a fresh build.
  # Must be "import" (not "iso") so it can be used as a VM disk import source on
  # PVE 8.2+/9. Requires the `import` content type enabled on the datastore
  # (local already has it). content iso -> disk import is rejected as wrong type.
  content_type = "import"
  datastore_id = "local"
  node_name    = var.pve_node
  url          = var.ubuntu_cloud_image_url
  # Ubuntu's cloud ".img" is actually QCOW2. The `import` content type rejects a
  # `.img` extension ("invalid filename or wrong extension"), so store it as
  # `.qcow2` — matching its real format — to pass Proxmox's extension check.
  file_name = "noble-server-cloudimg-amd64.qcow2"
  overwrite = false
}

# The VM was count-gated while a test environment existed (removed 2026-12).
# This keeps the existing state entry; delete it once prod has been applied.
moved {
  from = proxmox_virtual_environment_vm.ubuntu[0]
  to   = proxmox_virtual_environment_vm.ubuntu
}

resource "proxmox_virtual_environment_vm" "ubuntu" {
  node_name = var.pve_node
  vm_id     = 100
  name      = "ubuntu"
  tags      = ["iac", "docker", "frigate"]

  # Never let tofu reboot the main Docker/Frigate host on its own. Changes that
  # need a restart stay "pending" in Proxmox until the VM is rebooted by hand.
  reboot_after_update = false

  # Declared to MATCH live so import shows no diff on these.
  bios          = "ovmf"
  machine       = "q35"
  scsi_hardware = "virtio-scsi-single"
  on_boot       = true

  agent { enabled = false } # live prod has no guest agent

  operating_system {
    type = "l26" # Linux 2.6+ — matches live
  }

  cpu {
    cores = 9
    type  = "host"
  }

  # Ballooning off (floating = 0): with GPU passthrough Proxmox pins ALL guest
  # RAM for DMA, so a balloon only shrinks what the guest sees while the host
  # still holds the full amount. Was 20 GB / balloon 8 GB until 2026-10-29: the
  # guest saw ~7.5 GB (2.9 GB used) while the host held ~21 GB.
  memory {
    dedicated = 12288
    floating  = 0
  }

  efi_disk {
    datastore_id      = var.datastore
    type              = "4m"
    pre_enrolled_keys = true
  }

  # Boot disk from the cloud image (used on CREATE; ignored on import).
  # 128 GB. Live started at 64 and is grown by hand (`qm disk resize 100 scsi0
  # +64G`, then ansible --tags disk); ignore_changes = [disk] keeps tofu out of it.
  disk {
    datastore_id = var.datastore
    import_from  = proxmox_virtual_environment_download_file.ubuntu_cloud_img.id
    interface    = "scsi0"
    size         = 128
    ssd          = true
    discard      = "on"
    cache        = "writeback"
    iothread     = true
  }

  # 32 GB data disk (matches live scsi2): the GitHub runner's _work folder,
  # mounted by ansible roles/actions_runner. The physical 4TB passthrough (scsi1)
  # is hardware-specific and attached manually on new hardware.
  disk {
    datastore_id = var.datastore
    interface    = "scsi2"
    size         = 32
    backup       = false
    iothread     = true
  }

  network_device {
    bridge = "vmbr0"
  }

  initialization {
    datastore_id = var.datastore
    ip_config {
      ipv4 {
        address = var.ubuntu_ip
        gateway = var.ubuntu_ip == "dhcp" ? null : var.lan_gateway
      }
    }
    dns {
      servers = var.dns_servers
    }
    user_account {
      username = var.ci_user
      keys     = var.ci_ssh_public_key == "" ? [] : [var.ci_ssh_public_key]
    }
  }

  serial_device {}

  # GPU passthrough via a Datacenter resource mapping (portable across hardware).
  # Empty gpu_mapping = no passthrough. Ignored on import (live uses hostpci0).
  dynamic "hostpci" {
    for_each = var.gpu_mapping != "" ? [1] : []
    content {
      device  = "hostpci0"
      mapping = var.gpu_mapping
      pcie    = true
    }
  }

  # Absorb the hand-built live VM on import: as-built disks (incl. the physical
  # passthrough), no cloud-init drive, and the raw hostpci line.
  lifecycle {
    ignore_changes = [disk, efi_disk, initialization, network_device, hostpci, serial_device]
  }
}
