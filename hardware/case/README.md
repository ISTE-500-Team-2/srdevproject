# 3D-printed cases

Printable files for the reader and gateway cases, copied from the team's modeling folder on November 28, 2026. `.stl` files are single parts; `.3mf` files are ready-made print projects, set up for PETG (the gateway files mention a Creality K1C). Check the files with `sha256sum -c SHA256SUMS` from this folder (on a Mac, `shasum -a 256 -c SHA256SUMS`).

These are the latest versions we made, and most are still named fit prototypes, so measure your own boards before printing a batch.

## Big reader (`esp32-reader/`)

The ESP32 + PN532 reader case: the V25 base with the V30 lid.

| File | Part |
|---|---|
| `Base_V25_PETG.stl`, `S1_V25_BASE_ONLY_MEASURED_USB_10PCT.3mf` | Base, with the USB opening measured to the board |
| `Lid_V30_LOGO_PETG.stl`, `V30_COLLABORATORY_LOGO_LID_S1_PETG.3mf` | Lid with LED openings and The Collaboratory's logo |
| `Logo_black_PETG.stl`, `Logo_gold_PETG.stl`, `Logo_white_PETG.stl` | The logo's three colors, printed as separate parts |

## Side-by-side reader case (`pn532-side-by-side/`)

An earlier press-fit case holding the ESP32 and PN532 side by side: `...-usb-base-FIT-PROTOTYPE-v3.stl` and `...-press-fit-lid-FIT-PROTOTYPE-v3.stl`. There's no print project for it.

## Orange Pi gateway (`orange-pi/`)

The Orange Pi 4 Pro case, version 13, with room for the fan and an NFC reader on top.

| File | Part |
|---|---|
| `orange-pi-4-pro-solid-bottom-m2-2230-wedge-friction-FIT-PROTOTYPE-v13.stl`, `03-OPTIONAL-UNCHANGED-BOTTOM.3mf` | Bottom, with space for an M.2 2230 drive |
| `...-tight-top-...v13.stl` / `02-TOP-TIGHT.3mf`, `...-max-top-...` / `02-TOP-MAX.3mf`, `...-extra-top-...` / `02-TOP-EXTRA.3mf` | The same top with three friction fits, from least to most grip. Print one; if it's loose on your bottom, try the next |
| `BIG-BRAIN-white-inlay-v13.stl` / `.3mf`, `crafty-studio-white-badge-inlay-v13.stl` / `.3mf` | Optional white inlays for the top |

The board itself is described in the *Orange Pi 4 Pro (A733) User Manual*, available from Orange Pi's website.
