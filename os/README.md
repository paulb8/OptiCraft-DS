# OptiCraft Pi OS

The OS build is based on the official Raspberry Pi `pi-gen` image builder.
The target is a 32-bit ARMv6-compatible Raspberry Pi OS userspace for the
original Pi 1. Raspberry Pi lists its 32-bit OS as compatible with all Pi
models. The image is intended to be distributed as one compressed bootable
disk image (`.img.xz`), written with Raspberry Pi Imager's **Use Custom**
option—not copied onto the SD card as a normal file.

## Browser controller

The LAN controller lives in `control/`. It creates a Linux uinput keyboard
and mouse so SDL receives browser input like physical keyboard/mouse input.
It provides WASD, jump/sneak, look, mouse buttons, inventory and hotbar keys.
The Pi serves it at `http://<pi-hostname-or-ip>:8080/`.

The service needs `python3-evdev` and root access to `/dev/uinput`. It is
intended for a trusted home LAN only. Do not port-forward port 8080 or expose
it to the public internet. The page sends controls live; it does not yet
stream the Pi's HDMI video into the browser.

## Build the base OS

On a Debian/Ubuntu Linux build machine with Docker, Git, and sudo:

    ./os/build-image.sh

The script clones the official `pi-gen` project, applies the custom stage,
and produces a compressed image under `os/.pi-gen-work/pi-gen/deploy/`.
This first image stage installs the local control website and its service.

## Important: not yet a complete game image

The current image stage does **not** install the OptiCraft executable or
game assets, and the Pi 1 Broadcom EGL/GLES graphics path has not yet been
validated inside this generated image. The controller can inject SDL input
once the game is installed and running, but this commit is not a finished
flash-and-play release. The repository does not contain the proprietary
game asset pack. A release image must bundle a compatible ARMv6 executable,
user-authorized assets, boot-time game launcher, and pass a real Pi 1 boot
and graphics test.
