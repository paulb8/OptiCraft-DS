# OptiCraft Pi OS

The OS image foundation uses the official Raspberry Pi `pi-gen` builder and
targets 32-bit ARMv6-compatible Raspberry Pi OS. Raspberry Pi lists its 32-bit
OS as compatible with all Pi models. The intended end-user download is one
compressed bootable disk image (`.img.xz`), written with Raspberry Pi Imager's
**Use Custom** option—not copied onto the SD card as a normal file.

## Browser controller

The LAN controller in `control/` creates a Linux uinput keyboard and mouse,
so SDL receives browser input like physical keyboard/mouse input. It provides
WASD, jump/sneak, look, mouse buttons, inventory and hotbar keys. The Pi serves
it at `http://<pi-hostname-or-ip>:8080/`.

The service needs `python3-evdev` and root access to `/dev/uinput`. It is
intended for a trusted home LAN only. Do not port-forward port 8080 or expose
it to the public internet. The page sends controls live; it does not yet
stream the Pi's HDMI video into the browser.

## Build the base OS

On a Debian/Ubuntu Linux build machine with Docker, Git, and sudo:

    ./os/build-image.sh

The script clones the official `pi-gen` project, applies the custom stage,
and produces a compressed image under `os/.pi-gen-work/pi-gen/deploy/`.

## Important: not yet a flash-and-play release

The current stage installs the OS controller and a conditional game service.
The game service starts `/opt/opticraft/bin/OptiCraft` if that executable is
present. The current image stage does **not** yet install the game executable
or game assets, and the Pi 1 Broadcom EGL/GLES graphics path has not been
validated inside this generated image. The browser controller can inject SDL
input when the game is running, but it cannot show the game video yet.

The repository does not contain the proprietary game asset pack. A release
image must bundle a compatible ARMv6 executable, user-authorized assets,
validate the Pi 1 EGL/GLES driver, and pass a real Pi 1 boot/game test.
