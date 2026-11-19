# Routing handoff: mGB RP2350 cart

The board is placed and routed (see "Routing result"). Placement is final unless a routing problem forces a change (see "What you may change").
`../SPEC.md` is the design spec. The HW-* requirement IDs below refer to it.

## State

| File | What it is |
|---|---|
| `mgb.kicad_pcb` | **Routed** (see "Routing result" below). 36 footprints, GND pours filled on both layers, 2 keep-out rule areas. KiCad 10 format. |
| `mgb.kicad_dru` | Custom DRC rule: allows a single thermal spoke on three hemmed-in GND pads (R6, C6, U1 pad 17). |
| `prewire_address.py` | Draws the 16 edge-side address lines (GB_A0-GB_A15) as one tight bundle, wrapping the screw post, plus RN5's four control lines to fingers 2-5, and the 16 module-side address lines (A0-A15) straight into the tops of RN1-RN4. Already applied to the board. |
| `prewire_data.py` | Draws the data bus (D0-D7, GB_D0-GB_D7) as straight lanes through U2. Already applied to the board. |
| `place_refs.py` | Places every reference designator clear of part bodies, pads, vias, other silk and the board edge. Rerun it after moving parts. |
| `dogbone_vias.py` | Moves every via that touches, or sits within 0.25 mm of, a pad of its own net off the pad, with a short F.Cu stub (no via-in-pad, so solder cannot wick down an open via). |
| `stitch_islands.py` | Adds GND stitching vias until every piece of both GND pours is one connected network, including pockets KiCad would otherwise delete as unconnected islands; with `--grid PITCH` it also stitches the two pours on a regular lattice (not under the module, 0.25 mm from every pad). |
| `octilinear.py` | Splits every track segment that is not horizontal, vertical or 45 deg into one 45 deg and one straight leg. Run it, then `tidy_corners.py`, after anything that moves vias or track ends. |
| `tidy_corners.py` | Chamfers every 90 deg track corner at 45 deg and lists acute ones. Run it after any rerouting, then DRC. |
| `mgb.kicad_sch`, `mgb.net` | Schematic and netlist. Footprint `path`s in the board match the schematic symbol UUIDs. |
| `mgb.kicad_pro` | Net classes and minimum design rules (below). |
| `mgb.pretty/` | Project footprints: module, edge connector + cart outline, MIDI jack, TLP2361, TXS0108E with bypass pads. |
| `fp_cache/` | Copies of the KiCad 8.0.9 library footprints used, so the generators run without KiCad. |
| `mgb_placement.svg` | Placement preview with ratsnest. |
| `gen_kicad.py`, `gen_pcb.py` | Generators for schematic/netlist/footprints and for placement. |

## Routing result (2026-11-18, KiCad 10.0.8 + KiCadRoutingTools)

KiCad DRC: 0 errors, 0 unconnected items. The remaining warnings are silkscreen, `fp_cache` library-version mismatches and unconnected-net naming. 408 track segments, 101 vias. Routed in stages, each later stage keeping the earlier copper (`route.py --keep-input-copper` with `KICAD_RIP_PREEXISTING=0`), at 0.2 mm track/clearance and 0.6/0.3 mm vias:

1. Autorouted, in this order: finger-side nets (F.Cu only, bus mode), module-side A0-A15 and D0-D7, then CLK, /WR, /RD, /CS, /RST, TXS_OE, RST_HOLD (B.Cu preferred), then power (+5V_CART, VBUS, +3V3 at 0.5 mm) and the remaining signals, then GND into the pours. A few pad entries are narrowed (clearance down to 0.1875 mm, power to 0.2 mm at fine-pitch pads).
2. `prewire_address.py` replaced GB_A0-GB_A15 with a scripted bundle: concentric octagons around the screw post, the other lines stacked outside them at 0.42 mm pitch, 45 deg chamfers on every corner.
3. `prewire_data.py` replaced D0-D7 and GB_D0-GB_D7 with straight lanes through U2 (no F.Cu under its body except TXS_OE clipping the corner by ~0.1 mm), and cleared +3V3, +5V_CART, TXS_OE and GND around U2; those four were then autorouted again and the pours refilled.
4. Hand edits: /nWR runs beside /nCS and /nRD as one B.Cu bundle into RN5 (it used to swing wide and enclose an unfilled GND island); /CLK's shoulder run moved up to y 123.6; +5V_CART runs C1 to U2 on B.Cu at a full 0.5 mm at y 124.25; VBUS is a straight trunk through the hold-up caps C11/C10/C2 to D1 and the module; a staircase of ~50 tiny +3V3 segments beside the module is one straight run.
5. Edge-side fan-outs: A0-A6 converge from RN1 and RN2 into a 0.42 mm bundle snug against the post wraps (one band of 11 lines around the post's left side) and fan out to their fingers in the last ~6 mm; GB_D0-GB_D7 (`prewire_data.py --edge-only`) and RN5's lines stay at pin pitch and fan out just above the fingers too.
5b. Module-side address lines (A0-A15) redrawn by `prewire_address.py`: each inner-row line escapes through the gap on its left (A0 around the outside), so they come out in RN order with no crossings (the autorouter had needed two via hops); each jogs once at 45 deg and drops straight into its RN pad. A0 boxes in module pad 1 (GND), which gets a stub to its own GND via.
6. `tidy_corners.py`: every remaining 90 deg corner chamfered (including /MIDI_IN_SINK under U3, which must pass under the optocoupler to cross /OPTO_A).
7. Designators placed by `place_refs.py`. To fit C10's, the hold-up caps were spread: C11 moved up 1 mm and C2 down 1 mm (VBUS trunk redrawn); the three cap labels are 0.8 mm, above their caps; every other designator is 1.0 mm. DRC has no silkscreen warnings except J2's outline crossing the board edge (the jack overhangs on purpose).
8. No via-in-pad: `dogbone_vias.py` moved 22 vias off their pads (dog-bones), and RN5 pins 5-7 and RN6 pin 8 were done by hand: +5V_CART's diagonal toward finger 1 now turns at y 113 and comes down x 127.0 to make room above RN5, /nCS and /nRD reach vias right of RN5, /nWR's via sits above pin 7. Moving vias fenced off pieces of the GND pours; `stitch_islands.py` added 3 GND stitching vias to rejoin them. Every same-net via is at least 0.25 mm from its pad.
9. `octilinear.py` straightened the 25 segments (11 on B.Cu) that the via moves had left at odd angles; every segment on both layers is now horizontal, vertical or 45 deg (worst error 0.01 deg); pin 31's B.Cu run realigned on its via's x after the via moved.
10. GND stitching: `stitch_islands.py --grid 5` added 40 GND vias on a 5 mm lattice wherever both pours have room (none under the module, each at least 0.25 mm from any pad), so the top and back pours are tied together across the whole board rather than through a handful of vias. A second pass fills the pockets KiCad had dropped (pour pieces fenced off by tracks, with no GND copper of their own, which KiCad deletes as islands): the first fill keeps every piece, 6 pockets got a GND via, and 13 more lattice vias went into the newly filled areas, including beside RN5 and along the right edge by JP1.
11. Board text on F.Silkscreen, top-left corner, 0.9 mm: "RP2350B Cart" / "Nov. 19 2026". The two lattice stitching vias in that corner's top row (x 126.95 and 131.95, y 75.7) were removed to make room; `place_refs.py` now treats board-level silkscreen as an obstacle.

The bus pitch (0.42 mm address, 0.65 mm data) is below what the pour can fill, so each bus is a solid band and the pour lies in large areas either side of it instead of slivers between tracks.

**HW-B7 is not met for D6 and D7** (edge → U2 → module: 31.9 and 30.4 mm; D0-D5 are 20.9-28.1 mm). This is set by placement, not routing: D6 and D7 leave the module at y 95.77 and their fingers start at y 127.0, so even a straight vertical path is 31.2 mm. The module-side routes are within about 1.5 mm of the shortest octilinear path. Meeting < 30 mm needs the module moved toward the fingers or the data GPIOs moved to lower pads.

/CLK (y 123.6) and +5V_CART (y 124.25, 0.5 mm) run as a pair on B.Cu along the shoulder, both above the finger rule area. Below the shoulder there is only F.Cu copper running into its own finger.

**History:** these files were first opened in KiCad (10.0.8) on 2026-11-18. Two generator bugs were fixed before routing: unescaped newlines in schematic strings, and a finger rule area that forbade J1's own pads.

**After routing starts, do not run `gen_pcb.py` again.** It rewrites `mgb.kicad_pcb` from scratch. It now refuses to overwrite a board that has tracks unless you pass `--force`. For schematic changes after that, run `gen_kicad.py`, then use KiCad's *Update PCB from Schematic*.

## Board

- 2 layers (F.Cu, B.Cu), **0.8 mm thick** (DMG cart), ENIG or hard gold, 45° bevel on the finger edge. Board thickness is still to be confirmed against a real cart (SPEC HW-X1).
- **The outline is inside footprints, not on the board.** The cart outline and screw-post hole are Edge.Cuts in J1 (`mgb:GB_Cart_DMG_32`), and the module's 15.48 mm square cutout is Edge.Cuts in U1. KiCad treats footprint Edge.Cuts as board edge, including in the Specctra export. If a tool doesn't, copy them to board-level Edge.Cuts.
- On the KiCad page, the cart frame origin (centre of the finger row) is at (150, 130). Cart-frame x/y in `gen_pcb.py` map to page (150 + x, 130 + y).
- Board 51.0 mm wide × 60.7 mm tall. The upper-right corner is notched for a shell rib. The shell's top is cut off by the user, so the top edge region is outside the shell.
- The cart shell leaves **about 6 mm** of height above the board, which matters only if parts change.

## Rules (already in `mgb.kicad_pro`)

| | Track | Clearance | Via (dia/drill) |
|---|---|---|---|
| Default | 0.20 | 0.20 | 0.6 / 0.3 |
| Power (`GND`, `+5V_CART`, `VBUS`, `+3V3`) | 0.50 | 0.20 | 0.8 / 0.4 |

Board minimums: 0.15 mm track and clearance, 0.5 mm via, 0.3 mm drill, **0.3 mm copper to board edge**. The edge minimum matters at the module cutout, where the inner-ring pads sit exactly 0.30 mm from it.

Rule areas in the board:
- **Screw post keep-out:** a ring 1 mm wide around the shell screw-post hole. No copper on either layer.
- **Edge fingers:** everything below the shoulder line (page y > 124.65). Tracks may run to the fingers, but no vias, parts or pour.

GND pours cover both layers above the shoulder line. Filled and stitched (see step 10).

## Placement logic (keep it when routing)

- **U1 (Core2350B2 module) is rotated 90°.** Its address side faces the fingers, its data/control side faces right, its P4 side (MIDI, VIN PWM, VCC sense, reset hold) faces the top, and its P2 side (VBUS, 3V3) faces left.
- **Address bus:** A0–A15 leave the module's bottom edge in the same left-to-right order as the fingers. They go straight down through RN1–RN4 to fingers 6–21, splitting around the screw post.
- **Data bus:** D0–D7 leave the module's right side, drop into U2 (TXS0108E, A side up), and leave U2's B side straight down to fingers 22–29, in order with no crossings. Keep edge → U2 → module under 30 mm (HW-B8).
- **Reset hold:** RST_HOLD leaves the module's top-right corner pad (GPIO30). It runs down the outside of the right side to Q1, then to RN6 and finger 30 (/RST).
- **VIN audio:** the chain runs from the VIN_PWM pad (top) through R14 … RV1 along the top right. One line, R17 → JP1, runs down the right edge to finger 31.
- **VCC sense:** the divider (R7, R8, C3) is at the module's top-left corner pad (GPIO44). It's fed from +5V_CART, which comes up the left side from D1 and C1.
- **MIDI in:** J2 (top edge, nose overhanging) → R9 / D2 → U3 → MIDI_RX on the module's top side.

## Where the crossings are (route these deliberately)

Drawn as straight lines, the ratsnest has 91 crossings. Almost all of them are these:
1. **CLK, /WR, /RD, /CS.** They leave the module's right side, but their fingers (2–5) and RN5 are at the far left. Run them as one group on **B.Cu** under the address arrays.
2. **+5V_CART.** Finger 1 (far left) feeds C1, D1, R7 (top left) and U2's VCCB pin with C5 (bottom right). Use **B.Cu**.
3. **+3V3.** The module's 3V3 pad (left side) feeds C4 (U2 VCCA, bottom right), C6 (U3, top), and R27 (Q1 gate pull-up, right). Use **B.Cu**.
4. **TXS_OE.** U2's OE pin is on the far side of the data group, so it needs one via to cross under it. R6 is its pull-down.

## Footprint gotchas

- **Module inner-ring pads (U1):** all pads are 1.7 mm on the 2.54 mm grid. Inner-ring pads escape either between the outer pads (0.84 mm gap: one 0.2 mm track at 0.2 mm clearance fits) or through a via in the diagonal gap between four pads (a 0.6 mm via fits). Nothing can be routed inside the cutout.
- **U2 bypass pads (`mgb:TSSOP-20_TXS0108E_Bypass`):** under the chip body are solder-bridge pads joining each An to Bn (HW-B4), masked copper strips with small exposed ends. They're pads with the pin numbers, so they're already on the right nets. Don't route other nets under U2 on F.Cu.
- **Edge fingers (J1):** top layer only. Bring tracks straight in from above.
- **J2 (PJ-327C-4A):** pad 4 and the two NPTH holes are unconnected. Pad 1 (sleeve) is unconnected on MIDI IN.
- **No-connect pins:** 22 module pins (USB, SWD, RUN/BOOTSEL, free GPIOs), RN6 elements 2–4 (6 pins), and J2 pad 1 are deliberately unconnected. They need no routing.

## What you may change

- Nudge passives and the arrays by a millimetre or two in KiCad if it helps routing. Keep J2 and RV1 at the top (the user wants the trimmer reachable through the cut-off shell top), and keep J2 clear of the notch.
- **Swapping TXS0108E channels is not allowed:** the bypass pads assume the current An/Bn pairs.
- **GPIO assignments:** A0–A15 must stay GPIO0–15 and D0–D7 GPIO16–23, because the PIO bus engine needs them contiguous. The control lines are GPIO24–29 (/WR, /RD, /CS, CLK, /RST sense, TXS OE). Any change to the GPIO map means updating `GPIO_NET` in `gen_kicad.py` and the pin map in `../SPEC.md`.
- **Leave the lane clear for the USB cable.** It folds up and leaves through the cut-off shell top, roughly over page x 140–146 at the top of the board. Copper is fine there, but don't move tall parts into it.

## Suggested flow

1. Open `mgb.kicad_pro` in KiCad 8 or newer. Check that the board loads, then run `kicad-cli pcb drc mgb.kicad_pcb`. Before routing, expect only unconnected-item reports.
2. Run *Update PCB from Schematic* once and confirm it reports no changes (no added or removed footprints, no net changes).
3. Optionally pre-route the power nets and the four control lines on B.Cu.
4. Export Specctra DSN, autoroute with Freerouting, and import the SES.
5. Fill zones, add GND stitching vias, and run DRC until it's clean with zero unconnected items.
6. Check the data-bus lengths (HW-B8) and check that nothing crosses the finger area except the finger tracks.
