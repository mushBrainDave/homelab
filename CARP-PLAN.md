# Plan: OPNsense CARP high availability (pve + pvemini)

**Status (checked 2026-12-02):** working. **Steps 1–5 are done except the items
under "Open after step 5"; step 6 (tidy up) is not done.**

Step 5 (done 2026-12-02): shut down VM 105 on `pve` from the Proxmox UI while
pinging. Gateway and internet were unreachable for **about 2 s** (20:34:03 →
20:34:05), then B was MASTER on both addresses. Through B: web, DNS via
Pi-hole, and DNS over TLS all worked, so the Nokia follows `192.168.1.2` to B.
Starting VM 105 again: A came back at 20:37:07 and took MASTER back with **no
lost pings**; B returned to BACKUP.

DNS (2026-12-02, replaces decision 4): DHCP now hands out `192.168.0.1` as the
DNS server, and Unbound on both routers does the blocking (lists synced from A,
daily update cron at 04:17). The sync services are now Aliases, Cron, Dnsmasq,
Firewall Rules, NAT, Unbound DNS, Virtual IPs. Both routers were tested directly:
same blocking, local names and DNS over TLS. Pi-hole (.50) still runs as a
fallback and still serves devices with a static DNS setting, such as `pve`.

Open after step 5:
- ✅ Outbound NAT (fixed 2026-12-02, after the test): Firewall → NAT → Source
  NAT was still in "Automatic" mode, which ignores (and hides) manual rules, so
  during the failover test A sent from `192.168.1.3` and B from `192.168.1.4`.
  Now **Hybrid** on A, applied and synced; new connections on A leave from
  `192.168.1.2`. B shows Hybrid too, but B's NAT hasn't been observed while
  MASTER since the fix.
- **DHCP from B is untested for a new device.** With authoritative off, B
  ignored a *renewal* of a lease A had issued (the client just keeps its lease).
  A fresh DISCOVER should be answered after the 10 s delay; not tried.
- Not done from the plan's list: rebooting `pve` itself, and a phone lease
  renewal while B is MASTER.

Step 4 (done 2026-12-02): both routers are on **26.7.10p1** (the HA status page
refuses to vouch for a sync across versions, so A was updated too; its reboot
cost about 25 s of internet). On A, System → High Availability → Settings:
sync to `192.168.0.253`, user `root`, services Aliases, Dnsmasq, Firewall
Rules, NAT, Virtual IPs; no pfsync. After "Synchronize and reconfigure all"
(click the small icon next to the label), B has both CARP addresses with skew
100 and reports **BACKUP**; A stays **MASTER**. B also received the pass-CARP
rules and the Source NAT rule, and kept its own Dnsmasq range (`.200–.249`),
reply delay 10 and authoritative off. VM 105 on pvemini now has `onboot` 1.
Rollback point before A's update: vzdump `vzdump-qemu-105-2026_12_02-20_27_42`.

Step 3 (done 2026-12-02, no console needed, ~1 s blip): router A is
`OPNsense-a`, LAN `192.168.0.252`, WAN `192.168.1.3`, with CARP `192.168.0.1`
(VHID 1) and `192.168.1.2` (VHID 2), both MASTER, base 1 / skew 0, random
passwords (never displayed; step 4's sync copies them to B). `192.168.0.1` now
answers on the CARP MAC `00:00:5e:00:01:01`. Dnsmasq on A: range `.100–.199`,
option 3 = `192.168.0.1`, "Disable HA sync" on. Pass-CARP rules on LAN and WAN
(Firewall → Rules [new]). Outbound NAT: a Source NAT rule (LAN net →
`192.168.1.2`) was added, but the mode was left on Automatic, so the rule had
no effect until the mode was set to Hybrid (see "Open after step 5"). Rollback point: vzdump
`vzdump-qemu-105-2026_12_02-20_13_57` on `pve-backup`.
How it was done without the console: on Interfaces → [LAN], *Save* the new
address (don't apply), add the CARP address through
`/api/interfaces/vip_settings/add_item`, then press *Apply changes*. The apply
brings the interface and its CARP address up together, so the web session on
`192.168.0.1` survives. Same for WAN.

Still to do: new encrypted config backups for
both routers (the one in `secrets/` predates CARP). Leases A gave out in `.200–.249` before the pool shrank (Ring cameras, a phone,
ES208GP, ES210X-M2) move into `.100–.199` at their next renewal.

Steps 1 and 2: Router B
(VM 105 on pvemini, MACs `BC:24:11:10:C4:DE` WAN, `BC:24:11:BA:AB:86` LAN) is
running with both NICs connected: LAN `192.168.0.253`, WAN `192.168.1.4`
(gateway `.254`, pings the Nokia), hostname `OPNsense-b`. Its Dnsmasq has range
`.200–.249`, reply delay 10, option 3 = `192.168.0.1`, "Disable HA sync" on
(General and range), and **DHCP authoritative off** (so B never NAKs leases
from A's pool; not in the original plan). Written 2026-11-16.

Gotchas from step 2: the console needs a root login; Dnsmasq restarts by itself
when the LAN link comes up, so stop it (`configctl dnsmasq stop`) *after*
connecting net1 and fix the range before starting it again; the noVNC console
drops Shift when typed by automation (`|`, `$`, `?` come out wrong).

> While this is half-done, the cold standby in
> [OPNSENSE-STANDBY.md](OPNSENSE-STANDBY.md) doesn't work as written. See its note.
**Goal:** when `pve` reboots, the router on `pvemini` takes over in a few seconds,
with no cable moving and no stale standby copy. Replaces the manual cold
standby in [OPNSENSE-STANDBY.md](OPNSENSE-STANDBY.md) once done.

## What it looks like when finished

```
                 Nokia XS-2426X-A  192.168.1.254/24  (DHCP .64–.253)
                 port 4 │                  │ port 1   (new cable)
          ┌─────────────┴───┐      ┌───────┴──────────┐
          │ pve  enp131s0   │      │ pvemini  nic1    │
          │  vmbr1          │      │  vmbr1           │
          │ VM 105 "A"      │      │ VM 105 "B"       │
          │  MASTER (skew 0)│      │  BACKUP (skew 100)│
          │  vmbr0  nic0    │      │  vmbr0  nic0     │
          └─────────────┬───┘      └───────┬──────────┘
                        └── house LAN ─────┘   192.168.0.0/24
```

| | Router A (pve) | Router B (pvemini) | Shared CARP address |
|---|---|---|---|
| WAN (`vtnet0`) | `192.168.1.3` | `192.168.1.4` | **`192.168.1.2`** (VHID 2) |
| LAN (`vtnet1`) | `192.168.0.252` | `192.168.0.253` | **`192.168.0.1`** (VHID 1) |
| Web UI | https://192.168.0.252 | https://192.168.0.253 | |
| DHCP pool (Dnsmasq) | `.100–.199` | `.200–.249`, reply delay 10 s | |

- The shared addresses keep the old ones, so the Nokia, every device's gateway
  (`.1`) and anything else that points at `.1` or `192.168.1.2` stays the same.
- All four new addresses were checked free on 2026-11-16. `192.168.1.3` and `.4`
  sit below the Nokia's DHCP pool, and `.252` and `.253` sit above OPNsense's.
- Both routers are VMs with virtio NICs, so interface names match on both
  (`vtnet0` = WAN, `vtnet1` = LAN). CARP needs the assignments to be identical.

## Decisions made in this plan

1. **No state sync (pfsync) to start.** OPNsense strongly advises running pfsync
   over a dedicated cable, and neither box has a spare wired port. Without it,
   a failover drops open connections once (downloads, SSH sessions, streams
   reconnect), but routing comes back within seconds. Settings sync (XMLRPC)
   runs over the LAN, which is fine because it's authenticated HTTPS.
   *Upgrade later:* a USB NIC in each box with a direct cable gives you pfsync.
2. **Hybrid outbound NAT** with one manual rule (LAN net → WAN CARP address
   `192.168.1.2`). If NAT keeps using the interface's own address, the Nokia
   would see the source change on every failover.
3. **DHCP: split pools plus a reply delay.** That's the Dnsmasq approach
   OPNsense documents. Dnsmasq doesn't go quiet on the backup by itself.
   Router A answers right away. Router B answers only if A doesn't respond for
   10 seconds. Fixed leases (Hosts) still sync from A.
4. **Pi-hole stays on `pve` for now.** CARP keeps routing up, but DHCP still hands
   out `192.168.0.50` as the only DNS server, so names stop resolving while `pve`
   is down. Fixing that is a separate step (a second Pi-hole on `pvemini`, or
   OPNsense Unbound as a fallback DNS server).

## Before you start

- [ ] Pick a quiet time. Step 3 takes the internet down for about 5–10 minutes.
- [ ] Take a fresh config backup on the live router: System → Configuration →
      Backups → Download. Then re-encrypt it into `secrets/` as usual.
- [ ] Take a fresh vzdump of VM 105 on `pve` (Datacenter → Backup → Run now). This is the rollback.
- [ ] Run a cable from `pvemini`'s `nic1` jack to **Nokia port 1**. `vmbr1` on
      `pvemini` should then show a link (`ip -br link show vmbr1` → UP).
- [ ] Have the `pvemini` and `pve` Proxmox web consoles open. Steps 2 and 3
      re-address interfaces, so you'll use the VM console, not the web UI.

## Step 1: Give router B its own MAC addresses (pvemini, nothing live yet)

The cold-standby copy uses the same MACs as router A. With CARP both run at once,
so B needs new ones. Keep both NICs disconnected for now.

```bash
ssh pvemini.root
qm set 105 --net0 virtio,bridge=vmbr1,firewall=0,link_down=1 \
           --net1 virtio,bridge=vmbr0,firewall=0,link_down=1
qm set 105 --tags "router;carp-backup" --description "OPNsense router B (CARP backup). See CARP-PLAN.md"
qm start 105
```

(Leaving out `virtio=<MAC>` makes Proxmox generate a fresh MAC.)

## Step 2: Re-address router B (VM console on pvemini)

In the OPNsense console menu, choose **2) Set interface IP address**:
- **LAN:** `192.168.0.253/24`, no gateway. If it offers to turn on a DHCP server, answer **no**.
- **WAN:** `192.168.1.4/24`, gateway `192.168.1.254`.

Then bring the NICs up:

```bash
qm set 105 --net0 virtio=<new WAN MAC>,bridge=vmbr1,firewall=0 \
           --net1 virtio=<new LAN MAC>,bridge=vmbr0,firewall=0
# (copy the MACs from `qm config 105`; leaving link_down off re-enables them)
```

**Straight away**, open https://192.168.0.253 and set up DHCP before anything else.
B's Dnsmasq still has the full `.100–.249` pool:
- Services → Dnsmasq DNS & DHCP → General: tick **Disable HA sync**.
- DHCP ranges → LAN range: change it to `192.168.0.200–192.168.0.249` and tick **Disable HA sync**.
- Set **DHCP reply delay** to `10`.
- DHCP options: add option 3 (router) = `192.168.0.1`. Option 6 (DNS) = `192.168.0.50` should already be there.
- System → Settings → General: hostname `OPNsense-b`.

Dnsmasq checks an address is unused before offering it, so the minute or two
with two servers on the same pool is low risk.

## Step 3: Re-address router A and add the shared addresses (pve; the outage)

1. On the **VM 105 console on pve**: menu **2)** →
   LAN `192.168.0.252/24`. **Internet is down from here.**
2. Open https://192.168.0.252 (set a static IP on your desktop if DHCP stalls).
3. Interfaces → WAN: change the IPv4 address `192.168.1.2` → **`192.168.1.3`**.
   The gateway stays `WAN_GW` (`192.168.1.254`).
4. Interfaces → Virtual IPs → Settings → Add, twice:
   | Mode | Interface | Address | VHID | Advertising | Password |
   |---|---|---|---|---|---|
   | CARP | LAN | `192.168.0.1/24` | 1 | base 1 / skew 0 | (pick one) |
   | CARP | WAN | `192.168.1.2/24` | 2 | base 1 / skew 0 | (same) |
5. Firewall → Rules → LAN and WAN: add **pass, protocol CARP**, any source and destination.
6. Firewall → NAT → Outbound: select **Hybrid**. Add a rule: interface WAN,
   source LAN net, translation/target **`192.168.1.2` (WAN CARP)**.
7. Services → Dnsmasq: change the LAN range to `192.168.0.100–192.168.0.199`.
   Tick **Disable HA sync** (General and on the range). Leave reply delay empty.
   Add DHCP option 3 = `192.168.0.1`.
8. Hostname `OPNsense-a`.
9. **Internet should be back**: desktop → `ping 192.168.0.1`, `ping 1.1.1.1`.

## Step 4: Turn on settings sync (router A → B)

On **router A**, System → High Availability → Settings:
- **Synchronize Config to IP:** `192.168.0.253`
- **Remote System Username / Password:** router B's root login. A dedicated sync
  user is nicer; it needs the "System: HA node" privilege.
- Leave **Synchronize all states via** and **Synchronize Peer IP** empty (no pfsync, decision 1).
- Tick at least: Firewall rules, Aliases, NAT, **Virtual IPs**, Dnsmasq.
  *Not* the general system settings: each router keeps its own interface addresses.
- Save, then **Synchronize and reconfigure all**.

On **router B**, check that Interfaces → Virtual IPs now lists both CARP
addresses with skew **100**. The sync adds 100 to the skew on the receiving side,
which is what makes B the backup. Don't configure XMLRPC sync on B.

On `pvemini`, start router B at boot from now on:
```bash
qm set 105 --onboot 1
```

## Step 5: Test

- [ ] System → High Availability → Status: A shows **MASTER** for VHID 1 and 2, B shows **BACKUP**.
- [ ] From the desktop, run `ping -t 1.1.1.1`, then `ssh pve` → `sudo qm shutdown 105`.
      Expect a few lost pings, then replies through B. B's status page flips to MASTER.
- [ ] While B is MASTER: browse a site, renew a DHCP lease on a phone, and
      check the Nokia still reaches `192.168.1.2` (Nokia → Devices).
- [ ] `sudo qm start 105` on pve: A takes MASTER back (preempt is on by default). Pings keep flowing.
- [ ] Reboot `pve` for real once, same checks.
- [ ] **Nokia ARP watch:** if internet stalls for about a minute after a switch while
      LAN pings to `.1` work, the Nokia is holding on to the old MAC for `192.168.1.2`.
      CARP sends gratuitous ARP; if the Nokia ignores it, that's the one thing
      this plan can't fix from our side.

## Step 6: Tidy up

- Update `terraform/opnsense.tf` / `environments/prod.tfvars`: LAN/WAN
  addresses are set inside OPNsense, but write the CARP layout into the header
  comment. Router B isn't in Terraform (pvemini has no API token yet).
- Replace OPNSENSE-STANDBY.md with a short "how CARP is set up and how to
  do maintenance" note. For planned work on A: System → High Availability →
  Status → **Enter Persistent CARP Maintenance Mode** hands over to B gracefully.
- New encrypted config backups for **both** routers in `secrets/`.
- Update the Pi-hole DNS record `router` (currently `192.168.0.1`) as you see fit.
  Adding `opnsense-a` → `.252` and `opnsense-b` → `.253` helps.

## Rollback (any time)

1. On `pvemini`: `qm shutdown 105 && qm set 105 --onboot 0`.
2. On router A: delete both Virtual IPs, set outbound NAT back to Automatic.
   On the console (menu 2), set LAN to `192.168.0.1/24` and WAN to `192.168.1.2/24`
   (gateway `.254`). Then set the Dnsmasq range back to `.100–.249`.
3. If anything is stuck, restore router A from the vzdump taken in "Before you start".

## Open questions to settle before step 3

- Does anything on the Nokia (port forwards, DMZ) point at `192.168.1.2`? It
  keeps working, since `.2` becomes the shared address, but it's worth a look.
- Are both routers on the same OPNsense version? They should be: B was restored
  from A's 2026-11-15 backup. Update both together from now on.
