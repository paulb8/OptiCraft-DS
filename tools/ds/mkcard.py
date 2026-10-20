#!/usr/bin/env python3
"""Lays out the game's SD card folder from your own copy of Minecraft 1.2.5.

    tools/ds/mkcard.py JAR [RESOURCES_DIR] [OUT]

JAR is the 1.2.5 client jar (minecraft.jar, or a launcher's
minecraft-1.2.5-client.jar). Its textures, fonts and language files go to
OUT/OptiCraft/data/assets; the class files are not copied.

RESOURCES_DIR is a 1.2.5-era resources folder (the one holding newsound/,
sound/, music/, newmusic/ and streaming/; older launchers put it in
.minecraft/resources). When given, mksounds.py packs the sound effects into
OUT/OptiCraft/data/sounds.pak and the music and records into music.pak beside
it (needs ffmpeg). Without it the game runs silent.

OUT defaults to sdroot/ in the repo, which the tools/ds emulator scripts use
as the card. For a real console copy OUT's OptiCraft folder to the root of the
SD card, so the game finds /OptiCraft/data/assets/terrain.png.
"""
import os, subprocess, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    jar = sys.argv[1]
    resources = sys.argv[2] if len(sys.argv) > 2 else None
    out = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, 'sdroot')
    data = os.path.join(out, 'OptiCraft', 'data')
    assets = os.path.join(data, 'assets')

    count = 0
    with zipfile.ZipFile(jar) as z:
        if 'terrain.png' not in z.namelist():
            sys.exit('%s has no terrain.png: not a Minecraft client jar' % jar)
        for name in z.namelist():
            if name.endswith('/') or name.endswith('.class') or name.startswith('META-INF/'):
                continue
            # Keep the extraction inside assets/ whatever the jar says.
            path = os.path.normpath(os.path.join(assets, name))
            if not path.startswith(assets + os.sep):
                continue
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with z.open(name) as src, open(path, 'wb') as dst:
                dst.write(src.read())
            count += 1
    print('%s: %d files' % (assets, count))

    if resources:
        subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'ds', 'mksounds.py'),
                        resources, os.path.join(data, 'sounds.pak')], check=True)
    else:
        print('no resources folder given: no sounds.pak or music.pak (the game runs silent)')


if __name__ == '__main__':
    main()
