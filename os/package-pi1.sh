#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-$ROOT/dist/opticraft-pi1-armv6}"
GAME_BIN="${OPTICRAFT_GAME_BINARY:-$ROOT/bin/pi1/OptiCraft}"
ASSET_ROOT="${OPTICRAFT_ASSET_ROOT:-$ROOT/data}"
LOOSE_ASSET_ROOT="$ASSET_ROOT"
ASSET_TMP=""
if [[ -n "${OPTICRAFT_ASSET_PAK:-}" ]]; then
  [[ -s "$OPTICRAFT_ASSET_PAK" ]] || { echo "OPTICRAFT_ASSET_PAK is not a readable file: $OPTICRAFT_ASSET_PAK" >&2; exit 2; }
  ASSET_TMP="$(mktemp -d)"
  trap 'rm -rf "$ASSET_TMP"' EXIT
  python3 "$ROOT/os/extract-assets-pak.py" "$OPTICRAFT_ASSET_PAK" "$ASSET_TMP"
  # Explicit loose files override archive entries; untouched archive files remain intact.
  for name in assets resources; do
    if [[ -d "$LOOSE_ASSET_ROOT/$name" ]]; then
      mkdir -p "$ASSET_TMP/$name"
      cp -a "$LOOSE_ASSET_ROOT/$name/." "$ASSET_TMP/$name/"
    fi
  done
  ASSET_ROOT="$ASSET_TMP"
fi

# Runtime assets referenced by the current Pi game's boot, menu, HUD,
# inventory, weather, world-rendering and entity paths. Keep this list in
# sync with source resource paths. Missing optional-looking textures still
# produce checkerboard/missing-texture output in normal gameplay.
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

if [[ ! -x "$GAME_BIN" ]]; then
  echo "Missing executable Pi 1 game binary: $GAME_BIN" >&2
  exit 2
fi

rm -rf "$OUT"
mkdir -p "$OUT/bin/assets" "$OUT/bin/resources"
install -m 0755 "$GAME_BIN" "$OUT/bin/OptiCraft"

for name in assets resources; do
  source_dir="$ASSET_ROOT/$name"
  if [[ -d "$source_dir" ]]; then
    cp -a "$source_dir/." "$OUT/bin/$name/"
  fi
done

missing_assets=()
for relative_path in "${REQUIRED_RUNTIME_ASSETS[@]}"; do
  if [[ ! -s "$OUT/bin/assets/$relative_path" ]]; then
    missing_assets+=("$relative_path")
  fi
done

# Pi supports Ogg/WAV, APCM ADPCM (.adp) sound effects, and the archive's
# headerless 22,050 Hz mono signed-16-bit PCM music tracks. Validate the ADP
# header and require PCM files to contain complete 16-bit samples.
if ! find "$OUT/bin/resources" -type f \( -iname '*.ogg' -o -iname '*.wav' \) -print -quit | grep -q .; then
  if ! python3 - "$OUT/bin/resources" <<'PY'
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
    missing_assets+=("resources: no supported OGG, WAV, APCM ADP, or 16-bit PCM audio file")
  fi
fi

if [[ "${#missing_assets[@]}" -eq 0 ]]; then
  runtime_status="READY_FOR_HARDWARE_TEST"
  status_detail="All currently enumerated runtime assets are present. Physical hardware behavior is still unverified."
  : > "$OUT/MISSING-ASSETS.txt"
else
  runtime_status="INCOMPLETE_MISSING_ASSETS"
  status_detail="Missing ${#missing_assets[@]} referenced runtime assets. See MISSING-ASSETS.txt; do not treat this package as complete."
  printf '%s\n' "${missing_assets[@]}" > "$OUT/MISSING-ASSETS.txt"
fi

cat > "$OUT/README-FIRST.txt" <<EOF
OptiCraft Pi Edition - Raspberry Pi 1 ARMv6 package

Status: $runtime_status
$status_detail

Contents:
- bin/OptiCraft: ARMv6 hard-float game executable
- bin/assets/: game assets supplied at build time
- bin/resources/: optional game resources supplied at build time
- MISSING-ASSETS.txt: referenced runtime files absent from this package
- SHA256SUMS: integrity hashes for all files in bin/

Copy the complete bin/ directory to /opt/opticraft/bin/ only after reviewing
the status and missing-asset report. The package status does not prove that
the game launches or renders correctly on physical Raspberry Pi hardware.
Do not expose the local controller port 8080 to the public internet.
EOF

(
  cd "$OUT"
  find bin -type f -print0 | sort -z | xargs -0 -r sha256sum > SHA256SUMS
)
printf '%s\n' "$runtime_status" > "$OUT/RUNTIME-STATUS.txt"
echo "Created package: $OUT ($runtime_status)"
if [[ "${#missing_assets[@]}" -gt 0 ]]; then
  printf 'Missing referenced runtime assets (%s):\n' "${#missing_assets[@]}"
  printf ' - %s\n' "${missing_assets[@]}"
fi
