#!/usr/bin/env python3
"""Pre-route the address lines that wrap around the shell screw post (GB_A7..GB_A14).

Fingers 13-20 (A7-A14) sit under or beside the screw post, so their lines from RN2-RN4 must pass the
post on either side, nested: A10/A11 innermost, A7/A14 outermost. An autorouter takes the diagonal for
the inner lines and blocks the outer ones, so these eight are drawn here as concentric octagons around
the post (H/V/45 deg segments only), then the rest of the board is autorouted around them.

Run with KiCad's Python (it needs pcbnew):
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      prewire_post.py IN.kicad_pcb OUT.kicad_pcb
"""
import math
import sys

import pcbnew

CX, CY = 150.0, 118.3          # screw post centre (page mm); keep-out radius 4.65
T = math.tan(math.radians(22.5))
WIDTH = 0.2
FINGER_END_Y = 128.0           # inside the finger pads (they span y 127.0-132.5)

# net: (side, octagon inscribed radius, RN pad x, finger x). Radii step 0.42 mm (0.22 mm track gap).
# A10/A11 at 4.76: inner edge 4.66, outside the keep-out polygon (edges 4.628 from the centre).
# A9/A12 at 5.18: clears RN3 pin 1's pad (bottom y 112.8) by 0.22 mm where A9 passes under it.
NETS = {
    "/GB_A10": (-1, 4.76, 149.5, 149.25),
    "/GB_A9": (-1, 5.18, 148.7, 147.75),
    "/GB_A8": (-1, 5.60, 147.9, 146.25),
    "/GB_A7": (-1, 6.02, 145.2, 144.75),
    "/GB_A11": (+1, 4.76, 150.3, 150.75),
    "/GB_A12": (+1, 5.18, 152.9, 152.25),
    "/GB_A13": (+1, 5.60, 153.7, 153.75),
    "/GB_A14": (+1, 6.02, 154.5, 155.25),
}
PAD_Y = 112.4                  # RN1-RN4 edge-side pad row


def path(side, r, px, fx):
    """Pad centre -> around the post on `side` -> finger, as a list of points."""
    s = side
    top = (CX + s * T * r, CY - r)          # end of the octagon's top edge on this side
    upper = (CX + s * r, CY - T * r)        # top of the side edge
    lower = (CX + s * r, CY + T * r)        # bottom of the side edge
    bottom = (CX + s * T * r, CY + r)       # end of the bottom edge on this side
    pts = [(px, PAD_Y)]
    if s * (px - top[0]) <= 0:              # pad above the top edge: drop onto it
        pts += [(px, top[1]), top]
    else:                                   # pad above the upper diagonal: drop onto that
        k = top[1] - s * top[0]             # diagonal: y - s*x = k
        y = k + s * px
        assert top[1] <= y <= upper[1], (px, y)
        pts.append((px, y))
    pts += [upper, lower]
    if s * (fx - bottom[0]) <= 0:           # finger under the bottom edge
        pts += [bottom, (fx, bottom[1])]
    else:                                   # finger under the lower diagonal
        k = lower[1] + s * lower[0]         # diagonal: y + s*x = k
        y = k - s * fx
        assert lower[1] <= y <= bottom[1], (fx, y)
        pts.append((fx, y))
    pts.append((fx, FINGER_END_Y))
    out = []
    for p in pts:                           # drop zero-length steps
        p = (round(p[0], 4), round(p[1], 4))
        if not out or math.dist(out[-1], p) > 1e-6:
            out.append(p)
    return out


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    nets = board.GetNetsByName()
    for name, (side, r, px, fx) in NETS.items():
        net = nets[name]
        pts = path(side, r, px, fx)
        for a, b in zip(pts, pts[1:]):
            t = pcbnew.PCB_TRACK(board)
            t.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(a[0]), pcbnew.FromMM(a[1])))
            t.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(b[0]), pcbnew.FromMM(b[1])))
            t.SetWidth(pcbnew.FromMM(WIDTH))
            t.SetLayer(pcbnew.F_Cu)
            t.SetNet(net)
            board.Add(t)
        print(f"{name}: {len(pts) - 1} segments")
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
