#!/usr/bin/env python3
"""Route the data bus (module -> U2 -> fingers 22-29) as straight lanes, with no copper under U2.

Module side (D0-D7): each line leaves its module pad on a 45 deg diagonal (the inner-column lines pass
between the outer-column pads first), turns down at the x of its U2 A pin and drops straight onto it. The
vertical lanes are at U2's 0.65 mm pin pitch, which the GND pour cannot fill, so the bus is a solid band.

Edge side (GB_D0-GB_D7): from each U2 B pin straight down onto a 45 deg diagonal, stacked 0.42 mm apart
(D0-D3 fan left, D4-D7 fan right), then straight down onto the finger.

VCCA (pin 2) and VCCB (pin 19) sit between the D6 and D7 lanes. VCCA gets a stub up that gap, which the
router extends on F.Cu; VCCB is boxed in below by the fan, so it gets a via in the gap and the router
connects it on B.Cu. Copper of +3V3, +5V_CART, TXS_OE and GND around U2 is removed, and the router
reconnects those nets around the lanes.

Run with KiCad's Python (it needs pcbnew), then route those four nets and refill:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      prewire_data.py IN.kicad_pcb OUT.kicad_pcb
With --edge-only it redraws just GB_D0-GB_D7 (nothing else is touched or needs rerouting) and refills.
"""
import math
import sys

import pcbnew

from prewire_address import WIDTH, DIAG_STEP, FINGER_END_Y, chamfer

MOD_INNER_X, MOD_OUTER_X = 156.69, 159.23        # module's right-hand pad columns
MOD_ROW_Y = {7: 95.77, 6: 95.77, 5: 98.31, 4: 98.31, 3: 100.85, 2: 100.85, 1: 103.39, 0: 103.39}
PITCH_HALF = 1.27                                 # half the module pad pitch: escape row between rows
INNER_DIAG_X = 159.62                             # inner-column lines turn diagonal here (see module_path)
PIN_X = {0: 161.225, 1: 161.875, 2: 162.525, 3: 163.175, 4: 163.825, 5: 164.475, 6: 165.125, 7: 166.425}
A_PIN_Y, B_PIN_Y = 114.6375, 120.3625            # U2 A-side and B-side pad centres
FINGER_X = {i: 158.25 + 1.5 * i for i in range(8)}
FAN_START_Y = {-1: 123.4, +1: 123.4}              # where the innermost line of each side turns (the lines
                                                  # stay at pin pitch, then fan out just above the fingers)
VCCA_STUB = ((165.775, A_PIN_Y), (165.775, 113.2))  # pad -> up the gap between the D6 and D7 lanes
VCCB_VIA = ((165.775, B_PIN_Y), (165.775, 121.75))  # pad -> via, in the gap between the D6 and D7 fan
VIA_D, VIA_DRILL = 0.6, 0.3
CLEAR_NETS = ("+3V3", "+5V_CART", "/TXS_OE", "GND")
CLEAR_BOX = (159.5, 108.0, 170.5, 126.0)          # their copper inside this box is removed


def module_path(i):
    """Module pad -> 45 deg down-right -> straight down onto the A pin.

    Odd lines (outer column) start the diagonal at the pad. Even lines (inner column) first pass between
    the outer-column pads, then start theirs at INNER_DIAG_X, the nearest point that clears the next outer
    pad down by 0.22 mm. The diagonals come out stacked 0.88 or 1.66 mm apart in y - x, so they never meet.
    """
    y = MOD_ROW_Y[i]
    if i % 2:                                     # odd lines: outer column
        pts = [(MOD_OUTER_X, y)]
        x0 = MOD_OUTER_X
    else:                                         # even lines: inner column, between the outer pads
        y += PITCH_HALF
        pts = [(MOD_INNER_X, y - PITCH_HALF), (MOD_INNER_X + PITCH_HALF, y), (INNER_DIAG_X, y)]
        x0 = INNER_DIAG_X
    return pts + [(PIN_X[i], y + PIN_X[i] - x0), (PIN_X[i], A_PIN_Y)]


def edge_paths():
    """U2 B pins -> stacked 45 deg diagonals -> fingers. side -1: y + x = k (left), +1: y - x = k (right)."""
    out = {}
    for side, lines in ((-1, [3, 2, 1, 0]), (+1, [4, 5, 6, 7])):   # innermost first
        k = None
        for i in lines:
            px, fx = PIN_X[i], FINGER_X[i]
            k = FAN_START_Y[side] - side * px if k is None else k - DIAG_STEP
            y0, y1 = k + side * px, k + side * fx
            assert B_PIN_Y < y0 and y1 < FINGER_END_Y - 1, (i, y0, y1)
            out[f"/GB_D{i}"] = [(px, B_PIN_Y), (px, y0), (fx, y1), (fx, FINGER_END_Y)]
    return out


def main(src, dst, edge_only=False):
    board = pcbnew.LoadBoard(src)
    nets = board.GetNetsByName()
    routes = {} if edge_only else {f"/D{i}": module_path(i) for i in range(8)}
    routes.update(edge_paths())
    routes = {n: chamfer(p) for n, p in routes.items()}

    def inside(p):
        x, y = pcbnew.ToMM(p.x), pcbnew.ToMM(p.y)
        return CLEAR_BOX[0] <= x <= CLEAR_BOX[2] and CLEAR_BOX[1] <= y <= CLEAR_BOX[3]

    old = [t for t in board.GetTracks() if t.GetNetname() in routes or
           (not edge_only and t.GetNetname() in CLEAR_NETS and inside(t.GetStart()) and inside(t.GetEnd()))]
    for t in old:
        board.Delete(t)

    def track(a, b, net):
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(a[0]), pcbnew.FromMM(a[1])))
        t.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(b[0]), pcbnew.FromMM(b[1])))
        t.SetWidth(pcbnew.FromMM(WIDTH))
        t.SetLayer(pcbnew.F_Cu)
        t.SetNet(nets[net])
        board.Add(t)

    for name, pts in routes.items():
        for a, b in zip(pts, pts[1:]):
            track(a, b, name)
    if edge_only:
        print(f"removed {len(old)} old track(s); drew the edge-side lines GB_D0-GB_D7")
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        board.Save(dst)
        return
    track(*VCCA_STUB, "+3V3")
    pad, via_at = VCCB_VIA
    track(pad, via_at, "+5V_CART")
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(via_at[0]), pcbnew.FromMM(via_at[1])))
    v.SetWidth(pcbnew.FromMM(VIA_D))
    v.SetDrill(pcbnew.FromMM(VIA_DRILL))
    v.SetNet(nets["+5V_CART"])
    board.Add(v)
    print(f"removed {len(old)} old track(s)/via(s); drew {sum(len(p) - 1 for p in routes.values())} "
          f"segments on {len(routes)} nets plus the VCCA stub and VCCB via")
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], edge_only="--edge-only" in sys.argv[3:])
