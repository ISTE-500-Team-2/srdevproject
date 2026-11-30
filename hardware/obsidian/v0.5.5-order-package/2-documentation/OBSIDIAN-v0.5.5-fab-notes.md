# Fabrication and assembly notes, OBSIDIAN NFC reader v0.5.5

Board file SHA-256 `14f5645520f5d39b42fbd319f76436c96ccd29ae9a32734b5c07afe341e8bb19`. Build variant: **USB**.

## PCB

| Item | Requirement |
|---|---|
| Layers | 4 copper: F.Cu (signal) / In1.Cu (solid GND plane) / In2.Cu (signal + GND pour) / B.Cu |
| Thickness | 1.60 mm nominal (copper + dielectric 1.600 mm, plus mask), FR-4 TG >= 135 |
| Copper | outer 1.0 oz (35.0 um) finished; inner 0.5 oz (17.5 um) |
| Stackup | F.Cu 0.035 mm / dielectric 1 0.21 mm / In1.Cu 0.0175 mm / dielectric 2 1.075 mm / In2.Cu 0.0175 mm / dielectric 3 0.21 mm / B.Cu 0.035 mm (JLC JLC04161H-7628 or equivalent 1.6 mm 4-layer; impedance not controlled) |
| Surface finish | **ENIG** (QFN/VQFN-HR/X2QFN lands; flat finish required) |
| Min track / space | 0.15 mm / 0.15 mm |
| Vias | 0.50/0.20 x217, 0.60/0.30 x51 (diameter/drill mm). Tented both sides, **except the via-in-pad listed below** |
| Min hole-to-hole | 0.25 mm; copper-to-edge 0.25 mm |
| Solder mask | **BLACK**, both sides (board stackup colour); openings 1:1 with pads (mask expansion 0 in the Gerbers); do not add more than 0.05 mm |
| Silkscreen | **WHITE**, top only: references, polarity marks, labels (RUN / SVC at SW3, test-pad names, USB-C 5V >=1.5A) and three filled artwork blocks: the OBSIDIAN title block (framed name, 21.0 x 6.4 mm) in the NFC coil window, the revision block (signal mark, REV / MR, 0.5.5 - 2026; 13.0 x 3.0 mm) between the coil and the ESP32 module, and the bear logo in the bottom-right corner. Artwork measured on this F.SilkS Gerber: min feature 0.155 mm, min gap 0.16 mm, text cap height >= 1.0 mm. All lines >= 0.15 mm. Bottom: none |
| Outline | non-rectangular: USB-C tongue x 47-60 (y -2 to 0), Wi-Fi antenna cut-out x 48.1-61.5 / y >= 38.7; the v0.5.4 bottom-right step is closed (square corner, 1.0 mm radius like every convex corner). Internal corners at the router-bit radius: **CNC-routed edges only, no V-score**. No mounting holes |
| Panel | single board, or a JLC panel with **rails on the left and right only and a >= 2 mm routed gap** around each board. Breakaway tabs (mouse bites) only on the left edge (x 0), on the bottom edge at x 2-46 or x 63-72 (not in the antenna cut-out x 48.1-61.5), and on the right edge (x 74) outside y 12.6-21.4 and y 24.5-34.0. **No tab at design y 12.6-21.4 on the right edge**: the SW3 knob overhangs that edge by 0.55 mm. **No tab at design y 24.5-34.0 on the right edge**: the Qwiic connector J5 (y 25.4-33.2) opens 0.455 mm inside that edge, and a tab stub would stop the plug seating. **No tab on the top edge**: the USB-C receptacle overhangs it by 1.5 mm (tongue x 47-60). Design coordinates: KiCad mm - (60, 50) |
| Electrical test | yes (flying probe) |

## Via-in-pad

- Vias inside SMD pad openings: **U3.17 (GND, 4 x 0.3 mm drill); U2.41 (GND, 4 x 0.2 mm drill)**. All are GND thermal vias in exposed pads.
- Via rings reaching into an SMD pad opening (centre outside the pad): **R49.2 (GND, 0.60/0.3 mm via at design (61.10, 22.05): ring 0.17 mm and drill edge 0.02 mm into the pad opening)**. Treat like the vias above; inherited from v0.5.4 and harmless (GND on GND).
- Preferred: JLC **"Via-in-pad: epoxy filled and copper capped" (POFV)** for these vias, so no solder wicks into the barrels (JLC applies POFV to every via on the board, which adds cost).
- If POFV is not ordered: leave them **open on the top (pad) side and tented on the bottom side** as in the Gerbers (bottom mask covers them). The paste windows keep >= 0.10 mm off every drill on U3 (5 panes, 47 % of the pad) and >= 0.085 mm on U2 (about 51 % of its exposed pad, measured on the board 2026-11-14), so some wicking is expected and accepted; do NOT ask JLC to tent or plug them from the top, which would lift the parts.

## Assembly

- Single-sided SMT, top side only. CPL: `OBSIDIAN-v0.5.5-CPL-JLC.csv` (132 parts), BOM: `OBSIDIAN-v0.5.5-BOM-JLC.csv` (61 lines).
- Coordinates are KiCad absolute (Mid Y negated, as in a KiCad position file) and match the Gerbers' origin.
- Rotations already include the JLC-library corrections in `OBSIDIAN-v0.5.5-rotation-report.csv`; check the DFM preview against `OBSIDIAN-v0.5.5-orientation-overlay.png` and the polarity notes below before confirming.
- Not fitted (USB build): ANT1, C7, J4, LOGO1, LOGO2, LOGO3, R28, TP1, TP2, TP3, TP4, TP5, TP6, TP7, TP8, TP9, TP10, TP11, TP12, TP13, TP14, TP15, TP16, TP17, TP18, TP19, TP20.
- Test points (TP1-TP20, bare 1.0-1.2 mm pads), the three silk-only artwork footprints (LOGO1-LOGO3, board-only) and ANT1 (PCB coil) are not components. NPTH holes: J1 locating pegs (0.65 mm x2) and SW3 locating pegs (0.9 mm x2); no mounting holes.
- Stencil 0.10-0.12 mm; apertures 1:1 (except the exposed pads: U2 HVQFN40 paste is window-paned to about 51 % around its 4 vias, U3 to 47 % in 5 panes; NXP's 100 % figure assumes no vias in the pad).

## Substitutions (design MPN not orderable in quantity)

- C6: design C0805C226M8PACTU -> fitted Samsung Electro-Mechanics CL21A226MAQNNNE (C45783). 22uF 25V X5R 20% 0805. Higher voltage rating than the 10V KEMET, so DC-bias derating at 3.3-5 V is no worse (judgment - the v0.3 power review used the KEMET bias curve; re-check effective C if margins were tight). JLC basic part.
- SW1 SW2: design TL3701AF100QG -> fitted HYP (Hongyuan Precision) 1TS016A-1000-0600-CT (C390633). 3.0x2.6 mm 4-lead tact, lead span 3.5 (TL3701 3.6), row pitch 1.8, height 0.60 (TL3701 0.65), 100 gf, travel 0.15, 12 V/50 mA, 300k cycles. Circuit: 1-2 common, 3-4 common, switch between the two rows - same as TL3701, so the board's row-wise nets do not short. HYP land 0.55x0.6 at (+-1.475, +-0.9) sits inside the board's 0.75x0.8 pads at (+-1.425, +-0.9).
- U1: design ESP32-C3-MINI-1-N4X -> fitted Espressif Systems ESP32-C3-MINI-1-H4X (C41349510). Same module outline/pinout and same 'X' silicon revision as the designed N4X; 4 MB flash; 105 C rated instead of 85 C. Firmware-identical (judgment from Espressif ordering code, not bench-tested).

## USB-C shell legs (J1)

- J1 (HRO TYPE-C-31-M-12) has four through-hole shell legs. The footprint carries pin-in-paste apertures on the four legs and grown top-side rings, but the paste volume only gives a top fillet (front legs) and ~0.2 mm of barrel fill (rear legs).
- **Request JLC to hand-solder the four J1 shell legs after reflow** (through-hole / hand-soldering service in the order form). If the service is not ordered, someone must touch up the four legs with a soldering iron on every board before use: the USB-C receptacle carries the cable strain.

## Key part checks

- D10-D19 WS2812B-2020-V6 (C52917434): pin 1 DO top-left in the JLC library and on the board; data enters D10 (right end). U13 SN74LVC1T45DBVR (C7843) and U14 TPS2553DBVR (C55266) SOT-23-6 pin 1 at the dot. SW3 Nidec CUS-12TB (C2921739): non-shorting slide switch, pegs into the 0.9 mm NPTH holes, knob to the right board edge; its four metal tabs are soldered to GND.
- Y1 NDK NX2016SA-27.12M-EXS00A-CS06346 (C3008209): 27.12 MHz, CL 10 pF, ESR 60 ohm (LCSC) / <=100 ohm (NXP limit); C22/C23 13 pF give 6.5 pF + ~3 pF stray = ~10 pF. JLC stock is JLC-held (LCSC shows 0) - do not substitute a CL 6 pF 2016 crystal.
- U12 TLV803SDBZR: SOT-23 pin 1 GND / 2 RESET / 3 VDD (TI SBVS157E), JLC library symbol agrees.

## Orientation / polarity watch list

- **BZ1** (Buzzer_KLJ-5030, C18186311): KiCad 180 deg -> JLC 0 deg; curated: Pad numbers agree only at 180 (ident 1.00): JLC pad 1 (+, '+' doc mark) bottom-left / pad 2 (-) bottom-right / pad 3 (mech) top-left land on board pad 1 top-right / pad 2 top-left / mechanical pad bottom-right. Max pad-centre error 0.43 mm is the land difference (board = Keliking section-K land, pads 1.95 x 1.40 at x +-2.175; JLC library pads 1.90 x 1.00 at +-1.75), not misplacement. Fitted offset (0, +0.19) is an artefact of fitting only the two numbered pads (row y 1.56 vs 1.75); both footprints are centred on the 5.0 x 5.0 body, so offset 0. Check in the JLC DFM preview: the moulded (+) sits next to board pad 1 and the sound port is on the chamfer side. 
- **D4** (SOT23, C155248): KiCad 0 deg -> JLC 180 deg; auto (ok, theta=180, max pad error 0.28 mm) 
- **D6** (SOD323, C60580): KiCad 270 deg -> JLC 270 deg; auto (ok-sym, theta=0, max pad error 0.12 mm) 
- **D7** (SOD523, C8522): KiCad 180 deg -> JLC 180 deg; auto (ok-sym, theta=0, max pad error 0.01 mm) 
- **D10** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D11** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D12** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D13** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D14** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D15** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D16** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D17** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D18** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **D19** (LED_WS2812B_2020, C52917434): KiCad 0 deg -> JLC 0 deg; auto (ok-sym, theta=0, max pad error 0.05 mm) 
- **J1** (USB_C, C165948): KiCad 180 deg -> JLC 180 deg; curated: geometry fits only at 0 (max pad error 0.12 mm); JLC names merged pads A4B9/B4A9 (VBUS), A1B12/B1A12 (GND) and shell EH, every signal pad lands on the same-function KiCad pad. JLC origin is 1.54 mm from the KiCad origin along the plug axis - the fitted offset is applied to Mid X/Y. 
- **J5** (JST_SH_SM04B-SRSS-TB_1x04-1MP_P1.00mm_Horizontal, C160404): KiCad 90 deg -> JLC 90 deg; curated: Stock KiCad footprint vs JLC library: max pad error 0.001 mm at 0; pads 1-4 match, KiCad 'MP' tabs = JLC 5/6 (auto-fit says 'numbering'). Offset = fitted JLC origin (EasyEDA origin 0.062 mm from the KiCad origin along y). 
- **SW1** (TL3701, C390633): KiCad 0 deg -> JLC 0 deg; curated: HYP 1TS016A (TL3701 substitute): JLC pads 3/4 land on board pads 1/2 (ESP_RESET_RC row) and 1/2 on board 3/4 (GND row). HYP drawing: 1-2 and 3-4 are internally common along the 3.5 mm axis, so each common pair sits on one board row - electrically correct (a 180 deg placement would be equally correct). Max pad error 0.08 mm. 
- **SW2** (TL3701, C390633): KiCad 0 deg -> JLC 0 deg; curated: HYP 1TS016A (TL3701 substitute): JLC pads 3/4 land on board pads 1/2 (ESP_RESET_RC row) and 1/2 on board 3/4 (GND row). HYP drawing: 1-2 and 3-4 are internally common along the 3.5 mm axis, so each common pair sits on one board row - electrically correct (a 180 deg placement would be equally correct). Max pad error 0.08 mm. 
- **SW3** (SW_CUS-12TB, C2921739): KiCad 270 deg -> JLC 270 deg; curated: Geometry exact (max error 0.000 mm). JLC numbers the four metal tabs 4-7; the board numbers all four '4' (netted to GND), so the auto-fit reports 'numbering' (ident 0.57). Signal pads 1-3 match one-to-one. 
- **U1** (ESP32-C3-MINI-1, C41349510): KiCad 180 deg -> JLC 180 deg; auto (ok-sym, theta=0, max pad error 0.00 mm) 

## Checks

```
{
 "gerber_layer_count": 11,
 "copper_layers_in_gerbers": 4,
 "drill_hits_match": true,
 "cpl_rows": 132,
 "fitted_smt_parts": 132,
 "bom_lines": 61,
 "rotation_review": [],
 "ok": true
}
```

## Board appearance (v0.5.5)

Black solder mask, white silkscreen, ENIG finish - set in the board stackup, so 3D renders and these notes agree. Order option at JLC: PCB colour **Black**, silkscreen **White**, surface finish **ENIG**.

## Stock check

JLC / LCSC stock in `OBSIDIAN-v0.5.5-BOM-full.csv` was checked live on **2026-11-14** for every BOM line. Stock changes daily; re-check at order time. The lowest-stock fitted parts are listed in the design report (Appendix F).
