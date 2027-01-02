# Raspberry Pi runtime asset requirements

The Pi package is not complete merely because `terrain.png` exists. The
current game source references the required paths listed in
`REQUIRED_RUNTIME_ASSETS` in `os/package-pi1.sh`. The package builder checks
all of them before writing `READY_FOR_HARDWARE_TEST`.

The artifact staging script independently checks the same required paths
before copying a game-enabled package into the image build. This second check
prevents a stale or incorrectly labelled artifact from bypassing the asset
gate. Keep both lists synchronized when runtime resource references change.

The published MCPK archive was inspected against the Pi package gate. It
contains all 39 existing required paths and the additional legacy menu
textures now required by the source: `legacy/title.png`, `legacy/panorama.png`,
`legacy/logo1.png`, `legacy/logo2.png`, `legacy/scroll_down.png`,
`legacy/pointer_panel.png`, `legacy/tick.png`, `legacy/tickbox.png`,
`legacy/tickbox_hovered.png`, and `cursor.png`. These are direct renderer
inputs, not optional decoration, so they are checked by package creation,
artifact staging, and image staging.

## Supplying assets

- Supply assets only from an installation or pack you are authorized to use.
- Preserve the relative paths under `data/assets/`.
- Do not commit proprietary game assets or add them to public CI artifacts
  without confirmed redistribution permission.
- `INCOMPLETE_MISSING_ASSETS` packages are not complete playable releases.
- `READY_FOR_HARDWARE_TEST` means the enumerated paths exist and the package
  integrity checks passed; it does not establish that a physical Pi boots,
  initializes GLES2, renders correctly, plays audio, or sustains playable
  performance.
- Hardware validation remains a separate step and must be recorded as such.

## Package status

The asset status is determined from the exact files present in each built
artifact. Do not copy an asset status from an older package or infer it from
the presence of a terrain atlas. Consult that artifact's
`RUNTIME-STATUS.txt`, `MISSING-ASSETS.txt`, and `SHA256SUMS`.
