#!/bin/sh
# Builds the plain-DS (DS Lite, 4 MB) ROM with the BlocksDS Docker image.
#   tools/ds/build.sh [extra make args]
# Output: src/dsi/OptiCraftDS.nds (MP=1: OptiCraftDS-MP.nds), log in src/dsi/build-ds.log
set -e
# CLEAN=1 forces a full recompile (needed after changing any -D flag: object
# files land in src/dsi/build/ and src/dsi/external/, and make does not track flags).
W="$(cd "$(dirname "$0")/../.." && pwd)"
# MP=1 builds the ROM with multiplayer in it, OptiCraftDS-MP.nds (see
# MULTIPLAYER in Makefile.game for why that is a ROM of its own). The object
# files of the two are not kept apart, so switching from one to the other is a
# full recompile; .variant remembers which one the object files belong to.
NAME=OptiCraftDS; VARIANT=sp
[ -n "$MP" ] && { NAME=OptiCraftDS-MP; VARIANT=mp; }
VARIANT="$VARIANT mc=${MINECRAFT_DS:-0}"
[ "$(cat "$W/src/dsi/build/.variant" 2>/dev/null)" = "$VARIANT" ] || CLEAN=1
[ -n "$CLEAN" ] && rm -rf "$W/src/dsi/build" "$W/src/dsi/external"
mkdir -p "$W/src/dsi/build" && echo "$VARIANT" > "$W/src/dsi/build/.variant"
docker run --rm -u "$(id -u):$(id -g)" -v "$W:$W" -w "$W/src/dsi" \
    -e NAME="$NAME" -e MULTIPLAYER="${MP:+1}" -e MINECRAFT_DS="${MINECRAFT_DS:-0}" \
    skylyrac/blocksds:slim-latest sh -c \
    'make -f Makefile.game -j"$(nproc)" NAME=$NAME MULTIPLAYER=$MULTIPLAYER MINECRAFT_DS=$MINECRAFT_DS \
        SPECS=$BLOCKSDS/sys/crts/ds_arm9.specs "$@" > build-ds.log 2>&1' sh "$@" \
    || { grep -nE "error|undefined reference|overflowed|will not fit" "$W/src/dsi/build-ds.log" | head -40; echo BUILD FAILED; exit 1; }
# Section sizes, if a host arm-none-eabi-size is around (devkitARM or PATH).
SIZE=/opt/devkitpro/devkitARM/bin/arm-none-eabi-size
[ -x "$SIZE" ] || SIZE="$(command -v arm-none-eabi-size)" || exit 0
"$SIZE" -A "$W/src/dsi/build/$NAME.elf" \
    | awk '/^\.text|^\.rodata|^\.ARM\.extab|^ARM\.exidx|^\.data|^\.bss|^\.init_array/ {printf "%-12s %8d\n",$1,$2; t+=$2} END {printf "static total %8d (%.2f MB); heap to 0x02380000: %d KB\n", t, t/1048576, (0x380000-t)/1024}'
