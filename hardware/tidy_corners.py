#!/usr/bin/env python3
"""Chamfer every 90 deg track corner on the board at 45 deg, and list the acute ones.

A corner is a point where exactly two segments of the same net and layer meet, with no pad or via there.
Each 90 deg corner is cut back by CHAMFER mm (or less on short segments) along both segments and joined
by a 45 deg segment. Acute corners (sharper than 90 deg) need rerouting and are only reported.
Run DRC afterwards: a chamfer moves copper toward the inside of the corner.

Run with KiCad's Python (it needs pcbnew); it refills the zones before saving:
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      tidy_corners.py IN.kicad_pcb OUT.kicad_pcb
"""
import collections
import math
import sys

import pcbnew

CHAMFER = 0.5


def key(p):
    return (p.x, p.y)


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    occupied = collections.defaultdict(set)        # layer -> points with a pad or via
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
                if pad.IsOnLayer(layer):
                    occupied[layer].add(key(pad.GetPosition()))
    ends = collections.defaultdict(list)           # (net, layer, point) -> [(segment, which end)]
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
                occupied[layer].add(key(t.GetPosition()))
            continue
        for which, p in (("s", t.GetStart()), ("e", t.GetEnd())):
            ends[(t.GetNetCode(), t.GetLayer(), key(p))].append((t, which))

    done, acute = 0, []
    for (net, layer, p), segs in ends.items():
        if len(segs) != 2 or p in occupied[layer]:
            continue
        legs = []
        for t, which in segs:
            far = t.GetEnd() if which == "s" else t.GetStart()
            d = (far.x - p[0], far.y - p[1])
            legs.append((t, which, d, math.hypot(*d)))
        (t1, w1, u, l1), (t2, w2, v, l2) = legs
        if l1 == 0 or l2 == 0:
            continue
        cos = (u[0] * v[0] + u[1] * v[1]) / l1 / l2
        if cos > 0.01:                             # sharper than 90 deg
            acute.append((t1.GetNetname(), board.GetLayerName(layer),
                          round(pcbnew.ToMM(p[0]), 3), round(pcbnew.ToMM(p[1]), 3)))
            continue
        if cos < -0.01:                            # obtuse: already fine
            continue
        c = min(pcbnew.FromMM(CHAMFER), l1 / 2, l2 / 2)
        new = []
        for t, which, d, ln in ((t1, w1, u, l1), (t2, w2, v, l2)):
            q = pcbnew.VECTOR2I(int(round(p[0] + d[0] / ln * c)), int(round(p[1] + d[1] / ln * c)))
            (t.SetStart if which == "s" else t.SetEnd)(q)
            new.append(q)
        seg = pcbnew.PCB_TRACK(board)
        seg.SetStart(new[0])
        seg.SetEnd(new[1])
        seg.SetWidth(min(t1.GetWidth(), t2.GetWidth()))
        seg.SetLayer(layer)
        seg.SetNetCode(net)
        board.Add(seg)
        done += 1
    print(f"chamfered {done} corner(s)")
    for a in acute:
        print("acute corner, reroute by hand:", *a)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
