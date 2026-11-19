#!/usr/bin/env python3
"""Replace every track segment that is not horizontal, vertical or 45 deg with two segments that are.

A segment A->B at an odd angle becomes A->C->B, where one leg is 45 deg and the other straight. Of the two
choices for C (diagonal first or straight first), the one used clears other nets' copper by CLEARANCE, makes
no acute corner with the tracks already meeting at A and B, and best continues their direction.
Segments with no valid choice are reported. Exact duplicate segments are removed first. Run DRC afterwards.

Run with KiCad's Python (it needs pcbnew); it refills the zones before saving.
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      octilinear.py IN.kicad_pcb OUT.kicad_pcb
"""
import math
import sys

import pcbnew

CLEARANCE = 0.2
TOL_DEG = 0.05       # a segment within this of a multiple of 45 deg counts as clean


def mm(v):
    return pcbnew.ToMM(v)


def V(p):
    return pcbnew.VECTOR2I(pcbnew.FromMM(p[0]), pcbnew.FromMM(p[1]))


def pt(v):
    return (mm(v.x), mm(v.y))


def off_angle(a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    if math.hypot(dx, dy) < 0.02:
        return False
    r = math.degrees(math.atan2(dy, dx)) % 45
    return min(r, 45 - r) > TOL_DEG


def angle(p, q, r):
    """Interior angle at q between q->p and q->r, degrees."""
    a = (p[0] - q[0], p[1] - q[1])
    b = (r[0] - q[0], r[1] - q[1])
    la, lb = math.hypot(*a), math.hypot(*b)
    if la < 1e-6 or lb < 1e-6:
        return 180.0
    return math.degrees(math.acos(max(-1.0, min(1.0, (a[0] * b[0] + a[1] * b[1]) / la / lb))))


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    pads = [p for fp in board.GetFootprints() for p in fp.Pads()]

    def uid(item):
        return item.m_Uuid.AsString()

    def clear(a, b, width, layer, net, skip):
        s = pcbnew.SHAPE_SEGMENT(V(a), V(b), pcbnew.FromMM(width))
        for p in pads:
            if p.GetNetname() != net and p.IsOnLayer(layer) and \
                    p.GetEffectiveShape(layer).Collide(s, pcbnew.FromMM(CLEARANCE)):
                return False
        for t in board.GetTracks():
            if uid(t) in skip or t.GetNetname() == net:
                continue
            if (t.GetClass() == "PCB_VIA" or t.GetLayer() == layer) and \
                    t.GetEffectiveShape(layer).Collide(s, pcbnew.FromMM(CLEARANCE)):
                return False
        return True

    def in_pad(p, net, layer):
        """True if p sits inside one of the net's pads or vias, whose copper covers any corner there."""
        c = pcbnew.SHAPE_CIRCLE(V(p), 1)
        return any(q.GetNetname() == net and q.IsOnLayer(layer) and q.GetEffectiveShape(layer).Collide(c, 0)
                   for q in pads) or \
            any(v.GetClass() == "PCB_VIA" and v.GetNetname() == net and v.GetEffectiveShape(layer).Collide(c, 0)
                for v in board.GetTracks())

    def others_at(p, net, layer, me):
        out = []
        for t in board.GetTracks():
            if t.GetClass() == "PCB_VIA" or uid(t) == me or t.GetNetname() != net or t.GetLayer() != layer:
                continue
            for e, f in ((t.GetStart(), t.GetEnd()), (t.GetEnd(), t.GetStart())):
                if math.hypot(mm(e.x) - p[0], mm(e.y) - p[1]) < 0.02:
                    out.append(pt(f))
        return out

    seen, dupes = set(), []                      # exact duplicate segments go first
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            continue
        a, b = pt(t.GetStart()), pt(t.GetEnd())
        k = (t.GetNetname(), t.GetLayer(), tuple(sorted([(round(a[0], 3), round(a[1], 3)), (round(b[0], 3), round(b[1], 3))])))
        if k in seen:
            dupes.append(t)
        seen.add(k)
    for t in dupes:
        board.Delete(t)

    fixed, failed = 0, []
    for t in [t for t in board.GetTracks() if t.GetClass() != "PCB_VIA"]:
        a, b = pt(t.GetStart()), pt(t.GetEnd())
        if not off_angle(a, b):
            continue
        net, layer, w = t.GetNetname(), t.GetLayer(), mm(t.GetWidth())
        dx, dy = b[0] - a[0], b[1] - a[1]
        s = min(abs(dx), abs(dy))
        sx, sy = math.copysign(1, dx), math.copysign(1, dy)
        options = [(a[0] + sx * s, a[1] + sy * s),          # 45 deg first, then straight
                   (b[0] - sx * s, b[1] - sy * s)]          # straight first, then 45 deg
        # corners inside one of the net's pads or vias are covered by that copper: no angle rule there
        na = [] if in_pad(a, net, layer) else others_at(a, net, layer, uid(t))
        nb = [] if in_pad(b, net, layer) else others_at(b, net, layer, uid(t))
        best = None
        for c in options:
            angles = [angle(o, a, c) for o in na] + [angle(c, b, o) for o in nb]
            if any(x < 89.5 for x in angles):
                continue
            if not (clear(a, c, w, layer, net, {uid(t)}) and clear(c, b, w, layer, net, {uid(t)})):
                continue
            cost = sum(0 if x > 179 else 1 for x in angles)
            if not best or cost < best[0]:
                best = (cost, c)
        if not best:
            failed.append((net, board.GetLayerName(layer), a, b))
            continue
        c = best[1]
        t.SetEnd(V(c))
        n = pcbnew.PCB_TRACK(board)
        n.SetStart(V(c))
        n.SetEnd(V(b))
        n.SetWidth(t.GetWidth())
        n.SetLayer(layer)
        n.SetNet(t.GetNet())
        board.Add(n)
        fixed += 1
    print(f"removed {len(dupes)} duplicate segment(s); straightened {fixed} segment(s)")
    for f in failed:
        print("no clean option:", f)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
