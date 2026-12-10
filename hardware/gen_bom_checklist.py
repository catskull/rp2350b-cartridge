#!/usr/bin/env python3
"""Write mgb_bom_checklist.html: a hand-assembly checklist built from mgb_bom.csv and the part positions in
mgb.kicad_pcb. Open the HTML in a browser; ticks are kept per board in the browser's localStorage.

Rerun after changing the BOM or moving parts.
"""
import csv
import html
import json
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from sexp import parse  # noqa: E402

PROJECT = "mgb"
BOARDS = 3


def kids(n, h):
    return [c for c in n if isinstance(c, list) and c and c[0] == h]


def one(n, h):
    k = kids(n, h)
    return k[0] if k else None


def unq(s):
    return s[1:-1] if s.startswith('"') else s


def pt(n, h):
    c = one(n, h)
    return float(c[1]), float(c[2])


def xf(at, p):
    x, y, r = at
    a = math.radians(r)
    return (x + p[0] * math.cos(a) + p[1] * math.sin(a), y - p[0] * math.sin(a) + p[1] * math.cos(a))


def arc_pts(s, m, e, steps=16):
    """Sample a 3-point arc."""
    ax, ay = s
    bx, by = m
    cx, cy = e
    d = 2 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by))
    if abs(d) < 1e-9:
        return [s, e]
    ux = ((ax * ax + ay * ay) * (by - cy) + (bx * bx + by * by) * (cy - ay) + (cx * cx + cy * cy) * (ay - by)) / d
    uy = ((ax * ax + ay * ay) * (cx - bx) + (bx * bx + by * by) * (ax - cx) + (cx * cx + cy * cy) * (bx - ax)) / d
    rad = math.dist((ux, uy), s)
    a0, am, a1 = (math.atan2(p[1] - uy, p[0] - ux) for p in (s, m, e))

    def norm(a):
        return a % (2 * math.pi)
    sweep = norm(a1 - a0)
    if norm(am - a0) > sweep:          # mid not on the CCW path: go the other way
        sweep -= 2 * math.pi
    return [(ux + rad * math.cos(a0 + sweep * i / steps), uy + rad * math.sin(a0 + sweep * i / steps))
            for i in range(steps + 1)]


def shapes(n, at, layer, prefix):
    """Polylines (lists of world points) for the graphic items of one layer."""
    out = []
    for g in n:
        if not (isinstance(g, list) and g and g[0].startswith(prefix)):
            continue
        lay = one(g, "layer")
        if not lay or unq(lay[1]) != layer:
            continue
        kind = g[0][len(prefix):]
        if kind == "line":
            pts = [pt(g, "start"), pt(g, "end")]
        elif kind == "arc":
            pts = arc_pts(pt(g, "start"), pt(g, "mid"), pt(g, "end"))
        elif kind == "rect":
            (x1, y1), (x2, y2) = pt(g, "start"), pt(g, "end")
            pts = [(x1, y1), (x2, y1), (x2, y2), (x1, y2), (x1, y1)]
        elif kind == "circle":
            c, e = pt(g, "center"), pt(g, "end")
            r = math.dist(c, e)
            pts = [(c[0] + r * math.cos(t * math.pi / 12), c[1] + r * math.sin(t * math.pi / 12)) for t in range(25)]
        elif kind == "poly":
            pts = [(float(p[1]), float(p[2])) for p in kids(one(g, "pts"), "xy")]
            pts.append(pts[0])
        else:
            continue
        out.append([xf(at, p) for p in pts])
    return out


def load_pcb():
    t = parse(open(os.path.join(HERE, f"{PROJECT}.kicad_pcb")).read())[0]
    parts, edges = {}, shapes(t, (0, 0, 0), "Edge.Cuts", "gr_")
    for fp in kids(t, "footprint"):
        a = one(fp, "at")
        at = (float(a[1]), float(a[2]), float(a[3]) if len(a) > 3 else 0.0)
        ref = next(unq(p[2]) for p in kids(fp, "property") if unq(p[1]) == "Reference")
        edges += shapes(fp, at, "Edge.Cuts", "fp_")
        pads = []
        for p in kids(fp, "pad"):
            pa = one(p, "at")
            cx, cy = xf(at, (float(pa[1]), float(pa[2])))
            rot = float(pa[3]) if len(pa) > 3 else 0.0
            sz = one(p, "size")
            pads.append({"n": unq(p[1]), "x": round(cx, 3), "y": round(cy, 3), "w": float(sz[1]), "h": float(sz[2]),
                         "r": rot, "shape": p[3], "th": p[2] == "thru_hole"})
        crt = [q for s in shapes(fp, at, "F.CrtYd", "fp_") for q in s]
        if not crt:
            crt = [(p["x"] + dx * p["w"] / 2, p["y"] + dy * p["h"] / 2) for p in pads for dx in (-1, 1) for dy in (-1, 1)]
        xs, ys = [q[0] for q in crt], [q[1] for q in crt]
        parts[ref] = {"box": [min(xs), min(ys), max(xs), max(ys)], "pads": pads,
                      "silk": shapes(fp, at, "F.SilkS", "fp_")}
    return parts, edges


def svg_board(parts, edges, refs_in_bom):
    xs = [p[0] for e in edges for p in e]
    ys = [p[1] for e in edges for p in e]
    m = 1.5
    x0, y0, x1, y1 = min(xs) - m, min(ys) - m, max(xs) + m, max(ys) + m
    f = lambda v: f"{v:.3f}".rstrip("0").rstrip(".")  # noqa: E731
    poly = lambda pts: " ".join(f"{f(x)},{f(y)}" for x, y in pts)  # noqa: E731
    e = [f'<svg id="board" xmlns="http://www.w3.org/2000/svg" viewBox="{f(x0)} {f(y0)} {f(x1 - x0)} {f(y1 - y0)}">']
    e.append('<g class="edge">' + "".join(f'<polyline points="{poly(s)}"/>' for s in edges) + "</g>")
    for ref, p in parts.items():
        if ref == "J1":
            cls = "part fixed"
        elif ref in refs_in_bom:
            cls = "part"
        else:
            cls = "part other"
        bx0, by0, bx1, by1 = p["box"]
        g = [f'<g class="{cls}" data-ref="{html.escape(ref)}">',
             f'<rect class="crt" x="{f(bx0)}" y="{f(by0)}" width="{f(bx1 - bx0)}" height="{f(by1 - by0)}" rx="0.3"/>']
        g += [f'<polyline class="silk" points="{poly(s)}"/>' for s in p["silk"]]
        for d in p["pads"]:
            pin1 = ' pin1' if d["n"] == "1" and ref != "J1" else ""
            if d["shape"] == "circle":
                g.append(f'<circle class="pad{pin1}" cx="{f(d["x"])}" cy="{f(d["y"])}" r="{f(d["w"] / 2)}"/>')
            else:
                rx = min(d["w"], d["h"]) * (0.5 if d["shape"] == "oval" else 0.2 if d["shape"] == "roundrect" else 0)
                g.append(f'<rect class="pad{pin1}" x="{f(d["x"] - d["w"] / 2)}" y="{f(d["y"] - d["h"] / 2)}" '
                         f'width="{f(d["w"])}" height="{f(d["h"])}" rx="{f(rx)}" '
                         f'transform="rotate({f(-d["r"])} {f(d["x"])} {f(d["y"])})"/>')
        if ref != "J1":
            fs = 1.6 if ref == "U1" else 0.75
            g.append(f'<text x="{f((bx0 + bx1) / 2)}" y="{f((by0 + by1) / 2 + fs * 0.35)}" '
                     f'font-size="{fs}">{html.escape(ref)}</text>')
        g.append("</g>")
        e.append("".join(g))
    e.append("</svg>")
    return "".join(e)


def load_bom():
    rows = []
    with open(os.path.join(HERE, f"{PROJECT}_bom.csv"), newline="") as fh:
        for r in csv.DictReader(fh):
            if r["From Arduinoboy"].strip():
                src = "From Arduinoboy"
            elif "lifted" in r["Note"].lower():
                src = "Salvaged"
            elif "waveshare" in r["Note"].lower():
                src = "Waveshare"
            elif r["Digi-Key PN"].strip():
                src = "Digi-Key"
            else:
                src = ""
            rows.append({"refs": r["Designators"].split(), "value": r["Value"], "fp": r["Footprint"],
                         "dnp": r["Fitted"].strip().lower() != "yes", "mfr": r["Manufacturer"], "mpn": r["MPN"],
                         "dk": r["Digi-Key PN"], "note": r["Note"], "src": src})
    return rows


PAGE = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>mGB board population</title>
<style>
:root {
  --bg: #f6f5f2; --panel: #fff; --ink: #1d1d1b; --muted: #6b6a66; --line: #e2e0da;
  --pcb: #1f4d3a; --pad: #c9a227; --silk: #e8e6df; --edge: #d9b44a;
  --hi: #ff8a1f; --done: #2f9e5b; --done-soft: #e3f3e9; --hi-soft: #fff1e3;
}
@media (prefers-color-scheme: dark) {
  :root { --bg: #161615; --panel: #201f1d; --ink: #ecebe6; --muted: #9a988f; --line: #33322e;
          --done-soft: #1c3226; --hi-soft: #3a2a18; }
}
* { box-sizing: border-box; }
body { margin: 0; font: 15px/1.4 -apple-system, BlinkMacSystemFont, "Segoe UI", Helvetica, Arial, sans-serif;
       background: var(--bg); color: var(--ink); }
header { position: sticky; top: 0; z-index: 5; background: var(--bg); border-bottom: 1px solid var(--line);
         padding: 12px 20px; display: flex; flex-wrap: wrap; gap: 12px 20px; align-items: center; }
h1 { font-size: 17px; margin: 0; font-weight: 650; }
h1 small { color: var(--muted); font-weight: 400; margin-left: 6px; }
.tabs { display: flex; gap: 4px; }
.tabs button, .tools button, .tools label { font: inherit; font-size: 14px; border: 1px solid var(--line);
  background: var(--panel); color: var(--ink); border-radius: 8px; padding: 5px 12px; cursor: pointer; }
.tabs button[aria-pressed="true"] { background: var(--ink); color: var(--bg); border-color: var(--ink); }
.tabs button .pct { opacity: .65; margin-left: 4px; font-variant-numeric: tabular-nums; }
.progress { flex: 1 1 200px; display: flex; align-items: center; gap: 10px; min-width: 200px; }
.bar { flex: 1; height: 8px; background: var(--line); border-radius: 4px; overflow: hidden; }
.bar > div { height: 100%; background: var(--done); width: 0; transition: width .2s; }
.count { font-variant-numeric: tabular-nums; color: var(--muted); font-size: 14px; white-space: nowrap; }
.tools { display: flex; gap: 6px; align-items: center; }
.tools label { display: inline-flex; gap: 6px; align-items: center; }
main { display: grid; grid-template-columns: minmax(300px, 46%) 1fr; gap: 20px; padding: 16px 20px 60px; }
@media (max-width: 860px) { main { grid-template-columns: 1fr; } .mapwrap { position: static !important; } }
.mapwrap { position: sticky; top: 76px; align-self: start; }
#board { width: 100%; max-height: calc(100vh - 110px); display: block; background: #12261d; border-radius: 10px; }
#board .edge polyline { fill: none; stroke: var(--edge); stroke-width: .2; }
#board .crt { fill: transparent; stroke: none; }
#board .silk { fill: none; stroke: var(--silk); stroke-width: .1; opacity: .5; }
#board .pad { fill: var(--pad); opacity: .75; }
#board .pad.pin1 { fill: #e0e0e0; }
#board text { fill: #fff; opacity: .55; font-family: Helvetica, Arial, sans-serif; font-weight: 600;
              text-anchor: middle; pointer-events: none; }
#board .part { cursor: pointer; }
#board .part.fixed, #board .part.other { cursor: default; opacity: .45; }
#board .part.dnp { opacity: .25; }
#board .part.placed .crt { fill: var(--done); fill-opacity: .55; }
#board .part.placed .pad { fill: #8fd6a8; }
#board .part.placed text { opacity: 1; }
#board .part.hi .crt { fill: var(--hi); fill-opacity: .65; stroke: #fff; stroke-width: .15; }
#board .part.hi .pad { opacity: 1; }
#board .part.hi text { opacity: 1; }
#board .part.hi .pad.pin1 { fill: #fff; }
.legend { display: flex; flex-wrap: wrap; gap: 4px 14px; font-size: 12.5px; color: var(--muted); margin-top: 8px; }
.legend i { display: inline-block; width: 10px; height: 10px; border-radius: 2px; margin-right: 5px; vertical-align: -1px; }
.group-h { font-size: 12px; text-transform: uppercase; letter-spacing: .06em; color: var(--muted);
           margin: 18px 0 6px; font-weight: 600; }
.group-h:first-child { margin-top: 0; }
.line { background: var(--panel); border: 1px solid var(--line); border-radius: 10px; padding: 10px 12px;
        margin-bottom: 8px; display: grid; grid-template-columns: 28px 1fr; gap: 4px 10px; cursor: pointer;
        transition: background .15s, border-color .15s; }
.line.sel { border-color: var(--hi); background: var(--hi-soft); }
.line.done { background: var(--done-soft); }
.line.done .val { text-decoration: line-through; text-decoration-color: var(--done); }
.line.dnp { opacity: .55; cursor: default; }
.hide-done .line.done:not(.sel) { display: none; }
.big { width: 24px; height: 24px; border-radius: 6px; border: 2px solid var(--muted); background: transparent;
       display: grid; place-items: center; cursor: pointer; padding: 0; color: #fff; margin-top: 1px; }
.big.on { background: var(--done); border-color: var(--done); }
.big.part { background: linear-gradient(90deg, var(--done) var(--p), transparent var(--p)); border-color: var(--done); }
.top { display: flex; flex-wrap: wrap; align-items: baseline; gap: 4px 10px; }
.val { font-weight: 650; font-size: 16px; }
.fp { color: var(--muted); font-size: 13px; }
.src { font-size: 11.5px; padding: 1px 7px; border-radius: 10px; border: 1px solid var(--line); color: var(--muted); }
.qty { margin-left: auto; font-variant-numeric: tabular-nums; color: var(--muted); font-size: 13px; }
.refs { grid-column: 2; display: flex; flex-wrap: wrap; gap: 5px; }
.ref { font: 600 13px ui-monospace, SFMono-Regular, Menlo, monospace; border: 1px solid var(--line);
       border-radius: 6px; padding: 3px 8px; background: var(--bg); color: var(--ink); cursor: pointer; }
.ref.on { background: var(--done); border-color: var(--done); color: #fff; }
.meta { grid-column: 2; font-size: 12.5px; color: var(--muted); }
.meta code { font-size: 12px; }
.empty { color: var(--muted); padding: 20px 0; }
</style>
</head>
<body>
<header>
  <h1>mGB population<small>%%DATE%%</small></h1>
  <div class="tabs" id="tabs"></div>
  <div class="progress"><div class="bar"><div id="bar"></div></div><span class="count" id="count"></span></div>
  <div class="tools">
    <label><input type="checkbox" id="hidedone"> Hide done</label>
    <button id="reset" title="Clear every tick on this board">Reset board</button>
  </div>
</header>
<main>
  <div class="mapwrap">
    %%SVG%%
    <div class="legend">
      <span><i style="background:var(--hi)"></i>selected</span>
      <span><i style="background:var(--done)"></i>placed</span>
      <span><i style="background:#e0e0e0"></i>pin 1 pad</span>
      <span>Click a part to select its line.</span>
    </div>
  </div>
  <div id="list"></div>
</main>
<script>
const BOM = %%BOM%%;
const BOARDS = %%BOARDS%%;
const KEY = "mgb-bom-checklist-v1";
const store = JSON.parse(localStorage.getItem(KEY) || "{}");
store.board = store.board || 1;
store.placed = store.placed || {};
let sel = null;
const save = () => localStorage.setItem(KEY, JSON.stringify(store));
const placed = () => (store.placed[store.board] = store.placed[store.board] || {});
const fitted = BOM.filter(r => !r.dnp);
const total = fitted.reduce((n, r) => n + r.refs.length, 0);
const doneCount = b => fitted.reduce((n, r) => n + r.refs.filter(x => (store.placed[b] || {})[x]).length, 0);
const svg = document.getElementById("board");
const partEl = {};
svg.querySelectorAll(".part").forEach(g => partEl[g.dataset.ref] = g);
const lineOf = {};
BOM.forEach((r, i) => r.refs.forEach(x => lineOf[x] = i));
BOM.forEach(r => r.dnp && r.refs.forEach(x => partEl[x] && partEl[x].classList.add("dnp")));

function esc(s) { return String(s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c])); }

function render() {
  const p = placed();
  const groups = [["To place", BOM.map((r, i) => i).filter(i => !BOM[i].dnp)],
                  ["Not fitted (DNP)", BOM.map((r, i) => i).filter(i => BOM[i].dnp)]];
  let h = "";
  for (const [name, idx] of groups) {
    if (!idx.length) continue;
    h += `<div class="group-h">${name}</div>`;
    for (const i of idx) {
      const r = BOM[i];
      const n = r.refs.filter(x => p[x]).length;
      const all = n === r.refs.length;
      const cls = ["line", r.dnp ? "dnp" : "", all && !r.dnp ? "done" : "", sel === i ? "sel" : ""].join(" ");
      const box = r.dnp ? `<span></span>` :
        `<button class="big ${all ? "on" : n ? "part" : ""}" style="--p:${100 * n / r.refs.length}%"
           data-all="${i}" aria-label="Mark all ${esc(r.value)} placed">${all ? "&#10003;" : ""}</button>`;
      const meta = [r.mfr && r.mpn ? `${esc(r.mfr)} <code>${esc(r.mpn)}</code>` : "",
                    r.dk ? `DK <code>${esc(r.dk)}</code>` : "", esc(r.note)].filter(Boolean).join(" &middot; ");
      h += `<div class="${cls}" data-line="${i}">${box}
        <div class="top"><span class="val">${esc(r.value)}</span><span class="fp">${esc(r.fp)}</span>
          ${r.src ? `<span class="src">${esc(r.src)}</span>` : ""}
          <span class="qty">${r.dnp ? r.refs.length + " DNP" : n + " / " + r.refs.length}</span></div>
        <div class="refs">${r.refs.map(x => `<button class="ref ${p[x] && !r.dnp ? "on" : ""}" data-ref="${x}"
          ${r.dnp ? "disabled" : ""}>${x}</button>`).join("")}</div>
        ${meta ? `<div class="meta">${meta}</div>` : ""}</div>`;
    }
  }
  document.getElementById("list").innerHTML = h;
  for (const [ref, g] of Object.entries(partEl)) {
    g.classList.toggle("placed", !!p[ref] && lineOf[ref] !== undefined && !BOM[lineOf[ref]].dnp);
    g.classList.toggle("hi", sel !== null && lineOf[ref] === sel);
  }
  const d = doneCount(store.board);
  document.getElementById("bar").style.width = (100 * d / total) + "%";
  document.getElementById("count").textContent = `${d} / ${total} parts` + (d === total ? " — done!" : "");
  document.getElementById("tabs").innerHTML = Array.from({length: BOARDS}, (_, k) => k + 1).map(b =>
    `<button data-board="${b}" aria-pressed="${b === store.board}">Board ${b}<span class="pct">${
      Math.round(100 * doneCount(b) / total)}%</span></button>`).join("");
}

function select(i, scroll) {
  sel = sel === i && !scroll ? null : i;
  render();
  if (scroll && sel !== null) document.querySelector(`[data-line="${sel}"]`).scrollIntoView({block: "center", behavior: "smooth"});
}

document.getElementById("list").addEventListener("click", e => {
  const p = placed();
  const ref = e.target.closest(".ref");
  const all = e.target.closest("[data-all]");
  const line = e.target.closest(".line");
  if (ref) {
    p[ref.dataset.ref] = !p[ref.dataset.ref];
    sel = lineOf[ref.dataset.ref];
  } else if (all) {
    const r = BOM[+all.dataset.all];
    const v = !r.refs.every(x => p[x]);
    r.refs.forEach(x => p[x] = v);
    sel = +all.dataset.all;
  } else if (line && !line.classList.contains("dnp")) {
    return select(+line.dataset.line, false);
  } else return;
  save(); render();
});
svg.addEventListener("click", e => {
  const g = e.target.closest(".part");
  if (!g || lineOf[g.dataset.ref] === undefined || BOM[lineOf[g.dataset.ref]].dnp) return;
  if (sel === lineOf[g.dataset.ref]) {   // second click on a selected line's part toggles it
    const p = placed(); p[g.dataset.ref] = !p[g.dataset.ref]; save(); render();
  } else select(lineOf[g.dataset.ref], true);
});
document.getElementById("tabs").addEventListener("click", e => {
  const b = e.target.closest("[data-board]");
  if (b) { store.board = +b.dataset.board; save(); render(); }
});
document.getElementById("reset").addEventListener("click", () => {
  if (confirm(`Clear all ticks on board ${store.board}?`)) { store.placed[store.board] = {}; save(); render(); }
});
const hd = document.getElementById("hidedone");
hd.checked = !!store.hideDone;
document.getElementById("list").classList.toggle("hide-done", hd.checked);
hd.addEventListener("change", () => {
  store.hideDone = hd.checked; save();
  document.getElementById("list").classList.toggle("hide-done", hd.checked);
});
render();
</script>
</body>
</html>
"""


def main():
    import datetime
    parts, edges = load_pcb()
    bom = load_bom()
    refs = {x for r in bom for x in r["refs"]}
    missing = sorted(refs - parts.keys())
    if missing:
        print("warning: BOM refs not on the board:", " ".join(missing))
    out = (PAGE.replace("%%SVG%%", svg_board(parts, edges, refs))
               .replace("%%BOM%%", json.dumps(bom))
               .replace("%%BOARDS%%", str(BOARDS))
               .replace("%%DATE%%", datetime.date.today().isoformat()))
    path = os.path.join(HERE, f"{PROJECT}_bom_checklist.html")
    with open(path, "w") as fh:
        fh.write(out)
    print(f"wrote {os.path.basename(path)}: {len(bom)} lines, {sum(len(r['refs']) for r in bom if not r['dnp'])} "
          f"parts to place, {BOARDS} boards")


if __name__ == "__main__":
    main()
