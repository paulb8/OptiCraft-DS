# OptiCraft Pi OS

The OS image foundation uses the official Raspberry Pi `pi-gen` builder and
targets 32-bit ARMv6-compatible Raspberry Pi OS. Raspberry Pi lists its 32-bit
OS as compatible with all Pi models. The intended end-user download is one
compressed bootable disk image (`.img.xz`), written with Raspberry Pi Imager's
**Use Custom** option—not copied onto the SD card as a normal file.

## Browser controller

The Pi controller service has a local-network discovery page at
`http://opticraft.local:8080/` (or `http://<pi-ip>:8080/`). It broadcasts a
small UDP discovery request on port 45821, collects other OptiCraft Pis on the
same LAN, and lists them by their customizable device names. Each Pi stores
its unique ID in `/var/lib/opticraft/device-id` and its name/password hash in
`/var/lib/opticraft/settings.json`.

On first use, open `/settings` to name the Pi and set a password of at least
8 characters. Selecting a Pi from discovery opens its password pairing page;
after authentication it opens that Pi's personal controller page. The
controller also has a **Pi Settings** link. Passwords are stored using salted
PBKDF2-HMAC-SHA256 hashes, not plaintext, and login attempts are rate-limited.
The browser session uses an HttpOnly, SameSite cookie. Only one browser
can hold the controller lease at a time; another authenticated browser receives
a conflict response until the current controller logs out or its five-second
lease expires. Held input is independently released by the three-second input
watchdog if the controlling page stops sending heartbeats.

The controller page creates a Linux uinput keyboard and mouse, so SDL receives
phone input like physical keyboard/mouse input. The game remains on the Pi's
HDMI display; the phone is only a controller and no video is streamed. The
service needs `python3-evdev` and root access to `/dev/uinput`.

**The local controller and the cloud platform are separate paths.** Local
discovery requires Wi-Fi devices to be allowed to communicate with each other;
hotel guest networks with client isolation may block discovery. The local
controller currently uses HTTP, not TLS, so use it only on a trusted private
network; do not use the password over untrusted/public Wi-Fi, port-forward
port 8080, or expose it to the internet.

The repository now includes the cloud account/device API, WSS gateway, one-time
enrollment utility, and outbound Pi agent under `platform/`. These components
are not hosted yet. After a cloud domain is deployed, the Device Hub will issue
a one-time code; on an enrolled Pi the command is:

```sh
sudo python3 /opt/opticraft/platform/enroll_pi.py --platform-url https://your-domain.example --name "Living Room Pi"
```

The code is entered interactively. The Pi stores its unique credential with
mode 0600 and starts `opticraft-agent.service`, which connects outbound over
WSS. No router port forwarding is needed, and the cloud service relays control
input only—not gameplay video or audio. See [the cloud deployment guide](../platform/DEPLOYMENT.md).
Do not run this enrollment command until the real cloud service is deployed.

## Keyboard and mouse controls

The Pi game uses the normal SDL keyboard and mouse path as well as the browser
controller. Connect a USB keyboard and mouse before launching the game:

| Action | Default input |
| --- | --- |
| Move | W / A / S / D |
| Look | Mouse |
| Break / attack | Left mouse button |
| Place / use | Right mouse button |
| Jump | Space |
| Sneak | Left Shift |
| Sprint | Double-tap W while moving forward |
| Inventory | E |
| Drop held item | Q |
| Select hotbar slot | 1–9 |
| Pause / game menu | Escape |

These are the game's default bindings; the Controls menu can rebind keyboard
actions. The Pi build selects the SDL/PC input backend, so physical USB
keyboard and mouse events are delivered directly to the game. The browser
controller is an additional input method, not a replacement for the keyboard.

## Build the custom OptiCraft OS

On a Debian/Ubuntu Linux build machine with Git and sudo:

    ./os/build-image.sh

The script checks out a pinned official `pi-gen` revision, applies the custom
stage, and produces a compressed image under
`os/.pi-gen-work/pi-gen/deploy/`. Update the pin deliberately with
`OPTICRAFT_PI_GEN_REF` when refreshing the upstream base.
The image is a 32-bit Raspberry Pi OS Lite build with hostname `opticraft`,
US Wi-Fi regulatory defaults, and a US keyboard layout. It deliberately ships
without a preset login password. Raspberry Pi Imager 2.x does not automatically
offer customisation for a locally downloaded image, so after downloading the
`.img.xz` file, generate a local manifest beside it:

    python3 create-imager-manifest.py opticraft-pi-os-trixie-armhf.img.xz

The GitHub Actions download bundle includes this helper beside the image.
Run the command from that extracted folder. Open the generated
`opticraft-pi-os.rpi-imager-manifest` file in Raspberry Pi Imager 2.x (or
select it under App Options → Content Repository → Use custom file). Choose
the OptiCraft image, then set a username/password and your Wi-Fi network. The
manifest uses the image's absolute local path, so regenerate it if you move
the image. Imager 1.x cannot apply the Trixie `cloudinit-rpi` customisation
format. The controller is then available at
`http://opticraft.local:8080/` when the Pi joins your network.

The image deliberately omits a general-purpose desktop: SDL2 is configured
with KMS/DRM and the game service starts from `multi-user.target`, creating
its GLES2 window directly on the HDMI display. The image installs the EGL,
GLES, DRM and GBM runtime libraries needed by that path.

## Build from GitHub Actions

The repository includes a manual image-build workflow. Open **Actions → Build
OptiCraft Raspberry Pi OS image → Run workflow** on the `pi-gles2-graphics`
branch. The separate **Raspberry Pi controller tests** workflow validates the
web UI and input service automatically when those files change. The ARMv6
cross-build runs automatically when game/renderer source changes; wait for
that run to succeed before starting the image workflow if you want the game
binary included. When the image workflow finishes successfully, download the
`opticraft-pi-os-controller-base` artifact from that run. It contains the
compressed SD-card image, `SHA256SUMS`, and the Imager manifest helper.

Before image creation, the workflow looks for the latest successful ARMv6
build artifact from `Raspberry Pi 1 build check` on the selected branch. It
reuses it only when the game and renderer source files match the image commit. If found,
it stages that executable into the image; otherwise it still creates a
controller-only image. It never fetches or redistributes proprietary game
assets. To create a game-ready image, the authorized asset files must also be
present under `data/assets` when the image workflow runs. A successful image
build verifies the image archive, not boot or GLES rendering on physical Pi 1
hardware.

## Flashing the custom OptiCraft OS

The custom image always installs the OptiCraft OS services and controller.
When a matching ARMv6 executable and authorized game assets are staged, the
same image also installs and launches the game. The workflow writes
`IMAGE-MODE.txt` into its download bundle so you can distinguish a game-runtime
image from a controller-only OS image before flashing.

To flash it:

1. Download and extract the `opticraft-pi-os-image` artifact from the successful
   **Build OptiCraft Raspberry Pi OS image** workflow run.
2. Read `IMAGE-MODE.txt`. Do not mistake a controller-only image for a
   playable game release.
3. Open Raspberry Pi Imager and choose **Choose OS → Use custom**.
4. Select the `.img.xz` file directly; do not select the ZIP or the manifest.
5. Choose the microSD card, verify the selected card carefully, then write it.
   Writing erases the selected card.
6. Boot the Pi from that card. Set the first-boot username, password and Wi-Fi
   through Raspberry Pi Imager's supported customisation flow when offered.

The SDL KMS/DRM + EGL/GLES path is configured for the image, but it has not
yet been validated on physical Pi 1 hardware. The browser controller injects
input when the game is running; it does not stream game video.

The repository does not contain the proprietary game asset pack. A release
image must bundle a compatible ARMv6 executable, user-authorized assets,
validate the Pi 1 EGL/GLES driver, and pass a real Pi 1 boot/game test.

## Keyboard and mouse focus recovery

The SDL desktop input backend clears queued keyboard and mouse events when the
 game window loses focus. This prevents an old queued key-down or mouse event
 from being replayed after switching away from the game. Click the game window
 again before resuming keyboard or mouse input. The browser controller remains
 a separate input path and releases held controls when its page loses focus or
 its heartbeat expires.

## Controller checks

The **Raspberry Pi controller tests** workflow runs quickly whenever the
web controller, systemd units, or image-stage scripts change. It tests virtual
input state, release-all, automatic release after a dropped browser connection,
heartbeat renewal, relative-look clamping, exclusive controller leases
and handoff/expiry, physical keyboard detection, virtual keyboard exclusion,
page/status delivery, invalid input rejection, and physical-input priority. It also tests the image manifest generator and syntax-checks the browser
controller JavaScript. The full ARMv6 cross-build runs separately when game or
renderer source changes:

    python3 -m unittest discover -s tests -p 'test_pi_*.py' -v

The controller service now requires per-Pi password authentication and stores
only salted password hashes. Its local HTTP connection does not provide TLS;
use it only on a trusted private LAN and never expose port 8080 to the public
internet. The cloud platform code exists but is not deployed; remote use still requires a configured HTTPS host and live end-to-end tests.
