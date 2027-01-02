#!/usr/bin/env bash
set -euo pipefail

ARTIFACT_DIR="${1:?Usage: stage-pi1-artifact.sh ARTIFACT_DIR REPOSITORY_ROOT}"
REPO_ROOT="${2:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
STATUS_FILE="$ARTIFACT_DIR/RUNTIME-STATUS.txt"
GAME_BINARY="$ARTIFACT_DIR/bin/OptiCraft"

# Keep this gate aligned with REQUIRED_RUNTIME_ASSETS in package-pi1.sh.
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
    missing_assets=()
    for relative_path in "${REQUIRED_RUNTIME_ASSETS[@]}"; do
      if [[ ! -s "$ARTIFACT_DIR/bin/assets/$relative_path" ]]; then
        missing_assets+=("$relative_path")
      fi
    done
    if [[ "${#missing_assets[@]}" -gt 0 ]]; then
      printf 'ARMv6 artifact falsely claims READY_FOR_HARDWARE_TEST; %s required assets are missing:\n' "${#missing_assets[@]}" >&2
      printf ' - %s\n' "${missing_assets[@]}" >&2
      exit 3
    fi
    if [[ -s "$ARTIFACT_DIR/MISSING-ASSETS.txt" ]]; then
      echo "ARMv6 artifact claims READY_FOR_HARDWARE_TEST but MISSING-ASSETS.txt is not empty." >&2
      exit 3
    fi
    if [[ ! -d "$ARTIFACT_DIR/bin/resources" ]] || ! find "$ARTIFACT_DIR/bin/resources" -type f \( -iname '*.ogg' -o -iname '*.wav' \) -print -quit | grep -q .; then
      if ! python3 - "$ARTIFACT_DIR/bin/resources" <<'PY'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
for path in root.rglob("*"):
    if not path.is_file():
        continue
    try:
        if path.suffix.lower() == ".pcm" and path.stat().st_size >= 2 and path.stat().st_size % 2 == 0:
            raise SystemExit(0)
        if path.suffix.lower() == ".adp":
            data_size = path.stat().st_size
            with path.open("rb") as stream:
                header = stream.read(16)
            if len(header) != 16 or header[:4] != b"APCM" or header[5] not in (1, 2):
                continue
            channels = header[5]
            pitch = int.from_bytes(header[8:12], "little")
            samples = int.from_bytes(header[12:16], "little")
            supported_rates = (11025, 12000, 22050, 24000, 32000, 44100, 48000)
            valid_pitch = any(
                (channels == 2 or rate not in (12000, 24000)) and
                abs(pitch - (rate * 4096 // 48000)) <= 1
                for rate in supported_rates
            )
            blocks = (samples + 27) // 28
            required_size = 16 + blocks * 16 * channels
            if (samples > 0 and samples <= 44100 * 60 * 30 and
                    valid_pitch and required_size <= data_size):
                raise SystemExit(0)
    except OSError:
        pass
raise SystemExit(1)
PY
      then
        echo "ARMv6 artifact claims READY_FOR_HARDWARE_TEST but contains no supported OGG, WAV, APCM ADP, or 16-bit PCM audio." >&2
        exit 3
      fi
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
    echo "::warning::ARMv6 executable exists, but its package is incomplete. Building a controller-only image."
    ;;
  *)
    echo "Unrecognized ARMv6 runtime status: $status" >&2
    exit 2
    ;;
esac
