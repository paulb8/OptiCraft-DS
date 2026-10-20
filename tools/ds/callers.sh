#!/bin/sh
# Who calls a function, by sampling: stops the game at every Nth call of
# FUNCTION and prints the callers. For the library routines the sampling
# profiler (prof.sh) reports without saying on whose behalf they ran.
#   tools/ds/callers.sh FUNCTION [SAMPLES=25] [EVERY=200] [DEPTH=7]
# COND='$r2 > 256' counts only the calls where that holds (here: copies over 256 bytes).
# Needs an emulator already running with its gdb stub on, e.g. in another shell
#   DSGDB=1 tools/ds/private.sh "world NAME" "wait 400"
# and leaves it halted afterwards.
W="$(cd "$(dirname "$0")/../.." && pwd)"
C="${TMPDIR:-/tmp}/ds-callers.gdb"
{
    echo 'set pagination off'; echo 'target remote localhost:3333'; echo "break $1 ${COND:+if $COND}"
    i=0
    while [ $i -lt "${2:-25}" ]; do
        echo "ignore 1 ${3:-200}"; echo continue; echo "bt ${4:-7}"; echo 'echo ----\n'
        i=$((i + 1))
    done
} > "$C"
# One line per distinct chain of callers, most frequent first.
timeout 600 /opt/devkitpro/devkitARM/bin/arm-none-eabi-gdb -q -batch -x "$C" "$W/src/dsi/build/OptiCraftDS.elf" 2>&1 \
    | python3 -c '
import sys, re, collections
seen = collections.Counter()
for block in sys.stdin.read().split("----"):
    names = re.findall(r"^#\d+\s+(?:0x[0-9a-f]+ in )?([^\n(]+?) ?\(", block, re.M)
    if len(names) > 1:
        seen[" < ".join(n.strip() for n in names[1:])] += 1
for k, v in seen.most_common():
    print(v, k[:400])
'
