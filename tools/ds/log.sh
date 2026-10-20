#!/bin/sh
# Prints the game's debug.log straight out of melonDS's emulated SD image
# (.dsrun/dldi.bin), which works even when the emulator was killed before it
# synced the image back to sdroot/.
W="$(cd "$(dirname "$0")/../.." && pwd)"
mtype -i "${DSRUN:-$W/.dsrun}/dldi.bin@@32256" ::OptiCraft/debug.log
