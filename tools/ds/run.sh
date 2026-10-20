#!/bin/sh
# Runs the DS ROM in melonDS (flatpak) with a private config and SD folder
# (sdroot/), leaving the user's own melonDS setup alone. Emulator stdout,
# including the game's no$gba debug log, goes to .dsrun/run.log.
#   tools/ds/run.sh [seconds]     (default: run until closed)
#
# DSRUN=<dir> runs a second, independent copy instead (own config, SD image,
# SD folder and ROM copy under <dir>, see private.sh) and, when it stops,
# kills only that copy -- for testing while a melonDS window is in use.
W="$(cd "$(dirname "$0")/../.." && pwd)"
SECS="$1"
R="${DSRUN:-$W/.dsrun}"
ROM="$W/src/dsi/OptiCraftDS.nds"
[ -n "$DSRUN" ] && ROM="$R/OptiCraftDS.nds"
# XDG_CONFIG_HOME has to be set INSIDE the sandbox: flatpak overwrites it after
# applying --env, which silently sent an earlier version of this script to the
# user's real melonDS config.
CMD="flatpak run --command=sh net.kuribo64.melonDS -c"
# No flatpak build on this machine: use the melonDS on PATH the same way.
flatpak info net.kuribo64.melonDS >/dev/null 2>&1 || CMD="sh -c"
# stdbuf: the emulator's output is a pipe or a file here, and unless it is
# written a line at a time the end of the log is lost when the emulator is
# killed -- which is exactly when the end is what one wants to read.
# Sound: a run without a window (the default, and drive.py's) is silent, so
# that a test at night plays nothing through the speakers. DSAUDIO=<sink>
# sends it to that PulseAudio sink instead (a null sink to record from, see
# audio.sh); a run with a window (DSQPA=wayland) sounds as usual.
AUDIO="SDL_AUDIODRIVER=dummy"
[ -n "$DSAUDIO" ] && AUDIO="SDL_AUDIODRIVER=pulseaudio PULSE_SINK=$DSAUDIO"
[ "$DSQPA" = wayland ] && [ -z "$DSAUDIO" ] && AUDIO=""
INNER="XDG_CONFIG_HOME=$R/config QT_QPA_PLATFORM=${DSQPA:-offscreen} $AUDIO exec stdbuf -oL -eL melonDS $ROM"
if [ -n "$SECS" ]; then
    timeout "$SECS" $CMD "$INNER" > "$R/run.log" 2>&1
    [ -z "$DSRUN" ] && flatpak kill net.kuribo64.melonDS 2>/dev/null
    # -KILL: melonDS ignores SIGTERM when it has no window to close.
    pkill -KILL -f "melonDS $ROM" 2>/dev/null
else
    $CMD "$INNER" 2>&1 | tee "$R/run.log"
fi
