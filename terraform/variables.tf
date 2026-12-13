variable "pve_endpoint" {
  type        = string
  description = "Proxmox API endpoint, e.g. https://pve.lan:8006/"
  default     = "https://pve.lan:8006/"
}

variable "pve_node" {
  type        = string
  description = "Proxmox node name = the host's short hostname. Prod is 'mushbrain'."
  default     = "mushbrain"
}

variable "pve_api_token_id" {
  type      = string
  sensitive = true
}

variable "pve_api_token_secret" {
  type      = string
  sensitive = true
}

variable "datastore" {
  type        = string
  description = "LVM-thin pool for guest disks"
  default     = "local-lvm"
}

variable "lxc_template" {
  type        = string
  description = <<-EOT
    LXC template volid for the mqtt container. Adopted (imported) prod never
    validates it, so the version-less default is fine there. A FRESH build
    must override this with the EXACT downloaded name (see `pveam list local`), e.g.
    local:vztmpl/debian-12-standard_12.12-1_amd64.tar.zst
  EOT
  default     = "local:vztmpl/debian-12-standard_amd64.tar.zst"
}

# ── Guest login (cloud-init) ────────────────────────────────────────────────
variable "ci_user" {
  type        = string
  description = "cloud-init username for the ubuntu VM"
  default     = "mushbrain"
}

variable "ci_ssh_public_key" {
  type        = string
  description = "SSH public key injected into freshly built guests"
  default     = ""
}

variable "ubuntu_cloud_image_url" {
  type    = string
  default = "https://cloud-images.ubuntu.com/noble/current/noble-server-cloudimg-amd64.img"
}

# ── Prod / shared guest addressing & passthrough ────────────────────────────
variable "lan_gateway" {
  type        = string
  description = "Default gateway for static guest IPs (the OPNsense CARP address, shared by routers A and B)."
  default     = "192.168.0.1"
}

variable "dns_servers" {
  type        = list(string)
  description = "DNS servers for statically-addressed guests. 192.168.0.1 is the OPNsense CARP address: Unbound on whichever router is MASTER."
  default     = ["192.168.0.1"]
}

variable "mqtt_ip" {
  type        = string
  description = "Static CIDR for the mqtt container (e.g. 192.168.0.49/24) or \"dhcp\"."
  default     = "dhcp"
}

variable "ubuntu_ip" {
  type        = string
  description = "Static CIDR for the prod ubuntu VM (e.g. 192.168.0.183/24) or \"dhcp\"."
  default     = "dhcp"
}

variable "gpu_mapping" {
  type        = string
  description = "Proxmox Datacenter PCI resource-mapping name for GPU passthrough on the prod ubuntu VM (create it under Datacenter > Resource Mappings). Empty = no passthrough."
  default     = ""
}

# ── OPNsense router (VM 105, opnsense.tf) ───────────────────────────────────
variable "opnsense_version" {
  type        = string
  description = "OPNsense release for the installer ISO (pkg.opnsense.org/releases/<version>/)."
  default     = "26.7"
}

variable "opnsense_iso_sha256" {
  type        = string
  description = "SHA256 of OPNsense-<version>-dvd-amd64.iso.bz2, from the release's OPNsense-<version>-checksums-amd64.sha256. Update together with opnsense_version."
  default     = "95cafedda6d5b22ce832e249dc2309110fbee19f813ad78cf28bb3d387186bfb"
}

variable "opnsense_installer" {
  type        = bool
  description = "Download the OPNsense installer ISO and attach it to VM 105. Needed only for a fresh install; false on prod."
  default     = true
}

variable "opnsense_lan_connected" {
  type        = bool
  description = "Plug in OPNsense's LAN NIC (vmbr0). Keep false until LAN has a non-clashing IP and its DHCP server is off. See opnsense.tf."
  default     = false
}

variable "omada_ip" {
  type        = string
  description = "Static CIDR for the Omada controller container (e.g. 192.168.0.4/24), \"dhcp\", or \"\" to not build it."
  default     = ""
}

variable "sdr_ip" {
  type        = string
  description = "Static CIDR for the SDR receiver container (e.g. 192.168.0.5/24), \"dhcp\", or \"\" to not build it."
  default     = ""
}

variable "proxy_ip" {
  type        = string
  description = "Static CIDR for the Caddy reverse proxy container (e.g. 192.168.0.8/24), \"dhcp\", or \"\" to not build it."
  default     = ""
}
