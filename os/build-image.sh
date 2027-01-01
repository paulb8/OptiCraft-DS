#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORK="${OPTICRAFT_PI_GEN_WORKDIR:-$ROOT/.pi-gen-work}"
# Pin the upstream image builder so the same source revision produces the
# same base system. Override only when deliberately updating pi-gen.
PI_GEN_REF="${OPTICRAFT_PI_GEN_REF:-ef670ac8d460d683c25cebdfededcdf782d7ae92}"
mkdir -p "$WORK"

ASSET_ROOT="${OPTICRAFT_ASSET_ROOT:-$ROOT/../data}"
LOOSE_ASSET_ROOT="$ASSET_ROOT"
ASSET_TMP=""
if [[ -n "${OPTICRAFT_ASSET_PAK:-}" ]]; then
  [[ -s "$OPTICRAFT_ASSET_PAK" ]] || { echo "OPTICRAFT_ASSET_PAK is not a readable file: $OPTICRAFT_ASSET_PAK" >&2; exit 2; }
  ASSET_TMP="$WORK/opticraft-assets"
  rm -rf "$ASSET_TMP"
  mkdir -p "$ASSET_TMP"
  python3 "$ROOT/extract-assets-pak.py" "$OPTICRAFT_ASSET_PAK" "$ASSET_TMP"
  # Merge explicitly supplied loose files over the archive without discarding other entries.
  for name in assets resources; do
    if [[ -d "$LOOSE_ASSET_ROOT/$name" ]]; then
      mkdir -p "$ASSET_TMP/$name"
      cp -a "$LOOSE_ASSET_ROOT/$name/." "$ASSET_TMP/$name/"
    fi
  done
  ASSET_ROOT="$ASSET_TMP"
fi

if [[ ! -d "$WORK/pi-gen/.git" ]]; then
  git clone --depth 1 https://github.com/RPi-Distro/pi-gen.git "$WORK/pi-gen"
fi
git -C "$WORK/pi-gen" fetch --depth 1 origin "$PI_GEN_REF"
git -C "$WORK/pi-gen" checkout --detach FETCH_HEAD

# Docker's static binfmt registration supplies ARM execution without the
# qemu-arm userspace wrapper package that pi-gen's legacy dependency list
# checks for. The workflow validates ARM hard-float execution with arch-test
# before invoking pi-gen, so remove only that obsolete wrapper check.
sed -i '/^qemu-arm:qemu-user-binfmt$/d' "$WORK/pi-gen/depends"

cp "$ROOT/pi-gen/config" "$WORK/pi-gen/config"
rm -rf "$WORK/pi-gen/stage-opticraft"
cp -a "$ROOT/pi-gen/stage-opticraft" "$WORK/pi-gen/stage-opticraft"
mkdir -p "$WORK/pi-gen/stage-opticraft/files"
cp "$ROOT/control/control_server.py" "$WORK/pi-gen/stage-opticraft/files/control_server.py"
cp "$ROOT/../platform/pi_agent.py" "$WORK/pi-gen/stage-opticraft/files/pi_agent.py"
cp "$ROOT/../platform/enroll_pi.py" "$WORK/pi-gen/stage-opticraft/files/enroll_pi.py"
cp "$ROOT/control/index.html" "$WORK/pi-gen/stage-opticraft/files/index.html"
cp "$ROOT/control/connect.html" "$WORK/pi-gen/stage-opticraft/files/connect.html"
cp "$ROOT/control/settings.html" "$WORK/pi-gen/stage-opticraft/files/settings.html"
cp "$ROOT/control/login.html" "$WORK/pi-gen/stage-opticraft/files/login.html"
cp "$ROOT/systemd/opticraft-web.service" "$WORK/pi-gen/stage-opticraft/files/opticraft-web.service"
cp "$ROOT/systemd/opticraft-agent.service" "$WORK/pi-gen/stage-opticraft/files/opticraft-agent.service"
cp "$ROOT/systemd/opticraft-identity.service" "$WORK/pi-gen/stage-opticraft/files/opticraft-identity.service"
cp "$ROOT/systemd/opticraft-game.service" "$WORK/pi-gen/stage-opticraft/files/opticraft-game.service"

# Include a locally built ARMv6 game binary and user-supplied assets when present.
# Proprietary game assets are intentionally not downloaded or bundled by this script.
GAME_BIN="${OPTICRAFT_GAME_BINARY:-$ROOT/../bin/pi1/OptiCraft}"
if [[ -x "$GAME_BIN" ]]; then
  REQUIRED_RUNTIME_ASSETS=(
    "terrain.png"
    "font/default.png" "font/alternate.png"
    "gui/gui.png" "gui/icons.png" "gui/items.png" "gui/background.png"
    "gui/inventory.png" "gui/crafting.png" "gui/furnace.png"
    "gui/container.png" "gui/trap.png" "gui/alchemy.png" "gui/enchant.png"
    "gui/allitems.png"
    "title/mojang.png" "title/mclogo.png" "title/splashes.txt"
    "title/bg/panorama0.png" "title/bg/panorama1.png" "title/bg/panorama2.png"
    "title/bg/panorama3.png" "title/bg/panorama4.png" "title/bg/panorama5.png"
    "terrain/sun.png" "terrain/moon_phases.png"
    "environment/clouds.png" "environment/rain.png" "environment/snow.png"
    "misc/tunnel.png" "misc/pumpkinblur.png" "misc/vignette.png"
    "item/xporb.png" "item/chest.png" "item/largechest.png" "item/arrows.png"
    "mob/char.png" "armor/power.png" "achievement/bg.png" "legacy/title.png" "legacy/panorama.png" "legacy/logo1.png" "legacy/logo2.png" "legacy/scroll_down.png" "legacy/pointer_panel.png" "legacy/tick.png" "legacy/tickbox.png" "legacy/tickbox_hovered.png" "cursor.png"
  )
  missing_assets=()
  for relative_path in "${REQUIRED_RUNTIME_ASSETS[@]}"; do
    if [[ ! -s "$ASSET_ROOT/assets/$relative_path" ]]; then
      missing_assets+=("$relative_path")
    fi
  done
  if [[ "${#missing_assets[@]}" -gt 0 ]]; then
    printf 'Refusing to build a game-enabled image: %s required assets are missing.\n' "${#missing_assets[@]}" >&2
    printf ' - %s\n' "${missing_assets[@]}" >&2
    echo "Supply the complete authorized OptiCraft asset set, or unset OPTICRAFT_GAME_BINARY for a controller-only custom OS." >&2
    exit 3
  fi
  cp "$GAME_BIN" "$WORK/pi-gen/stage-opticraft/files/OptiCraft"
elif [[ -n "${OPTICRAFT_GAME_BINARY:-}" ]]; then
  echo "OPTICRAFT_GAME_BINARY is set but is not an executable: $GAME_BIN" >&2
  exit 2
fi

for asset_dir in "$ASSET_ROOT/assets" "$ASSET_ROOT/resources"; do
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
