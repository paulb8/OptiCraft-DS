#!/usr/bin/env python3
"""Packs the game's sound effects for the DS.

    tools/ds/mksounds.py [RESOURCES_DIR] [OUT]

RESOURCES_DIR is a 1.2.5 resources folder (the one holding newsound/ and
sound/); OUT defaults to sdroot/OptiCraft/data/sounds.pak, which belongs at
/OptiCraft/data/sounds.pak on the card. Needs ffmpeg.

The music (music/ and newmusic/) and the jukebox's records (streaming/, the
eleven discs of 1.2.5) go into music.pak beside it: each track as IMA ADPCM in
blocks that stand on their own (the WAV kind: s16 first sample, u8 step index,
u8 0, then nibbles), which the game reads a little at a time and decodes
itself (src/platform/audio/DsiMusic.cpp):

    "DSMU", u16 version (2), u16 tracks
    tracks: u32 file offset, u32 bytes, u16 rate, u16 bytes in a block,
            char name[12] (the record's name, "13", "cat"...; empty for music)

Records ship as .mus files, Ogg scrambled with a key from the file name
(MusInputStream.cpp); they are unscrambled here.

The DS plays IMA ADPCM in hardware, so that is what the pack holds: mono,
16 kHz for short sounds and 11 kHz for long ones, cut off (with a fade) at
MAX_SECONDS because a sound has to fit in the game's sample cache whole. The
layout is read by src/dsi/audio/DsiSound.cpp:

    "DSND", u16 version, u16 names, u16 variants, u16 0
    names:    u32 hash (FNV-1a of the sound's name), u16 first variant, u16 count
              sorted by hash
    variants: u32 file offset, u32 bytes (a multiple of 4), u16 rate, u16 0
    samples:  each a DS ADPCM block: s16 first sample, u16 step index, nibbles
"""
import os, shutil, struct, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MAX_SECONDS = 4.0
FADE_SECONDS = 0.35
SHORT_SECONDS = 1.5
SHORT_RATE, LONG_RATE = 16000, 11025
MUSIC_RATE, MUSIC_BLOCK = 16000, 1024

STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
         107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
         876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
         4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
         22385, 24623, 27086, 29794, 32767]
INDEX_STEP = [-1, -1, -1, -1, 2, 4, 6, 8]


def fnv(name):
    h = 0x811c9dc5
    for c in name.lower().encode('ascii'):
        h = ((h ^ c) * 0x01000193) & 0xffffffff
    return h


def decode(path, rate):
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-ac', '1', '-ar', str(rate), '-f', 's16le', '-'],
                         capture_output=True, check=True).stdout
    return list(struct.unpack('<%dh' % (len(raw) // 2), raw))


def adpcm(samples):
    """A DS ADPCM block: header, then one nibble a sample after the first."""
    predictor = max(-32767, min(32767, samples[0]))
    # Start near the step the first few samples need, or a loud attack is lost.
    first = max((abs(samples[i + 1] - samples[i]) for i in range(min(8, len(samples) - 1))), default=0)
    index = 0
    while index < 88 and STEPS[index] < first:
        index += 1
    out = bytearray(struct.pack('<hH', predictor, index))
    nibbles = []
    for sample in samples[1:]:
        step = STEPS[index]
        diff = sample - predictor
        code = 0
        if diff < 0:
            code = 8
            diff = -diff
        delta = step >> 3
        if diff >= step:
            code |= 4; diff -= step; delta += step
        if diff >= step >> 1:
            code |= 2; diff -= step >> 1; delta += step >> 1
        if diff >= step >> 2:
            code |= 1; delta += step >> 2
        predictor = max(-32767, min(32767, predictor - delta if code & 8 else predictor + delta))
        index = max(0, min(88, index + INDEX_STEP[code & 7]))
        nibbles.append(code)
    while len(nibbles) % 8:
        nibbles.append(0)
    for i in range(0, len(nibbles), 2):
        out.append(nibbles[i] | (nibbles[i + 1] << 4))
    return bytes(out)


def main():
    resources = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        ROOT, '..', 'OptiCraftHeritageEdition', 'bin', 'Release', 'resources')
    out_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'sdroot', 'OptiCraft', 'data', 'sounds.pak')
    sounds = {}  # name -> [paths]
    # newsound/ first: where both folders have a sound, 1.2.5 plays the new one.
    for folder in ('newsound', 'sound'):
        base = os.path.join(resources, folder)
        found = {}
        for directory, _, files in os.walk(base):
            for file in sorted(files):
                if not file.lower().endswith('.ogg'):
                    continue
                relative = os.path.relpath(os.path.join(directory, file), base)[:-4]
                name = relative.replace(os.sep, '.').rstrip('0123456789').lower()
                found.setdefault(name, []).append(os.path.join(directory, file))
        for name, paths in found.items():
            sounds.setdefault(name, paths)
    if not sounds:
        raise SystemExit('no .ogg files under %s/newsound or /sound' % resources)

    hashes = {}
    for name in sounds:
        if hashes.setdefault(fnv(name), name) != name:
            raise SystemExit('hash collision: %s and %s' % (name, hashes[fnv(name)]))

    names, variants, blobs = [], [], []
    for name in sorted(sounds, key=fnv):
        names.append((fnv(name), len(variants), len(sounds[name])))
        for path in sounds[name]:
            seconds = float(subprocess.run(
                ['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', path],
                capture_output=True, text=True, check=True).stdout.strip() or 0)
            rate = SHORT_RATE if seconds <= SHORT_SECONDS else LONG_RATE
            samples = decode(path, rate) or [0, 0]
            limit = int(MAX_SECONDS * rate)
            if len(samples) > limit:
                samples = samples[:limit]
                fade = int(FADE_SECONDS * rate)
                for i in range(fade):
                    samples[limit - fade + i] = samples[limit - fade + i] * (fade - i) // fade
            if len(samples) < 2:
                samples = samples + [0]
            blob = adpcm(samples)
            variants.append((len(blob), rate))
            blobs.append(blob)

    header = 12 + 8 * len(names) + 12 * len(variants)
    offset = header
    with open(out_path, 'wb') as f:
        f.write(b'DSND' + struct.pack('<HHHH', 1, len(names), len(variants), 0))
        for entry in names:
            f.write(struct.pack('<IHH', *entry))
        for size, rate in variants:
            f.write(struct.pack('<IIHH', offset, size, rate, 0))
            offset += size
        for blob in blobs:
            f.write(blob)
    print('%s: %d sounds, %d files, %d KB, largest %d KB' % (
        out_path, len(names), len(variants), offset // 1024, max(size for size, _ in variants) // 1024))


RECORDS = ['13', 'cat', 'blocks', 'chirp', 'far', 'mall', 'mellohi', 'stal', 'strad', 'ward', '11']


def unmus(data, file_name):
    """Undoes MusInputStream's scrambling: a rolling key seeded with the Java
    hashCode of the file name, fed back with each decoded byte."""
    key = 0
    for c in file_name:
        key = (31 * key + ord(c)) & 0xffffffff
    out = bytearray(len(data))
    for i, b in enumerate(data):
        signed_key = key - (1 << 32) if key & 0x80000000 else key
        d = b ^ ((signed_key >> 8) & 0xff)
        out[i] = d
        key = (key * 0x1dba038f + 0x14ee3 * (d - 256 if d > 127 else d)) & 0xffffffff
    return bytes(out)


def encode_track(path):
    # The tracks are quiet and a DS speaker is small: louder, with a limiter
    # so that the loud passages do not clip.
    wav = subprocess.run(['ffmpeg', '-v', 'error', '-i', path, '-ac', '1', '-ar', str(MUSIC_RATE),
                          '-af', 'volume=3.5,alimiter=limit=0.95', '-c:a', 'adpcm_ima_wav',
                          '-block_size', str(MUSIC_BLOCK), '-f', 'wav', '-'], capture_output=True, check=True).stdout
    at = 12
    block, data = MUSIC_BLOCK, b''
    while at + 8 <= len(wav):
        tag, size = wav[at:at + 4], struct.unpack('<I', wav[at + 4:at + 8])[0]
        if tag == b'fmt ':
            block = struct.unpack('<H', wav[at + 20:at + 22])[0]
        if tag == b'data':
            # ffmpeg writes to a pipe, so the length it records is a placeholder.
            data = wav[at + 8:] if size in (0, 0xffffffff) or at + 8 + size > len(wav) else wav[at + 8:at + 8 + size]
            break
        at += 8 + size + (size & 1)
    if block != MUSIC_BLOCK:
        raise SystemExit('%s: ffmpeg made blocks of %d bytes, not %d' % (path, block, MUSIC_BLOCK))
    return data[:len(data) // MUSIC_BLOCK * MUSIC_BLOCK]


def music(resources, out_path):
    tracks = []  # (name, path); music has no name
    for folder in ('music', 'newmusic'):
        base = os.path.join(resources, folder)
        if os.path.isdir(base):
            tracks += [('', os.path.join(base, f)) for f in sorted(os.listdir(base)) if f.lower().endswith('.ogg')]
    if not tracks:
        print('no music under %s' % resources)
        return
    scratch = tempfile.mkdtemp(prefix='mksounds-')
    streaming = os.path.join(resources, 'streaming')
    for name in RECORDS:
        ogg, mus = os.path.join(streaming, name + '.ogg'), os.path.join(streaming, name + '.mus')
        if os.path.isfile(ogg):
            tracks.append((name, ogg))
        elif os.path.isfile(mus):
            plain = os.path.join(scratch, name + '.ogg')
            with open(mus, 'rb') as f, open(plain, 'wb') as g:
                g.write(unmus(f.read(), name + '.mus'))
            tracks.append((name, plain))
        else:
            print('no record %s under %s' % (name, streaming))
    blobs = [encode_track(path) for _, path in tracks]
    shutil.rmtree(scratch, ignore_errors=True)
    offset = 8 + 24 * len(blobs)
    with open(out_path, 'wb') as f:
        f.write(b'DSMU' + struct.pack('<HH', 2, len(blobs)))
        for (name, _), blob in zip(tracks, blobs):
            f.write(struct.pack('<IIHH12s', offset, len(blob), MUSIC_RATE, MUSIC_BLOCK, name.encode('ascii')))
            offset += len(blob)
        for blob in blobs:
            f.write(blob)
    records = sum(1 for name, _ in tracks if name)
    print('%s: %d tracks (%d records), %d KB' % (out_path, len(blobs), records, offset // 1024))


if __name__ == '__main__':
    main()
    _resources = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        ROOT, '..', 'OptiCraftHeritageEdition', 'bin', 'Release', 'resources')
    _out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'sdroot', 'OptiCraft', 'data', 'sounds.pak')
    music(_resources, os.path.join(os.path.dirname(_out), 'music.pak'))
