#!/bin/sh
# Boots the ROM headlessly straight into "AutoWorld" (via sdroot's
# autostart.txt developer marker, which this creates) and runs the drive.py
# commands given as $1. Default: wait two minutes and take a screenshot.
W="$(cd "$(dirname "$0")/../.." && pwd)"
: > "$W/sdroot/OptiCraft/autostart.txt"   # emptied: scene.sh leaves its request in it
exec "$W/tools/ds/drive.py" "${1:-wait 120; shot world}"
