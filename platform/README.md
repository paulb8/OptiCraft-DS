# OptiCraft cloud platform core

This directory contains the first cloud platform service and Raspberry Pi agent for the unified multi-Pi platform. It is intentionally separate from the Pi's local HTTP controller.

## What is implemented

- HTTPS-edge FastAPI endpoints for account registration/login/logout, device
  listing/rename/revocation, enrollment-code creation/claim, and controller
  session creation/revocation.
- A WSS gateway: a Pi authenticates with its unique credential, and a separate
  per-device controller page authenticates with its secure account cookie plus
  a one-time controller token passed in memory from the dashboard.
  Input is allowlisted, bounded, sequenced, rate-limited, and routed only to the
  device selected by that controller session.
- A Pi agent that initiates outbound WSS (no router port forwarding), sends only
  presence/game-running heartbeats, and relays controller input to the local
  loopback-only agent bridge. It never streams the game screen, audio, or world.
- A one-time Pi enrollment utility that stores the unique credential with mode
  0600 and writes the WSS endpoint configuration.

`store.py` provides transactional SQLite operations for:

- account creation and password verification (PBKDF2-HMAC-SHA256; only salted
  password hashes are stored);
- opaque, hashed browser sessions with a 12-hour expiry and revocation;
- short-lived, one-time enrollment codes (10 minutes);
- unique device ownership and per-device random credentials (only SHA-256
  credential hashes are stored);
- account-scoped device listing, renaming, and revocation;
- device presence with a 30-second stale threshold;
- per-device controller sessions, with a single active session per Pi;
- account-wide browser/controller session revocation.

The device credential is returned exactly once by `claim_device`. Callers must
deliver it to the Pi over a trusted encrypted enrollment channel and persist it
in a root-readable, owner-only file. Never put it in a public image or browser
bundle.

## What is not implemented yet

The service and agent are **not deployed**. The API currently uses in-process
rate limits and a process-local WebSocket registry; a production deployment
must either keep a single gateway instance or add a shared connection broker,
coordinate rate limits across instances, configure a durable database, perform
account recovery/email verification, and add operational monitoring and backups.
It must run behind a trusted TLS reverse proxy that forwards secure scheme
information to Uvicorn. Do not expose the API directly to the internet or treat
remote pairing as ready until that deployment is configured and tested.

Remaining work includes public hosting/domain setup, account recovery/email verification, multi-instance connection coordination, live integration tests against a deployed TLS endpoint, and physical Raspberry Pi 1 testing. The Pi-side three-second input watchdog remains the fallback if a release message is lost.

## Deployment

A Docker Compose + Caddy deployment is provided in [`compose.yaml`](compose.yaml), with a container build in [`Dockerfile`](Dockerfile) and a step-by-step guide in [`DEPLOYMENT.md`](DEPLOYMENT.md). It serves the dashboard and API from one HTTPS origin, publishes only ports 80/443, keeps the API private on the Docker network, and stores SQLite data in a persistent volume. A domain, DNS record, and Linux host are still required; this repository does not contain hosting credentials and the service is not deployed.

A manual systemd unit and Caddy template are also provided in [`opticraft-platform.service`](opticraft-platform.service) and [`Caddyfile.example`](Caddyfile.example). The first deployment must use one Uvicorn worker because the live WebSocket registry is process-local.

## Local tests

From the repository root:

```sh
python3 -m unittest discover -s tests -p 'test_platform_*.py' -v
```

The test suite uses temporary SQLite files and a controllable clock. Production
deployment should use a durable database volume and regular encrypted backups.
