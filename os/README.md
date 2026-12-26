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
The image is a 32-bit Raspberry Pi OS Lite build. It deliberately omits a
full desktop: SDL2 is configured with KMS/DRM and the game service starts from
`multi-user.target`, creating its GLES2 window directly on the HDMI display.
The image installs the EGL, GLES, DRM and GBM runtime libraries needed by that
path.

## Build from GitHub Actions

The repository includes a manual image-build workflow. Open **Actions → Build
OptiCraft Raspberry Pi OS image → Run workflow** on the `pi-gles2-graphics`
branch. When it finishes successfully, download the
`opticraft-pi-os-controller-base` artifact from that run. It contains the
compressed SD-card image and its `SHA256SUMS` file.

This workflow builds the controller-enabled OS base. It does not claim to
include the game executable or proprietary assets unless those files are
explicitly staged by a separate authorized build process. A successful image
build verifies the image archive, not boot or GLES rendering on physical Pi 1
hardware.

## Important: not yet a flash-and-play release

The stage always installs the OS controller and conditional game service.
If a locally built ARMv6 executable exists at `bin/pi1/OptiCraft`, the build
script stages it into the image. It also stages local `data/assets` and
`data/resources` directories when present. No proprietary assets are fetched
or included automatically. The game service starts
`/opt/opticraft/bin/OptiCraft` only when the executable and
`/opt/opticraft/bin/assets/terrain.png` are present.
The SDL KMS/DRM + EGL/GLES path is configured for the image, but it has not
yet been validated on physical Pi 1 hardware. The service waits for a supplied
game executable and `assets/terrain.png`, so an image without the game files
boots to the controller-only system rather than restarting a broken game. The browser controller can inject SDL input when the
game is running, but it cannot show the game video yet.

The repository does not contain the proprietary game asset pack. A release
image must bundle a compatible ARMv6 executable, user-authorized assets,
validate the Pi 1 EGL/GLES driver, and pass a real Pi 1 boot/game test.

## Controller checks

The Pi build workflow runs controller unit and HTTP integration tests for
virtual input state, release-all, relative-look clamping, physical keyboard
detection, page/status delivery, invalid input rejection, and physical-input
priority. It also syntax-checks the browser controller JavaScript:

    python3 -m unittest discover -s tests -p 'test_pi_controller.py' -v

The controller service requires a trusted local network. It has no login or
TLS; do not expose port 8080 to the public internet.
