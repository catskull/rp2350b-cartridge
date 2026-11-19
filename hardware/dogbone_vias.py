#!/usr/bin/env python3
"""Move every via that touches, or sits within PAD_GAP of, a pad of its own net off it ("dog-bone").

For each such via, the new position is found by sliding it back along its own B.Cu track until it clears
the pad (that track just gets shorter and stays straight); if no spot on the track works, positions all
around the pad are tried, closest first. A position is accepted only if the via keeps PAD_GAP from every
pad, CLEARANCE from other nets' copper on both layers, VIA_PITCH from other vias, and stays clear of the
board edge, cutouts, the screw-post keep-out and the edge-finger area. The pad gets a straight F.Cu stub to
the via, and the via's B.Cu tracks (and any F.Cu track that ended outside the pad) are re-ended on it.

Run with KiCad's Python (it needs pcbnew); it refills the zones before saving. Run DRC afterwards.
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      dogbone_vias.py IN.kicad_pcb OUT.kicad_pcb
"""
import math
import sys

import pcbnew

VIA_R = 0.3          # via copper radius (0.6 mm via)
PAD_GAP = 0.25       # via copper to any pad's copper: room for a solder-mask dam
CLEARANCE = 0.2      # to other nets' copper
VIA_PITCH = 0.85     # centre to centre, any two vias (0.25 mm copper gap)
EDGE = 0.3           # via copper to board edge / cutouts
FINGER_Y = 124.65    # no vias in the edge-finger area
SCREW = (150.0, 118.3, 4.65)


def mm(v):
    return pcbnew.ToMM(v)


def nm(v):
    return pcbnew.FromMM(v)


def V(x, y):
    return pcbnew.VECTOR2I(nm(x), nm(y))


def uid(item):
    return item.m_Uuid.AsString()


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    outline = pcbnew.SHAPE_POLY_SET()
    board.GetBoardPolygonOutlines(outline, False)
    pads = [p for fp in board.GetFootprints() for p in fp.Pads()]

    def via_touches(v):
        """Same-net pads the via touches or comes within PAD_GAP of (too close for a solder-mask dam)."""
        c = pcbnew.SHAPE_CIRCLE(v.GetPosition(), nm(VIA_R))
        return [p for p in pads if p.IsOnLayer(pcbnew.F_Cu) and p.GetNetname() == v.GetNetname()
                and p.GetEffectiveShape(pcbnew.F_Cu).Collide(c, nm(PAD_GAP) - nm(0.02))]

    def ok_via(q, net, skip):
        x, y = q
        if y > FINGER_Y - VIA_R or math.hypot(x - SCREW[0], y - SCREW[1]) < SCREW[2] + VIA_R:
            return False
        r = VIA_R + EDGE
        if not all(outline.Contains(V(x + r * math.cos(a), y + r * math.sin(a)))
                   for a in [k * math.pi / 8 for k in range(16)]):
            return False
        c = pcbnew.SHAPE_CIRCLE(V(x, y), nm(VIA_R))
        for p in pads:
            for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
                if p.IsOnLayer(layer) and p.GetEffectiveShape(layer).Collide(c, nm(PAD_GAP)):
                    return False
            if p.HasHole() and math.hypot(x - mm(p.GetPosition().x), y - mm(p.GetPosition().y)) < \
                    mm(max(p.GetDrillSize().x, p.GetDrillSize().y)) / 2 + VIA_R + EDGE:
                return False
        for t in board.GetTracks():
            if uid(t) in skip:
                continue
            if t.GetClass() == "PCB_VIA":
                if math.hypot(x - mm(t.GetPosition().x), y - mm(t.GetPosition().y)) < VIA_PITCH:
                    return False
            elif t.GetNetname() != net and t.GetEffectiveShape(t.GetLayer()).Collide(c, nm(CLEARANCE)):
                return False
        return True

    def ok_seg(a, b, width, layer, net, skip):
        s = pcbnew.SHAPE_SEGMENT(V(*a), V(*b), nm(width))
        for p in pads:
            if p.GetNetname() != net and p.IsOnLayer(layer) and p.GetEffectiveShape(layer).Collide(s, nm(CLEARANCE)):
                return False
        for t in board.GetTracks():
            if uid(t) in skip or t.GetNetname() == net:
                continue
            if t.GetClass() == "PCB_VIA" or t.GetLayer() == layer:
                if t.GetEffectiveShape(layer).Collide(s, nm(CLEARANCE)):
                    return False
        return True

    moved, failed = [], []
    for v in [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]:
        touched = via_touches(v)
        if not touched:
            continue
        pad, net = touched[0], v.GetNetname()
        P = (mm(v.GetPosition().x), mm(v.GetPosition().y))
        pc = (mm(pad.GetPosition().x), mm(pad.GetPosition().y))
        ends = []                                    # (track, which end, far end) attached to the via
        for t in board.GetTracks():
            if t.GetClass() == "PCB_VIA" or t.GetNetname() != net:
                continue
            for which, e, f in (("s", t.GetStart(), t.GetEnd()), ("e", t.GetEnd(), t.GetStart())):
                if math.hypot(mm(e.x) - P[0], mm(e.y) - P[1]) < VIA_R + mm(t.GetWidth()) / 2:
                    ends.append((t, which, (mm(f.x), mm(f.y))))
        # F.Cu tracks ending inside the pad stay on the pad; everything else follows the via
        follow = [(t, w, f) for t, w, f in ends if not (
            t.GetLayer() == pcbnew.F_Cu and pad.GetEffectiveShape(pcbnew.F_Cu).Collide(
                pcbnew.SHAPE_CIRCLE((t.GetStart() if w == "s" else t.GetEnd()), 1), 0))]
        width = max([mm(t.GetWidth()) for t, _, _ in ends] + [0.2])
        skip = {uid(v)} | {uid(t) for t, _, _ in ends}
        # at each followed track's far end, the other segments there (to keep corners from turning acute)
        neighbours = []
        for t, w, f in follow:
            others = []
            for o in board.GetTracks():
                if o.GetClass() == "PCB_VIA" or uid(o) == uid(t) or o.GetNetname() != net or o.GetLayer() != t.GetLayer():
                    continue
                for e, g in ((o.GetStart(), o.GetEnd()), (o.GetEnd(), o.GetStart())):
                    if math.hypot(mm(e.x) - f[0], mm(e.y) - f[1]) < 0.02:
                        others.append((mm(g.x), mm(g.y)))
            neighbours.append((f, others))

        def corner_cost(q):
            """Penalty for the corners the moved tracks make at their far ends; None if one turns acute."""
            cost = 0.0
            for f, others in neighbours:
                for g in others:
                    a = (q[0] - f[0], q[1] - f[1])
                    b = (g[0] - f[0], g[1] - f[1])
                    la, lb = math.hypot(*a), math.hypot(*b)
                    if la < 1e-6 or lb < 1e-6:
                        continue
                    ang = math.degrees(math.acos(max(-1.0, min(1.0, (a[0] * b[0] + a[1] * b[1]) / la / lb))))
                    if ang < 89.5:
                        return None
                    cost += 0 if ang > 179 else 0.2 if abs(ang - 135) < 1 else 0.8 if ang < 91 else 0.5
            return cost

        def stubs(q):
            """Pad-to-via stub shapes: straight, or straight out of the pad along an axis then 45 deg."""
            out = [([pc, q], 0.0)]
            dx, dy = q[0] - pc[0], q[1] - pc[1]
            if abs(dy) > abs(dx) + 1e-6:
                out.append(([pc, (pc[0], q[1] - math.copysign(abs(dx), dy)), q], 0.3))
            if abs(dx) > abs(dy) + 1e-6:
                out.append(([pc, (q[0] - math.copysign(abs(dy), dx), pc[1]), q], 0.3))
            return out

        cands = []
        for t, w, f in follow:                       # slide back along a B.Cu track
            if t.GetLayer() != pcbnew.B_Cu:
                continue
            L = math.hypot(f[0] - P[0], f[1] - P[1])
            if L < 0.1:
                continue
            ux, uy = (f[0] - P[0]) / L, (f[1] - P[1]) / L
            step = 0.05
            while step < L - 0.05:
                cands.append((step, (P[0] + ux * step, P[1] + uy * step)))
                step += 0.05
        for k in range(24):                          # then anywhere around the pad
            a = k * math.pi / 12
            for d in [0.6 + 0.1 * i for i in range(25)]:
                q = (pc[0] + d * math.cos(a), pc[1] + d * math.sin(a))
                cost = math.hypot(q[0] - P[0], q[1] - P[1]) + 1.0 + (0 if k % 3 == 0 else 0.5)
                cands.append((cost, q))

        best = None
        for cost, q in sorted(cands, key=lambda c: c[0]):
            if best and cost >= best[0]:
                break
            cc = corner_cost(q)
            if cc is None or (best and cost + cc >= best[0]) or not ok_via(q, net, skip):
                continue
            if not all(ok_seg(f, q, mm(t.GetWidth()), t.GetLayer(), net, skip) for t, w, f in follow):
                continue
            for path, sc in stubs(q):
                if all(ok_seg(a, b, width, pcbnew.F_Cu, net, skip) for a, b in zip(path, path[1:])):
                    if not best or cost + cc + sc < best[0]:
                        best = (cost + cc + sc, q, path)
                    break
        if not best:
            failed.append((pad.GetParentFootprint().GetReference(), pad.GetNumber(), net, P))
            continue
        _, q, path = best
        for t, w, f in follow:
            (t.SetStart if w == "s" else t.SetEnd)(V(*q))
        v.SetPosition(V(*q))
        for a, b in zip(path, path[1:]):
            stub = pcbnew.PCB_TRACK(board)
            stub.SetStart(V(*a))
            stub.SetEnd(V(*b))
            stub.SetWidth(nm(width))
            stub.SetLayer(pcbnew.F_Cu)
            stub.SetNet(v.GetNet())
            board.Add(stub)
        moved.append((pad.GetParentFootprint().GetReference(), pad.GetNumber(), net, P, q))

    for ref, num, net, P, q in moved:
        print(f"{ref:4s} pad {num:3s} {net:12s} via ({P[0]:.2f},{P[1]:.2f}) -> ({q[0]:.2f},{q[1]:.2f})")
    for f in failed:
        print("NO SPOT:", *f)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
