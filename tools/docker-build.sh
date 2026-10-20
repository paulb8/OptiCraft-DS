#!/bin/sh
# Runs inside the build image (see Dockerfile); build.sh and build.bat start it.
# Builds the ROM(s) and, when input/ holds a Minecraft 1.2.5 jar, the game's
# SD card folder, all into out/sd-card/.
#   MP=1           also build OptiCraftDS-MP.nds (multiplayer)
#   MINECRAFT_DS=1 see MINECRAFT_DS in src/dsi/Makefile.game
set -e
cd "$(dirname "$0")/.."
OUT=out/sd-card
mkdir -p "$OUT"

rom() { # rom NAME MULTIPLAYER
    # Object files are shared between ROM variants and make does not track
    # -D flags, so a different variant than last time starts clean.
    variant="$1 mc=${MINECRAFT_DS:-0}"
    if [ "$(cat src/dsi/build/.variant 2>/dev/null)" != "$variant" ]; then
        rm -rf src/dsi/build src/dsi/external
    fi
    mkdir -p src/dsi/build && echo "$variant" > src/dsi/build/.variant
    echo "Building $1.nds (takes a few minutes the first time)..."
    if ! make -C src/dsi -f Makefile.game -j"$(nproc)" NAME="$1" MULTIPLAYER="$2" \
            MINECRAFT_DS="${MINECRAFT_DS:-0}" SPECS="$BLOCKSDS/sys/crts/ds_arm9.specs" \
            > "out/$1-build.log" 2>&1; then
        grep -nE "error|undefined reference|overflowed|will not fit" "out/$1-build.log" | head -40
        echo "BUILD FAILED: see out/$1-build.log"
        exit 1
    fi
    cp "src/dsi/$1.nds" "$OUT/"
    echo "  -> $OUT/$1.nds"
}

rom OptiCraftDS 0
[ -n "$MP" ] && [ "$MP" != 0 ] && rom OptiCraftDS-MP 1

JAR="$(ls input/*.jar 2>/dev/null | head -n 1)"
if [ -n "$JAR" ]; then
    RES=""
    [ -d input/resources ] && RES=input/resources
    if [ -n "$RES" ] && [ -f "$OUT/OptiCraft/data/sounds.pak" ] && [ -f "$OUT/OptiCraft/data/music.pak" ] \
            && [ -z "$(find "$RES" -newer "$OUT/OptiCraft/data/music.pak" -print -quit)" ]; then
        echo "Sounds already packed (delete out/sd-card/OptiCraft/data/*.pak to redo)"
        RES=""
    fi
    python3 tools/ds/mkcard.py "$JAR" "$RES" "$OUT"
else
    echo
    echo "No Minecraft 1.2.5 jar in input/, so out/sd-card has only the ROM."
    echo "Put your own minecraft 1.2.5 jar (and optionally its resources folder)"
    echo "in input/ and build again to get the game's data folder as well."
fi
echo
echo "Done. Copy everything in out/sd-card/ to the root of your SD card."
