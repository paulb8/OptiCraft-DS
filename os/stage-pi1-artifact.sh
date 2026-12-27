#!/usr/bin/env bash
set -euo pipefail

ARTIFACT_DIR="${1:?Usage: stage-pi1-artifact.sh ARTIFACT_DIR REPOSITORY_ROOT}"
REPO_ROOT="${2:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
STATUS_FILE="$ARTIFACT_DIR/RUNTIME-STATUS.txt"
GAME_BINARY="$ARTIFACT_DIR/bin/OptiCraft"

if [[ ! -x "$GAME_BINARY" ]]; then
  echo "ARMv6 artifact is missing executable bin/OptiCraft" >&2
  exit 2
fi
if [[ ! -s "$STATUS_FILE" ]]; then
  echo "ARMv6 artifact is missing RUNTIME-STATUS.txt" >&2
  exit 2
fi
if [[ ! -s "$ARTIFACT_DIR/SHA256SUMS" ]]; then
  echo "ARMv6 artifact is missing SHA256SUMS" >&2
  exit 2
fi
(
  cd "$ARTIFACT_DIR"
  sha256sum --check --status SHA256SUMS || {
    echo "ARMv6 artifact checksum verification failed" >&2
    exit 4
  }
)

status="$(tr -d '\r\n' < "$STATUS_FILE")"
case "$status" in
  READY_FOR_HARDWARE_TEST)
    if [[ ! -s "$ARTIFACT_DIR/bin/assets/terrain.png" ]]; then
      echo "ARMv6 package claims required assets are ready, but terrain.png is missing." >&2
      exit 3
    fi
    mkdir -p "$REPO_ROOT/bin/pi1" "$REPO_ROOT/data/assets" "$REPO_ROOT/data/resources"
    install -m 0755 "$GAME_BINARY" "$REPO_ROOT/bin/pi1/OptiCraft"
    cp -a "$ARTIFACT_DIR/bin/assets/." "$REPO_ROOT/data/assets/"
    if [[ -d "$ARTIFACT_DIR/bin/resources" ]]; then
      cp -a "$ARTIFACT_DIR/bin/resources/." "$REPO_ROOT/data/resources/"
    fi
    echo "Staged game binary and authorized runtime assets."
    ;;
  INCOMPLETE_MISSING_ASSETS)
    echo "::warning::ARMv6 executable exists, but its package has no required terrain asset. Building a controller-only image."
    ;;
  *)
    echo "Unrecognized ARMv6 runtime status: $status" >&2
    exit 2
    ;;
esac
