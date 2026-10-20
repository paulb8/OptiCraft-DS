#!/bin/sh
# Records what the game plays, without a sound leaving the PC: a private run
# (private.sh) with its audio sent to a null sink, captured to a WAV.
#   tools/ds/audio.sh "<autostart text>" "<drive script>" [out.wav]
# Prints the loudness of each second so a silent game is obvious.
W="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${3:-$W/.dsrun-private/audio.wav}"
MOD="$(pactl load-module module-null-sink sink_name=dsaudio sink_properties=device.description=dsaudio)" || exit 1
trap 'kill $REC 2>/dev/null; pactl unload-module "$MOD"' EXIT
parec -d dsaudio.monitor --format=s16le --rate=32000 --channels=2 --file-format=wav "$OUT" &
REC=$!
# PULSE_SINK is not honoured for the flatpak (the sound server puts the stream
# back where melonDS last played), so the emulator's stream is moved by hand
# as soon as it appears: the game is still silent then, it is booting. Streams
# of a melonDS that was already running are left alone.
inputs() { pactl -f json list sink-inputs | python3 -I -c "
import json, sys
print(' '.join(str(i['index']) for i in json.load(sys.stdin) if i['properties'].get('application.name') == 'melonDS'))"; }
BEFORE=" $(inputs) "
DSAUDIO=dsaudio "$W/tools/ds/private.sh" "$1" "$2" &
RUN=$!
for _ in $(seq 120); do
    for I in $(inputs); do
        case "$BEFORE" in *" $I "*) ;; *) pactl move-sink-input "$I" dsaudio 2>/dev/null && BEFORE="$BEFORE$I " ;; esac
    done
    sleep 0.25
done
wait $RUN
kill $REC 2>/dev/null
python3 -I - "$OUT" <<'PY'
import struct, sys, wave
w = wave.open(sys.argv[1]); n = w.getnframes(); data = w.readframes(n); rate = w.getframerate()
samples = struct.unpack('<%dh' % (len(data) // 2), data)
line = []
for second in range(0, len(samples) // (2 * rate)):
    part = samples[second * 2 * rate:(second + 1) * 2 * rate]
    left = max(abs(x) for x in part[0::2]); right = max(abs(x) for x in part[1::2])
    line.append('%d/%d' % (left // 328, right // 328))
print('peak %% left/right per second:', ' '.join(line))
PY
