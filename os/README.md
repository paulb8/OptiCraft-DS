# OptiCraft Pi OS

This directory is the first OS integration layer for the Pi 1 edition. It
contains a lightweight browser controller that creates a Linux uinput keyboard
and mouse. SDL receives those events like physical input.

The controller page is served by the Pi at `http://<pi-hostname-or-ip>:8080/`.
It provides movement, jump/sneak, look, mouse buttons, inventory and hotbar
controls. The service needs root access to `/dev/uinput` and is intended for
a trusted home LAN only. Do not port-forward it to the public internet.

## Image format

The intended user download is one compressed bootable disk image (`.img.xz`)
built using the official Raspberry Pi `pi-gen` image builder. Write it to the
SD card using Raspberry Pi Imager's **Use Custom** option. Do not copy the
image file onto the FAT boot partition; writing the image erases the selected
card.

## Not a release image yet

The controller foundation is not a complete bootable OptiCraft OS. The
game executable, a compatible Pi 1 EGL/GLES driver stack, first-boot setup,
and legally supplied game assets still need to be integrated and tested.
The source repository does not contain the proprietary game asset pack.
