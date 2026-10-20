#!/bin/sh
# Boots the ROM headlessly, creates a new world from the menus, then runs any
# extra drive.py commands given as $1. Screenshots land in .dsrun/shots/.
W="$(cd "$(dirname "$0")/../.." && pwd)"
# Slow, well-separated presses: the menus drop or repeat input when a press is
# shorter than a frame or two, and frame time differs a lot between builds.
D="wait 1.5; key down 0.3"
exec "$W/tools/ds/drive.py" "wait 45; key a 0.3; wait 6; key a 0.3; wait 8; key start 0.3; wait 3; $D; $D; $D; $D; $D; wait 1.5; shot precreate; key a 0.3; ${1:-wait 120; shot world}"
