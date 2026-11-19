#!/usr/bin/env python3
"""Write mgb_print_1to1.pdf: the placed board at true scale on US Letter, for a paper fit check.

Shows the board outline and cutouts, every pad, each part's body outline (F.Fab) and reference.
Print at 100% / "Actual size" and check both 50 mm scale bars with a ruler.
Uses the placement in gen_pcb.py (PLACE). Run after gen_kicad.py.
"""
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gen_pcb as G  # noqa: E402  (loads the netlist, footprints and PLACE; writes nothing)

PT = 72 / 25.4                      # points per mm
PAGE_W, PAGE_H = 612, 792           # US Letter, points
ops = []


def P(x, y):
    """Cart-frame mm -> PDF points, board centred on the page (PDF y is up)."""
    cx, cy = 0.0, (G.TOP_Y + 4.0) / 2
    return PAGE_W / 2 + (x - cx) * PT, PAGE_H / 2 - 30 - (y - cy) * PT


def stroke(rgb, w_mm, dash=None):
    ops.append(f"{rgb[0]} {rgb[1]} {rgb[2]} RG {w_mm * PT:.3f} w " + (f"[{dash[0]} {dash[1]}] 0 d" if dash else "[] 0 d"))


def fill(rgb):
    ops.append(f"{rgb[0]} {rgb[1]} {rgb[2]} rg")


def polyline(pts, close=False):
    (x0, y0), rest = P(*pts[0]), pts[1:]
    s = f"{x0:.3f} {y0:.3f} m " + " ".join("%.3f %.3f l" % P(*p) for p in rest)
    ops.append(s + (" h S" if close else " S"))


def circle(cx, cy, r, mode="S"):
    k = 0.5523 * r
    pts = [(cx + r, cy), (cx + r, cy + k), (cx + k, cy + r), (cx, cy + r), (cx - k, cy + r), (cx - r, cy + k),
           (cx - r, cy), (cx - r, cy - k), (cx - k, cy - r), (cx, cy - r), (cx + k, cy - r), (cx + r, cy - k), (cx + r, cy)]
    q = [P(*p) for p in pts]
    s = "%.3f %.3f m " % q[0]
    for i in range(1, 13, 3):
        s += "%.3f %.3f %.3f %.3f %.3f %.3f c " % (*q[i], *q[i + 1], *q[i + 2])
    ops.append(s + mode)


def text(s, x, y, size_mm, center=True, rgb=(0, 0, 0)):
    px, py = P(x, y)
    size = size_mm * PT
    if center:
        px -= 0.27 * size * len(s)
        py -= 0.35 * size
    s = s.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")
    ops.append(f"BT {rgb[0]} {rgb[1]} {rgb[2]} rg /F1 {size:.2f} Tf {px:.3f} {py:.3f} Td ({s}) Tj ET")


def arc_points(a, m, b, n=24):
    (x1, y1), (x2, y2), (x3, y3) = a, m, b
    d = 2 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if abs(d) < 1e-9:
        return [a, b]
    ux = ((x1 * x1 + y1 * y1) * (y2 - y3) + (x2 * x2 + y2 * y2) * (y3 - y1) + (x3 * x3 + y3 * y3) * (y1 - y2)) / d
    uy = ((x1 * x1 + y1 * y1) * (x3 - x2) + (x2 * x2 + y2 * y2) * (x1 - x3) + (x3 * x3 + y3 * y3) * (x2 - x1)) / d
    r = math.hypot(x1 - ux, y1 - uy)
    t1, t2, t3 = (math.atan2(p[1] - uy, p[0] - ux) for p in (a, m, b))
    span = (t3 - t1) % (2 * math.pi)
    if (t2 - t1) % (2 * math.pi) > span:   # the arc goes the other way round
        span -= 2 * math.pi
    return [(ux + r * math.cos(t1 + span * k / n), uy + r * math.sin(t1 + span * k / n)) for k in range(n + 1)]


def graphics(ref, layer):
    """Yield polylines (closed flag) and circles for one footprint layer, in the cart frame."""
    x0, y0, rot = G.PLACE[ref]
    def T(px, py):
        dx, dy = G.xform(px, py, rot)
        return x0 + dx, y0 + dy
    for g in G.FP[ref]:
        if not (isinstance(g, list) and g[0] in ("fp_line", "fp_rect", "fp_circle", "fp_arc", "fp_poly")):
            continue
        if G.unq((G.one(g, "layer") or [0, ""])[1]) != layer:
            continue
        pt = lambda k: (float(G.one(g, k)[1]), float(G.one(g, k)[2]))
        if g[0] == "fp_line":
            yield "line", [T(*pt("start")), T(*pt("end"))]
        elif g[0] == "fp_rect":
            (ax, ay), (bx, by) = pt("start"), pt("end")
            yield "poly", [T(ax, ay), T(bx, ay), T(bx, by), T(ax, by)]
        elif g[0] == "fp_poly":
            yield "poly", [T(float(p[1]), float(p[2])) for p in G.kids(G.one(g, "pts"), "xy")]
        elif g[0] == "fp_arc":
            yield "line", [T(*p) for p in arc_points(pt("start"), pt("mid"), pt("end"))]
        else:
            c, e = pt("center"), pt("end")
            yield "circle", (T(*c), math.hypot(e[0] - c[0], e[1] - c[1]))


def draw():
    # board outline and cutouts (Edge.Cuts live in the J1 and U1 footprints)
    stroke((0, 0, 0), 0.25)
    for ref in ("J1", "U1"):
        for kind, data in graphics(ref, "Edge.Cuts"):
            if kind == "circle":
                circle(*data[0], data[1])
            else:
                polyline(data, close=(kind == "poly"))
    # shell lip line
    stroke((0.55, 0.55, 0.55), 0.15, dash=(3, 2))
    polyline([(-G.BOARD_X, G.LIP_Y), (G.BOARD_X, G.LIP_Y)])
    text("shell lip", -G.BOARD_X + 3.5, G.LIP_Y + 0.9, 1.2, rgb=(0.4, 0.4, 0.4))
    # pads
    pads = G.pad_positions()
    for ref, num, x, y, w, h, shape in pads:
        fill((0.62, 0.62, 0.62) if num else (1, 1, 1))
        if shape in ("circle",) or (shape == "oval" and abs(w - h) < 1e-6):
            circle(x, y, w / 2, "f")
            if not num:   # NPTH: outline only
                stroke((0, 0, 0), 0.1)
                circle(x, y, w / 2)
        else:
            px, py = P(x - w / 2, y + h / 2)
            ops.append(f"{px:.3f} {py:.3f} {w * PT:.3f} {h * PT:.3f} re f")
    # body outlines (F.Fab) and references
    boxes = {ref: G.placed_box(ref) for ref in G.COMPS}
    for ref in sorted(G.COMPS):
        if ref == "J1":
            continue
        dnp = G.COMPS[ref]["dnp"]
        stroke((0.5, 0.5, 0.5) if dnp else (0.75, 0.1, 0.1), 0.15, dash=(2, 1.5) if dnp else None)
        for kind, data in graphics(ref, "F.Fab"):
            if kind == "circle":
                circle(*data[0], data[1])
            else:
                polyline(data, close=(kind == "poly"))
        x1, y1, x2, y2 = boxes[ref]
        size = 2.2 if ref == "U1" else (1.1 if min(x2 - x1, y2 - y1) > 2.5 else 0.8)
        text(ref + (" (DNP)" if dnp else ""), (x1 + x2) / 2, (y1 + y2) / 2, size)
    # scale bars, header
    stroke((0, 0, 0), 0.3)
    bx, by = -25.0, 12.0
    polyline([(bx, by), (bx + 50, by)])
    for k in range(0, 51, 10):
        polyline([(bx + k, by - 1.2), (bx + k, by + 1.2)])
    text("50 mm", bx + 25, by + 3.0, 2.0)
    vx, vy = 35.0, 2.0
    polyline([(vx, vy), (vx, vy - 50)])
    for k in range(0, 51, 10):
        polyline([(vx - 1.2, vy - k), (vx + 1.2, vy - k)])
    text("50 mm", vx + 6, vy - 25, 2.0)
    text("mGB RP2350 cart - placement fit check, 1:1, top view", 0, G.TOP_Y - 14, 3.2)
    text("Print at 100% / Actual size (no fit-to-page). Both scale bars must measure 50.0 mm.", 0, G.TOP_Y - 9, 2.3)
    text("Grey = copper pads. Red = part body (fab outline). Dashed grey = DNP. Black = board edge and cutouts.",
         0, G.TOP_Y - 5, 2.0, rgb=(0.3, 0.3, 0.3))


def write_pdf(path):
    draw()
    content = "\n".join(ops).encode("latin-1")
    objs = [b"<< /Type /Catalog /Pages 2 0 R >>",
            b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {PAGE_W} {PAGE_H}] /Contents 4 0 R "
            f"/Resources << /Font << /F1 5 0 R >> >> >>".encode(),
            b"<< /Length " + str(len(content)).encode() + b" >>\nstream\n" + content + b"\nendstream",
            b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"]
    out = bytearray(b"%PDF-1.4\n")
    offs = []
    for i, o in enumerate(objs, 1):
        offs.append(len(out))
        out += f"{i} 0 obj\n".encode() + o + b"\nendobj\n"
    xref = len(out)
    out += f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode()
    out += b"".join(f"{o:010d} 00000 n \n".encode() for o in offs)
    out += f"trailer\n<< /Size {len(objs) + 1} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
    with open(path, "wb") as fh:
        fh.write(out)


if __name__ == "__main__":
    out = os.path.join(HERE, f"{G.PROJECT}_print_1to1.pdf")
    write_pdf(out)
    print("wrote", out)
