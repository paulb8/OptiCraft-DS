# OptiCraft Pi Edition release readiness

This document separates automated checks from tests that require physical hardware or a real deployment. A green CI run is not a release approval.

## Automated checks

Run the repository workflows on every change to the Pi OS, platform, or website:

- Python syntax and unit tests for the controller and platform.
- Browser JavaScript syntax and HTML parsing.
- Shell syntax checks for image and package scripts.
- ARMv6 hard-float cross-compilation and QEMU smoke execution.
- Runtime package layout and required terrain-asset checks.
- Container build validation.

Review the full workflow logs and artifact status. Do not treat a successful compile as proof that SDL/KMSDRM initializes on a physical Pi.

## Hardware acceptance

Use a Raspberry Pi 1 with the exact intended OS image, display, and authorized OptiCraft assets. Complete the hardware, clean-install, update, recovery, and long-run sections in [PI_FIELD_TEST.md](PI_FIELD_TEST.md). Record the commit, OS, resolution, FPS measurement method, memory, temperature, and failures.

Do not advertise a frame-rate target or 3DS-equivalent performance until measured on the target hardware.

## Cloud acceptance

Before enabling real users:

1. Deploy only to a private test environment with guardian/owner authorization for any hosting account or costs.
2. Terminate TLS at a trusted edge and use HTTPS/WSS only. Do not expose the Pi's port 8080 to the public internet.
3. Keep one Uvicorn worker for the current process-local WebSocket registry. Multi-worker or multi-host operation is unsupported until a shared connection broker is implemented and tested.
4. Configure a persistent volume mounted at `/data`; verify `OPTICRAFT_PLATFORM_DATABASE=/data/platform.sqlite3`.
5. Set `OPTICRAFT_FORWARDED_ALLOW_IPS` to the exact trusted Railway ingress proxy IP/CIDR. Startup now refuses an unset or wildcard (`*`) trusted-proxy list on Railway; do not guess the CIDR.
6. Confirm allowed host and public origin match the actual HTTPS hostname.
6. Keep secrets out of source control, deployment logs, screenshots, and support messages.
7. Test account isolation, two-device routing, credential revocation, disconnect release-all, server restart, database persistence, and backup restoration.
8. Monitor service health and disk space. Keep a known-good image and a tested rollback path.

The current platform is not considered production-ready solely because the Docker image builds. The current WebSocket registry is process-local and is intentionally single-worker.

## Backup and restore

Use the included SQLite maintenance utility. It uses SQLite's online backup API so a live WAL-mode database is copied consistently, verifies integrity and foreign keys, creates files with mode 0600 in private mode-0700 directories, and refuses to overwrite an existing destination:

```sh
python3 platform/db_maintenance.py backup \
  /data/platform.sqlite3 \
  /secure-backup/opticraft-platform.sqlite3
python3 platform/db_maintenance.py verify \
  /secure-backup/opticraft-platform.sqlite3
python3 platform/db_maintenance.py restore \
  /secure-backup/opticraft-platform.sqlite3 \
  /data/platform-restored.sqlite3
```

The restore command writes to a new path; point a separate staging instance at that file and verify accounts and device records before any planned production recovery. Do not overwrite a live database. Keep backups encrypted and access-controlled. Do not put raw device credentials, browser cookies, or controller tokens in backups shared outside the trusted operator group.

## Attribution and asset rights

Heritage OptiCraft created the original OptiCraft game. OptiCraft Pi Edition is an adaptation for Raspberry Pi. Keep that distinction in documentation and distribution. Only include game assets when the project owner has authorization to redistribute them; CI deliberately does not fetch or fabricate proprietary assets. Because this repository is public, its ARMv6 workflow excludes all game assets from downloadable artifacts by default. The repository owner must set the Actions secret `OPTICRAFT_ASSET_REDISTRIBUTION_ALLOWED` to the exact value `true` only after confirming redistribution permission; otherwise the artifact remains an incomplete executable-only package and the OS image workflow builds a controller-only image. Never commit proprietary assets to this public repository.

## Release status

Until the physical Pi 1 acceptance checklist and cloud acceptance checklist are completed and recorded, label builds as **test builds**. Hardware tests, live deployment, and recovery drills must be performed by an authorized project owner on the actual equipment and hosting environment.
