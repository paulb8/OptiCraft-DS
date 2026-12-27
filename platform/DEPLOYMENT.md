# Single-server deployment (not yet deployed)

The cloud API, WebSocket gateway, and static dashboard are designed to share one
HTTPS origin. The simplest supported first deployment uses Docker Compose and
Caddy. It still requires a Linux server, a domain you control, DNS pointing to
that server, and inbound ports 80/443.

## Quick deployment with Docker Compose

1. Provision a Linux server with Docker Engine and the Docker Compose plugin.
   Allow inbound TCP ports 80 and 443 (and UDP 443 for HTTP/3) in its firewall.
2. Create a DNS A/AAAA record for a domain you control and point it at the
   server. Do not use the example hostname as a real domain.
3. Check out this repository on the server and enter its root directory.
4. Create the platform environment file:

   ```sh
   cp platform/.env.example platform/.env
   ```

   Edit `platform/.env` and replace `opticraft.example.com` with your real
   domain. The value must be only a hostname, with no scheme or path.
5. Start the platform:

   ```sh
   docker compose -f platform/compose.yaml --env-file platform/.env up -d --build
   ```

6. Check that the API is healthy and inspect logs:

   ```sh
   docker compose -f platform/compose.yaml --env-file platform/.env ps
   docker compose -f platform/compose.yaml --env-file platform/.env logs -f opticraft-api opticraft-web
   curl -fsS https://YOUR-DOMAIN/healthz
   ```

Caddy automatically obtains and renews the TLS certificate. The API container
has no published host port; Caddy is the only public entry point. The Docker
network restricts trusted forwarded-protocol headers to the Caddy/API subnet.
The SQLite database and Caddy certificates live in persistent named volumes.
Back up the `platform_data` volume regularly and keep backups encrypted.

The deployment is intentionally single-host and single-process: do not scale
the API container or add Uvicorn workers. The WebSocket registry and rate limits
are process-local. The included compose stack does not provide email
verification, password recovery, cross-host failover, or production monitoring;
do not invite public users until those operational controls are in place.

## Enroll each Pi

1. Open `https://YOUR-DOMAIN/dashboard.html`, create an account, and sign in.
2. Choose **Add a Raspberry Pi** to create a one-time enrollment code.
3. On the Pi, run:

   ```sh
   sudo python3 /opt/opticraft/platform/enroll_pi.py --platform-url https://YOUR-DOMAIN --name "Living Room Pi"
   ```

4. Enter the code when prompted. The Pi stores its unique credential in
   `/var/lib/opticraft/device-credential` with mode 0600 and starts
   `opticraft-agent.service`.
5. The Pi opens an outbound WSS connection. No router port forwarding is
   required. The game remains on the Pi's connected display; no video is sent
   to the phone.

## Manual systemd deployment

The manual single-server systemd/Caddy procedure is retained below for hosts
where Docker is unavailable. It requires the same public DNS, TLS, and
single-worker restrictions.


The cloud API, WebSocket gateway, and static dashboard are designed to share one
HTTPS origin. This keeps browser cookies same-site and avoids CORS. A small
Linux server with a public DNS name can host the first version.

## Requirements

- A Linux server with a public IPv4/IPv6 address and ports 80/443 available.
- A DNS A/AAAA record for a domain you control.
- Python 3.11+, the `python3-venv` package, and Caddy.
- The domain must be yours to administer. Do not use a made-up hostname or
  publish credentials in this repository.

The first version intentionally runs **one Uvicorn worker**. The active WSS
connection registry and rate limits are process-local; multiple workers or
multiple hosts would split device connections and are not supported yet.

## Install the application

From a checked-out copy of this repository, install Python virtual-environment
support, create the service account and directories, then copy the application
and static website:

```sh
sudo apt install python3-venv
sudo useradd --system --home /opt/opticraft-platform --shell /usr/sbin/nologin opticraft
sudo install -d -o opticraft -g opticraft -m 0755 /opt/opticraft-platform
sudo install -d -o opticraft -g opticraft -m 0700 /var/lib/opticraft-platform
sudo install -d -o root -g root -m 0755 /var/www/opticraft
sudo cp -a platform/. /opt/opticraft-platform/
sudo chown -R opticraft:opticraft /opt/opticraft-platform
sudo cp -a website/. /var/www/opticraft/
```

Create a virtual environment and install the pinned-compatible runtime
requirements:

```sh
sudo -u opticraft python3 -m venv /opt/opticraft-platform/venv
sudo -u opticraft /opt/opticraft-platform/venv/bin/pip install -r /opt/opticraft-platform/requirements.txt
```

Create `/etc/opticraft-platform.env` as root, mode 0600. Replace the example
host with your actual domain:

```sh
sudo install -m 0600 /dev/null /etc/opticraft-platform.env
sudo sh -c 'cat > /etc/opticraft-platform.env' <<'EOF'
OPTICRAFT_PUBLIC_ORIGIN=https://example.com
OPTICRAFT_ALLOWED_HOSTS=example.com
OPTICRAFT_PLATFORM_DATABASE=/var/lib/opticraft-platform/platform.sqlite3
EOF
```

Install and start the service:

```sh
sudo install -m 0644 /opt/opticraft-platform/opticraft-platform.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now opticraft-platform.service
sudo systemctl status opticraft-platform.service
```

## Configure Caddy and HTTPS

Point the domain's DNS record at this server. Install Caddy using its official
package instructions, then adapt `Caddyfile.example` to your domain and install
it as `/etc/caddy/Caddyfile`. Caddy obtains and renews the TLS certificate
automatically when DNS and ports 80/443 are correct.

The Caddy configuration serves the static website and proxies only `/v1/*`
and `/healthz` to Uvicorn. Uvicorn trusts forwarded scheme headers only from
127.0.0.1, where Caddy connects. Do not expose port 8000 publicly.

Copy the contents of `website/` into `/var/www/opticraft/`, then reload Caddy.
Open `https://example.com/dashboard.html`. The dashboard and API must be on
the same origin; the GitHub Pages preview by itself cannot call this private
API without a separate, carefully configured same-origin proxy.

## Enroll each Pi

1. Create an account on the hosted dashboard and sign in.
2. Choose **Add a Raspberry Pi** to create a one-time enrollment code.
3. On the Pi, run:

   ```sh
   sudo python3 /opt/opticraft/platform/enroll_pi.py --platform-url https://example.com --name "Living Room Pi"
   ```

4. Enter the code when prompted. The Pi stores its unique credential in
   `/var/lib/opticraft/device-credential` with mode 0600 and starts
   `opticraft-agent.service`.
5. The Pi opens an outbound WSS connection. No router port forwarding is
   required. The game remains on the Pi's connected display.

## Before inviting users

This first deployment has no email verification, password reset, account
recovery, or cross-instance connection coordination. Add edge rate limiting,
monitoring, encrypted database backups, and an account recovery process before
treating it as a public production service. Keep the database volume persistent.
Do not enable additional Uvicorn workers. Never forward the Pi's local port
8080 to the internet.

Useful checks:

```sh
curl -fsS https://example.com/healthz
sudo journalctl -u opticraft-platform.service -f
sudo journalctl -u opticraft-agent.service -f
```
