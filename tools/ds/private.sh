#!/bin/sh
# Runs drive.py commands in a second, independent emulator: its own config, SD
# image, SD folder and ROM copy under .dsrun-private/, so it can run while a
# melonDS window is open on the normal setup and never kills that window.
#   tools/ds/private.sh "scene 0 0 0 30" "wait 105; shot name"
# $1 is written to the private card's autostart.txt (empty = plain AutoWorld,
# "world FOLDER" = that existing save, "scene ..." = AutoWorld + test scene,
# "creative" = a creative-mode world; add "oom" to any of them to have the game
# run out of memory five seconds in;
# "menu" = no autostart.txt, so the game stops at its main menu),
# $2 is the drive.py script. Shots land in .dsrun-private/shots/, the game log
# is printed by:  DSRUN=.dsrun-private tools/ds/log.sh
W="$(cd "$(dirname "$0")/../.." && pwd)"
R="$W/.dsrun-private"
mkdir -p "$R/config/melonDS" "$R/sdroot/OptiCraft"
[ -d "$R/sdroot/OptiCraft/data" ] || cp -r "$W/sdroot/OptiCraft/data" "$R/sdroot/OptiCraft/"
# The normal setup's screen layout is whatever the user last picked in the
# emulator's menus; screenshots need the plain one, top above bottom.
sed -e "s|$W/.dsrun/dldi.bin|$R/dldi.bin|" -e "s|$W/sdroot|$R/sdroot|" \
    -e "s|^ScreenLayout = .*|ScreenLayout = 0|" -e "s|^ScreenSizing = .*|ScreenSizing = 0|" \
    -e "s|^ScreenRotation = .*|ScreenRotation = 0|" -e "s|^ScreenSwap = .*|ScreenSwap = false|" \
    "$W/.dsrun/config/melonDS/melonDS.toml" > "$R/config/melonDS/melonDS.toml"
# No game controller: melonDS reads one whether or not its window has the
# focus, so a controller being used in another emulator would play this copy
# too (it paused a test run and quit to the title screen).
sed -i -e '/^\[Instance0.Joystick\]/,/^$/ s/^\([A-Za-z_]* = \).*/\1-1/' "$R/config/melonDS/melonDS.toml"
# The lid is on the P key here, for drive.py's "hold lid" / "release lid".
sed -i -e '/^\[Instance0.Keyboard\]/,/^$/ s/^HK_Lid = .*/HK_Lid = 80/' "$R/config/melonDS/melonDS.toml"
# And a DSi's power button on O ("key power").
sed -i -e '/^\[Instance0.Keyboard\]/,/^$/ s/^HK_PowerButton = .*/HK_PowerButton = 79/' "$R/config/melonDS/melonDS.toml"
# DSI=1: the emulated console is a DSi (16 MB, the game runs in DSi mode),
# with your own DSi BIOS and firmware dumps and a copy of your NAND image
# (DSIFILES, default .dsrun/dsi: a folder or link holding bios7i.bin,
# bios9i.bin, dsfirmware.bin and nand.bin), and the same SD folder on the
# DSi's own SD slot.
if [ -n "$DSI" ]; then
    D="${DSIFILES:-$W/.dsrun/dsi}"
    [ -f "$D/nand.bin" ] || { echo "DSI=1: no nand.bin in $D (set DSIFILES)"; exit 1; }
    [ -f "$R/dsi-nand.bin" ] || cp "$D/nand.bin" "$R/dsi-nand.bin"
    sed -i -e "s|^ConsoleType = .*|ConsoleType = 1|" \
        -e "/^\[DSi\]/,/^\$/ { s|^NANDPath = .*|NANDPath = \"$R/dsi-nand.bin\"|; s|^BIOS7Path = .*|BIOS7Path = \"$D/bios7i.bin\"|; s|^BIOS9Path = .*|BIOS9Path = \"$D/bios9i.bin\"|; s|^FirmwarePath = .*|FirmwarePath = \"$D/dsfirmware.bin\"|; }" \
        -e "/^\[DSi.SD\]/,/^\$/ { s|^Enable = .*|Enable = true|; s|^FolderSync = .*|FolderSync = true|; s|^FolderPath = .*|FolderPath = \"$R/sdroot\"|; s|^ImagePath = .*|ImagePath = \"$R/dsisd.bin\"|; }" \
        "$R/config/melonDS/melonDS.toml"
    [ -n "$FRESH" ] && rm -f "$R/dsisd.bin" "$R/dsisd.bin.idx"
fi
# NET=1: Wi-Fi. melonDS's own firmware is used instead of the console's dump,
# because it comes set up for the emulator's access point (melonAP); the PC
# is 10.64.0.1 from inside, so autostart "connect 10.64.0.1" reaches a server
# running here (tools/ds/mcserver.sh).
[ -n "$NET" ] && sed -i -e "s|^ExternalBIOSEnable = .*|ExternalBIOSEnable = false|" "$R/config/melonDS/melonDS.toml"
# DSGDB=1: the copy listens for gdb on port 3333 (the JIT has to be off for
# that), to ask a hung game where it is:
#   arm-none-eabi-gdb -batch -ex 'target remote :3333' -ex bt src/dsi/build/OptiCraftDS.elf
[ -n "$DSGDB" ] && sed -i -e '/^\[Instance0.Gdb\]/,/^$/ s/^Enabled = .*/Enabled = true/' \
    -e '/^\[JIT\]/,/^$/ s/^Enable = .*/Enable = false/' "$R/config/melonDS/melonDS.toml"
# FRESH=1: start from the saves as they are in .dsrun-private/sdroot, not as
# the last run left them on the emulated card (where the game saved a player
# position, explored chunks and so on). Needed for a run to be repeatable.
[ -n "$FRESH" ] && rm -f "$R/dldi.bin" "$R/dldi.bin.idx"
# NET=1 runs the multiplayer ROM (MP=1 tools/ds/build.sh), under the usual name.
SRC=OptiCraftDS; [ -n "$NET" ] && SRC=OptiCraftDS-MP
cp "$W/src/dsi/$SRC.nds" "$R/OptiCraftDS.nds"
# Saves other than AutoWorld are copied from the normal card when missing.
mkdir -p "$R/sdroot/OptiCraft/saves"
for S in "$W/sdroot/OptiCraft/saves"/*; do
    N="$(basename "$S")"
    [ "$N" = AutoWorld ] || [ -e "$R/sdroot/OptiCraft/saves/$N" ] || cp -r "$S" "$R/sdroot/OptiCraft/saves/"
done
if [ "$1" = menu ]; then rm -f "$R/sdroot/OptiCraft/autostart.txt"
else printf '%s\n' "$1" > "$R/sdroot/OptiCraft/autostart.txt"; fi
# TOUR="DX DZ [Y]": the player is carried DX, DZ blocks a second through the
# world (at height Y if given) and cannot be hurt, to measure travelling.
if [ -n "$TOUR" ]; then printf '%s\n' "$TOUR" > "$R/sdroot/OptiCraft/tour.txt"; else rm -f "$R/sdroot/OptiCraft/tour.txt"; fi
DSRUN="$R" exec "$W/tools/ds/drive.py" "${2:-wait 105; shot private}"
