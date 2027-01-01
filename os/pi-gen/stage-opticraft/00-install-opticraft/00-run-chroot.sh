#!/bin/bash -e
apt-get update
apt-get install -y --no-install-recommends python3 python3-evdev python3-websockets libegl1 libgles2 libdrm2 libgbm1 libasound2t64 libsamplerate0 avahi-daemon
systemctl enable avahi-daemon.service
systemctl enable opticraft-web.service
systemctl enable opticraft-game.service
# Enable the outbound agent now; systemd's credential conditions keep it inactive until enrollment.
systemctl enable opticraft-identity.service
systemctl enable opticraft-agent.service

# This is an appliance OS, not Raspberry Pi OS with an app shortcut.
# Use the text/systemd target and let opticraft-game.service own the HDMI display.
systemctl set-default multi-user.target
