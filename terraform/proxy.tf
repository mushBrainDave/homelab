# ─────────────────────────────────────────────────────────────────────────────
# Reverse proxy — LXC 108 (192.168.0.8).
#
# Runs Caddy, which holds one Let's Encrypt wildcard certificate for
# *.lab.swanson.network (DNS-01 through Cloudflare, so nothing is exposed to
# the internet) and fronts the LAN dashboards with trusted HTTPS:
# pve.lab.swanson.network, ha.lab.swanson.network, ... See ansible/roles/caddy
# and CERTS-SETUP.md.
#
# The names resolve only on the LAN: one wildcard Unbound host override on the
# routers points *.lab.swanson.network at this container.
#
# Shares the Debian 13 template with the sdr container (sdr.tf).
# ─────────────────────────────────────────────────────────────────────────────

resource "proxmox_virtual_environment_container" "proxy" {
  count = var.proxy_ip == "" ? 0 : 1

  node_name = var.pve_node
  vm_id     = 108
  tags      = ["iac", "proxy"]

  network_interface {
    name   = "eth0"
    bridge = "vmbr0"
  }

  initialization {
    hostname = "proxy"
    ip_config {
      ipv4 {
        address = var.proxy_ip
        gateway = var.proxy_ip == "dhcp" ? null : var.lan_gateway
      }
    }
    dns {
      servers = var.dns_servers
    }
    user_account {
      keys = var.ci_ssh_public_key == "" ? [] : [var.ci_ssh_public_key]
    }
  }

  # Caddy idles at ~30 MB; the headroom is for TLS handshakes and big uploads.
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

  # After OPNsense (1) and the other LXCs (3): it needs DNS and the internet
  # to renew, and the dashboards it fronts are reachable by IP without it.
  startup {
    order = 4
  }

  start_on_boot = true
  unprivileged  = true

  lifecycle {
    ignore_changes = [initialization, operating_system, console]
  }
}
