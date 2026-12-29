# OptiCraft OS

OptiCraft OS is a dedicated Raspberry Pi appliance image built with the
official Raspberry Pi `pi-gen` base-system builder. It is not a Raspberry Pi
OS desktop with an OptiCraft shortcut pinned to it.

The image uses a 32-bit ARM hard-float base for the Raspberry Pi 1 target and
installs OptiCraft-specific system identity, services, controller support,
and the game runtime when a complete authorized runtime package is supplied.
It is intended to boot straight into the OptiCraft game on the HDMI display.
There is no general-purpose desktop environment.

## What makes it OptiCraft OS

- Distribution identity: `OptiCraft OS - Raspberry Pi Edition`.
- Hostname: `opticraft`.
- Dedicated systemd boot target (`multi-user.target`), not a desktop session.
- OptiCraft game service starts automatically when the game binary and
  required runtime assets are installed.
- Local phone-controller service and Pi discovery are built into the image.
- SDL KMS/DRM + EGL/GLES runtime libraries are installed for direct display.
- A minimal Debian/Raspberry Pi OS base is used underneath for boot firmware,
  kernel, package management, and hardware support.

The current branding includes the OS identity, console issue, and login
message. A graphical branded boot animation/logo is a separate polish item;
it is not yet included.

## Browser controller

The local controller page is available at `http://opticraft.local:8080/`
(or `http://<pi-ip>:8080/`) when the Pi is on the same trusted LAN. It
supports discovery of other OptiCraft Pis and per-device password pairing.
The phone is an input controller only; gameplay video is not streamed.

The local controller currently uses HTTP, not TLS. Do not expose port 8080
to the public internet or use its password on an untrusted network. The cloud
account/device platform in `platform/` is separate and is not hosted yet.

## Build the image

On a Debian/Ubuntu Linux build host with Git and sudo:

```sh
./os/build-image.sh
```

The script checks out a pinned `pi-gen` revision, applies the OptiCraft
stage, and writes a compressed bootable image under
`os/.pi-gen-work/pi-gen/deploy/`. Override the upstream pin deliberately
with `OPTICRAFT_PI_GEN_REF` when updating the base.

The custom stage list is intentionally `stage0 stage1 stage-opticraft`.
It omits upstream `stage2`, which installs the Raspberry Pi desktop.
Do not add `stage2` back unless the product direction changes.

To include the game, build the matching ARMv6 executable and supply the
original MCPK v1 archive through a private local path. The build now has a
safe extractor for `assets.pak`; it validates the header, sorted index,
FNV-1a path hashes, file bounds, alignment, duplicate names, and path traversal
before writing files. It extracts `assets/*` and `resources/*`, skips
`irx/*` modules, and writes an asset manifest with SHA-256 hashes.

Example (run on your private Linux build host; do not commit the archive):

```sh
OPTICRAFT_ASSET_PAK=/private/path/assets.pak \
OPTICRAFT_GAME_BINARY="$PWD/bin/pi1/OptiCraft" \
./os/build-image.sh
```

The package-only validation path is also available:

```sh
OPTICRAFT_ASSET_PAK=/private/path/assets.pak \
OPTICRAFT_GAME_BINARY="$PWD/bin/pi1/OptiCraft" \
./os/package-pi1.sh
```

Loose files under `OPTICRAFT_ASSET_ROOT` (or `data/` by default) are merged
over archive entries, so targeted local overrides do not discard other files.
The package builder still checks the enumerated required runtime assets. An
incomplete game package must never be described as playable. Keep the archive
and extracted proprietary assets private unless redistribution rights are
confirmed.

## Build from GitHub Actions

Open **Actions → Build OptiCraft OS image → Run workflow** on
the intended branch. The workflow produces an artifact named
`opticraft-os-image`. Check `IMAGE-MODE.txt` before flashing:
`GAME_RUNTIME_STAGED` means the executable and enumerated assets were
included; `CUSTOM_OS_CONTROLLER_ONLY_GAME_ASSETS_NOT_STAGED` means the
custom OS boots without the game runtime.

A successful image build validates the compressed image archive and its
checksums. It does not prove a physical Pi 1 boots, initializes GLES2, renders,
plays audio, or achieves playable performance.

## Flashing

1. Download and extract the `opticraft-os-image` workflow artifact.
2. Read `IMAGE-MODE.txt` and `SHA256SUMS`.
3. Open Raspberry Pi Imager and choose **Choose OS → Use custom**.
4. Select the `.img.xz` image directly.
5. Select a microSD card and verify the target carefully. Writing erases the
   selected card.
6. Apply a first-boot username/password and Wi-Fi configuration if prompted,
   then write the card and boot the Pi.

The image is not ready to be called a playable release until the full runtime
is staged and a physical Pi test has passed. The current KMS/DRM + EGL/GLES
path still needs real hardware validation.

## Controls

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

The browser controller is an additional input method. Physical USB keyboard
and mouse input remain supported by the SDL/PC input backend.
