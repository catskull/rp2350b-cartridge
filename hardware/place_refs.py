#!/usr/bin/env python3
"""Place every reference designator where it is readable: never under a part, on a pad or on other silk.

For each footprint, candidate positions are tried all around its body, at 0 and 90 deg, at 1.0 mm text
height (0.8 mm only if nothing at 1.0 fits). A candidate is rejected if its text box, grown by a margin,
touches any part's body (its F.Fab outline, else its courtyard; its own included: text there ends up under
the part), any pad, any via,
any footprint silkscreen, another designator, the board edge or a cutout, or the edge-finger area. Of the
rest, the one closest to the footprint wins. Footprints with the fewest options are placed first.

Run with KiCad's Python (it needs pcbnew):
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
      place_refs.py IN.kicad_pcb OUT.kicad_pcb
"""
import math
import sys

import pcbnew

SIZES = ((1.0, 0.15), (0.8, 0.12))   # (text height, stroke) in preference order
MARGIN = 0.15                        # clearance from the text box to anything it must not touch
EDGE_MARGIN = 0.3                    # to the board edge, the module cutout and the screw hole
FINGER_Y = 124.4                     # keep silk above the edge-finger area (page y)
GAPS = (0.1, 0.4, 0.8, 1.3, 2.0, 2.8, 3.6)   # text box distance from the part's body
SLIDES = (0, -0.6, 0.6, -1.2, 1.2, -2.0, 2.0, -3.0, 3.0)


def mm(v):
    return pcbnew.ToMM(v)


def box(b, grow=0.0):
    return (mm(b.GetLeft()) - grow, mm(b.GetTop()) - grow, mm(b.GetRight()) + grow, mm(b.GetBottom()) + grow)


def hits(a, b):
    return a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]


def main(src, dst):
    board = pcbnew.LoadBoard(src)
    outline = pcbnew.SHAPE_POLY_SET()
    board.GetBoardPolygonOutlines(outline, False)

    def on_board(r):
        x0, y0, x1, y1 = r[0] - EDGE_MARGIN, r[1] - EDGE_MARGIN, r[2] + EDGE_MARGIN, r[3] + EDGE_MARGIN
        if y1 > FINGER_Y + EDGE_MARGIN:
            return False
        n = 6
        pts = [(x0 + (x1 - x0) * i / n, y) for i in range(n + 1) for y in (y0, y1)] + \
              [(x, y0 + (y1 - y0) * i / n) for i in range(n + 1) for x in (x0, x1)]
        return all(outline.Contains(pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y))) for x, y in pts)

    fps = sorted(board.GetFootprints(), key=lambda f: f.GetReference())
    fixed = []                                       # obstacle boxes shared by every designator
    court = {}
    for fp in fps:
        # The part's body (its F.Fab outline) is what would cover a designator; without one, the courtyard.
        fab = [box(g.GetBoundingBox()) for g in fp.GraphicalItems()
               if g.GetLayer() == pcbnew.F_Fab and not isinstance(g, (pcbnew.PCB_FIELD, pcbnew.PCB_TEXT))]
        if fab:
            court[fp.GetReference()] = (min(b[0] for b in fab), min(b[1] for b in fab),
                                        max(b[2] for b in fab), max(b[3] for b in fab))
        else:
            fp.BuildCourtyardCaches()
            cy = fp.GetCourtyard(pcbnew.F_CrtYd)
            court[fp.GetReference()] = box(cy.BBox()) if cy.OutlineCount() else box(fp.GetBoundingBox(False))
        fixed.append(court[fp.GetReference()])
        for pad in fp.Pads():
            fixed.append(box(pad.GetBoundingBox()))
        for g in fp.GraphicalItems():
            if g.GetLayer() == pcbnew.F_SilkS and not isinstance(g, pcbnew.PCB_FIELD):
                fixed.append(box(g.GetBoundingBox()))
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            fixed.append(box(t.GetBoundingBox()))
    for d in board.GetDrawings():                    # board-level silkscreen, e.g. the name and date text
        if d.GetLayer() == pcbnew.F_SilkS:
            fixed.append(box(d.GetBoundingBox()))

    def candidates(fp):
        ref = fp.Reference()
        cx0, cy0, cx1, cy1 = court[fp.GetReference()]
        ccx, ccy = (cx0 + cx1) / 2, (cy0 + cy1) / 2
        out = []
        for size_rank, (h, th) in enumerate(SIZES):
            for ang in (0, 90):
                ref.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(h), pcbnew.FromMM(h)))
                ref.SetTextThickness(pcbnew.FromMM(th))
                ref.SetTextAngleDegrees(ang)
                ref.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(ccx), pcbnew.FromMM(ccy)))
                b = box(ref.GetEffectiveTextShape().BBox())   # the stroked glyphs, not the looser text box
                w, hh = b[2] - b[0], b[3] - b[1]
                ox, oy = (b[0] + b[2]) / 2 - ccx, (b[1] + b[3]) / 2 - ccy   # box centre vs anchor
                for gap in GAPS:
                    for slide in SLIDES:
                        for tx, ty in ((ccx + slide, cy0 - gap - hh / 2), (ccx + slide, cy1 + gap + hh / 2),
                                       (cx0 - gap - w / 2, ccy + slide), (cx1 + gap + w / 2, ccy + slide)):
                            r = (tx - w / 2, ty - hh / 2, tx + w / 2, ty + hh / 2)
                            if not on_board(r):
                                continue
                            grown = (r[0] - MARGIN, r[1] - MARGIN, r[2] + MARGIN, r[3] + MARGIN)
                            if any(hits(grown, o) for o in fixed):
                                continue
                            score = math.hypot(tx - ccx, ty - ccy) + 3.0 * size_rank + 0.05 * (ang == 90)
                            out.append((score, h, th, ang, tx - ox, ty - oy, r))
        out.sort(key=lambda c: c[0])
        return out

    fps = [fp for fp in fps if fp.Reference().IsVisible()]   # hidden designators (J1) stay hidden
    options = {fp.GetReference(): candidates(fp) for fp in fps}
    placed = []
    failed = []
    for fp in sorted(fps, key=lambda f: len(options[f.GetReference()])):
        refname = fp.GetReference()
        for score, h, th, ang, x, y, r in options[refname]:
            grown = (r[0] - MARGIN, r[1] - MARGIN, r[2] + MARGIN, r[3] + MARGIN)
            if any(hits(grown, p) for p in placed):
                continue
            ref = fp.Reference()
            ref.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(h), pcbnew.FromMM(h)))
            ref.SetTextThickness(pcbnew.FromMM(th))
            ref.SetTextAngleDegrees(ang)
            ref.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y)))
            placed.append(r)
            print(f"{refname:5s} {h:.1f} mm {ang:3d} deg at ({x:.2f}, {y:.2f})  options {len(options[refname])}")
            break
        else:
            failed.append(refname)
    if failed:
        print("NO SPOT FOUND:", " ".join(failed))
    board.Save(dst)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
