#!/usr/bin/env python3
"""Join every piece of the GND pours into one network with stitching vias.

After a fill, each GND pour can break into pieces ("islands") where tracks fence an area off. The pieces on
both layers are linked through the existing GND vias into groups; while there is more than one group, a
GND via is added where a piece of one group overlaps a piece of another group on the other layer, at a spot
where both pours have room for it (so the via lands in GND copper on both sides and clears everything
else), nearest the middle of the smaller piece. Groups that cannot be joined are reported.

Run with KiCad's Python (it needs pcbnew); it refills before and after. Run DRC afterwards.
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      stitch_islands.py IN.kicad_pcb OUT.kicad_pcb
"""
import math
import sys

import pcbnew

VIA_D, VIA_DRILL = 0.6, 0.3
ROOM = 0.6           # pour needed all around the via centre: via radius + the zone's own clearance
VIA_PITCH = 0.85     # to any other via
GRID = 0.25


def V(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y))


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    filler = pcbnew.ZONE_FILLER(board)
    filler.Fill(board.Zones())
    gnd = board.GetNetsByName()["GND"]
    fills = {z.GetLayer(): z.GetFilledPolysList(z.GetLayer())
             for z in board.Zones() if not z.GetIsRuleArea() and z.GetNetname() == "GND"}
    layers = sorted(fills)
    islands = [(L, i) for L in layers for i in range(fills[L].OutlineCount())]
    parent = {k: k for k in islands}

    def find(k):
        while parent[k] != k:
            parent[k] = parent[parent[k]]
            k = parent[k]
        return k

    def island_at(L, x, y):
        p = V(x, y)
        for i in range(fills[L].OutlineCount()):
            if fills[L].Outline(i).PointInside(p):
                return (L, i)
        return None

    vias = []
    for t in board.GetTracks():
        if t.GetClass() != "PCB_VIA":
            continue
        x, y = pcbnew.ToMM(t.GetPosition().x), pcbnew.ToMM(t.GetPosition().y)
        vias.append((x, y))
        if t.GetNetname() == "GND":
            hit = [island_at(L, x, y) for L in layers]
            hit = [h for h in hit if h]
            for h in hit[1:]:
                parent[find(h)] = find(hit[0])

    def room(x, y):
        pts = [(x, y)] + [(x + ROOM * math.cos(a), y + ROOM * math.sin(a)) for a in [k * math.pi / 8 for k in range(16)]]
        return all(fills[L].Contains(V(px, py)) for L in layers for px, py in pts)

    # every spot where a via fits, with the pieces it would land in
    bb = board.GetBoardEdgesBoundingBox()
    spots = []
    y = pcbnew.ToMM(bb.GetTop())
    while y <= pcbnew.ToMM(bb.GetBottom()):
        x = pcbnew.ToMM(bb.GetLeft())
        while x <= pcbnew.ToMM(bb.GetRight()):
            if room(x, y) and all(math.hypot(x - vx, y - vy) >= VIA_PITCH for vx, vy in vias):
                spots.append((x, y, tuple(island_at(L, x, y) for L in layers)))
            x += GRID
        y += GRID

    def area(k):
        return abs(fills[k[0]].Outline(k[1]).Area())

    def middle(k):
        b = fills[k[0]].Outline(k[1]).BBox()
        return (pcbnew.ToMM(b.GetLeft() + b.GetRight()) / 2, pcbnew.ToMM(b.GetTop() + b.GetBottom()) / 2)

    added = []
    while len({find(k) for k in islands}) > 1:
        best = None
        for x, y, hit in spots:
            if None in hit or len({find(h) for h in hit}) < 2:
                continue
            if any(math.hypot(x - ax, y - ay) < VIA_PITCH for ax, ay in added):
                continue
            small = min(hit, key=area)
            mx, my = middle(small)
            d = math.hypot(x - mx, y - my)
            if not best or d < best[0]:
                best = (d, x, y, hit)
        if not best:
            groups = {}
            for k in islands:
                groups.setdefault(find(k), []).append(k)
            for g in groups.values():
                if len(groups) > 1:
                    print("cannot join:", [(board.GetLayerName(L), i) for L, i in g])
            break
        _, x, y, hit = best
        v = pcbnew.PCB_VIA(board)
        v.SetPosition(V(x, y))
        v.SetWidth(pcbnew.FromMM(VIA_D))
        v.SetDrill(pcbnew.FromMM(VIA_DRILL))
        v.SetNet(gnd)
        board.Add(v)
        added.append((x, y))
        for h in hit[1:]:
            parent[find(h)] = find(hit[0])
        print(f"GND via at ({x:.2f}, {y:.2f}) joins " +
              " + ".join(f"{board.GetLayerName(L)} piece {i}" for L, i in hit))
    filler.Fill(board.Zones())
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
