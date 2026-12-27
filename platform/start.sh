#!/bin/sh
set -eu

# Railway supplies a stable public hostname and terminates TLS at its edge.
# Docker Compose keeps its existing Caddy network defaults.
if [ -n "${RAILWAY_PUBLIC_DOMAIN:-}" ]; then
  : "${OPTICRAFT_PUBLIC_ORIGIN:=https://${RAILWAY_PUBLIC_DOMAIN}}"
  : "${OPTICRAFT_ALLOWED_HOSTS:=${RAILWAY_PUBLIC_DOMAIN}}"
  : "${OPTICRAFT_PLATFORM_DATABASE:=/data/platform.sqlite3}"
  if [ -z "${OPTICRAFT_FORWARDED_ALLOW_IPS:-}" ] || [ "$OPTICRAFT_FORWARDED_ALLOW_IPS" = "*" ]; then
    echo "Set OPTICRAFT_FORWARDED_ALLOW_IPS to the exact trusted Railway proxy IP/CIDR; wildcard proxy trust is refused." >&2
    exit 78
  fi
else
  : "${OPTICRAFT_FORWARDED_ALLOW_IPS:=172.30.0.0/24}"
fi

export OPTICRAFT_PUBLIC_ORIGIN OPTICRAFT_ALLOWED_HOSTS OPTICRAFT_PLATFORM_DATABASE OPTICRAFT_FORWARDED_ALLOW_IPS
exec uvicorn app:app \
  --host 0.0.0.0 \
  --port "${PORT:-8000}" \
  --proxy-headers \
  --forwarded-allow-ips="${OPTICRAFT_FORWARDED_ALLOW_IPS:-172.30.0.0/24}" \
  --ws-max-size 1024 \
  --ws-ping-interval 20 \
  --ws-ping-timeout 20
