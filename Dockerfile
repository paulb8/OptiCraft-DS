# The build environment for the DS ROMs and the SD card folder: BlocksDS (the
# DS toolchain) plus Python and ffmpeg for tools/ds/mkcard.py's sound packs.
# build.sh / build.bat build this image and run tools/docker-build.sh in it.
FROM skylyrac/blocksds:slim-v1.24.0
RUN apt-get update \
    && apt-get install -y --no-install-recommends python3 ffmpeg libgles2-mesa-dev \
    && rm -rf /var/lib/apt/lists/*
