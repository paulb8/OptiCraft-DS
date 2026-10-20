#!/bin/sh
# Like world.sh, but also has the game build its block test scene in front of
# the player (dsiBuildTestScene in src/client/Minecraft.cpp: redstone dust,
# torches, ladder, rails, glass, pressure plate on a stone floor) and takes a
# screenshot of it.
#   tools/ds/scene.sh [DX DZ YAW PITCH] [drive.py commands]
# The four numbers move the camera from the default view (0 0 0 30).
W="$(cd "$(dirname "$0")/../.." && pwd)"
echo "scene ${1:-0 0 0 30}" > "$W/sdroot/OptiCraft/autostart.txt"
"$W/tools/ds/drive.py" "${2:-wait 105; shot scene}"
: > "$W/sdroot/OptiCraft/autostart.txt"
