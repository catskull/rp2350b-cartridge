#!/usr/bin/env python3
"""Join every piece of the GND pours into one network with stitching vias.

After a fill, each GND pour can break into pieces ("islands") where tracks fence an area off. KiCad deletes
a piece that touches no GND copper, so the first fill here keeps every piece (island removal off), and the
pours' own setting is restored for the final fill: a fenced-off pocket that gets a via keeps its copper,
and slivers too small for one are removed as before. The pieces on
both layers are linked through the existing GND vias into groups; while there is more than one group, a
GND via is added where a piece of one group overlaps a piece of another group on the other layer, at a spot
where both pours have room for it (so the via lands in GND copper on both sides and clears everything
else), nearest the middle of the smaller piece. Groups that cannot be joined are reported.

With --grid PITCH it then also stitches the two pours together on a regular lattice: at each lattice point,
a GND via goes on the nearest spot within a quarter pitch that has room on both layers, keeps PAD_GAP from
every pad (no solder wicking), and is not under the module (KEEP_CLEAR) or too close to another GND via.

Run with KiCad's Python (it needs pcbnew); it refills before and after. Run DRC afterwards.
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      stitch_islands.py IN.kicad_pcb OUT.kicad_pcb [--grid 5]
"""
import math
import sys

import pcbnew

VIA_D, VIA_DRILL = 0.6, 0.3
ROOM = 0.6           # pour needed all around the via centre: via radius + the zone's own clearance
VIA_PITCH = 0.85     # to any other via
GRID = 0.25
PAD_GAP = 0.25       # lattice vias to any pad
KEEP_CLEAR = ("U1",)  # no lattice vias under these parts (the module is soldered flat over its footprint)


def V(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y))


def main(src, dst, pitch=None):
    board = pcbnew.LoadBoard(src)
    filler = pcbnew.ZONE_FILLER(board)
    pours = [z for z in board.Zones() if not z.GetIsRuleArea() and z.GetNetname() == "GND"]
    modes = [z.GetIslandRemovalMode() for z in pours]
    for z in pours:                              # see every piece, including ones with no GND copper yet
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_NEVER)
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
            main_group = find(max(islands, key=area))
            small = [g for r, g in groups.items() if r != main_group]
            print(f"{len(small)} piece group(s) have no room for a via; their copper is removed on the final fill")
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
    if pitch:
        pads = [p for fp in board.GetFootprints() for p in fp.Pads()]
        keep = []
        for ref in KEEP_CLEAR:
            fp = board.FindFootprintByReference(ref)
            fp.BuildCourtyardCaches()
            b = fp.GetCourtyard(pcbnew.F_CrtYd).BBox()
            keep.append((pcbnew.ToMM(b.GetLeft()), pcbnew.ToMM(b.GetTop()), pcbnew.ToMM(b.GetRight()), pcbnew.ToMM(b.GetBottom())))
        gnd_vias = [(pcbnew.ToMM(t.GetPosition().x), pcbnew.ToMM(t.GetPosition().y)) for t in board.GetTracks()
                    if t.GetClass() == "PCB_VIA" and t.GetNetname() == "GND"] + added

        def clear_of_pads(x, y):
            c = pcbnew.SHAPE_CIRCLE(V(x, y), pcbnew.FromMM(VIA_D / 2))
            return not any(p.IsOnLayer(L) and p.GetEffectiveShape(L).Collide(c, pcbnew.FromMM(PAD_GAP))
                           for p in pads for L in layers)

        lattice = 0
        y0, y1 = pcbnew.ToMM(bb.GetTop()), pcbnew.ToMM(bb.GetBottom())
        x0, x1 = pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetRight())
        ly = y0 + pitch / 2
        while ly < y1:
            lx = x0 + pitch / 2
            while lx < x1:
                near = sorted((math.hypot(x - lx, y - ly), x, y) for x, y, _ in spots
                              if abs(x - lx) <= pitch / 4 and abs(y - ly) <= pitch / 4)
                for d, x, y in near:
                    if any(k[0] <= x <= k[2] and k[1] <= y <= k[3] for k in keep):
                        continue
                    if any(math.hypot(x - vx, y - vy) < VIA_PITCH for vx, vy in added):
                        continue
                    if any(math.hypot(x - vx, y - vy) < pitch / 2 for vx, vy in gnd_vias):
                        continue
                    if not clear_of_pads(x, y):
                        continue
                    v = pcbnew.PCB_VIA(board)
                    v.SetPosition(V(x, y))
                    v.SetWidth(pcbnew.FromMM(VIA_D))
                    v.SetDrill(pcbnew.FromMM(VIA_DRILL))
                    v.SetNet(gnd)
                    board.Add(v)
                    added.append((x, y))
                    gnd_vias.append((x, y))
                    lattice += 1
                    break
                lx += pitch
            ly += pitch
        print(f"{lattice} lattice stitching via(s) at {pitch} mm pitch")
    for z, m in zip(pours, modes):
        z.SetIslandRemovalMode(m)
    filler.Fill(board.Zones())
    board.Save(dst)


if __name__ == "__main__":
    args = sys.argv[1:]
    grid = None
    if "--grid" in args:
        i = args.index("--grid")
        grid = float(args[i + 1])
        del args[i:i + 2]
    main(args[0], args[1], grid)
