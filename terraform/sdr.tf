# ─────────────────────────────────────────────────────────────────────────────
# SDR receiver — LXC 107 (192.168.0.5).
#
# Runs rtl_433 on the RTL-SDR USB dongle plugged into pve and publishes the
# Ecowitt WH51 soil moisture sensor (915 MHz) to MQTT on mqtt.lan, on the same
# topics zeroDesktop used (rtl_433/wh51/...). See ansible/roles/rtl433.
#
# The USB passthrough is NOT done here: it needs raw lxc.* keys in
# /etc/pve/lxc/107.conf, which the API token can't write. Ansible's
# proxmox/tasks/sdr.yml adds them on pve (plus the TV-driver blacklist and a
# udev rule), then restarts this container.
#
# Debian 13 rather than the Debian 12 template omada uses: its rtl-433 package
# (25.02) is the version tested on pve, so the decoder number (-R 142) matches.
# ─────────────────────────────────────────────────────────────────────────────

resource "proxmox_virtual_environment_download_file" "debian13_lxc" {
  # Also the template for the proxy container (proxy.tf).
  count = var.sdr_ip == "" && var.proxy_ip == "" ? 0 : 1

  content_type       = "vztmpl"
  datastore_id       = "local"
  node_name          = var.pve_node
  url                = "http://download.proxmox.com/images/system/debian-13-standard_13.6-1_amd64.tar.zst"
  checksum           = "4c0c27ca6ceab5ef0b84db57825a00f26157ef1854bafe97297813e1cbe8ecb8cc9c453cab6b3b0efe1ba193a50c47ece1e41d950e411b8730b835b71e9e754b"
  checksum_algorithm = "sha512"
  file_name          = "debian-13-standard_13.6-1_amd64.tar.zst"
  overwrite          = false
}

resource "proxmox_virtual_environment_container" "sdr" {
  count = var.sdr_ip == "" ? 0 : 1

  node_name = var.pve_node
  vm_id     = 107
  tags      = ["iac", "sdr"]

  network_interface {
    name   = "eth0"
    bridge = "vmbr0"
  }

  initialization {
    hostname = "sdr"
    ip_config {
      ipv4 {
        address = var.sdr_ip
        gateway = var.sdr_ip == "dhcp" ? null : var.lan_gateway
      }
    }
    dns {
      servers = var.dns_servers
    }
    user_account {
      keys = var.ci_ssh_public_key == "" ? [] : [var.ci_ssh_public_key]
    }
  }

  # rtl_433 at 1 Msps uses a few % of one core and ~20 MB.
  cpu { cores = 1 }
  memory {
    dedicated = 512
    swap      = 256
  }

  disk {
    datastore_id = var.datastore
    size         = 4
  }

  operating_system {
    template_file_id = proxmox_virtual_environment_download_file.debian13_lxc[0].id
    type             = "debian"
  }

  # After OPNsense (1) and the other LXCs (3); needs the network for MQTT.
  startup {
    order = 4
  }

  start_on_boot = true
  unprivileged  = true

  lifecycle {
    ignore_changes = [initialization, operating_system, console]
  }
}
