#!/usr/bin/env python3
"""Place the mGB cart footprints and write mgb.kicad_pcb (KiCad 8), plus a placement check and an SVG preview.

Inputs: mgb.net (from gen_kicad.py), mgb.pretty/ (project footprints), fp_cache/ (KiCad 8.0.9 library
footprints, copied so this script runs without KiCad installed).
Run gen_kicad.py first, then this. Edit PLACE below to move parts.

Coordinates in PLACE are in the cart frame: origin = the edge-connector footprint origin (finger row),
x to the right, y down (so everything on the cart has negative y). Rotation in degrees, KiCad convention
(positive = counter-clockwise on screen).
"""
import math
import os
import sys
import uuid

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from sexp import parse  # noqa: E402

PROJECT = "mgb"
OX, OY = 150.0, 130.0          # where the cart frame origin lands on the KiCad page
BOARD_THICKNESS = 0.8          # retail DMG cart PCB (SPEC HW-X1, still to be confirmed)
NS = uuid.UUID("0c7d1f5e-6a2b-4c55-9d1e-3f8a2b6c7d90")

# ---- cart geometry used by the checker (cart frame, mm) ----
BOARD_X = 25.5                 # half width above the shoulders
TOP_Y = -56.75                 # top edge
LIP_Y = -7.2                   # keep parts above the shell lip / insertion area
SHOULDER_Y = -5.35             # top of the connector tongue (where the board widens to full width)
NOTCH = (21.45, -54.95)        # upper-right shell-rib notch: x > 21.45 and y < -54.95 is cut away
SCREW = (0.0, -11.7, 3.65)     # shell screw-post hole
SCREW_KEEPOUT = 1.0            # extra clearance around the screw post
EDGE_CLEAR = 0.3               # courtyard to board edge

# ref: (x, y, rot). Groups follow the module sides: P1 (left) = A0-A14, P3 (bottom) = A15, D0-D7, control,
# P4 (right) = MIDI, VIN PWM, VCC sense, reset hold, P2 (top) = power.
PLACE = {
    # Module rotated 90 deg: P1 (A0-A14) faces the edge fingers in the same left-to-right order as the
    # address fingers, P3 (D0-D7, control) faces right above the data fingers, P4 (MIDI, VIN PWM, VCC sense,
    # reset hold) faces the top, P2 (VBUS, 3V3) faces left.
    "J1": (0, 0, 0),
    "U1": (-2.2, -35.5, 90),
    # address series arrays in a row between the module and the screw post, each under its own pads
    "RN1": (-11.1, -18.5, 90),          # A0-A3
    "RN2": (-6.0, -18.5, 90),           # A4-A7
    "RN3": (-0.9, -18.5, 90),           # A8-A11
    "RN4": (4.1, -18.5, 90),            # A12-A15
    # bottom-left: cart VCC entry, control-line array at fingers 2-5
    "C1": (-24.2, -9.4, 90),            # 10uF at VCC finger
    "RN5": (-19.5, -9.4, 90),           # CLK, /WR, /RD, /CS
    # left of the module: VBUS diode next to the module's VBUS pad, hold-up caps (DNP)
    "D1": (-18.5, -24.5, 270),
    "C2": (-19.9, -33.0, 0), "C10": (-19.9, -38.0, 0), "C11": (-19.9, -43.0, 0),
    # bottom-right: data level shifter under the data fingers, reset parts by finger 30
    "U2": (13.5, -12.5, 270),
    "R6": (8.3, -13.0, 90),             # OE pull-down
    "C4": (18.0, -14.8, 90),            # VCCA
    "C5": (18.0, -10.2, 90),            # VCCB
    "RN6": (22.3, -9.4, 90),            # /RST series (element 1)
    "Q1": (22.2, -14.2, 0),
    "R27": (22.2, -18.0, 0),
    "JP1": (23.8, -21.0, 90),
    # right column, top: VIN audio chain with the trimmer at the very top (adjustable through the cut-off
    # shell top); one line (R17 -> JP1) then runs down the right edge to finger 31
    "R14": (14.5, -42.0, 90), "C7": (16.5, -42.0, 90), "R15": (18.5, -42.0, 90), "C8": (20.5, -42.0, 90),
    "C9": (23.4, -41.5, 90),
    "R16": (23.4, -45.5, 0),
    "RV1": (23.3, -50.0, 90),           # Bourns TC33X-2, wiper/adjust screw toward the top edge
    "R17": (23.4, -37.5, 90),
    # top band: MIDI in (jack top right, clear of the shell-rib notch), VCC sense divider
    "J2": (16.0, TOP_Y, 270),
    "U3": (3.0, -52.5, 180),
    "C6": (1.0, -49.6, 0),
    "R9": (9.0, -54.6, 90),
    "D2": (9.0, -51.0, 90),
    "R7": (-14.6, -51.5, 90), "R8": (-12.8, -51.5, 90), "C3": (-11.0, -51.5, 90),
}
EDGE_EXEMPT = {"J1", "J2"}  # J1 is the edge itself; the jack overhangs the top edge on purpose


# --------------------------------------------------------------------------------------
def kids(n, h):
    return [c for c in n if isinstance(c, list) and c and c[0] == h]


def one(n, h):
    k = kids(n, h)
    return k[0] if k else None


def unq(s):
    return s[1:-1] if isinstance(s, str) and s.startswith('"') else s


def q(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


def fnum(v):
    v = round(v, 4)
    return str(int(v)) if v == int(v) else f"{v:.4f}".rstrip("0").rstrip(".")


def ser(n, ind=1):
    if not isinstance(n, list):
        return n
    simple = all(not isinstance(c, list) for c in n)
    if simple or n[0] in ("at", "size", "xy", "start", "end", "mid", "center", "layers", "net", "font",
                          "stroke", "effects", "offset", "scale", "rotate", "drill", "pts"):
        return "(" + " ".join(ser(c, ind) for c in n) + ")"
    pad = "\n" + "  " * ind
    return "(" + " ".join(ser(c, ind + 1) for c in n if not isinstance(c, list)) + \
        "".join(pad + ser(c, ind + 1) for c in n if isinstance(c, list)) + ")"


def uid(tag):
    return str(uuid.uuid5(NS, tag))


def xform(x, y, rot):
    """Footprint-local point -> cart frame offset (KiCad: positive rotation is CCW on screen, y down)."""
    a = math.radians(rot)
    return x * math.cos(a) + y * math.sin(a), -x * math.sin(a) + y * math.cos(a)


# ---- netlist ----
net_tree = parse(open(os.path.join(HERE, f"{PROJECT}.net")).read())[0]
COMPS = {}
for c in kids(one(net_tree, "components"), "comp"):
    ref = unq(one(c, "ref")[1])
    COMPS[ref] = dict(value=unq(one(c, "value")[1]), fp=unq(one(c, "footprint")[1]),
                      tstamp=unq(one(c, "tstamps")[1]).split()[0],
                      dnp=any(unq(one(p, "name")[1]) == "dnp" for p in kids(c, "property")))
NETS = []
PADNET = {}
for n in kids(one(net_tree, "nets"), "net"):
    name = unq(one(n, "name")[1])
    NETS.append(name)
    for nd in kids(n, "node"):
        PADNET[(unq(nd[1][1]), unq(nd[2][1]))] = name
NETCODE = {n: i + 1 for i, n in enumerate(NETS)}

missing = set(COMPS) - set(PLACE)
extra = set(PLACE) - set(COMPS)
if missing or extra:
    raise SystemExit(f"placement table mismatch: missing {sorted(missing)}, unknown {sorted(extra)}")


def load_fp(fpid):
    lib, name = fpid.split(":")
    path = os.path.join(HERE, f"{PROJECT}.pretty" if lib == PROJECT else os.path.join("fp_cache", f"{lib}.pretty"),
                        f"{name}.kicad_mod")
    return parse(open(path).read())[0]


def courtyard(fp):
    xs, ys = [], []
    for g in fp:
        if not (isinstance(g, list) and g[0] in ("fp_line", "fp_rect", "fp_circle", "fp_arc", "fp_poly")):
            continue
        if unq((one(g, "layer") or [0, ""])[1]) != "F.CrtYd":
            continue
        if g[0] == "fp_circle":
            c, e = one(g, "center"), one(g, "end")
            r = math.hypot(float(e[1]) - float(c[1]), float(e[2]) - float(c[2]))
            xs += [float(c[1]) - r, float(c[1]) + r]
            ys += [float(c[2]) - r, float(c[2]) + r]
            continue
        for k in ("start", "end", "mid"):
            p = one(g, k)
            if p:
                xs.append(float(p[1]))
                ys.append(float(p[2]))
        if g[0] == "fp_poly":
            for xy in kids(one(g, "pts"), "xy"):
                xs.append(float(xy[1]))
                ys.append(float(xy[2]))
    return min(xs), min(ys), max(xs), max(ys)


def placed_box(ref):
    """Courtyard bounding box in the cart frame (rotations are multiples of 90)."""
    x, y, r = PLACE[ref]
    x1, y1, x2, y2 = courtyard(FP[ref])
    pts = [xform(px, py, r) for px, py in ((x1, y1), (x2, y1), (x2, y2), (x1, y2))]
    return (x + min(p[0] for p in pts), y + min(p[1] for p in pts),
            x + max(p[0] for p in pts), y + max(p[1] for p in pts))


FP = {ref: load_fp(c["fp"]) for ref, c in COMPS.items()}


# --------------------------------------------------------------------------------------
def board_footprint(ref):
    c = COMPS[ref]
    src = FP[ref]
    x, y, rot = PLACE[ref]
    out = ["footprint", q(c["fp"]), ["layer", '"F.Cu"'], ["uuid", q(uid("fp-" + ref))],
           ["at", fnum(OX + x), fnum(OY + y)] + ([fnum(rot)] if rot else [])]
    have_fp_prop = False
    for g in src[2:]:
        if not isinstance(g, list) or g[0] in ("version", "generator", "generator_version", "layer"):
            continue
        g = [list(e) if isinstance(e, list) else e for e in g]
        head = g[0]
        if head == "fp_text" and g[1] in ("reference", "value"):
            # KiCad 7 style text -> KiCad 8 property
            g = ["property", '"Reference"' if g[1] == "reference" else '"Value"',
                 q(ref if g[1] == "reference" else c["value"])] + g[3:]
            head = "property"
        if head == "property":
            name = unq(g[1])
            if name == "Reference":
                g[2] = q(ref)
            elif name == "Value":
                g[2] = q(c["value"])
            elif name == "Footprint":
                have_fp_prop = True
                g[2] = q(c["fp"])
        if head in ("property", "fp_text", "pad"):
            at = one(g, "at")
            if at is not None and rot:
                ang = (float(at[3]) if len(at) > 3 else 0.0) + rot
                ang = ang % 360
                at[3:] = [fnum(ang)] if ang else []
        if head == "pad":
            num = unq(g[1])
            net = PADNET.get((ref, num))
            g = [e for e in g if not (isinstance(e, list) and e[0] in ("net", "uuid"))]
            if net is not None:
                g.append(["net", str(NETCODE[net]), q(net)])
            g.append(["uuid", q(uid(f"pad-{ref}-{num}-{len(out)}"))])
        if head in ("fp_line", "fp_arc", "fp_circle", "fp_rect", "fp_poly", "fp_text", "property"):
            g = [e for e in g if not (isinstance(e, list) and e[0] == "uuid")]
            g.append(["uuid", q(uid(f"g-{ref}-{len(out)}"))])
        if head == "attr" and c["dnp"]:
            g = g + ["dnp"]
        out.append(g)
    if not have_fp_prop:
        out.append(["property", '"Footprint"', q(c["fp"]), ["at", "0", "0", fnum(rot) if rot else "0"],
                    ["layer", '"F.Fab"'], ["hide", "yes"], ["uuid", q(uid("fpp-" + ref))],
                    ["effects", ["font", ["size", "1.27", "1.27"]]]])
    if c["dnp"] and not one(out, "attr"):
        out.append(["attr", "smd", "dnp"])
    out += [["path", q("/" + c["tstamp"])], ["sheetname", '"Root"'], ["sheetfile", q(f"{PROJECT}.kicad_sch")]]
    return out


LAYERS = """  (layers
    (0 "F.Cu" signal) (31 "B.Cu" signal)
    (32 "B.Adhes" user "B.Adhesive") (33 "F.Adhes" user "F.Adhesive")
    (34 "B.Paste" user) (35 "F.Paste" user)
    (36 "B.SilkS" user "B.Silkscreen") (37 "F.SilkS" user "F.Silkscreen")
    (38 "B.Mask" user) (39 "F.Mask" user)
    (40 "Dwgs.User" user "User.Drawings") (41 "Cmts.User" user "User.Comments")
    (42 "Eco1.User" user "User.Eco1") (43 "Eco2.User" user "User.Eco2")
    (44 "Edge.Cuts" user) (45 "Margin" user)
    (46 "B.CrtYd" user "B.Courtyard") (47 "F.CrtYd" user "F.Courtyard")
    (48 "B.Fab" user) (49 "F.Fab" user))"""


def write_pcb():
    o = ['(kicad_pcb (version 20240108) (generator "pcbnew") (generator_version "8.0")',
         f"  (general (thickness {BOARD_THICKNESS}) (legacy_teardrops no))",
         '  (paper "A4")',
         '  (title_block (title "mGB RP2350 cart") (rev "A") (comment 1 "Placed by gen_pcb.py; routing: see ROUTING.md"))',
         LAYERS,
         "  (setup (pad_to_mask_clearance 0) (allow_soldermask_bridges_in_footprints no))",
         '  (net 0 "")']
    o += [f"  (net {NETCODE[n]} {q(n)})" for n in NETS]
    for ref in sorted(COMPS):
        o.append("  " + ser(board_footprint(ref), 2))
    o += zones()
    o.append(")")
    with open(os.path.join(HERE, f"{PROJECT}.kicad_pcb"), "w") as fh:
        fh.write("\n".join(o) + "\n")


def zones():
    """GND pours on both layers (above the shell lip) and keep-out rule areas. Cart-frame coordinates."""
    def pts(poly):
        return " ".join(f"(xy {fnum(OX + x)} {fnum(OY + y)})" for x, y in poly)
    gnd = NETCODE["GND"]
    out = []
    pour = [(-BOARD_X, TOP_Y), (BOARD_X, TOP_Y), (BOARD_X, SHOULDER_Y), (-BOARD_X, SHOULDER_Y)]
    for layer in ("F.Cu", "B.Cu"):
        out.append(f'  (zone (net {gnd}) (net_name "GND") (layer "{layer}") (uuid {q(uid("pour-" + layer))}) '
                   f'(name "GND pour {layer}") (hatch edge 0.5) (connect_pads (clearance 0.25)) (min_thickness 0.25) '
                   f'(filled_areas_thickness no) (fill (thermal_gap 0.4) (thermal_bridge_width 0.4)) '
                   f'(polygon (pts {pts(pour)})))')

    def keepout(name, poly, tracks, vias, pour_ok=False, parts_ok=False):
        parts = "allowed" if parts_ok else "not_allowed"
        return (f'  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (uuid {q(uid("ko-" + name))}) '
                f'(name {q(name)}) (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25) '
                f'(filled_areas_thickness no) (keepout (tracks {tracks}) (vias {vias}) (pads {parts}) '
                f'(copperpour {"allowed" if pour_ok else "not_allowed"}) (footprints {parts})) '
                f'(fill (thermal_gap 0.5) (thermal_bridge_width 0.5)) (polygon (pts {pts(poly)})))')
    sx, sy, sr = SCREW
    r = sr + SCREW_KEEPOUT
    circ = [(sx + r * math.cos(2 * math.pi * k / 32), sy + r * math.sin(2 * math.pi * k / 32)) for k in range(32)]
    out.append(keepout("Screw post keep-out", circ, "not_allowed", "not_allowed"))
    # edge fingers / insertion area: tracks may reach the fingers, but no vias or pour. Pads and footprints
    # must be allowed or KiCad flags J1's own fingers; the placement check keeps other parts above LIP_Y.
    fingers = [(-BOARD_X, SHOULDER_Y), (BOARD_X, SHOULDER_Y), (BOARD_X, 4.0), (-BOARD_X, 4.0)]
    out.append(keepout("Edge fingers: no vias or parts", fingers, "allowed", "not_allowed", parts_ok=True))
    return out


# --------------------------------------------------------------------------------------
def check():
    problems = []
    boxes = {ref: placed_box(ref) for ref in COMPS}
    refs = sorted(r for r in boxes if r != "J1")
    for i, a in enumerate(refs):
        ax1, ay1, ax2, ay2 = boxes[a]
        for b in refs[i + 1:]:
            bx1, by1, bx2, by2 = boxes[b]
            ox, oy = min(ax2, bx2) - max(ax1, bx1), min(ay2, by2) - max(ay1, by1)
            if ox > 1e-6 and oy > 1e-6:
                problems.append(f"courtyard overlap {a} / {b} ({ox:.2f} x {oy:.2f} mm)")
        if ax2 > NOTCH[0] - EDGE_CLEAR and ay1 < NOTCH[1] + EDGE_CLEAR:
            problems.append(f"{a} in the upper-right notch")
        if a in EDGE_EXEMPT:
            continue
        if ax1 < -BOARD_X + EDGE_CLEAR or ax2 > BOARD_X - EDGE_CLEAR:
            problems.append(f"{a} too close to a side edge")
        if ay1 < TOP_Y + EDGE_CLEAR:
            problems.append(f"{a} too close to the top edge")
        if ay2 > LIP_Y:
            problems.append(f"{a} below the shell lip line (y {ay2:.2f} > {LIP_Y})")
        sx, sy, sr = SCREW
        nx, ny = min(max(sx, ax1), ax2), min(max(sy, ay1), ay2)
        d = math.hypot(nx - sx, ny - sy)
        if d < sr + SCREW_KEEPOUT:
            problems.append(f"{a} within {SCREW_KEEPOUT} mm of the screw post (gap {d - sr:.2f} mm)")
    return boxes, problems


def pad_positions():
    """(ref, pad, x, y, w, h, shape) in the cart frame, sizes axis-aligned after rotation."""
    out = []
    for ref in COMPS:
        x, y, r = PLACE[ref]
        for p in kids(FP[ref], "pad"):
            at, sz = one(p, "at"), one(p, "size")
            px, py = xform(float(at[1]), float(at[2]), r)
            w, h = float(sz[1]), float(sz[2])
            if (r + (float(at[3]) if len(at) > 3 else 0)) % 180 == 90:
                w, h = h, w
            out.append((ref, unq(p[1]), x + px, y + py, w, h, p[3]))
    return out


def ratsnest():
    """Per-net minimum spanning tree over pad centres (GND skipped: it will be a pour)."""
    bynet = {}
    for ref, num, x, y, *_ in pad_positions():
        n = PADNET.get((ref, num))
        if n and n != "GND" and not n.startswith("unconnected"):
            bynet.setdefault(n, []).append((x, y))
    edges = []
    for n, pts in bynet.items():
        pts = list(dict.fromkeys(pts))
        tree, left = [pts[0]], pts[1:]
        while left:
            a, b = min(((a, b) for a in tree for b in left), key=lambda ab: math.dist(*ab))
            edges.append((n, a, b))
            tree.append(b)
            left.remove(b)
    return edges


def crossings(edges):
    def ccw(a, b, c):
        return (c[1] - a[1]) * (b[0] - a[0]) - (b[1] - a[1]) * (c[0] - a[0])
    def cross(p1, p2, p3, p4):
        if len({p1, p2, p3, p4}) < 4:
            return False
        d1, d2, d3, d4 = ccw(p3, p4, p1), ccw(p3, p4, p2), ccw(p1, p2, p3), ccw(p1, p2, p4)
        return d1 * d2 < 0 and d3 * d4 < 0
    n = 0
    for i, (na, a1, a2) in enumerate(edges):
        for nb, b1, b2 in edges[i + 1:]:
            if na != nb and cross(a1, a2, b1, b2):
                n += 1
    return n


def write_svg(boxes, path):
    pads = pad_positions()
    s = 8
    X0, Y0, W, H = -29, -62, 58, 74
    e = []

    def line(x1, y1, x2, y2, col, w=0.15, dash=""):
        e.append(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{col}" stroke-width="{w}"{dash}/>')

    # board outline from the J1 and U1 Edge.Cuts graphics
    for ref in ("J1", "U1"):
        bx, by, br = PLACE[ref]
        for g in FP[ref]:
            if isinstance(g, list) and g[0] in ("fp_line", "fp_arc", "fp_circle") and \
                    unq((one(g, "layer") or [0, ""])[1]) == "Edge.Cuts":
                if g[0] == "fp_circle":
                    c, en = one(g, "center"), one(g, "end")
                    r = math.hypot(float(en[1]) - float(c[1]), float(en[2]) - float(c[2]))
                    e.append(f'<circle cx="{bx + float(c[1])}" cy="{by + float(c[2])}" r="{r}" fill="none" '
                             f'stroke="#d4a017" stroke-width="0.2"/>')
                elif g[0] == "fp_line":
                    a, b = one(g, "start"), one(g, "end")
                    line(bx + float(a[1]), by + float(a[2]), bx + float(b[1]), by + float(b[2]), "#d4a017", 0.2)
                else:
                    a, m, b = one(g, "start"), one(g, "mid"), one(g, "end")
                    e.append(f'<polyline points="{bx + float(a[1])},{by + float(a[2])} {bx + float(m[1])},'
                             f'{by + float(m[2])} {bx + float(b[1])},{by + float(b[2])}" fill="none" '
                             f'stroke="#d4a017" stroke-width="0.2"/>')
    line(-BOARD_X, LIP_Y, BOARD_X, LIP_Y, "#999", 0.1, ' stroke-dasharray="0.6 0.4"')
    e.append(f'<circle cx="{SCREW[0]}" cy="{SCREW[1]}" r="{SCREW[2] + SCREW_KEEPOUT}" fill="none" stroke="#999" '
             f'stroke-width="0.1" stroke-dasharray="0.6 0.4"/>')
    # ratsnest: chain each net's pads in nearest-neighbour order (skip GND, drawn as a pour later)
    bynet = {}
    for ref, num, x, y, *_ in pads:
        n = PADNET.get((ref, num))
        if n and n != "GND" and not n.startswith("unconnected"):
            bynet.setdefault(n, []).append((x, y))
    for n, pts in bynet.items():
        left = pts[1:]
        tree = [pts[0]]
        while left:
            best = min(((a, b) for a in tree for b in left), key=lambda ab: math.dist(*ab))
            line(*best[0], *best[1], "#2a7fff" if n.startswith(("/A", "/GB_A", "/D", "/GB_D")) else "#36a64f", 0.08)
            tree.append(best[1])
            left.remove(best[1])
    for ref, (x1, y1, x2, y2) in boxes.items():
        if ref == "J1":
            continue
        dnp = COMPS[ref]["dnp"]
        e.append(f'<rect x="{x1}" y="{y1}" width="{x2 - x1}" height="{y2 - y1}" fill="{"#eee" if dnp else "#fff8dc"}" '
                 f'fill-opacity="0.5" stroke="{"#aaa" if dnp else "#c0392b"}" stroke-width="0.08"/>')
    for ref, num, x, y, w, h, shape in pads:
        col = "#b87333" if PADNET.get((ref, num), "").startswith("unconnected") is False else "#ccc"
        if num == "":
            col = "#555"
        if shape in ("circle",) or (shape == "oval" and abs(w - h) < 1e-6):
            e.append(f'<circle cx="{x}" cy="{y}" r="{w / 2}" fill="{col}" fill-opacity="0.8"/>')
        else:
            e.append(f'<rect x="{x - w / 2}" y="{y - h / 2}" width="{w}" height="{h}" rx="{min(w, h) * 0.25}" '
                     f'fill="{col}" fill-opacity="0.8"/>')
    for ref, (x1, y1, x2, y2) in boxes.items():
        if ref == "J1":
            continue
        fs = 1.1 if ref == "U1" else 0.7
        cx, cy = (x1 + x2) / 2, (y1 + y2) / 2
        e.append(f'<text x="{cx}" y="{cy}" font-size="{fs}" text-anchor="middle" '
                 f'font-family="Helvetica" font-weight="bold" fill="#222">{ref}</text>')
        val = COMPS[ref]["value"] + (" (DNP)" if COMPS[ref]["dnp"] else "")
        e.append(f'<text x="{cx}" y="{cy + fs * 0.8}" font-size="{fs * 0.6}" text-anchor="middle" '
                 f'font-family="Helvetica" fill="#555">{val}</text>')
    legend = [("#c0392b", "fitted part (courtyard)"), ("#aaa", "not fitted (DNP)"), ("#2a7fff", "address/data connection"),
              ("#36a64f", "other connection (GND not drawn)"), ("#d4a017", "board edge / cutouts"),
              ("#999", "shell lip line and screw-post keep-out (dashed)")]
    for k, (col, txt) in enumerate(legend):
        lx, ly = -27 + (k % 3) * 19, 6.5 + (k // 3) * 1.6
        e.append(f'<rect x="{lx}" y="{ly - 0.8}" width="1.2" height="1" fill="{col}"/>')
        e.append(f'<text x="{lx + 1.6}" y="{ly}" font-size="0.9" font-family="Helvetica" fill="#333">{txt}</text>')
    e.append(f'<text x="{X0 + 1}" y="{Y0 + 2}" font-size="1.4" font-family="Helvetica" font-weight="bold" '
             f'fill="#222">mGB RP2350 cart: component placement (top view, mm grid origin at the finger row)</text>')
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W * s * 2}" height="{H * s * 2}" '
           f'viewBox="{X0} {Y0} {W} {H}"><rect x="{X0}" y="{Y0}" width="{W}" height="{H}" fill="white"/>'
           + "".join(e) + "</svg>")
    with open(path, "w") as fh:
        fh.write(svg)


if __name__ == "__main__":
    boxes, problems = check()
    pcb = os.path.join(HERE, f"{PROJECT}.kicad_pcb")
    if os.path.exists(pcb) and "--force" not in sys.argv:
        txt = open(pcb).read()
        if "(segment" in txt or "\n  (via" in txt or "(via (at" in txt:
            raise SystemExit(f"{pcb} has routed tracks; refusing to overwrite them. Move parts in KiCad instead, "
                             "or rerun with --force to discard the routing.")
    write_pcb()
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    write_svg(boxes, args[0] if args else os.path.join(HERE, f"{PROJECT}_placement.svg"))
    edges = ratsnest()
    print(f"wrote {PROJECT}.kicad_pcb: {len(COMPS)} footprints, {len(NETS)} nets; "
          f"ratsnest {sum(math.dist(a, b) for _, a, b in edges):.0f} mm, {crossings(edges)} crossings")
    for p in problems:
        print("  PROBLEM:", p)
    print("placement check:", "OK" if not problems else f"{len(problems)} problem(s)")
