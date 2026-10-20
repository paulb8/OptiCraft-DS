#!/bin/sh
# Runs the ROM headlessly for N seconds, then attaches gdb to melonDS's ARM9
# stub and prints a backtrace: answers "where is it stuck" for a hang.
#   tools/ds/bt.sh [seconds=40]
#   tools/ds/bt.sh attach     ask an emulator that is already running instead
#                             (one started with its gdb stub on: the normal
#                             setup, or private.sh with DSGDB=1) and leave it
#                             and its log alone. Without "attach" every melonDS
#                             is closed at the end, a window being played in too.
W="$(cd "$(dirname "$0")/../.." && pwd)"
if [ "$1" = attach ]; then
    timeout 12 /opt/devkitpro/devkitARM/bin/arm-none-eabi-gdb -q -batch \
        -ex 'set pagination off' -ex 'target remote localhost:3333' \
        -ex 'bt 25' -ex 'info registers pc lr sp cpsr' -ex 'detach' \
        "$W/src/dsi/build/OptiCraftDS.elf" 2>&1 | grep -v '^warning' | cut -c1-200
    exit
fi
"$W/tools/ds/run.sh" $(( ${1:-40} + 15 )) &
sleep "${1:-40}"
timeout 12 /opt/devkitpro/devkitARM/bin/arm-none-eabi-gdb -q -batch \
    -ex 'set pagination off' -ex 'target remote localhost:3333' \
    -ex 'bt 25' -ex 'info registers pc lr sp cpsr' -ex 'detach' \
    "$W/src/dsi/build/OptiCraftDS.elf" 2>&1 | grep -v '^warning' | cut -c1-200
flatpak kill net.kuribo64.melonDS 2>/dev/null
wait
