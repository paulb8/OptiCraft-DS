# OptiCraft Raspberry Pi Edition

An experimental Raspberry Pi 1 / ARMv6 Linux target for
[OptiCraft Heritage](https://github.com/OptiJuegos/OptiCraftHeritageEdition),
a clean-room C++ reimplementation of Minecraft 1.2.5. The Pi target uses SDL2,
OpenGL ES 2.0 and a shader-based renderer rather than desktop fixed-function
OpenGL.

This repository also retains the existing Nintendo DS/DSi port. The DS-specific
instructions and feature list below describe that port; they are not a claim
that the Raspberry Pi target is already hardware-verified.

**This is a fan project. It is not affiliated with, endorsed by, or sponsored
by Mojang Studios, Microsoft or Nintendo. No Minecraft game files are included:
you need your own copy of Minecraft 1.2.5.**

## AI disclosure

Most of the DS port's code was written by an AI coding assistant (Claude Code,
by Anthropic), directed, reviewed and tested on real DS Lite and DSi hardware
by the maintainer. The DSi port it started from was also largely written with
AI assistance. Expect the code and its comments to read that way, and please
report anything that looks wrong.

## Existing DS/DSi port

- Survival and creative, world creation, saving (autosaves every two
  minutes and when the lid is closed), renaming and deleting worlds.
- Worlds made by Minecraft 1.2.5 on PC load on the DS.
- The Nether and the End, including the dragon fight.
- Day and night lighting, rain and snow, maps.
- Sound effects, music and the jukebox (if you add the sound files, see below).
- Menus, inventory and HUD on the touch screen, the world on the top screen.
- Multiplayer on a vanilla 1.2.5 server over Wi-Fi (separate ROM, see below).

Known rough edges: very dense maps (big cities) can still run out of memory,
generating new terrain causes short pauses while exploring, water shows thin
lines at block edges, and the Achievements screen is cut off at the top.

## Building the DS/DSi ROM

You need a DS flashcart with DLDI, or a DSi/3DS with TWiLight Menu++ or
another homebrew launcher, your own copy of Minecraft 1.2.5, and
[Docker](https://docs.docker.com/get-docker/) (Docker Desktop on Windows and
macOS). Nothing else needs installing.

1. Put your Minecraft 1.2.5 client jar in the `input/` folder. For sound and
   music, put its `resources` folder there too (`input/README.txt` says where
   launchers keep both).
2. Run the build: double-click `build.bat` on Windows, or run `./build.sh`
   on Linux and macOS. The first run downloads the build environment (about
   1 GB) and takes a few minutes; later runs are quicker.
3. Copy everything in `out/sd-card/` to the root of your SD card: the ROM
   (`OptiCraftDS.nds`) and the `OptiCraft` folder with the game's data.
   `./build.sh /path/to/sdcard` (or `build.bat E:\`) copies it for you.

`OptiCraftDS.nds` is also on the releases page, but the game still needs the
`OptiCraft` folder from step 3 to start. `MP=1 ./build.sh` (or `set MP=1`
before `build.bat`) also builds `OptiCraftDS-MP.nds`, the same game with
multiplayer; it leaves about 100 KB less memory for the world on a DS Lite, so
use it only if you want to play online.

To play a world from PC, copy its folder from `.minecraft/saves/` into
`/OptiCraft/saves/` on the card.

### Multiplayer

Use `OptiCraftDS-MP.nds`, set up Wi-Fi in the console's own settings (a DS or
DS Lite can only join open or WEP networks; a DSi in DSi mode can also join
WPA ones), and add a 1.2.5 server in the Multiplayer screen.

## Controls

| Button | In game |
| --- | --- |
| D-pad | Walk |
| Touch screen (drag) | Look around |
| B | Jump |
| R | Break / attack |
| L | Place / use |
| X | Inventory |
| SELECT | Sneak (toggle) |
| START | Pause |
| A + L / R | Previous / next hotbar slot |
| A + D-pad | Look around |
| A + X | Change perspective |
| A + Y | Drop one item |
| Y | Debug info; chat in multiplayer |

In menus the D-pad and A/B work as well as the stylus. In a container, tap a
slot to pick up or put down, L places one item, R drops the held stack and Y
moves a stack between the hotbar and the inventory. Help & Options >
Controls shows this list in the game.

## Building

`build.sh` / `build.bat` above are the whole build: they make a Docker image
with [BlocksDS](https://blocksds.skylyrac.net/) (the DS toolchain), Python and
ffmpeg (`Dockerfile`) and run `tools/docker-build.sh` in it. Build logs go to
`out/`.

For working on the port, `tools/ds/build.sh` builds straight into `src/dsi/`
with the plain BlocksDS image (`MP=1` for the multiplayer ROM), and with
BlocksDS installed natively:

```text
cd src/dsi
make -f Makefile.game NAME=OptiCraftDS SPECS=$BLOCKSDS/sys/crts/ds_arm9.specs
```

Switching between the two ROMs needs a clean build (the scripts do that by
themselves). The DS-specific code lives in `src/dsi/` and in the `*_DSI` files
under `src/platform/`; shared game code changes for the DS are behind
`PLATFORM_DSI` defines.

`tools/ds/` also holds the scripts used to develop the port: running it in
[melonDS](https://melonds.kuribo64.net/) (`run.sh`, `private.sh`), driving it
headlessly for screenshots (`drive.py`), reading its log (`log.sh`), a
sampling profiler (`prof.sh`) and heap tracing (`trace.sh`, `holders.sh`).
They are written for Linux and expect your own DS BIOS and firmware dumps in
melonDS's settings. The commit history is the project's notes: `git log` explains why most things
are the way they are.

## Unified Pi controller and device platform

The Raspberry Pi edition includes a local phone controller and a public-site prototype. The game stays on the Pi's connected display; the phone sends controls only and does not receive a gameplay video stream. Each Pi has its own stable device identity, name, password, and local controller session. The website currently connects to a Pi on the same trusted LAN by local address.

The repository now includes an initial cloud account/device API, one-time Pi enrollment utility, outbound WSS agent, and remote controller-routing gateway. These components are **not deployed or publicly reachable yet**; the website still connects to a Pi by local address until a cloud host/domain is configured. See the [cloud platform implementation and deployment guide](platform/README.md) and [unified device platform architecture](docs/architecture/unified-device-platform.md). Do not expose the local HTTP controller port 8080 to the internet.

## Raspberry Pi 1 build

The Pi target is experimental. It is configured for the ARM1176JZF-S
(ARMv6 hard-float) and uses SDL2 plus GLES2. CI cross-builds the complete
ARMv6 executable and checks its ABI/link dependencies, but this does not
replace testing on a real Pi 1 with its Broadcom EGL/GLES driver.

For a native build on 32-bit hard-float (armhf) Raspberry Pi OS, install CMake 3.21 or newer,
a C/C++ build toolchain, SDL2_net development files, and an EGL/GLES2 provider.
For Mesa-based systems install `libegl1-mesa-dev` and `libgles2-mesa-dev`;
for the legacy VideoCore stack install the package that provides `bcm_host`
(often `libraspberrypi-dev`):

```sh
sudo apt install build-essential cmake libsdl2-net-dev libzip-dev libasound2-dev
# Choose one EGL/GLES2 provider:
sudo apt install libegl1-mesa-dev libgles2-mesa-dev libdrm-dev libgbm-dev   # Mesa
# Or, for the legacy VideoCore driver:
sudo apt install libraspberrypi-dev

cmake --preset pi1-native-release
cmake --build --preset pi1-native-release
cmake --build build/pi1-native-release --target pi1-data
./bin/pi1/OptiCraft
```

The `pi1-data` target stages files into `bin/pi1/assets` and
`bin/pi1/resources`, which are the directories the runtime reads beside the
executable. Keep your own game files in `data/assets` and `data/resources`
before staging.

The native preset limits the build to one job to reduce memory pressure on the
Pi 1. It applies the ARM1176JZF-S hard-float compiler flags automatically.

For a cross-build, provide an ARM hard-float compiler and a Raspberry Pi OS
sysroot containing SDL2_net, libzip, and the target's EGL/GLES2 libraries
(and VideoCore `bcm_host` files when using the legacy Raspberry Pi driver).
The CI workflow also performs an ARMv6 hard-float cross-build against Ubuntu
armhf Mesa EGL/GLES libraries. That checks the executable architecture and
link dependencies, but does not emulate the Pi 1's Broadcom VideoCore driver
or replace a real-device graphics test:

```sh
cmake --preset pi1-release -DPI_SYSROOT=/path/to/raspberry-pi-sysroot
cmake --build --preset pi1-release
cmake --build build/pi1-release --target pi1-data
./bin/pi1/OptiCraft
```

The toolchain is in `cmake/pi1_toolchain.cmake`; the target configuration is
in `cmake/pi1.cmake`. Supply your own Minecraft 1.2.5 game assets in the
project's `data/assets` and `data/resources` directories before staging them.
No proprietary Minecraft engine source is included.

## Other platforms

OptiCraft Heritage also retains PC, PlayStation 2, Wii and DS/DSi code paths.
The Raspberry Pi 1 target is the focus of this branch; the other platform
targets are not substitutes for a tested Pi build.

## Clean-room implementation

OptiCraft Heritage is developed as a clean-room implementation. The project code is independently implemented in C/C++ and is heavily modified around its own runtime and platform architecture.

The project does not rely on original proprietary game source code as part of its implementation. Compatibility-oriented behavior may be reproduced from observable behavior, documented formats, protocol behavior, and independently developed interfaces.

This project is not affiliated with, endorsed by, or sponsored by Mojang Studios or Microsoft.


## Source layout (from OptiCraft Heritage)

```text
src/
  client/       Client-side shared code
  java/         Java compatibility/runtime helpers
  net/          Game implementation
  platform/     Shared platform interfaces and backend selection
  dsi/          Nintendo DS / DSi implementation (BlocksDS Makefile)
  pc/           Desktop-specific implementation
  ps2/          PlayStation 2 implementation
  wii/          Nintendo Wii implementation
  util/         Shared utility code

cmake/          Toolchains, source selection, and platform build logic
external/       Third-party dependencies
```

Platform targets deliberately select one implementation for each public backend. This keeps PC, PS2, and Wii implementations from accidentally entering the same link target.

## Development notes

OptiCraft Heritage contains substantial platform-specific changes compared with the behavior it reproduces. Examples include custom render backends, legacy UI work, low-memory chunk policies, console input layers, asset streaming, platform storage, audio backends, profiling, and console-specific performance tuning.

When changing shared systems, keep the platform abstraction boundary intact and avoid introducing PC-only assumptions into common code. Likewise, console-specific optimizations should remain behind platform policies or dedicated backends whenever possible.

## Third-party software

Third-party libraries are kept under `external/` and retain their respective licenses and notices. Review those licenses independently before redistributing binaries.

## Credits

- [OptiJuegos](https://github.com/OptiJuegos/OptiCraftHeritageEdition): OptiCraft Heritage, the engine this is built on.
- [Danielpro9](https://github.com/Danielpro9/Opticraftheritage-Dsi-port): the DSi port this one started from.
- [BlocksDS](https://github.com/blocksds/sdk), libnds and DSWiFi: the DS toolchain and libraries.

## License

GNU General Public License version 2, the license of OptiCraft Heritage; see
`LICENSE`. Third-party code under `external/` keeps its own license.
Minecraft is a trademark of Mojang Synergies AB.
