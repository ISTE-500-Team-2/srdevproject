# OBSIDIAN reader board v0.5.5: KiCad design files

The editable KiCad 10 design of the OBSIDIAN reader board, version 0.5.5. The files for ordering boards are in
[`../v0.5.5-order-package/`](../v0.5.5-order-package/).

| Folder | Contents |
|---|---|
| `board/` | The v0.5.5 design: board layout, schematic (5 sheets), the project's symbol and footprint libraries, and the 3D models of its custom parts |
| `schematic-redrawn/` | The same circuit drawn as a readable schematic, for understanding the board |

## Board

Open `board/fieldnote.kicad_pro` in KiCad 10, and make design changes here.

The files keep the board's earlier working name, "fieldnote" (`fieldnote.kicad_pcb`, `Fieldnote.kicad_sym`,
`Fieldnote.pretty`). Don't rename them: KiCad finds the libraries and sheets by these names.

`board/fieldnote.kicad_pcb` has SHA-256 `14f5645520f5d39b42fbd319f76436c96ccd29ae9a32734b5c07afe341e8bb19`, the board
the order package was made from (see its fab notes). Editing the board changes the hash.

The libraries and the custom parts' 3D models (`board/3dmodels/`) load from inside `board/`. Standard parts use KiCad
10's built-in 3D models.

## Redrawn schematic

Open `schematic-redrawn/drawn/obsidian.kicad_pro` to read the circuit. Its netlist matches the board's schematic (see
`schematic-redrawn/README.md`). It uses the footprint libraries in `board/`, so keep the two folders side by side. It
doesn't follow changes made in `board/`: after changing the circuit, redraw the affected sheet.

After any change, export new Gerbers, parts list and placement files from `board/`, and check them the way the order
package's instructions describe before ordering.
