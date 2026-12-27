#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-$ROOT/dist/opticraft-pi1-armv6}"
GAME_BIN="${OPTICRAFT_GAME_BINARY:-$ROOT/bin/pi1/OptiCraft}"
ASSET_ROOT="${OPTICRAFT_ASSET_ROOT:-$ROOT/data}"

if [[ ! -x "$GAME_BIN" ]]; then
  echo "Missing executable Pi 1 game binary: $GAME_BIN" >&2
  exit 2
fi

rm -rf "$OUT"
mkdir -p "$OUT/bin" "$OUT/assets" "$OUT/resources"
install -m 0755 "$GAME_BIN" "$OUT/bin/OptiCraft"

for name in assets resources; do
  source_dir="$ASSET_ROOT/$name"
  if [[ -d "$source_dir" ]]; then
    cp -a "$source_dir/." "$OUT/$name/"
  fi
done

if [[ -s "$OUT/assets/terrain.png" ]]; then
  runtime_status="READY_FOR_HARDWARE_TEST"
  status_detail="Required terrain.png is present. Hardware launch and rendering are still unverified."
else
  runtime_status="INCOMPLETE_MISSING_ASSETS"
  status_detail="Required file assets/terrain.png is missing. The executable can be inspected, but the game service will not start. Supply the game assets from an authorized OptiCraft installation."
fi

cat > "$OUT/README-FIRST.txt" <<EOF
OptiCraft Pi Edition - Raspberry Pi 1 ARMv6 package

Status: $runtime_status
$status_detail

Contents:
- bin/OptiCraft: ARMv6 hard-float game executable
- assets/: game assets supplied at build time
- resources/: optional game resources supplied at build time
- SHA256SUMS: integrity hashes

Install/copy the complete bin, assets, and resources directories together.
The game service expects /opt/opticraft/bin/assets/terrain.png.
Do not expose the local controller port 8080 to the public internet.

A READY_FOR_HARDWARE_TEST status only means the required terrain asset was
found; it does not mean a physical Raspberry Pi has been tested.
EOF

(
  cd "$OUT"
  find bin assets resources -type f -print0 | sort -z | xargs -0 -r sha256sum > SHA256SUMS
)
printf '%s\n' "$runtime_status" > "$OUT/RUNTIME-STATUS.txt"
echo "Created package: $OUT ($runtime_status)"
