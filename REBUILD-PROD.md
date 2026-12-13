# Rebuilding prod (adopt current, or spin up fresh on new hardware)

The prod Terraform is now **create-capable and idempotent**: one definition either
**adopts** the live guests (via `import`) or **builds** them from scratch on new hardware.
Scope is **infrastructure + software config** — application **data** (OPNsense config,
pocketbase `pb_data`, HAOS config, Frigate recordings) is restored separately from your backups.

Guest map (live prod): **LXC 102 = mqtt (.49)**, **VM 100 = ubuntu**
(Docker/Frigate), **VM 103 = HAOS (.133)**, **VM 105 = OPNsense router A**, **LXC 106 = omada (.4)**, **LXC 107 = sdr (.5)**, **LXC 108 = proxy (.8, `CERTS-SETUP.md`)**.
Pi-hole (LXC 101, .50) is retired: DNS is Unbound on the routers at `192.168.0.1` ([CARP-PLAN.md](CARP-PLAN.md)).

## One-command bring-up (orchestrator)

[scripts/spin-up.sh](scripts/spin-up.sh) runs the whole sequence — Terraform → HAOS → Ansible:

```bash
scripts/spin-up.sh prod --plan-only  # dry-run prod (safe: plan only, no apply)
scripts/spin-up.sh prod              # full prod build (new hardware)
```
Flags: `--plan-only` (stop after `tofu plan`), `--skip-haos`, `--skip-ansible`, `--yes`
(auto-approve apply). It resolves the Proxmox token from SOPS if configured, else from
`$TF_VAR_pve_api_token_secret`. The manual steps below are what the script automates — use them
when you want to run a phase by hand or debug.

## Workspace
Prod state lives in the Terraform **workspace** `prod` (a leftover from when a test box shared
this code). `scripts/tofu-prod.sh` and `scripts/spin-up.sh` select it for you; by hand:
```bash
cd terraform
tofu workspace select prod          # first time on a new checkout: tofu workspace new prod
```

## A. Adopt the current prod box into state (idempotency check)

Run from WSL. Set the API token secret first (`export TF_VAR_pve_api_token_secret='...'`).

```bash
cd terraform
cp environments/prod.tfvars.example environments/prod.tfvars   # local working copy
tofu init
tofu import -var-file=environments/prod.tfvars proxmox_virtual_environment_container.mqtt   mushbrain/102
tofu import -var-file=environments/prod.tfvars proxmox_virtual_environment_vm.ubuntu        mushbrain/100
tofu plan  -var-file=environments/prod.tfvars
```

**SAFETY GATE:** the `plan` must show **no destructive changes** (no destroy/replace of any
guest). If it wants to destroy/recreate a live guest, STOP and widen `lifecycle.ignore_changes`
on that resource in [terraform/main.tf](terraform/main.tf) until the plan is clean. **Never
`apply` a dirty plan against live prod.** In-place, non-destructive nudges (e.g. adding a `tags`
line) are fine to apply.

## B. Spin up fresh on NEW hardware

1. **Install Proxmox VE** (ext4/LVM), set hostname = node name (`mushbrain`, or update
   `pve_node`). Wire it to ethernet with a bridged `vmbr0` on `nic0` (see the `proxmox` Ansible
   role for the nic0 offload fix).
2. **API token:** `pveum user add terraform@pve; pveum aclmod / -user terraform@pve -role Administrator; pveum user token add terraform@pve iac --privsep 0` → `export TF_VAR_pve_api_token_secret=...`
3. **LXC template:** `pveam update && pveam download local debian-12-standard_12.12-1_amd64.tar.zst`
4. **GPU resource mapping** (for Frigate): Datacenter → Resource Mappings → Add (PCI), name it
   `frigate-gpu`, covering the GPU's functions (on the current box `0000:02:00.0` + `0000:02:00.1`;
   re-check with `lspci -nn` on the new box). Skip by setting `gpu_mapping = ""`.
5. **Apply:**
   ```bash
   cd terraform && tofu init
   tofu apply -var-file=environments/prod.tfvars
   ```
6. **Physical media disk** (Frigate storage): the 4 TB drive passthrough is hardware-specific and
   NOT created by Terraform. Attach it manually after apply:
   `qm set 100 --scsi1 /dev/disk/by-id/<the-new-drive>,backup=0`
   **Backup SSD** (vzdump target, currently a 1 TB Samsung 860 QVO): format it once by hand.
   The disk is found by the `pve-backup` label. This **erases the disk**, so use its by-id path:
   ```bash
   D=/dev/disk/by-id/<the-backup-ssd>
   sgdisk --zap-all $D && sgdisk -n1:0:0 -t1:8300 -c1:pve-backup $D && udevadm settle
   mkfs.ext4 -L pve-backup ${D}-part1
   ```
   The `proxmox` Ansible role (step 7) then mounts it at `/mnt/pve-backup`, adds it as the
   `pve-backup` storage and points the backup jobs at it. To restore, copy the old `vzdump-*`
   files into `/mnt/pve-backup/dump/`. If there's no `pve-backup` disk, the role skips this part.
7. **Configure with Ansible:**
   ```bash
   cd ../ansible && ansible-playbook -i inventory.yml site.yml -K
   ```
   DNS bootstrap note: the `*.lan` names are Unbound host overrides on the OPNsense routers, so
   on a bare rebuild they won't resolve until a router is up with its config restored. Until
   then, temporarily use IPs in the inventory.
   NVIDIA note: the `nvidia` role (runs on the ubuntu host because `nvidia_gpu: true` in the
   inventory) installs the in-guest driver + `nvidia-container-toolkit` + Docker `nvidia` runtime
   that Frigate's tensorrt/CUDA path needs — GPU passthrough alone does not. A **reboot** of the
   ubuntu guest is normally required after the first driver install; re-run the play (or just
   `nvidia-smi`) to confirm, then start Frigate. Defaults install `cuda-drivers` (latest
   recommended branch — best for a brand-new card); pin a branch via `nvidia_driver_package` if
   needed.
8. **HAOS:** `./scripts/haos-vm-create.sh 103 15.2 BC:24:11:CF:95:10` (run on the node).
9. **Restore data** from backups (OPNsense config, pocketbase `pb_data`, HAOS, Frigate media).

## Known non-reproducible-by-Terraform bits (by design)
- **Physical disk passthrough** (ubuntu `scsi1`) — hardware-specific `/dev/disk/by-id`; step B6.
- **Backup SSD format** — erasing a disk is left manual on purpose; step B6. Ansible handles
  the mount, storage and backup-job settings.
- **GPU passthrough** — the *mapping* is per-box (the `frigate-gpu` resource mapping, step B4);
  the *in-guest* NVIDIA driver + container toolkit is now automated by the `nvidia` Ansible role
  (step B7), so this is no longer a manual step beyond the mapping + a post-install reboot.
- **Container TUN device** (`/dev/net/tun`) on mqtt — a raw LXC option bpg doesn't model;
  add manually if a container needs it (`pct set <id> -mp...`/`lxc.mount.entry`).
- **RTL-SDR USB passthrough** to sdr (LXC 107) — raw `lxc.*` keys the API token can't write.
  Not manual: `ansible-playbook site.yml -K --tags sdr` adds them on pve (plus the TV-driver
  blacklist and udev rule) after `tofu apply` creates the LXC. Needs the dongle plugged into pve.
- **HAOS** — scripted (`.qcow2.xz`), not declarative.
