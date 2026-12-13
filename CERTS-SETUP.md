# Trusted HTTPS for the LAN dashboards

LXC 108 `proxy` (`192.168.0.8`) runs Caddy. It holds one Let's Encrypt wildcard
certificate for `*.lab.swanson.network` and proxies each dashboard, so browsers
stop warning about self-signed certificates.

| Name | Goes to |
|------|---------|
| `https://pve.lab.swanson.network` | Proxmox pve, `192.168.0.84:8006` |
| `https://pvemini.lab.swanson.network` | Proxmox pvemini, `192.168.0.3:8006` |
| `https://router-a.lab.swanson.network` | OPNsense A, `192.168.0.252` |
| `https://router-b.lab.swanson.network` | OPNsense B, `192.168.0.253` |
| `https://omada.lab.swanson.network` | Omada controller, `192.168.0.4:8043` |
| `https://ha.lab.swanson.network` | Home Assistant, `192.168.0.133` |
| `https://frigate.lab.swanson.network` | Frigate, `192.168.0.183:5000` |
| `https://apps.lab.swanson.network` | nginx on ubuntu (`/pb/ /forms/ /cla/ /cod/`) |
| `https://pb.lab.swanson.network/_/` | PocketBase admin, `192.168.0.183:8090` |

The list is `caddy_sites` in `ansible/roles/caddy/defaults/main.yml`.

How it works:

- **Certificate:** Let's Encrypt checks ownership through a TXT record that
  Caddy creates in the Cloudflare zone (DNS-01). Nothing on the LAN is reachable
  from the internet, and no `lab` names exist in public DNS.
- **Names:** one wildcard host override in Unbound on the routers sends
  `*.lab.swanson.network` to `192.168.0.8`.
- **Fallback:** the old `https://<ip>:<port>` addresses still work. Use them
  when the proxy or `pve` is down.

## Setup

### 1. Cloudflare token

In the Cloudflare dashboard: My Profile → API Tokens → Create Token → the
**Edit zone DNS** template → Zone Resources: `swanson.network` only.

Store it in SOPS (never in git, never in chat):

```bash
sops secrets/secrets.sops.yaml
```

```yaml
cloudflare:
  dns_api_token: <the token>
```

Cloudflare can't limit a token to one subdomain, so this token can edit every
record in the zone, the mail records included.

### 2. Build the container

```bash
scripts/tofu-prod.sh plan     # expect: 1 to add (the proxy container)
scripts/tofu-prod.sh apply
```

The address comes from `proxy_ip` in `environments/prod.tfvars` (git-ignored;
the committed `.example` has the same line).

### 3. Install Caddy

From a real terminal (WSL), in `ansible/`:

```bash
ansible-playbook site.yml -K --limit proxies
```

The last task waits until the container serves a publicly trusted certificate.
The first issue takes a minute or two.

### 4. Point the names at the proxy

On router A (it syncs to B): Services → Unbound DNS → Overrides → Host
Overrides → add:

- **Host:** `*`
- **Domain:** `lab.swanson.network`
- **IP address:** `192.168.0.8`

Apply, then check from the desktop:

```powershell
Resolve-DnsName pve.lab.swanson.network
```

### 5. Per-app settings

- **Proxmox (`pve`, `pvemini`):** nothing to change.
- **OPNsense (`router-a`, `router-b`):** System → Settings → Administration →
  Alternate Hostnames: add the router's new name. Without it the router shows a
  "DNS rebind attack" page. Set it on each router.
- **Home Assistant (`ha`):** Settings → System → Network, in the HTTP
  settings: turn on the X-Forwarded-For option and add `192.168.0.8` as a
  trusted proxy, then restart HA. Without it HA answers 400. This install has
  migrated its HTTP settings to the UI, so an `http:` block in
  `configuration.yaml` is ignored (HA raises a repair notice about it).

- **Omada (`omada`):** untested behind a proxy. The role sends it `Host:
  <name>:8043` and strips `:8043` from its redirects. If login loops or
  redirects to port 8043, keep using `https://192.168.0.4:8043` and adjust the
  `omada` entry in `caddy_sites`.
- **Frigate, apps:** nothing to change.

## Maintenance

- **Add a dashboard:** add an entry to `caddy_sites`, re-run step 3. No DNS or
  certificate change is needed: the wildcard covers it.
- **Renewal:** automatic, about 30 days before expiry.
- **Upgrading Caddy:** the apt package is on hold, because the stock binary has
  no Cloudflare module. Upgrade on the container with:

  ```bash
  caddy upgrade && systemctl restart caddy
  ```

- **Rotating the token:** replace it in SOPS and re-run step 3.

## Troubleshooting

- **Logs:** `journalctl -u caddy -f` on the container.
- **Issuance fails:** set `caddy_acme_staging: true` while debugging (untrusted
  certificates, but no rate limit worth worrying about), then set it back.
  Production allows 5 failed validations an hour.
- **Challenge never verifies:** Caddy checks the TXT record through `1.1.1.1`
  and `1.0.0.1`, so the container needs outbound DNS to them. A firewall rule
  that blocks or redirects outbound port 53 breaks it.
- **Browser still warns:** the name is resolving somewhere other than
  `192.168.0.8` (step 4), or the browser is using its own DNS-over-HTTPS and
  can't see the LAN-only names.
