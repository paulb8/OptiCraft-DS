#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK="${OPTICRAFT_PI_GEN_WORKDIR:-$ROOT/.pi-gen-work}"
mkdir -p "$WORK"

if [[ ! -d "$WORK/pi-gen/.git" ]]; then
  git clone --depth 1 https://github.com/RPi-Distro/pi-gen.git "$WORK/pi-gen"
else
  git -C "$WORK/pi-gen" pull --ff-only
fi

cp "$ROOT/pi-gen/config" "$WORK/pi-gen/config"
rm -rf "$WORK/pi-gen/stage-opticraft"
cp -a "$ROOT/pi-gen/stage-opticraft" "$WORK/pi-gen/stage-opticraft"
mkdir -p "$WORK/pi-gen/stage-opticraft/files"
cp "$ROOT/control/control_server.py" "$WORK/pi-gen/stage-opticraft/files/control_server.py"
cp "$ROOT/control/index.html" "$WORK/pi-gen/stage-opticraft/files/index.html"
cp "$ROOT/systemd/opticraft-web.service" "$WORK/pi-gen/stage-opticraft/files/opticraft-web.service"
cp "$ROOT/systemd/opticraft-game.service" "$WORK/pi-gen/stage-opticraft/files/opticraft-game.service"

# Include a locally built ARMv6 game binary and user-supplied assets when present.
# Proprietary game assets are intentionally not downloaded or bundled by this script.
GAME_BIN="${OPTICRAFT_GAME_BINARY:-$ROOT/../bin/pi1/OptiCraft}"
if [[ -x "$GAME_BIN" ]]; then
  cp "$GAME_BIN" "$WORK/pi-gen/stage-opticraft/files/OptiCraft"
elif [[ -n "${OPTICRAFT_GAME_BINARY:-}" ]]; then
  echo "OPTICRAFT_GAME_BINARY is set but is not an executable: $GAME_BIN" >&2
  exit 2
fi

for asset_dir in "$ROOT/../data/assets" "$ROOT/../data/resources"; do
  if [[ -d "$asset_dir" ]]; then
    name="$(basename "$asset_dir")"
    mkdir -p "$WORK/pi-gen/stage-opticraft/files/$name"
    cp -a "$asset_dir/." "$WORK/pi-gen/stage-opticraft/files/$name/"
  fi
done

cd "$WORK/pi-gen"
sudo ./build.sh

DEPLOY="$WORK/pi-gen/deploy"
mapfile -t IMAGES < <(find "$DEPLOY" -maxdepth 1 -type f -name '*.img.xz' -print | sort)
if [[ "${#IMAGES[@]}" -eq 0 ]]; then
  echo "pi-gen finished without producing a .img.xz image in $DEPLOY" >&2
  exit 1
fi

echo "Validated image outputs:"
for image in "${IMAGES[@]}"; do
  xz --test "$image"
  sha256sum "$image"
  printf '%s\n' "$image"
done
