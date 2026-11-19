#!/usr/bin/env python3
"""Route the edge-side address lines (GB_A0..GB_A15, RN1-RN4 -> fingers 6-21) as one tight bundle.

Also the four control lines from RN5 to fingers 2-5 (GB_CLK, GB_nWR, GB_nRD, GB_nCS), the same way.

Fingers 13-20 (A7-A14) sit under or beside the shell screw post, so their lines must pass the post on
either side, nested: A10/A11 innermost, A7/A14 outermost. They are drawn as concentric octagons around the
post. A0-A6 converge from RN1 and RN2 into a vertical bundle snug against A7's octagon, so the bundle and
the wraps form one band, and fan back out just above the fingers. A15 runs outside A14's octagon. Every
90 deg corner is chamfered at 45 deg.

The pitch is 0.42 mm (0.2 mm tracks, 0.22 mm gaps), below what the GND pour can fill, so the bus is a
solid band and the pour stays in large areas on either side instead of slivers between tracks.

Existing copper on these nets is removed first, so the script can be rerun on the routed board.
Run with KiCad's Python (it needs pcbnew); it refills the zones before saving:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      prewire_address.py IN.kicad_pcb OUT.kicad_pcb
"""
import math
import sys

import pcbnew

CX, CY = 150.0, 118.3          # screw post centre (page mm); keep-out radius 4.65
T = math.tan(math.radians(22.5))
WIDTH = 0.2
PITCH = 0.42                   # centre-to-centre between neighbouring lines (0.22 mm gap)
DIAG_STEP = PITCH * math.sqrt(2)   # the same pitch, measured along x for 45 deg lines
CHAMFER = 0.5                  # 45 deg chamfer leg on 90 deg corners
PAD_Y = 112.4                  # RN1-RN4 edge-side pad row
FINGER_END_Y = 128.0           # inside the finger pads (they span y 127.0-132.5)

PAD_X = {0: 137.7, 1: 138.5, 2: 139.3, 3: 140.1, 4: 142.8, 5: 143.6, 6: 144.4, 7: 145.2,
         8: 147.9, 9: 148.7, 10: 149.5, 11: 150.3, 12: 152.9, 13: 153.7, 14: 154.5, 15: 155.3}
FINGER_X = {i: 134.25 + 1.5 * i for i in range(16)}

# Post wraps: line -> (side, octagon inscribed radius). Radii step by PITCH from 4.76, whose inner edge
# (4.66) clears the keep-out polygon (edges 4.628 from the centre). A9/A12 at 5.18 clear RN3 pin 1's pad
# (bottom y 112.8) by 0.22 mm where A9 passes under it.
WRAP = {10: (-1, 4.76), 9: (-1, 5.18), 8: (-1, 5.60), 7: (-1, 6.02),
        11: (+1, 4.76), 12: (+1, 5.18), 13: (+1, 5.60), 14: (+1, 6.02)}


def octagon(side, r):
    s = side
    return dict(top=(CX + s * T * r, CY - r),      # end of the top edge on this side
                upper=(CX + s * r, CY - T * r),    # top of the side edge
                lower=(CX + s * r, CY + T * r),    # bottom of the side edge
                bottom=(CX + s * T * r, CY + r))   # end of the bottom edge on this side


def wrap_path(i):
    """Pad -> around the post -> finger."""
    s, r = WRAP[i]
    o = octagon(s, r)
    px, fx = PAD_X[i], FINGER_X[i]
    pts = [(px, PAD_Y)]
    k = o["top"][1] - s * o["top"][0]              # upper diagonal: y - s*x = k
    if s * (px - o["top"][0]) <= 0:                # pad above the top edge: drop onto it
        pts += [(px, o["top"][1]), o["top"]]
    else:                                          # pad above the upper diagonal: drop onto that
        pts.append((px, k + s * px))               # (a few um below the pad centre for A8)
    pts += [o["upper"], o["lower"]]
    k = o["lower"][1] + s * o["lower"][0]          # lower diagonal: y + s*x = k, followed (past the bottom
    pts.append((fx, k - s * fx))                   # vertex for A10/A11) to the finger's x: one 45 deg bend
    return pts + [(fx, FINGER_END_Y)]


def stacked_path(i, side, k):
    """Pad -> down onto the 45 deg diagonal y - side*x = k -> along it to the finger's x -> down."""
    return diag_path(PAD_X[i], PAD_Y, FINGER_X[i], side, k)


def diag_path(px, py, fx, side, k):
    return [(px, py), (px, k + side * px), (fx, k + side * fx), (fx, FINGER_END_Y)]


# RN5 (control lines, fingers 2-5): pad x -> finger x; the two left lines fan left, the two right ones right.
RN5_PAD_Y = 121.5
RN5 = {"/GB_CLK": (129.3, 128.25), "/GB_nWR": (130.1, 129.75), "/GB_nRD": (130.9, 131.25), "/GB_nCS": (131.7, 132.75)}
RN5_FAN_Y = 125.3              # where the inner line of each pair turns (fans out just above the fingers)


def rn5_paths():
    out = {}
    for side, (inner, outer) in ((-1, ("/GB_nWR", "/GB_CLK")), (+1, ("/GB_nRD", "/GB_nCS"))):
        k = RN5_FAN_Y - side * RN5[inner][0]
        for net, kk in ((inner, k), (outer, k - DIAG_STEP)):
            px, fx = RN5[net]
            out[net] = diag_path(px, RN5_PAD_Y, fx, side, kk)
    return out


def chamfer(pts):
    """Replace each 90 deg corner with a 45 deg chamfer (legs CHAMFER, or less on short segments)."""
    out = [pts[0]]
    for a, b, c in zip(pts, pts[1:], pts[2:]):
        u = (b[0] - a[0], b[1] - a[1])
        v = (c[0] - b[0], c[1] - b[1])
        lu, lv = math.hypot(*u), math.hypot(*v)
        if lu > 1e-9 and lv > 1e-9 and abs(u[0] * v[0] + u[1] * v[1]) < 1e-6 * lu * lv:
            d = min(CHAMFER, lu / 2, lv / 2)
            out += [(b[0] - u[0] / lu * d, b[1] - u[1] / lu * d), (b[0] + v[0] / lv * d, b[1] + v[1] / lv * d)]
        else:
            out.append(b)
    out.append(pts[-1])
    clean = []
    for p in out:                                  # drop zero-length steps
        p = (round(p[0], 4), round(p[1], 4))
        if not clean or math.dist(clean[-1], p) > 1e-6:
            clean.append(p)
    return clean


# A0-A6 converge into a vertical bundle snug against the post wraps (A6 one PITCH outside A7's octagon side),
# run down it, then fan back out just above the fingers. RN1's lines converge down-right, RN2's down-left
# (stacked outside A7's upper-left diagonal), so the bundle and the wraps read as one band.
BUNDLE = range(7)
LANE_X = {i: CX - WRAP[7][1] - PITCH * (7 - i) for i in BUNDLE}
CONVERGE_Y = 113.5             # where the innermost RN1 line (A3) turns toward the bundle
FAN_Y = 120.8                  # where the innermost line (A6) turns toward its finger, as A7 leaves the side


def converge_k():
    """Diagonal constant per line: y - x = k (down-right, lane right of the pad) or y + x = k (down-left)."""
    right = [i for i in BUNDLE if LANE_X[i] > PAD_X[i]]
    left = [i for i in BUNDLE if LANE_X[i] <= PAD_X[i]]
    assert right == list(range(len(right))), right  # RN1 lines move right, RN2 lines left
    k, out = None, {}
    for i in reversed(right):                      # innermost (largest index) first, outer lines below it
        k = CONVERGE_Y - PAD_X[i] if k is None else k + DIAG_STEP
        out[i] = (+1, k)
    k = octagon(-1, WRAP[7][1])["top"]             # left movers stack outside A7's upper-left diagonal
    k = k[1] + k[0]
    for i in reversed(left):
        k -= DIAG_STEP
        out[i] = (-1, k)
    return out


def fan_f():
    """Fan diagonal per line (side, f): y - side*x = f, stacked outward from the innermost line."""
    out = {}
    for side in (-1, +1):
        lines = [i for i in BUNDLE if (FINGER_X[i] - LANE_X[i]) * side > 0]
        lines.sort(key=lambda i: abs(FINGER_X[i] - LANE_X[i]))
        for n, i in enumerate(lines):
            out[i] = (side, FAN_Y - side * LANE_X[lines[0]] - n * DIAG_STEP)
    return out


def bundle_path(i, conv, fan):
    """Pad -> converging diagonal -> its lane -> fan diagonal -> finger."""
    px, lx, fx = PAD_X[i], LANE_X[i], FINGER_X[i]
    s, k = conv
    pts = [(px, PAD_Y), (px, k + s * px), (lx, k + s * lx)]
    s, f = fan
    pts += [(lx, f + s * lx), (fx, f + s * fx)]
    assert pts[1][1] >= PAD_Y - 0.4 and pts[2][1] < pts[3][1] and pts[4][1] < FINGER_END_Y - 1, (i, pts)
    return pts + [(fx, FINGER_END_Y)]


# Module side (A0-A15, module -> RN1-RN4 top pads). The module's two bottom pad rows interleave the lines:
# the outer row (y 105.93) holds A2, A4 ... A14 and A15; the inner row (y 103.39) holds A0, A1, A3 ... A13.
# Each inner-row line escapes through the gap on the left of its pad (A0 around the outside of the module's
# first column), so the lines come out in order A0..A15 with no crossings. Each runs straight down, jogs
# once at 45 deg (stacked within its RN group), and drops straight into the top of its RN pad.
MOD_COL0, MOD_PITCH = 136.37, 2.54
MOD_INNER_Y, MOD_OUTER_Y = 103.39, 105.93
RN_TOP_Y = 110.6               # RN1-RN4 module-side pad row
JOG_END_Y = 109.6              # the line nearest its pad finishes its jog here (1 mm straight into the pad)
RN_TOP_X = {i: PAD_X[i] for i in range(16)}   # module-side pad i sits above edge-side pad i
# A0 wraps module pad 1 (GND), which leaves that pad in a pocket the pour cannot reach; it gets a stub
# straight down to a GND via. A0's jog (y - x = A0_JOG_K) sits low enough to clear the via by 0.2 mm.
PAD1_VIA = (MOD_COL0, 107.35)     # 0.27 mm below the pad: room for a solder-mask dam
A0_JOG_K = -28.1
MOD_PAD = {0: (MOD_COL0, MOD_INNER_Y), 15: (MOD_COL0 + 8 * MOD_PITCH, MOD_OUTER_Y)}
for _m in range(1, 8):
    MOD_PAD[2 * _m - 1] = (MOD_COL0 + _m * MOD_PITCH, MOD_INNER_Y)
    MOD_PAD[2 * _m] = (MOD_COL0 + _m * MOD_PITCH, MOD_OUTER_Y)


def module_paths():
    lane = {}
    for i, (x, y) in MOD_PAD.items():
        lane[i] = x - MOD_PITCH / 2 if y == MOD_INNER_Y else x    # inner lines use the gap on their left
    for i in (3, 7, 11):                                           # these gaps line up with their RN pad:
        lane[i] = RN_TOP_X[i]                                      # go straight down, no jog
    out = {}
    for group in ((0, 1, 2), (4, 5, 6), (8, 9, 10), (12, 13, 14), (15,), (3,), (7,), (11,)):
        k = None
        for i in reversed(group):          # the line nearest its pad jogs lowest; ones further left stack above
            dx = RN_TOP_X[i] - lane[i]
            s = 1 if dx >= 0 else -1                               # jog direction going down
            k = JOG_END_Y - s * RN_TOP_X[i] if k is None else k + DIAG_STEP
            if i == 0:
                k = max(k, A0_JOG_K)                               # clear module pad 1 and its GND via
            x, y = MOD_PAD[i]
            pts = [(x, y)]
            if y == MOD_INNER_Y:                                   # 45 deg out between the outer-row pads
                pts.append((lane[i], y + abs(x - lane[i])))
            if abs(dx) > 1e-6:
                pts += [(lane[i], k + s * lane[i]), (RN_TOP_X[i], k + s * RN_TOP_X[i])]
            pts.append((RN_TOP_X[i], RN_TOP_Y))
            assert all(b[1] >= a[1] - 1e-9 for a, b in zip(pts, pts[1:])), (i, pts)   # always heading down
            assert pts[-2][1] <= JOG_END_Y + 1e-9, (i, pts)
            out[f"/A{i}"] = pts
    return out


def paths():
    p = {i: wrap_path(i) for i in WRAP}
    conv, fan = converge_k(), fan_f()
    for i in BUNDLE:
        p[i] = bundle_path(i, conv[i], fan[i])
    # A15 stacks outside A14's upper-right diagonal (y - x = k).
    k = octagon(+1, WRAP[14][1])["top"]
    p[15] = stacked_path(15, +1, k[1] - k[0] - DIAG_STEP)
    for i, pts in p.items():
        assert pts[1][1] >= PAD_Y - 1e-9 and pts[-2][1] < FINGER_END_Y, (i, pts)
    out = {f"/GB_A{i}": chamfer(pts) for i, pts in p.items()}
    out.update({n: chamfer(pts) for n, pts in rn5_paths().items()})
    out.update({n: chamfer(pts) for n, pts in module_paths().items()})
    return out


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    nets = board.GetNetsByName()
    routes = paths()
    old = [t for t in board.GetTracks() if t.GetNetname() in routes]
    for t in old:
        board.Delete(t)
    for name, pts in routes.items():
        for a, b in zip(pts, pts[1:]):
            t = pcbnew.PCB_TRACK(board)
            t.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(a[0]), pcbnew.FromMM(a[1])))
            t.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(b[0]), pcbnew.FromMM(b[1])))
            t.SetWidth(pcbnew.FromMM(WIDTH))
            t.SetLayer(pcbnew.F_Cu)
            t.SetNet(nets[name])
            board.Add(t)
    # module pad 1 (GND) -> its via, replacing any earlier copy
    def at_via(p):
        return abs(pcbnew.ToMM(p.x) - PAD1_VIA[0]) < 0.1 and abs(pcbnew.ToMM(p.y) - PAD1_VIA[1]) < 0.1

    for t in [t for t in board.GetTracks() if t.GetNetname() == "GND" and (at_via(t.GetStart()) or at_via(t.GetEnd()))]:
        board.Delete(t)
    t = pcbnew.PCB_TRACK(board)
    t.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(MOD_COL0), pcbnew.FromMM(MOD_OUTER_Y)))
    t.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(PAD1_VIA[0]), pcbnew.FromMM(PAD1_VIA[1])))
    t.SetWidth(pcbnew.FromMM(0.3))
    t.SetLayer(pcbnew.F_Cu)
    t.SetNet(nets["GND"])
    board.Add(t)
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(PAD1_VIA[0]), pcbnew.FromMM(PAD1_VIA[1])))
    v.SetWidth(pcbnew.FromMM(0.6))
    v.SetDrill(pcbnew.FromMM(0.3))
    v.SetNet(nets["GND"])
    board.Add(v)
    print(f"removed {len(old)} old track(s)/via(s); drew {sum(len(p) - 1 for p in routes.values())} "
          f"segments on {len(routes)} nets, plus module pad 1's GND via")
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
