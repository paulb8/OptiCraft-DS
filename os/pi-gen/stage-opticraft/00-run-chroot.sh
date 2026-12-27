#!/bin/bash -e
apt-get update
apt-get install -y --no-install-recommends python3 python3-evdev python3-websockets libegl1 libgles2 libdrm2 libgbm1 libasound2t64 avahi-daemon
systemctl enable avahi-daemon.service
systemctl enable opticraft-web.service
systemctl enable opticraft-game.service
