#!/bin/bash -e
apt-get update
apt-get install -y --no-install-recommends python3 python3-evdev
systemctl enable opticraft-web.service
systemctl enable opticraft-game.service
