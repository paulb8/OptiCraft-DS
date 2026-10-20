#!/bin/sh
# One-step build for Linux and macOS: needs only Docker.
#   ./build.sh                 the ROM, plus the SD card folder if input/ has your 1.2.5 jar
#   ./build.sh /path/to/sdcard ...and copy the result onto that SD card
#   MP=1 ./build.sh            also the multiplayer ROM
# Everything lands in out/sd-card/. See README.md.
set -e
cd "$(dirname "$0")"
command -v docker >/dev/null || { echo "Docker is needed: https://docs.docker.com/get-docker/"; exit 1; }
echo "Preparing the build environment (the first time downloads about 1 GB)..."
docker build -q -t opticraft-ds-builder . >/dev/null
USER_FLAG=""
[ "$(uname)" = Linux ] && USER_FLAG="-u $(id -u):$(id -g)"
docker run --rm $USER_FLAG -v "$PWD:/work" -w /work \
    -e MP="$MP" -e MINECRAFT_DS="$MINECRAFT_DS" \
    opticraft-ds-builder sh tools/docker-build.sh
if [ -n "$1" ]; then
    [ -d "$1" ] || { echo "$1 is not a folder"; exit 1; }
    cp -R out/sd-card/. "$1/"
    echo "Copied to $1"
fi
