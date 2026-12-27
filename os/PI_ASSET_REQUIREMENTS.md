# Raspberry Pi runtime asset requirements

The Pi package is not complete merely because `terrain.png` exists. The
current game source references the following paths during boot, menu, HUD,
inventory, world rendering, and entity rendering. The package script checks
these files before writing `READY_FOR_HARDWARE_TEST`.

The list is maintained in `os/package-pi1.sh` as
`REQUIRED_RUNTIME_ASSETS`.

## Supplying assets

- Supply assets only from an installation or pack you are authorized to use.
- Preserve the relative paths under `data/assets/`.
- Do not commit proprietary game assets or add them to public CI artifacts
  without confirmed redistribution permission.
- `INCOMPLETE_MISSING_ASSETS` packages are not complete playable releases.
- `READY_FOR_HARDWARE_TEST` means the enumerated paths exist; it does not
  establish that a physical Pi boots, initializes GLES2, renders correctly,
  or sustains playable performance.

## Known asset gap in the currently supplied texture pack

The uploaded `[1.0-1.4.2]MC New Textrues` pack includes `terrain.png`,
GUI atlases, mob textures, colormaps, and some item/terrain files. It does
not include the complete set of files currently referenced by this source
tree. The private test package therefore remains marked
`INCOMPLETE_MISSING_ASSETS`. See its `MISSING-ASSETS.txt` for the exact
paths missing from that package.
