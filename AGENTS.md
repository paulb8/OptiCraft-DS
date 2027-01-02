# Agent Instructions — OptiCraft

These instructions apply to the entire repository. Read this file before changing code, build configuration, packaging, workflows, or platform services. Keep this document accurate when architecture or commands change.

## 1. Project identity and current priorities

OptiCraft is a multi-platform C/C++ game project derived from OptiCraft Heritage, with an experimental Raspberry Pi Linux appliance target as the focus of the `feature/opticraft-os-shell` branch. The repository also retains PC, Nintendo DS/DSi, PlayStation 2, and Nintendo Wii targets.

The Raspberry Pi target is intended to boot directly into the OptiCraft experience without a desktop environment. It uses SDL2, OpenGL ES 2.0, KMS/DRM, and an ARMv6 hard-float build profile for the original Raspberry Pi 1 Model B (ARM1176JZF-S). Future Pi models may be supported, but do not assume compatibility without checking the actual toolchain, ABI, libraries, and hardware path.

Important status distinction:
- A successful compile or CI artifact is not proof of correct operation on a physical Pi.
- A package marked `READY_FOR_HARDWARE_TEST` means required files were staged; it does not mean hardware testing passed.
- The cloud account/device platform is implemented in part but is not deployed. Do not describe remote pairing as production-ready.
- Do not claim the OS image is game-complete unless the exact-revision runtime build, asset checks, root-filesystem checks, and image workflow all pass.

## 2. Architecture map

### Game and shared engine
- `src/net/`, `src/client/`, `src/java/`, `src/util/`: shared game/client/runtime code and Java-compatibility helpers.
- `src/platform/`: platform facades and selected backend implementations. Keep shared game code independent of platform-specific APIs.
- `src/pc/`, `src/dsi/`, `src/ps2/`, `src/wii/`, `src/pi/`: platform-specific implementations and entry points.
- `src/platform/GLES2*` and GLES2 renderer files: GLES2 rendering support used by the Pi target.
- `external/`: vendored third-party dependencies. Preserve upstream license notices and avoid unnecessary dependency changes.

### Platform selection and builds
- Root `CMakeLists.txt` selects a platform-specific CMake branch early. PS2, Wii, and Pi include their dedicated configuration and return before desktop setup.
- `cmake/SourceSelection.cmake` collects shared sources and explicitly selects one implementation for each platform facade. Do not add a second competing backend to a target.
- `cmake/pi1.cmake`: Pi dependencies, source selection, SDL2 KMS/DRM and GLES2 configuration, and Pi target definition.
- `cmake/pi1_toolchain.cmake`: ARM hard-float cross-toolchain settings.
- `CMakePresets.json`: canonical named configure/build presets. Inspect it before inventing commands or preset names.
- `tests/`: unit and platform-policy regression tests.
- `.github/workflows/`: CI build, architecture, packaging, and image checks.

### Raspberry Pi OS and runtime
- `os/build-image.sh`: orchestrates the pi-gen based Raspberry Pi OS image build.
- `os/pi-gen/stage-opticraft/`: pi-gen stage that installs OptiCraft files, systemd units, and runtime configuration into the image.
- `os/package-pi1.sh`: creates a distributable Pi runtime package and writes an explicit runtime status.
- `os/stage-pi1-artifact.sh`: stages a built runtime artifact and validates its status and expected contents.
- `os/extract-assets-pak.py`: extracts and validates the MCPK asset archive.
- `os/systemd/`: game, web/controller, agent, and first-boot identity services.
- `os/control/`: local browser controller UI.
- Runtime assets are loaded from directories beside the executable (normally `bin/assets` and `bin/resources` in a package, installed under `/opt/opticraft/bin/` on the image).

### Device and web platform
- `platform/`: local device/controller service, account/device API, WSS gateway, Pi agent, enrollment utility, and deployment material.
- `website/`: public-site prototype and controller-facing UI.
- `docs/architecture/unified-device-platform.md`: design contract for identity, enrollment, device authorization, and controller routing.
- `platform/README.md`: implemented scope, known deployment limitations, and local tests.
- The Pi renders the game locally. The phone/browser is an input controller, not a gameplay video client.
- The local controller port 8080 must not be exposed to the public internet. The hosted cloud platform must use HTTPS/WSS behind a trusted TLS reverse proxy; it is currently not deployed.

## 3. Non-negotiable engineering rules

1. **Preserve platform boundaries.** Shared code must not casually include SDL, Linux, Windows, Wii, PS2, or DS-only APIs. Put platform behavior behind the existing facade/backend or a platform-specific implementation.
2. **Select exactly one backend.** When editing source selection, verify the final target source list and avoid duplicate symbol implementations.
3. **Protect ARMv6 compatibility.** The Pi 1 target is ARM1176JZF-S / ARMv6 hard-float. Compiler flags on the game alone are insufficient: statically built dependencies and shipped shared libraries must also be compatible. Verify the produced ELF attributes and runtime dependencies.
4. **Do not weaken gates to get green CI.** Fix the cause. Do not skip a failing test, relax architecture assertions, mark incomplete packages ready, or let the image workflow consume an artifact from a different commit.
5. **Keep asset requirements synchronized.** If a new runtime path is introduced, update the authoritative requirements and every staging/package/image validation list and fixture that mirrors it. Prefer consolidating duplicated lists when safe.
6. **Do not commit generated build output.** Build directories, downloaded dependency trees, generated images, and temporary assets are not source changes unless the task explicitly requires a tracked fixture or artifact.
7. **Respect asset provenance.** Do not add proprietary game files to Git. Use the authorized asset archive or user-provided local files through the existing secure build/package path. Never print secrets or credentials in logs.
8. **Keep credentials out of images and source.** Device credentials are per-device, stored with restrictive permissions, and must never be embedded in a shared image, browser bundle, source file, or log.
9. **Be explicit about evidence.** Report which command/workflow/job/commit was checked and what passed or failed. Distinguish local checks, CI cross-builds, emulation, packaging validation, and physical hardware validation.
10. **Avoid speculative rewrites.** Inspect existing interfaces and neighboring implementations before changing architecture. Make the smallest coherent change and add a regression test for the failure mode.

## 4. Build commands

Run commands from the repository root. Use the preset definitions in `CMakePresets.json` as the source of truth.

### Raspberry Pi 1 cross-build

Requires CMake 3.21+, Ninja, an ARM hard-float cross compiler, and a compatible target sysroot containing the target EGL/GLES2 and other required development libraries.

```sh
cmake --preset pi1-release -DPI_SYSROOT=/path/to/raspberry-pi-sysroot
cmake --build --preset pi1-release --parallel 2
cmake --build build/pi1-release --target pi1-data
```

Debug variant:

```sh
cmake --preset pi1-debug -DPI_SYSROOT=/path/to/raspberry-pi-sysroot
cmake --build --preset pi1-debug --parallel 2
```

### Native Pi 1 build

Use 32-bit hard-float Raspberry Pi OS and install the development packages described in `README.md`. The native preset applies ARM1176/VFP flags.

```sh
cmake --preset pi1-native-release
cmake --build --preset pi1-native-release --parallel 1
cmake --build build/pi1-native-release --target pi1-data
```

### Desktop/PC

Use an appropriate GCC/MinGW environment and the matching preset. For example:

```sh
cmake --preset gcc-release
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure
```

### DS/DSi

The documented top-level workflow is `./build.sh` on Linux/macOS or `build.bat` on Windows. It uses Docker and the BlocksDS toolchain. See `README.md` and `tools/ds/` before changing DS build behavior.

### PS2 and Wii

Use the `ps2-*` and `wii-*` presets in `CMakePresets.json`. These targets require their respective SDK/toolchain environments. Read `cmake/ps2.cmake`, `cmake/wii.cmake`, and their toolchain files before modifying those builds.

### Tests

For a configured CMake build:

```sh
ctest --test-dir build/<preset-build-directory> --output-on-failure
```

Platform-specific tests may also be invoked directly by CI. Inspect the relevant workflow for the authoritative commands and required environment.

## 5. Pi build, package, and image validation

The Pi workflow is intentionally layered. Diagnose the earliest failing stage first:

1. **Configure:** CMake and dependency detection. Inspect `cmake/pi1.cmake`, the toolchain, sysroot, and configure log.
2. **Compile/link:** identify the first compiler or linker error, not merely the final Ninja summary.
3. **ABI gate:** inspect the actual executable with `file`, `readelf -h`, and `readelf -A`. Confirm ARM EABI hard-float and ARMv6-compatible attributes. Do not infer ARMv6 from a compiler command line.
4. **Dependency gate:** inspect `readelf -d` / `ldd` in a suitable target environment. Check every shipped dynamic dependency for availability and CPU compatibility. The workflow deliberately avoids certain host-provided shared dependencies by building them statically.
5. **Asset/package gate:** run `os/package-pi1.sh` and inspect `RUNTIME-STATUS.txt`, `MISSING-ASSETS.txt`, `README-FIRST.txt`, and `SHA256SUMS`. A missing required asset is a real failure, not a reason to downgrade the check.
6. **Image build:** `.github/workflows/pi-os-image.yml` must wait for a successful Pi runtime artifact from the exact same source SHA. It must then validate the installed rootfs, not only staging inputs.
7. **Hardware validation:** only a physical target can establish actual boot, display/EGL, input, audio, storage, thermal, and performance behavior.

Useful inspection commands:

```sh
file bin/pi1/OptiCraft
readelf -h bin/pi1/OptiCraft
readelf -A bin/pi1/OptiCraft
readelf -d bin/pi1/OptiCraft
```

Do not call an image complete merely because pi-gen produced an `.img.xz` file. Verify the image workflow's runtime mode/status, required files in the installed rootfs, systemd units, and KMS configuration.

## 6. Diagnosing failures methodically

For every bug or CI failure:

1. Reproduce or retrieve the exact failing command and full log for the exact commit.
2. Find the **first meaningful error**. Later errors may be cascading failures.
3. Identify whether the failure is source code, platform selection, compiler/ABI, dependency discovery, packaging, asset provenance, service configuration, or test logic.
4. Inspect the relevant source and its callers, CMake target properties, workflow environment, and adjacent tests before editing.
5. Make a targeted fix and add/update a regression test or explicit validation where practical.
6. Run the narrow test first, then the relevant full test/build stage.
7. Re-check the new commit's CI. A pushed change is not a verified fix until the relevant check completes successfully.
8. If a subsequent failure appears, diagnose that new failure independently. Do not assume the previous fix resolved the whole build.
9. Report exact changed files, commit, checks run, and any remaining blockers. Never claim a test passed if it was not run or its result was not inspected.

For GitHub Actions, inspect the run for the exact branch and commit, then inspect the failing job and its logs. Do not use an older successful run as evidence for a newer commit. Do not assume a dependent workflow succeeded because the upstream workflow passed.

## 7. Assets and resource handling

- The runtime asset archive is an MCPK archive. Use `os/extract-assets-pak.py` rather than ad-hoc extraction.
- The archive integrity is checked by SHA-256 in workflows. Preserve that validation when changing archive handling.
- Keep runtime asset paths case-sensitive and preserve directory structure.
- Audio/resource formats supported by the Pi backend include OGG/WAV, APCM ADP sound effects, and the currently implemented raw PCM music path. Verify decoder constraints in the implementation and tests before changing package validation.
- Do not assume an asset is optional because the game can fall back to a placeholder; compare actual source lookups and the required-asset gate.
- Do not copy assets from a user's archive into Git or expose the archive in build logs.

## 8. Services, security, and operational behavior

- Inspect the systemd unit and its ordering/dependencies when diagnosing startup failures. Identity creation must precede services that consume the device ID.
- Keep the game service, local web/controller service, cloud agent, and identity service responsibilities separate.
- The local controller is for a trusted LAN. Never recommend public port-forwarding of port 8080.
- The cloud agent should establish outbound authenticated WSS; do not add inbound router-port requirements.
- Never log passwords, cookies, enrollment codes, device credentials, or raw control messages.
- Validate origin, session/device ownership, message size, rate limits, sequence/replay protections, and release/watchdog behavior when changing controller routing.
- The cloud platform's in-process WebSocket registry and rate limits impose a single-instance deployment constraint unless a shared broker is added. See `platform/README.md`.

## 9. Documentation and change discipline

When making a meaningful architectural or build change:
- Update the relevant README/architecture document and this file if the agent workflow or repository-wide invariant changed.
- Keep commands copy-pasteable and aligned with actual presets/scripts.
- Add tests for regressions and keep fixtures representative.
- Do not rewrite unrelated files or normalize large areas of code without need.
- Do not add generated artifacts, credentials, user data, or proprietary game assets to commits.

## 10. Definition of done

A change is done only when:
- The implementation addresses the diagnosed root cause.
- Relevant tests and build stages have been run and their outcomes inspected.
- Platform/ABI and packaging constraints remain enforced.
- Documentation is updated where needed.
- The final report separates verified results from pending checks and physical-hardware unknowns.

If blocked by unavailable hardware, secrets, sysroot, dependencies, or permissions, state the precise blocker and the validation that remains. Never manufacture success.
