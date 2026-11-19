#!/usr/bin/env python3
"""Generate the rev A KiCad schematic, symbol library and netlist for the mGB cart.

Source of truth: ../SPEC.md (draft v0.1). Run:  python3 gen_kicad.py
Outputs (next to this script):
  mgb.kicad_sch   schematic (KiCad 8 format, opens in KiCad 8/9)
  mgb.kicad_sym   project symbol library (same symbols as embedded in the schematic)
  sym-lib-table   points KiCad at mgb.kicad_sym
  mgb.kicad_pro   minimal project file
  mgb.net         KiCad s-expression netlist, extracted from the schematic geometry

The schematic is label-based: each pin gets a short wire stub ending in a net label,
a power symbol or a no-connect flag. The netlist is built by tracing that geometry
(not from the design table), and then checked against the design table, so the two
files can't silently disagree.
"""
import math
import os
import uuid
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = "mgb"
LIB = "mgb"
NS = uuid.UUID("6b1f3f4e-2c55-4f0e-9a3c-6d4b8a1e0c11")
ROOT_UUID = str(uuid.uuid5(NS, "root-sheet"))
G = 1.27  # 50 mil grid
STUB = 2.54

_uuid_n = 0


def uid(tag=None):
    global _uuid_n
    _uuid_n += 1
    return str(uuid.uuid5(NS, f"{tag or ''}#{_uuid_n}"))


def q(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def f(v):
    v = round(v, 4)
    if v == int(v):
        return str(int(v))
    return f"{v:.4f}".rstrip("0").rstrip(".")


FONT = "(effects (font (size 1.27 1.27)))"
FONT_HIDE = "(effects (font (size 1.27 1.27)) hide)"

# --------------------------------------------------------------------------------------
# Symbol definitions. Pins: (number, name, etype, x, y, angle, length) in library coords
# (y up). The pin's (x, y) is its connection point; angle points from there into the body.
# --------------------------------------------------------------------------------------
SYMBOLS = {}


def stroke(w=0.254):
    return f"(stroke (width {f(w)}) (type default))"


def rect(x1, y1, x2, y2, fill="background"):
    return f"(rectangle (start {f(x1)} {f(y1)}) (end {f(x2)} {f(y2)}) {stroke()} (fill (type {fill})))"


def poly(pts, w=0.254, fill="none"):
    p = " ".join(f"(xy {f(x)} {f(y)})" for x, y in pts)
    return f"(polyline (pts {p}) {stroke(w)} (fill (type {fill})))"


def circle(x, y, r, w=0.254, fill="none"):
    return f"(circle (center {f(x)} {f(y)}) (radius {f(r)}) {stroke(w)} (fill (type {fill})))"


def text(s, x, y, size=1.27):
    return f"(text {q(s)} (at {f(x)} {f(y)} 0) (effects (font (size {f(size)} {f(size)}))))"


def defsym(name, prefix, desc, pins, graphics, footprint="", value=None, power=False,
           hide_pin_names=False, hide_pin_numbers=False, units=1, unit_graphics=None,
           ref_at=(0, 0), val_at=(0, 0), in_bom=True):
    """pins: list of (unit, number, name, etype, x, y, angle, length)."""
    SYMBOLS[name] = dict(name=name, prefix=prefix, desc=desc, pins=pins, graphics=graphics,
                         footprint=footprint, value=value or name, power=power,
                         hide_pin_names=hide_pin_names, hide_pin_numbers=hide_pin_numbers,
                         units=units, unit_graphics=unit_graphics or {}, ref_at=ref_at,
                         val_at=val_at, in_bom=in_bom)


def P(number, name, etype, x, y, angle, length=2.54, unit=1):
    return (unit, str(number), name, etype, x, y, angle, length)


# ---- two-pin vertical passives (pin 1 top, pin 2 bottom) ----
defsym("R", "R", "Resistor", [P(1, "~", "passive", 0, 3.81, 270, 1.27),
                              P(2, "~", "passive", 0, -3.81, 90, 1.27)],
       [rect(-1.016, -2.54, 1.016, 2.54, "none")], "Resistor_SMD:R_0603_1608Metric",
       hide_pin_names=True, hide_pin_numbers=True)
defsym("C", "C", "Capacitor", [P(1, "~", "passive", 0, 3.81, 270, 2.794),
                               P(2, "~", "passive", 0, -3.81, 90, 2.794)],
       [poly([(-2.032, 0.762), (2.032, 0.762)], 0.508),
        poly([(-2.032, -0.762), (2.032, -0.762)], 0.508)],
       "Capacitor_SMD:C_0603_1608Metric", hide_pin_names=True, hide_pin_numbers=True)
defsym("C_Polarized", "C", "Polarized capacitor (pin 1 = +)",
       [P(1, "+", "passive", 0, 3.81, 270, 2.794), P(2, "-", "passive", 0, -3.81, 90, 2.794)],
       [rect(-2.032, 0.508, 2.032, 1.016, "none"), rect(-2.032, -1.016, 2.032, -0.508, "outline"),
        poly([(-1.778, 2.286), (-0.762, 2.286)], 0.15), poly([(-1.27, 2.794), (-1.27, 1.778)], 0.15)],
       "Capacitor_THT:CP_Radial_D10.0mm_P5.00mm", hide_pin_names=True, hide_pin_numbers=True)
# Diode drawn vertically: anode (pin 2) on top, cathode (pin 1) at the bottom, KiCad pin numbering.
_dio = [poly([(-1.27, 1.016), (1.27, 1.016), (0, -1.016), (-1.27, 1.016)], 0.254),
        poly([(-1.27, -1.016), (1.27, -1.016)], 0.254)]
defsym("D", "D", "Diode (pin 1 = K, pin 2 = A)",
       [P(1, "K", "passive", 0, -3.81, 90, 2.794), P(2, "A", "passive", 0, 3.81, 270, 2.794)],
       _dio, "Diode_SMD:D_SMA", hide_pin_names=True, hide_pin_numbers=True)
defsym("SolderJumper_Open", "JP", "Solder jumper, open by default",
       [P(1, "A", "passive", 0, 3.81, 270, 2.54), P(2, "B", "passive", 0, -3.81, 90, 2.54)],
       [poly([(-1.016, 1.27), (1.016, 1.27), (1.016, 0.254), (-1.016, 0.254), (-1.016, 1.27)], 0.254, "outline"),
        poly([(-1.016, -1.27), (1.016, -1.27), (1.016, -0.254), (-1.016, -0.254), (-1.016, -1.27)], 0.254, "outline")],
       "Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm", hide_pin_names=True, hide_pin_numbers=True)
# BAV99 (SOT-23) using one diode: pin 1 = A, pin 3 = K (pin 2, the second diode's cathode, is unused).
defsym("D_BAV99_A1K3", "D", "BAV99 dual diode, one half used (pin 1 = A, pin 3 = K, pin 2 unused)",
       [P(3, "K", "passive", 0, -3.81, 90, 2.794), P(1, "A", "passive", 0, 3.81, 270, 2.794)],
       _dio, "Package_TO_SOT_SMD:SOT-23", value="BAV99", hide_pin_names=True, hide_pin_numbers=True)
defsym("R_Pot_Trim", "RV", "Trimmer potentiometer (pin 2 = wiper)",
       [P(1, "1", "passive", 0, 3.81, 270, 1.27), P(3, "3", "passive", 0, -3.81, 90, 1.27),
        P(2, "W", "passive", 3.81, 0, 180, 2.54)],
       [rect(-1.016, -2.54, 1.016, 2.54, "none"), poly([(1.27, 0), (1.016, 0)], 0.254),
        poly([(1.016, 0), (1.524, 0.508), (1.524, -0.508), (1.016, 0)], 0.15, "outline")],
       "Potentiometer_SMD:Potentiometer_Bourns_TC33X_Vertical", hide_pin_names=True, hide_pin_numbers=True)

# ---- resistor array, 4 isolated resistors (convex 4x0603: 1-8, 2-7, 3-6, 4-5) ----
_rn_pins = []
_rn_g = [rect(-2.54, 1.27, 2.54, -9.144, "background")]
for i in range(4):
    y = -i * 2.54
    _rn_pins.append(P(1 + i, "~", "passive", -5.08, y, 0, 2.54))
    _rn_pins.append(P(8 - i, "~", "passive", 5.08, y, 180, 2.54))
    _rn_g.append(rect(-1.27, y + 0.508, 1.27, y - 0.508, "none"))
    _rn_g.append(poly([(-2.54, y), (-1.27, y)], 0.15))
    _rn_g.append(poly([(1.27, y), (2.54, y)], 0.15))
defsym("R_Array_4", "RN", "4x isolated resistor array", _rn_pins, _rn_g,
       "Resistor_SMD:R_Array_Convex_4x0603", hide_pin_names=True)


def box_symbol(name, prefix, desc, left, right, footprint, width=15.24, unit=1, top_pad=1):
    """left/right: list of (number, name, etype) or None for a gap, top to bottom."""
    n = max(len(left), len(right))
    pins = []
    for side, lst in (("L", left), ("R", right)):
        for i, p in enumerate(lst):
            if p is None:
                continue
            num, nm, et = p
            y = -(i + top_pad) * 2.54
            if side == "L":
                pins.append(P(num, nm, et, -width / 2 - 2.54, y, 0, 2.54, unit))
            else:
                pins.append(P(num, nm, et, width / 2 + 2.54, y, 180, 2.54, unit))
    g = [rect(-width / 2, 0, width / 2, -(n + top_pad) * 2.54, "background")]
    return pins, g


# ---- Game Boy 32-pin cartridge edge ----
_edge_names = ["VCC", "CLK", "~{WR}", "~{RD}", "~{CS}"] + [f"A{i}" for i in range(16)] + \
              [f"D{i}" for i in range(8)] + ["~{RST}", "VIN", "GND"]
_edge_types = ["passive"] * 32
pins, g = box_symbol("GB_Cart_Edge", "J", "", [], [(i + 1, _edge_names[i], "passive") for i in range(32)],
                     "", width=10.16)
defsym("GB_Cart_Edge", "J", "Game Boy cartridge edge connector, 32 fingers (cart side)", pins, g,
       "mgb:GB_Cart_Edge_32")

# ---- TXS0108E (TSSOP-20 / PW) ----
pins, g = box_symbol("TXS0108E", "U", "",
                     [(2, "VCCA", "power_in")] + [(n, f"A{i + 1}", "bidirectional") for i, n in
                                                  enumerate([1, 3, 4, 5, 6, 7, 8, 9])] + [(10, "OE", "input")],
                     [(19, "VCCB", "power_in")] + [(n, f"B{i + 1}", "bidirectional") for i, n in
                                                   enumerate([20, 18, 17, 16, 15, 14, 13, 12])] + [(11, "GND", "power_in")],
                     "Package_SO:TSSOP-20_4.4x6.5mm_P0.65mm")
defsym("TXS0108E", "U", "8-bit bidirectional auto-direction level translator, TSSOP-20", pins, g,
       "Package_SO:TSSOP-20_4.4x6.5mm_P0.65mm", value="TXS0108EPWR")

# ---- TLP2361 (SO-6 body, 5 leads; pin 2 absent) ----
pins, g = box_symbol("TLP2361", "U", "",
                     [(1, "A", "passive"), (3, "K", "passive")],
                     [(6, "VCC", "power_in"), (5, "VO", "output"), (4, "GND", "power_in")],
                     "mgb:SO-6_TLP2361", width=12.7)
defsym("TLP2361", "U", "High-speed optocoupler, 2.7-5.5 V, totem-pole output (LED on -> VO low)", pins, g,
       "mgb:SO-6_TLP2361")

# ---- 3.5 mm TRS jack, Hroparts PJ-327C-4A (pad 1 = S, 2 = T, 3 = R; pad 4 unused, as on Arduinoboy Pro) ----
pins, g = box_symbol("AudioJack3", "J", "", [], [(2, "T", "passive"), (3, "R", "passive"), (1, "S", "passive")],
                     "", width=7.62)
defsym("AudioJack3", "J", "3.5 mm TRS jack, PJ-327C-4A", pins, g, "mgb:Jack_3.5mm_PJ-327C-4A")


# ---- N-channel MOSFET, SOT-23 (KiCad pin order: 1 = G, 2 = S, 3 = D) ----
defsym("Q_NMOS_GSD", "Q", "N-channel MOSFET, SOT-23, pins G-S-D",
       [P(1, "G", "input", -5.08, 0, 0, 2.54), P(3, "D", "passive", 2.54, 5.08, 270, 2.54),
        P(2, "S", "passive", 2.54, -5.08, 90, 2.54)],
       [poly([(-2.54, 0), (-1.016, 0)], 0.254), poly([(-1.016, 1.905), (-1.016, -1.905)], 0.254),
        poly([(-0.508, 2.286), (-0.508, 1.27)], 0.254), poly([(-0.508, 0.508), (-0.508, -0.508)], 0.254),
        poly([(-0.508, -1.27), (-0.508, -2.286)], 0.254),
        poly([(-0.508, 1.778), (2.54, 1.778), (2.54, 2.54)], 0.254),
        poly([(-0.508, -1.778), (2.54, -1.778), (2.54, -2.54)], 0.254),
        poly([(-0.508, 0), (2.54, 0), (2.54, -1.778)], 0.254),
        poly([(-0.508, 0), (0.508, 0.381), (0.508, -0.381), (-0.508, 0)], 0.15, "outline"),
        circle(0.762, 0, 2.794, 0.254)],
       "Package_TO_SOT_SMD:SOT-23", hide_pin_names=True)

# ---- Waveshare Core2350B2: 4 units, one per 2x8 header ----
# Derived from the Waveshare Core2350B schematic (header net-label positions). Odd pins left.
# Symbol pin number = 16*(header_index) + header_pin, headers ordered P1, P2, P3, P4.
CORE_HDR = {
    "P1": ["GND", "GPIO0", "GPIO2", "GPIO1", "GPIO4", "GPIO3", "GPIO6", "GPIO5",
           "GPIO8", "GPIO7", "GPIO10", "GPIO9", "GPIO12", "GPIO11", "GPIO14", "GPIO13"],
    "P2": ["GND", "GPIO45", "GPIO47", "GPIO46", "BOOTSEL", "SWDIO", "USB_DM", "GND",
           "USB_DP", "SWCLK", "RUN", "ADC_VREF", "3V3_EN", "GND", "VBUS", "3V3"],
    "P3": ["GND", "GPIO15", "GPIO17", "GPIO16", "GPIO19", "GPIO18", "GPIO21", "GPIO20",
           "GPIO23", "GPIO22", "GPIO25", "GPIO24", "GPIO27", "GPIO26", "GPIO29", "GPIO28"],
    "P4": ["GND", "GPIO30", "GPIO32", "GPIO31", "GPIO34", "GPIO33", "GPIO36", "GPIO35",
           "GPIO38", "GPIO37", "GPIO40", "GPIO39", "GPIO42", "GPIO41", "GPIO44", "GPIO43"],
}
CORE_ORDER = ["P1", "P2", "P3", "P4"]


def core_etype(n):
    if n == "GND":
        return "power_in"
    if n == "3V3":
        return "power_out"
    if n == "VBUS":
        return "power_in"
    if n.startswith("GPIO"):
        return "bidirectional"
    if n in ("RUN", "BOOTSEL", "3V3_EN"):
        return "input"
    return "bidirectional" if n.startswith("SW") or n.startswith("USB") else "passive"


core_pins, core_ug = [], {}
for ui, hdr in enumerate(CORE_ORDER):
    names = CORE_HDR[hdr]
    left = [(16 * ui + k + 1, names[k], core_etype(names[k])) for k in range(0, 16, 2)]
    right = [(16 * ui + k + 1, names[k], core_etype(names[k])) for k in range(1, 16, 2)]
    pins, g = box_symbol("", "U", "", left, right, "", width=20.32, unit=ui + 1)
    core_pins += pins
    core_ug[ui + 1] = g + [text(f"Header {hdr}", 0, 0.0 - 1.27 * 1.0 - 0.3)]
defsym("Core2350B2", "U", "Waveshare Core2350B2 RP2350B module (16 MB flash, 8 MB PSRAM), "
       "units A-D = headers P1-P4", core_pins, [], "mgb:Waveshare_Core2350B2", units=4,
       unit_graphics=core_ug)


# ---- power symbols ----
def power_sym(name, kind):
    if kind == "gnd":
        g = [poly([(0, 0), (0, -1.27), (1.27, -1.27), (0, -2.54), (-1.27, -1.27), (0, -1.27)])]
        val_at = (0, -3.81)
    elif kind == "flag":
        g = [poly([(0, 0), (0, 1.27), (-1.016, 1.905), (0, 2.54), (1.016, 1.905), (0, 1.27)])]
        val_at = (0, 3.81)
    else:
        g = [poly([(-0.762, 1.27), (0, 2.54)]), poly([(0, 0), (0, 2.54)]), poly([(0, 2.54), (0.762, 1.27)])]
        val_at = (0, 3.556)
    et = "power_out" if kind == "flag" else "power_in"
    defsym(name, "#FLG" if kind == "flag" else "#PWR", f"Power symbol: {name}",
           [P(1, name, et, 0, 0, 90 if kind == "flag" else 270, 0)], g, "", power=True,
           hide_pin_numbers=True, hide_pin_names=True, val_at=val_at)


power_sym("GND", "gnd")
power_sym("+3V3", "sup")
power_sym("+5V_CART", "sup")
power_sym("VBUS", "sup")
power_sym("PWR_FLAG", "flag")
POWER_NETS = {"GND", "+3V3", "+5V_CART", "VBUS"}


def lib_symbol_sexpr(s, prefix_lib=True):
    nm = f"{LIB}:{s['name']}" if prefix_lib else s["name"]
    base = s["name"]
    out = [f"(symbol {q(nm)}"]
    if s["power"]:
        out.append("(power)")
    if s["hide_pin_numbers"]:
        out.append("(pin_numbers hide)")
    out.append("(pin_names (offset 0)" + (" hide)" if s["hide_pin_names"] else ")"))
    out.append(f"(exclude_from_sim no) (in_bom {'yes' if s['in_bom'] else 'no'}) (on_board yes)")
    rx, ry = s["ref_at"]
    vx, vy = s["val_at"]
    out.append(f"(property \"Reference\" {q(s['prefix'])} (at {f(rx)} {f(ry)} 0) {FONT_HIDE if s['power'] else FONT})")
    out.append(f"(property \"Value\" {q(s['value'])} (at {f(vx)} {f(vy)} 0) {FONT})")
    out.append(f"(property \"Footprint\" {q(s['footprint'])} (at 0 0 0) {FONT_HIDE})")
    out.append(f"(property \"Datasheet\" \"~\" (at 0 0 0) {FONT_HIDE})")
    out.append(f"(property \"Description\" {q(s['desc'])} (at 0 0 0) {FONT_HIDE})")
    if s["graphics"]:
        out.append(f"(symbol {q(base + '_0_1')} " + " ".join(s["graphics"]) + ")")
    for u in range(1, s["units"] + 1):
        items = list(s["unit_graphics"].get(u, []))
        for (pu, num, name, et, x, y, a, ln) in s["pins"]:
            if pu != u:
                continue
            hide = " hide" if s["power"] else ""
            items.append(f"(pin {et} line (at {f(x)} {f(y)} {a}) (length {f(ln)}){hide} "
                         f"(name {q(name)} {FONT}) (number {q(num)} {FONT}))")
        out.append(f"(symbol {q(base + f'_{u}_1')} " + " ".join(items) + ")")
    out.append(")")
    return " ".join(out)


# --------------------------------------------------------------------------------------
# Design: instances and their pin -> net assignment
# --------------------------------------------------------------------------------------
class Inst:
    def __init__(self, ref, sym, x, y, value=None, fp=None, unit=1, dnp=False, nets=None, desc=None, lcsc=""):
        self.ref, self.sym, self.x, self.y = ref, sym, x, y
        self.lcsc = lcsc
        s = SYMBOLS[sym]
        self.value = value or s["value"]
        self.fp = s["footprint"] if fp is None else fp
        self.unit, self.dnp = unit, dnp
        self.nets = nets or {}
        self.desc = desc or s["desc"]
        self.uuid = uid("sym-" + ref + f"-{unit}")


INSTS = []
POWER_INSTS = []  # (lib, x, y, rot)
WIRES = []
LABELS = []
NOCONNECTS = []
TEXTS = []
EXPECTED = {}  # (ref, pin) -> net or None


def add(ref, sym, x, y, nets, **kw):
    i = Inst(ref, sym, x, y, nets=nets, **kw)
    s = SYMBOLS[sym]
    for (pu, num, name, et, px, py, a, ln) in s["pins"]:
        if pu != i.unit:
            continue
        if num not in nets:
            raise SystemExit(f"{ref} pin {num} ({name}) has no assignment")
        EXPECTED[(ref, num)] = nets[num]
    extra = set(nets) - {p[1] for p in s["pins"] if p[0] == i.unit}
    if extra:
        raise SystemExit(f"{ref}: unknown pins {extra}")
    INSTS.append(i)
    return i


def note(s, x, y, size=1.27):
    TEXTS.append((s, x, y, size))


NC = None

# ---------------- Block 1: cart edge ----------------
EX, EY = 30.48, 50.8
edge_nets = {"1": "+5V_CART", "2": "GB_CLK", "3": "GB_nWR", "4": "GB_nRD", "5": "GB_nCS"}
for i in range(16):
    edge_nets[str(6 + i)] = f"GB_A{i}"
for i in range(8):
    edge_nets[str(22 + i)] = f"GB_D{i}"
edge_nets.update({"30": "GB_nRST", "31": "GB_VIN", "32": "GND"})
add("J1", "GB_Cart_Edge", EX, EY, edge_nets, value="GB_CART_EDGE", fp="mgb:GB_Cart_DMG_32")
note("CART EDGE (HW-X1)\n⚠ Verify pinout and PCB thickness vs Pan Docs before layout\n"
     "Footprint mgb:GB_Cart_DMG_32: fingers + closed DMG cart outline + screw-post hole.", EX - 10.16, EY - 17.78)
C1 = add("C1", "C", EX + 25.4, EY + 6.35, {"1": "+5V_CART", "2": "GND"}, value="10uF",
         fp="Capacitor_SMD:C_0805_2012Metric", desc="Bulk on cart VCC, place at edge (HW-P5)")

# ---------------- Block 2: series resistors (HW-B1) ----------------
SX, SY = 80.01, 45.72
note("BUS SERIES RESISTORS 330R (HW-B1)\nDirect to 5V-tolerant GPIOs. Place close to the edge connector",
     SX - 12.7, SY - 12.7)
for k in range(4):
    nets = {}
    for j in range(4):
        a = 4 * k + j
        nets[str(1 + j)] = f"GB_A{a}"
        nets[str(8 - j)] = f"A{a}"
    add(f"RN{k + 1}", "R_Array_4", SX, SY + k * 17.78, nets, value="4x330R")
# RN5: control lines, in edge-finger order (pins 2-5: CLK, /WR, /RD, /CS) so the array sits under its fingers
ctl = [("GB_CLK", "CLK"), ("GB_nWR", "nWR"), ("GB_nRD", "nRD"), ("GB_nCS", "nCS")]
add("RN5", "R_Array_4", SX, SY + 4 * 17.78, {**{str(1 + j): a for j, (a, b) in enumerate(ctl)},
                                             **{str(8 - j): b for j, (a, b) in enumerate(ctl)}}, value="4x330R")
# RN6: /RST on its own array (one part type for every 330R); pins 2-4 / 5-7 unused
add("RN6", "R_Array_4", SX + 25.4, SY + 4 * 17.78, {"1": "GB_nRST", "8": "nRST", "2": NC, "3": NC, "4": NC,
                                                     "5": NC, "6": NC, "7": NC}, value="4x330R",
    desc="/RST series (sense only), next to edge pin 30; 3 elements unused")

# ---------------- Block 3: TXS0108E data bus (HW-B2..B4, B8) ----------------
TX, TY = 165.1, 50.8
note("DATA BUS LEVEL SHIFTER (HW-B2, HW-B3, HW-B7, HW-B8)\n"
     "No pull-ups/downs on D lines. Keep edge-TXS-module traces < 30 mm", TX - 22.86, TY - 15.24)
tx_nets = {"2": "+3V3", "19": "+5V_CART", "11": "GND", "10": "TXS_OE"}
# Channels reversed (A1/B1 = D7 ... A8/B8 = D0) so that, with U2 rotated 270 deg on the PCB, D0..D7 run
# left to right on both the module side and the edge-finger side without crossing.
for i, (a, b) in enumerate(zip([1, 3, 4, 5, 6, 7, 8, 9], [20, 18, 17, 16, 15, 14, 13, 12])):
    tx_nets[str(a)] = f"D{7 - i}"
    tx_nets[str(b)] = f"GB_D{7 - i}"
add("U2", "TXS0108E", TX, TY, tx_nets, value="TXS0108EPWR", fp="mgb:TSSOP-20_TXS0108E_Bypass",
    desc="Data bus level shifter; bypass pads under the body (HW-B4)")
add("R6", "R", TX - 20.32, TY + 45.72, {"1": "TXS_OE", "2": "GND"}, value="5.1k",
    desc="OE pull-down, shifter powers up disabled (HW-B3)")
add("C4", "C", TX - 5.08, TY + 45.72, {"1": "+3V3", "2": "GND"}, value="100nF", desc="VCCA decoupling")
add("C5", "C", TX + 10.16, TY + 45.72, {"1": "+5V_CART", "2": "GND"}, value="100nF", desc="VCCB decoupling")
note("BYPASS (HW-B4): U2 footprint mgb:TSSOP-20_TXS0108E_Bypass has a solder-bridge pad pair per channel\n"
     "under the body (An to Bn). To test a direct data bus: remove U2, then bridge all 8 pairs.", TX - 22.86, TY + 60.96)

# ---------------- Block 3b: Game Boy reset hold (HW-B10) ----------------
# BSS138 open-drain on edge pin 30 (/RST). The gate pull-up to 3V3 holds the console in reset
# as soon as the module powers up. Firmware releases it (GPIO30 low) once the bus engine is running
# and cart VCC is valid. /RST is open-drain on the console: only ever pull it low, never drive high.
LX, LY = 254.0, 147.32
note("GAME BOY RESET HOLD (HW-B10)\nQ1 holds edge pin 30 (/RST) low until firmware drives GPIO30 low.\n"
     "Open-drain only: never drive /RST high. GPIO28 still senses /RST via R5.", LX - 15.24, LY - 25.4)
add("Q1", "Q_NMOS_GSD", LX, LY, {"1": "RST_HOLD", "2": "GND", "3": "GB_nRST"}, value="BSS138",
    desc="Open-drain /RST hold (HW-B10)")
add("R27", "R", LX + 17.78, LY, {"1": "+3V3", "2": "RST_HOLD"}, value="5.1k",
    desc="Gate pull-up: reset asserted by default")

# ---------------- Block 4: Core2350B2 ----------------
GPIO_NET = {}
for i in range(16):
    GPIO_NET[i] = f"A{i}"
for i in range(8):
    GPIO_NET[16 + i] = f"D{i}"
GPIO_NET.update({24: "nWR", 25: "nRD", 26: "nCS", 27: "CLK", 28: "nRST", 29: "TXS_OE",
                 30: "RST_HOLD",            # P4 corner pad: runs straight down the right side to Q1
                 33: "MIDI_RX", 34: "VIN_PWM",
                 44: "VCC_SENSE"})          # ADC4, P4 corner pad on the left
OTHER_NET = {"GND": "GND", "VBUS": "VBUS", "3V3": "+3V3"}
MX, MY = 260.35, 50.8
note("WAVESHARE CORE2350B2 (C-1). Pin map from the Waveshare schematic, confirmed by the module silkscreen.\n"
     "Surface mounted: footprint mgb:Waveshare_Core2350B2 (SMD pads, 16 mm board cutout for underside parts).\n"
     "Symbol pin n: header P1 = 1-16, P2 = 17-32, P3 = 33-48, P4 = 49-64 (pin = 16*hdr + header pin).\n"
     "GPIO39 = on-module LED, GPIO47 = PSRAM CS: leave unconnected. USB via FPC adapter (C-3).",
     MX - 30.48, MY - 22.86)
for ui, hdr in enumerate(CORE_ORDER):
    nets = {}
    for k, nm in enumerate(CORE_HDR[hdr]):
        num = str(16 * ui + k + 1)
        if nm.startswith("GPIO"):
            nets[num] = GPIO_NET.get(int(nm[4:]))
        else:
            nets[num] = OTHER_NET.get(nm)
    ux = MX + (ui % 2) * 76.2
    uy = MY + (ui // 2) * 38.1
    add("U1", "Core2350B2", ux, uy, nets, unit=ui + 1, value="Core2350B2")

# ---------------- Block 5: power ----------------
PX, PY = 30.48, 205.74
note("POWER (HW-P1..P6)\nD1 blocks USB 5 V back-feeding the Game Boy. U2 VCCB from cart VCC before D1.\n"
     "VCC sense: 5.1k/5.1k (divide by 2) -> GPIO44 (ADC4, 3.3 V only) = 2.5 V at 5 V. C2/C10/C11 VBUS hold-up, DNP (HW-P4, FW-S3).",
     PX - 7.62, PY - 30.48)
add("D1", "D", PX, PY, {"2": "+5V_CART", "1": "VBUS"}, value="SS14", desc="Cart VCC -> module VBUS (HW-P1)")
for j, ref in enumerate(["C2", "C10", "C11"]):  # fit 0-3 of them; ~2.8-3.1 mm tall (6 mm cart clearance)
    add(ref, "C_Polarized", PX + 12.7 + j * 15.24, PY + 25.4, {"1": "VBUS", "2": "GND"}, value="330uF 10V", dnp=True,
        fp="Capacitor_Tantalum_SMD:CP_EIA-7343-31_Kemet-D",
        desc="VBUS hold-up (HW-P4), polymer tantalum 220-330 uF 10 V, EIA 7343-31 (D case), DNP")
add("R7", "R", PX + 25.4, PY, {"1": "+5V_CART", "2": "VCC_SENSE"}, value="5.1k", desc="Cart VCC sense top (divide by 2)")
add("R8", "R", PX + 38.1, PY, {"1": "VCC_SENSE", "2": "GND"}, value="5.1k", desc="Cart VCC sense bottom (divide by 2)")
add("C3", "C", PX + 50.8, PY, {"1": "VCC_SENSE", "2": "GND"}, value="100nF", desc="ADC pin filter (HW-P3)")

# ---------------- Block 6: MIDI ----------------
DX, DY = 165.1, 205.74
note("MIDI IN (HW-M1): TRS Type A, TLP2361 at 3.3 V (totem-pole, no pull-up), out -> GPIO33 (UART0 RX)\n"
     "Tip = DIN pin 5, Ring = DIN pin 4, Sleeve = shield (not connected on MIDI IN)", DX - 12.7, DY - 30.48)
add("J2", "AudioJack3", DX - 5.08, DY, {"2": "MIDI_IN_SINK", "3": "MIDI_IN_SRC", "1": NC}, value="MIDI_IN",
    desc="MIDI IN, 3.5 mm TRS Type A", lcsc="C145813")
add("R9", "R", DX + 25.4, DY + 2.54, {"1": "MIDI_IN_SRC", "2": "OPTO_A"}, value="220")
add("D2", "D_BAV99_A1K3", DX + 38.1, DY + 2.54, {"1": "MIDI_IN_SINK", "3": "OPTO_A"}, value="BAV99",
    desc="Reverse protection across opto LED (one half of BAV99)", lcsc="C2500")
add("U3", "TLP2361", DX + 71.12, DY - 2.54, {"1": "OPTO_A", "3": "MIDI_IN_SINK",
                                            "6": "+3V3", "5": "MIDI_RX", "4": "GND"},
    value="TLP2361", desc="MIDI IN optocoupler, 3.3 V, totem-pole output")
add("C6", "C", DX + 88.9, DY + 22.86, {"1": "+3V3", "2": "GND"}, value="100nF", desc="TLP2361 decoupling, place at pins 4/6")
note("MIDI OUT (HW-M2): not on the cart. Wire to GPIO32 (UART0 TX) on the module if needed.", DX - 12.7, DY + 40.64)

# ---------------- Block 7: VIN audio ----------------
AX, AY = 312.42, 205.74
note("VIN AUDIO INJECTION (HW-A1..A4, experimental)\nGPIO34 PWM -> 2x RC LPF (~16 kHz) -> 1uF -> 100k bleed -> "
     "10k trim -> 1k -> JP1 (default OPEN) -> edge pin 31\nReturn audio ground directly to edge pin 32. "
     "Leave JP1 open on AGB.", AX - 7.62, AY - 33.02)
add("R14", "R", AX, AY, {"1": "VIN_PWM", "2": "VIN_F1"}, value="1k")
add("C7", "C", AX + 10.16, AY + 12.7, {"1": "VIN_F1", "2": "GND"}, value="10nF")
add("R15", "R", AX + 20.32, AY, {"1": "VIN_F1", "2": "VIN_F2"}, value="1k")
add("C8", "C", AX + 30.48, AY + 12.7, {"1": "VIN_F2", "2": "GND"}, value="10nF")
add("C9", "C", AX + 40.64, AY, {"1": "VIN_F2", "2": "VIN_AC"}, value="1uF", fp="Capacitor_SMD:C_1210_3225Metric",
    desc="AC coupling, 1 uF X7R 50 V 1210 (Wurth 885012209047)")
add("R16", "R", AX + 50.8, AY + 12.7, {"1": "VIN_AC", "2": "GND"}, value="100k", desc="Bleed to GND")
add("RV1", "R_Pot_Trim", AX + 63.5, AY + 12.7, {"1": "VIN_AC", "3": "GND", "2": "VIN_LVL"}, value="10k", lcsc="C719176",
    desc="Level trimmer, Bourns TC33X-2-103E (1.2 mm tall SMD)")
add("R17", "R", AX + 78.74, AY, {"1": "VIN_LVL", "2": "VIN_SER"}, value="1k")
add("JP1", "SolderJumper_Open", AX + 91.44, AY, {"1": "VIN_SER", "2": "GB_VIN"}, value="VIN_EN",
    desc="VIN injection enable, default open")

# ---------------- Block 8: notes ----------------
note("NOT ON THE CART: button, status LED, SWD header, test points, RUN/BOOTSEL and I2S (GPIO35-38) pads.\n"
     "Wire to the module directly if needed.", 459.74 - 7.62, 50.8 - 22.86)

# PWR_FLAGs on rails without a power_out driver (ERC)
FLAG_AT = []  # (net, x, y)

# --------------------------------------------------------------------------------------
# Geometry
# --------------------------------------------------------------------------------------

def snap(v):
    return round(v / G) * G


for i in INSTS:
    i.x, i.y = snap(i.x), snap(i.y)


def pin_pos(inst, px, py):
    return (round(inst.x + px, 4), round(inst.y - py, 4))


OUTWARD = {0: (-1, 0), 180: (1, 0), 90: (0, 1), 270: (0, -1)}  # schematic coords (y down)

pwr_n = 0
GLOBAL_PTS = defaultdict(list)  # point -> list of ("pin", ref, num) / ("label", name) / ("pwr", net)


def add_power(net, x, y, outward):
    global pwr_n
    pwr_n += 1
    # KiCad symbol rotation is counter-clockwise on screen. GND body points down at 0 deg,
    # supply symbols point up at 0 deg; rotate so the body points away from the pin.
    gnd_rot = {(0, 1): 0, (0, -1): 180, (-1, 0): 270, (1, 0): 90}
    sup_rot = {(0, 1): 180, (0, -1): 0, (-1, 0): 90, (1, 0): 270}
    rot = (gnd_rot if net == "GND" else sup_rot)[outward]
    POWER_INSTS.append((net, x, y, rot, f"#PWR{pwr_n:03d}", outward))
    GLOBAL_PTS[(x, y)].append(("pwr", net))


flag_done = set()
for inst in INSTS:
    s = SYMBOLS[inst.sym]
    for (pu, num, name, et, px, py, a, ln) in s["pins"]:
        if pu != inst.unit:
            continue
        x, y = pin_pos(inst, px, py)
        GLOBAL_PTS[(x, y)].append(("pin", inst.ref, num))
        net = inst.nets[num]
        if net is None:
            NOCONNECTS.append((x, y))
            continue
        dx, dy = OUTWARD[a]
        ex, ey = round(x + dx * STUB, 4), round(y + dy * STUB, 4)
        WIRES.append(((x, y), (ex, ey)))
        if net in POWER_NETS:
            add_power(net, ex, ey, (dx, dy))
        else:
            LABELS.append((net, ex, ey, (dx, dy)))
            GLOBAL_PTS[(ex, ey)].append(("label", net))

for j, net in enumerate(["+5V_CART", "VBUS", "GND"]):
    fx, fy = snap(PX + 66.04 + j * 15.24), snap(PY + 22.86)
    add_power(net, fx, fy, (0, 1))
    FLAG_AT.append((net, fx, fy))
    GLOBAL_PTS[(fx, fy)].append(("flag", net))

# --------------------------------------------------------------------------------------
# Connectivity extraction (union-find over coincident points and wires)
# --------------------------------------------------------------------------------------
parent = {}


def find(a):
    parent.setdefault(a, a)
    while parent[a] != a:
        parent[a] = parent[parent[a]]
        a = parent[a]
    return a


def union(a, b):
    ra, rb = find(a), find(b)
    if ra != rb:
        parent[ra] = rb


for pt in GLOBAL_PTS:
    find(pt)
for a, b in WIRES:
    union(a, b)
# Wire endpoints must not land mid-wire elsewhere (we only use 2-point stubs; check overlaps)
pts = set(GLOBAL_PTS) | {p for w in WIRES for p in w}
for (a, b) in WIRES:
    for p in pts:
        if p in (a, b):
            continue
        if a[0] == b[0] == p[0] and min(a[1], b[1]) < p[1] < max(a[1], b[1]):
            raise SystemExit(f"point {p} lies on wire {a}-{b}")
        if a[1] == b[1] == p[1] and min(a[0], b[0]) < p[0] < max(a[0], b[0]):
            raise SystemExit(f"point {p} lies on wire {a}-{b}")

group_names = defaultdict(set)
group_pins = defaultdict(list)
for pt, items in GLOBAL_PTS.items():
    r = find(pt)
    for it in items:
        if it[0] in ("label", "pwr"):
            group_names[r].add(("pwr" if it[0] == "pwr" else "label", it[1]))
        elif it[0] == "pin":
            group_pins[r].append((it[1], it[2]))

# merge groups sharing a name (labels/power are global within this single sheet)
name_groups = defaultdict(set)
for r, ns in group_names.items():
    for n in ns:
        name_groups[n[1]].add(r)
for n, rs in name_groups.items():
    rs = list(rs)
    for r in rs[1:]:
        union(rs[0], r)

NETS = defaultdict(lambda: {"names": set(), "pins": []})
for pt, items in GLOBAL_PTS.items():
    r = find(pt)
    for it in items:
        if it[0] in ("label", "pwr"):
            NETS[r]["names"].add((it[0], it[1]))
        elif it[0] == "pin":
            NETS[r]["pins"].append((it[1], it[2]))

nc_set = set(NOCONNECTS)
problems = []
extracted = {}
final_nets = {}
for r, d in NETS.items():
    if not d["pins"]:
        continue
    names = {n for _, n in d["names"]}
    if len(names) > 1:
        problems.append(f"net with multiple names {names}")
    if not names:
        # only legitimate for no-connect pins
        for ref, num in d["pins"]:
            extracted[(ref, num)] = None
        continue
    nm = names.pop()
    kinds = {k for k, _ in d["names"]}
    kname = nm if "pwr" in kinds else "/" + nm
    final_nets[kname] = sorted(set(d["pins"]), key=lambda p: (p[0], p[1]))
    for ref, num in d["pins"]:
        extracted[(ref, num)] = nm
    if len(set(d["pins"])) < 2:
        problems.append(f"net {nm} has only one pin: {d['pins']}")

for k, v in EXPECTED.items():
    if extracted.get(k, "MISSING") != v:
        problems.append(f"{k}: expected {v}, extracted {extracted.get(k, 'MISSING')}")
if problems:
    raise SystemExit("Connectivity check failed:\n  " + "\n  ".join(problems))

# --------------------------------------------------------------------------------------
# Writers
# --------------------------------------------------------------------------------------
TITLE = "mGB Cart - RP2350B Game Boy cartridge"
DATE = "2026-11-18"
REV = "A"


def title_block():
    return (f"(title_block (title {q(TITLE)}) (date {q(DATE)}) (rev {q(REV)}) "
            f"(comment 1 \"Generated from SPEC.md draft v0.1 by hardware/gen_kicad.py\") "
            f"(comment 2 \"Constraints: C-1 single RP2350B (Core2350B2), C-2 TXS0108E only, C-3 USB via FPC\"))")


def sym_instance(inst):
    s = SYMBOLS[inst.sym]
    o = [f"(symbol (lib_id {q(LIB + ':' + inst.sym)}) (at {f(inst.x)} {f(inst.y)} 0) (unit {inst.unit})",
         f"(exclude_from_sim no) (in_bom yes) (on_board yes) (dnp {'yes' if inst.dnp else 'no'})",
         f"(uuid {q(inst.uuid)})"]
    # property placement: right of body, or above for box symbols
    pins_u = [p for p in s["pins"] if p[0] == inst.unit]
    xs = [p[4] for p in pins_u] or [0]
    ys = [p[5] for p in pins_u] or [0]
    if inst.sym in ("Core2350B2", "TXS0108E", "TLP2361", "GB_Cart_Edge", "AudioJack3", "R_Array_4"):
        rx, ry = inst.x, inst.y - max(ys) - 3.81 - (1.27 if inst.sym != "R_Array_4" else 0)
        vx, vy = inst.x, inst.y - min(ys) + 3.81
        just = ""
    else:
        rx, ry = inst.x + 2.54, inst.y - 1.27
        vx, vy = inst.x + 2.54, inst.y + 1.27
        if inst.sym == "Q_NMOS_GSD":
            rx, vx = inst.x + 5.08, inst.x + 5.08
        if inst.sym == "TestPoint":
            rx, ry, vx, vy = inst.x + 2.54, inst.y - 3.81, inst.x + 2.54, inst.y - 1.27
        if inst.sym == "R_Pot_Trim":
            rx, vx = inst.x - 2.54, inst.x - 2.54
            just = " (justify right)"
        else:
            just = " (justify left)"
    ref_disp = inst.ref
    val = inst.value + (" (DNP)" if inst.dnp else "")
    o.append(f"(property \"Reference\" {q(ref_disp)} (at {f(rx)} {f(ry)} 0) (effects (font (size 1.27 1.27)){just}))")
    o.append(f"(property \"Value\" {q(val if False else inst.value)} (at {f(vx)} {f(vy)} 0) (effects (font (size 1.27 1.27)){just}))")
    o.append(f"(property \"Footprint\" {q(inst.fp)} (at {f(inst.x)} {f(inst.y)} 0) {FONT_HIDE})")
    o.append(f"(property \"Datasheet\" \"~\" (at {f(inst.x)} {f(inst.y)} 0) {FONT_HIDE})")
    o.append(f"(property \"Description\" {q(inst.desc)} (at {f(inst.x)} {f(inst.y)} 0) {FONT_HIDE})")
    if inst.lcsc:
        o.append(f"(property \"LCSC\" {q(inst.lcsc)} (at {f(inst.x)} {f(inst.y)} 0) {FONT_HIDE})")
    for p in pins_u:
        o.append(f"(pin {q(p[1])} (uuid {q(uid('pin'))}))")
    o.append(f"(instances (project {q(PROJECT)} (path {q('/' + ROOT_UUID)} (reference {q(inst.ref)}) (unit {inst.unit}))))")
    o.append(")")
    return "\n  ".join(o)


def power_instance(net, x, y, rot, ref, lib_name=None, outward=(0, -1)):
    lib_name = lib_name or net
    s = SYMBOLS[lib_name]
    vx, vy = s["val_at"]
    just = ""
    if outward[0] == 0:  # body vertical: text beyond the body end
        tx, ty = x, y + outward[1] * (abs(vy) + 0.635)
    else:  # body horizontal: text beyond the body end, read left-to-right
        tx, ty = x + outward[0] * (abs(vy) - 0.635), y - 0.635
        just = " (justify left)" if outward[0] > 0 else " (justify right)"
    return (f"(symbol (lib_id {q(LIB + ':' + lib_name)}) (at {f(x)} {f(y)} {rot}) (unit 1)\n"
            f"  (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no) (uuid {q(uid('pwr'))})\n"
            f"  (property \"Reference\" {q(ref)} (at {f(x)} {f(y)} 0) {FONT_HIDE})\n"
            f"  (property \"Value\" {q(lib_name)} (at {f(tx)} {f(ty)} 0) (effects (font (size 1.27 1.27)){just}))\n"
            f"  (property \"Footprint\" \"\" (at {f(x)} {f(y)} 0) {FONT_HIDE})\n"
            f"  (property \"Datasheet\" \"\" (at {f(x)} {f(y)} 0) {FONT_HIDE})\n"
            f"  (property \"Description\" \"\" (at {f(x)} {f(y)} 0) {FONT_HIDE})\n"
            f"  (pin \"1\" (uuid {q(uid('pwrpin'))}))\n"
            f"  (instances (project {q(PROJECT)} (path {q('/' + ROOT_UUID)} (reference {q(ref)}) (unit 1)))))")


def label_sexpr(name, x, y, d):
    if d == (1, 0):
        ang, j = 0, "left bottom"
    elif d == (-1, 0):
        ang, j = 180, "right bottom"
    elif d == (0, -1):
        ang, j = 90, "left bottom"
    else:
        ang, j = 270, "right bottom"
    return (f"(label {q(name)} (at {f(x)} {f(y)} {ang}) (fields_autoplaced yes) "
            f"(effects (font (size 1.27 1.27)) (justify {j})) (uuid {q(uid('lbl'))}))")


def write_schematic():
    used = sorted({i.sym for i in INSTS} | {p[0] for p in POWER_INSTS} | {"PWR_FLAG"})
    out = ["(kicad_sch (version 20231120) (generator \"eeschema\") (generator_version \"8.0\")",
           f"(uuid {q(ROOT_UUID)})", "(paper \"A2\")", title_block(), "(lib_symbols"]
    for nm in used:
        out.append("  " + lib_symbol_sexpr(SYMBOLS[nm]))
    out.append(")")
    for (a, b) in WIRES:
        out.append(f"(wire (pts (xy {f(a[0])} {f(a[1])}) (xy {f(b[0])} {f(b[1])})) "
                   f"(stroke (width 0) (type default)) (uuid {q(uid('w'))}))")
    for (x, y) in NOCONNECTS:
        out.append(f"(no_connect (at {f(x)} {f(y)}) (uuid {q(uid('nc'))}))")
    for (n, x, y, d) in LABELS:
        out.append(label_sexpr(n, x, y, d))
    for (s, x, y, size) in TEXTS:
        out.append(f"(text {q(s)} (exclude_from_sim no) (at {f(snap(x))} {f(snap(y))} 0) "
                   f"(effects (font (size {f(size)} {f(size)}) (thickness 0.254) bold) (justify left top)) "
                   f"(uuid {q(uid('t'))}))")
    for i in INSTS:
        out.append(sym_instance(i))
    for (net, x, y, rot, ref, ow) in POWER_INSTS:
        out.append(power_instance(net, x, y, rot, ref, outward=ow))
    for k, (net, x, y) in enumerate(FLAG_AT):
        out.append(power_instance("PWR_FLAG", x, y, 0, f"#FLG{k + 1:02d}", "PWR_FLAG", outward=(0, -1)))
    out.append(f"(sheet_instances (path \"/\" (page \"1\")))")
    out.append(")")
    with open(os.path.join(HERE, f"{PROJECT}.kicad_sch"), "w") as fh:
        fh.write("\n".join(out) + "\n")


def write_symlib():
    out = ["(kicad_symbol_lib (version 20231120) (generator \"mgb_gen\") (generator_version \"1.0\")"]
    for nm in sorted(SYMBOLS):
        out.append("  " + lib_symbol_sexpr(SYMBOLS[nm], prefix_lib=False))
    out.append(")")
    with open(os.path.join(HERE, f"{LIB}.kicad_sym"), "w") as fh:
        fh.write("\n".join(out) + "\n")
    with open(os.path.join(HERE, "sym-lib-table"), "w") as fh:
        fh.write("(sym_lib_table\n  (version 7)\n"
                 f"  (lib (name \"{LIB}\")(type \"KiCad\")(uri \"${{KIPRJMOD}}/{LIB}.kicad_sym\")(options \"\")"
                 "(descr \"mGB cart project symbols\"))\n)\n")


def core_pad_grid(hdr, k):
    """Header pin k (1..16) of header hdr -> (col, row) on the module's 10x10 grid, top view.

    From Waveshare's Core2350B outline drawing (pad silkscreen) and schematic. Col 0 = left edge,
    row 0 = top edge (the edge with the VB/3V/RU/U+/U- pads). The headers form a pinwheel with
    the GND pad (pin 1) of each one in a corner.
    """
    j, odd = (k - 1) // 2, k % 2 == 1
    if hdr == "P1":  # left two columns, top -> bottom
        return (0 if odd else 1, j)
    if hdr == "P2":  # top two rows, right -> left
        return (9 - j, 0 if odd else 1)
    if hdr == "P3":  # bottom two rows, left -> right
        return (j, 9 if odd else 8)
    if hdr == "P4":  # right two columns, bottom -> top
        return (9 if odd else 8, 9 - j)
    raise ValueError(hdr)


def short_pin_name(n):
    return {"BOOTSEL": "BS", "SWDIO": "SD", "SWCLK": "SC", "USB_DM": "U-", "USB_DP": "U+", "RUN": "RU",
            "ADC_VREF": "AV", "3V3_EN": "3E", "VBUS": "VB", "3V3": "3V", "GND": "G"}.get(n, n.replace("GPIO", ""))


# Surface-mount land pattern for the Core2350B2 module, which is soldered flat onto the cart PCB.
CORE_SMD_PAD = 1.7          # round SMD pad diameter for all 64 pads, on the module's exact 2.54 mm grid
CORE_CUTOUT_MIN_GAP = 0.3   # copper to cutout edge
# Board cutout (module frame), as large as the inner pad ring allows: inner pads are centred 8.89 mm from
# the middle, so the edge goes at 8.89 - pad radius - min gap = 7.74 mm on every side (15.48 mm square).
# The module's underside parts reach ~7.6 mm on the P3 side (measured from Waveshare's bottom photo).
_CH = round(3.5 * 2.54 - CORE_SMD_PAD / 2 - CORE_CUTOUT_MIN_GAP, 4)
CORE_CUTOUT = (-_CH, -_CH, _CH, _CH)   # x1, y1, x2, y2


def write_core_footprint():
    """Waveshare Core2350B / B2 SMD footprint: 25.4 x 25.4 mm, 64 SMD pads, 2.54 mm grid, origin at centre.

    The module is reflowed flat onto the cart PCB (pads under its plated holes). An Edge.Cuts cutout
    inside the pad ring gives clearance for the flash and PSRAM on the module's underside.
    Pad numbers match the Core2350B2 symbol: 16*header_index + header pin (P1, P2, P3, P4).
    """
    pitch, half = 2.54, 4.5 * 2.54  # outer pad centres at +-11.43 (22.86 mm span)
    body = 12.7                    # 25.40 mm board
    pad_d = CORE_SMD_PAD
    seen = set()
    min_gap = 99.0
    o = ['(footprint "Waveshare_Core2350B2" (version 20221018) (generator "pcbnew")',
         '  (layer "F.Cu")',
         '  (descr "Waveshare Core2350B/Core2350B2 RP2350B module, 25.4x25.4 mm, 64 SMD pads on 2.54 mm grid '
         '(4x 2x8 headers in a pinwheel), surface mounted flat, board cutout under the module for its underside QSPI flash/PSRAM. Top view. Pad n = 16*header + pin, headers P1..P4. '
         'https://www.waveshare.com/wiki/Core2350B")',
         '  (tags "Waveshare Core2350B RP2350B module")',
         '  (attr smd)',
         '  (fp_text reference "REF**" (at 0 -14.2) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))',
         '  (fp_text value "Waveshare_Core2350B2" (at 0 14.2) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))',
         '  (fp_text user "${REFERENCE}" (at 0 1.5) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))']
    def line(x1, y1, x2, y2, layer, w):
        o.append(f'  (fp_line (start {f(x1)} {f(y1)}) (end {f(x2)} {f(y2)}) '
                 f'(stroke (width {f(w)}) (type solid)) (layer "{layer}"))')
    def rect_(x1, y1, x2, y2, layer, w):
        for a, b, c, d in ((x1, y1, x2, y1), (x2, y1, x2, y2), (x2, y2, x1, y2), (x1, y2, x1, y1)):
            line(a, b, c, d, layer, w)
    # body outline (fab), chamfered pin-1 corner as on the module
    ch = 1.0
    for a, b, c, d in ((-body + ch, -body, body, -body), (body, -body, body, body), (body, body, -body, body),
                       (-body, body, -body, -body + ch), (-body, -body + ch, -body + ch, -body)):
        line(a, b, c, d, "F.Fab", 0.1)
    # silkscreen just outside the board edge, gap at the pin-1 corner plus a pin-1 tick
    s = body + 0.12
    line(-s + 1.6, -s, s, -s, "F.SilkS", 0.12)
    line(s, -s, s, s, "F.SilkS", 0.12)
    line(s, s, -s, s, "F.SilkS", 0.12)
    line(-s, s, -s, -s + 1.6, "F.SilkS", 0.12)
    line(-s - 0.5, -s - 0.5, -s + 0.6, -s - 0.5, "F.SilkS", 0.12)
    line(-s - 0.5, -s - 0.5, -s - 0.5, -s + 0.6, "F.SilkS", 0.12)
    # courtyard
    cy = 12.95
    rect_(-cy, -cy, cy, cy, "F.CrtYd", 0.05)
    # board cutout for the module's underside parts (QSPI flash, PSRAM)
    if CORE_CUTOUT:
        x1, y1, x2, y2 = CORE_CUTOUT
        rect_(x1, y1, x2, y2, "Edge.Cuts", 0.05)
        rect_(x1, y1, x2, y2, "F.Fab", 0.1)
        o.append(f'  (fp_text user "CUTOUT {f(x2 - x1)} x {f(y2 - y1)} mm" (at 0 -1.5) (layer "F.Fab") '
                 '(effects (font (size 0.8 0.8) (thickness 0.12))))')
        o.append('  (fp_text user "clears module flash, PSRAM, passives" (at 0 3.5) (layer "F.Fab") '
                 '(effects (font (size 0.6 0.6) (thickness 0.09))))')
    # FPC USB connector position on the module (from the outline photo, approximate)
    rect_(2.6, -7.6, 7.9, -4.3, "F.Fab", 0.1)
    o.append('  (fp_text user "FPC USB" (at 5.25 -5.95) (layer "F.Fab") (effects (font (size 0.6 0.6) (thickness 0.09))))')
    for hi, hdr in enumerate(CORE_ORDER):
        o.append(f'  (fp_text user "{hdr}" (at {f({"P1": -7.2, "P2": 0, "P3": 0, "P4": 7.2}[hdr])} '
                 f'{f({"P1": 0, "P2": -7.6, "P3": 7.6, "P4": 0}[hdr])}) (layer "F.Fab") '
                 f'(effects (font (size 0.8 0.8) (thickness 0.12))))')
        for k in range(1, 17):
            col, row = core_pad_grid(hdr, k)
            assert (col, row) not in seen, (hdr, k)
            seen.add((col, row))
            x, y = -half + col * pitch, -half + row * pitch
            num = 16 * hi + k
            shape, sx, sy = ("rect" if num == 1 else "circle"), pad_d, pad_d
            if CORE_CUTOUT:
                x1, y1, x2, y2 = CORE_CUTOUT
                dx, dy = max(x1 - x, 0, x - x2), max(y1 - y, 0, y - y2)
                gap = math.hypot(dx, dy) - pad_d / 2   # (square pin 1 is at a corner, far from the cutout)
                min_gap = min(min_gap, gap)
                assert gap >= CORE_CUTOUT_MIN_GAP - 1e-6, (num, gap)
            o.append(f'  (pad "{num}" smd {shape} (at {f(x)} {f(y)}) (size {f(sx)} {f(sy)}) '
                     f'(layers "F.Cu" "F.Paste" "F.Mask"))')
            o.append(f'  (fp_text user "{short_pin_name(CORE_HDR[hdr][k - 1])}" (at {f(x)} {f(y + 1.1)}) '
                     f'(layer "F.Fab") (effects (font (size 0.4 0.4) (thickness 0.06))))')
    assert len(seen) == 64 and all(c in (0, 1, 8, 9) or r in (0, 1, 8, 9) for c, r in seen)
    print(f"Core2350B2 footprint: 64 x {pad_d} mm pads, cutout {CORE_CUTOUT}, min pad-to-cutout {min_gap:.2f} mm")
    o.append(")")
    d = os.path.join(HERE, f"{LIB}.pretty")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "Waveshare_Core2350B2.kicad_mod"), "w") as fh:
        fh.write("\n".join(o) + "\n")
    with open(os.path.join(HERE, "fp-lib-table"), "w") as fh:
        fh.write("(fp_lib_table\n  (version 7)\n"
                 f"  (lib (name \"{LIB}\")(type \"KiCad\")(uri \"${{KIPRJMOD}}/{LIB}.pretty\")(options \"\")"
                 "(descr \"mGB cart project footprints\"))\n)\n")


CART_TOP_Y = -56.75  # top of a standard DMG cart PCB in the footprint frame (from HDR's GB_Cartridge)


def write_edge_footprint(outline=False):
    """Game Boy cartridge edge fingers, 32 x 1.5 mm pitch.

    Geometry transcribed from Gekkio's GameBoy_Cartridge_1x32_P1.50mm_Edge
    (https://github.com/Gekkio/gekkio-kicad-libs, CC-BY 4.0, (c) Joonas Javanainen), rewritten in
    KiCad 7/8 format so it opens in KiCad 8+. Pads only: the board outline (Edge.Cuts) is drawn on the
    PCB. The F.Fab outline shows the connector tongue: 49.2 mm wide, bottom edge 4.0 mm below the pad row.
    """
    name = "GB_Cart_DMG_32" if outline else "GB_Cart_Edge_32"
    o = [f'(footprint "{name}" (version 20221018) (generator "pcbnew")',
         '  (layer "F.Cu")',
         '  (descr "Game Boy cartridge edge connector, 32 fingers, 1.5 mm pitch. Based on Gekkio '
         'GameBoy_Cartridge_1x32_P1.50mm_Edge (gekkio-kicad-libs, CC-BY 4.0). Board outline not included.")',
         '  (tags "gameboy cartridge edge")',
         '  (attr exclude_from_pos_files exclude_from_bom)',
         '  (fp_text reference "REF**" (at 0 -6) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))',
         '  (fp_text value "GB_Cart_Edge_32" (at 0 -8) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))',
         '  (fp_text user "${REFERENCE}" (at 0 3) (layer "F.Fab") (effects (font (size 0.6 0.6) (thickness 0.08))))',
         '  (fp_text user "1" (at -23.7 -4.5) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))',
         '  (fp_text user "32" (at 23.2 -4.5) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))']
    def line(x1, y1, x2, y2, layer, w):
        o.append(f'  (fp_line (start {f(x1)} {f(y1)}) (end {f(x2)} {f(y2)}) (stroke (width {f(w)}) (type solid)) (layer "{layer}"))')
    for a, b, c, d in ((-24.6, -3.5, 24.6, -3.5), (24.6, -3.5, 24.6, 3.5), (24.6, 3.5, -24.6, 3.5), (-24.6, 3.5, -24.6, -3.5)):
        line(a, b, c, d, "F.CrtYd", 0.05)
    for a, b, c, d in ((-25.7, -4.6, -25.7, -7), (-24.6, -4.6, -25.7, -4.6), (-24.6, 3.1, -24.6, -4.6),
                       (-23.7, 4, 23.7, 4), (24.6, -4.6, 25.7, -4.6), (24.6, 3.1, 24.6, -4.6), (25.7, -4.6, 25.7, -7)):
        if not outline:  # the outline variant shows the real board edge instead
            line(a, b, c, d, "F.Fab", 0.1)
    if not outline:
        o.append('  (fp_arc (start -23.7 4) (mid -24.336396 3.736396) (end -24.6 3.1) (stroke (width 0.1) (type solid)) (layer "F.Fab"))')
        o.append('  (fp_arc (start 24.6 3.1) (mid 24.336396 3.736396) (end 23.7 4) (stroke (width 0.1) (type solid)) (layer "F.Fab"))')
    for n in range(1, 33):
        if n in (1, 32):  # VCC and GND fingers: wider and longer (first to mate)
            x, y, w, h = (-23.4 if n == 1 else 23.4), 0, 1.3, 6
        else:
            x, y, w, h = -21.75 + 1.5 * (n - 2), -0.25, 1, 5.5
        o.append(f'  (pad "{n}" connect rect (at {f(x)} {f(y)}) (size {f(w)} {f(h)}) (layers "F.Cu" "F.Mask"))')
    if outline:
        # DMG cart PCB outline in the same frame as the fingers. Dimensions from HDR's GB_Cartridge
        # (github.com/HDR/HDR_Gameboy): 49.4 mm tongue, 51.0 mm body, shell screw-post hole and the
        # shell-rib notch at the upper right. The shell's 2.2 mm locating-pin hole (0, -36.7) is left out
        # on purpose: that area is used by the RP2350 module, and the pin is cut off the shell instead.
        # Closed at the standard cart top (CART_TOP_Y). To let the board stick out of the shell (HW-X2),
        # move the top edge and its two corner arcs upward.
        E = "Edge.Cuts"
        def arc(sx, sy, mx, my, ex, ey, layer=E, w=0.1):
            o.append(f'  (fp_arc (start {f(sx)} {f(sy)}) (mid {f(mx)} {f(my)}) (end {f(ex)} {f(ey)}) '
                     f'(stroke (width {f(w)}) (type solid)) (layer "{layer}"))')
        line(-23.2, 3.95, 23.2, 3.95, E, 0.1)                     # bottom (connector) edge
        arc(23.2, 3.95, 24.2607, 3.5107, 24.7, 2.45)              # tongue corners, r = 1.5
        arc(-24.7, 2.45, -24.2607, 3.5107, -23.2, 3.95)
        line(24.7, 2.45, 24.7, -4.6, E, 0.1)                       # tongue sides
        line(-24.7, 2.45, -24.7, -4.6, E, 0.1)
        arc(24.7, -4.6, 24.7732, -4.7768, 24.95, -4.85)           # shoulder, r = 0.25 then 0.5
        arc(-24.95, -4.85, -24.7732, -4.7768, -24.7, -4.6)
        line(24.95, -4.85, 25.0, -4.85, E, 0.1)
        line(-25.0, -4.85, -24.95, -4.85, E, 0.1)
        arc(25.0, -4.85, 25.3536, -4.9964, 25.5, -5.35)
        arc(-25.5, -5.35, -25.3536, -4.9964, -25.0, -4.85)
        line(-25.5, -5.35, -25.5, CART_TOP_Y + 1.0, E, 0.1)       # left side
        arc(-25.5, CART_TOP_Y + 1.0, -25.2071, CART_TOP_Y + 0.2929, -24.5, CART_TOP_Y)  # top-left, r = 1
        line(-24.5, CART_TOP_Y, 20.45, CART_TOP_Y, E, 0.1)        # top edge
        arc(20.45, CART_TOP_Y, 21.1571, CART_TOP_Y + 0.2929, 21.45, CART_TOP_Y + 1.0)  # top-right, r = 1
        line(25.5, -5.35, 25.5, -53.95, E, 0.1)                    # right side up to the notch
        arc(25.5, -53.95, 25.3536, -54.3036, 25.0, -54.45)
        line(25.0, -54.45, 21.95, -54.45, E, 0.1)
        arc(21.95, -54.45, 21.5964, -54.5964, 21.45, -54.95)
        line(21.45, -54.95, 21.45, CART_TOP_Y + 1.0, E, 0.1)       # notch side
        o.append(f'  (fp_circle (center 0 -11.7) (end 3.65 -11.7) (stroke (width 0.1) (type solid)) (fill none) (layer "{E}"))')
        D = "Dwgs.User"
        line(-25.5, -6.8, 25.5, -6.8, D, 0.12)
        for txt, y in (("Standard DMG cart PCB outline (fits a stock shell)", CART_TOP_Y + 2.5),
                       ("Shell screw post (7.3 mm)", -16.2),
                       ("Shell lip / insertion line", -5.6)):
            o.append(f'  (fp_text user "{txt}" (at 0 {f(y)}) (layer "{D}") (effects (font (size 0.8 0.8) (thickness 0.12))))')
        o[2] = ('  (descr "Game Boy DMG cartridge: 32 edge fingers (1.5 mm pitch, from Gekkio gekkio-kicad-libs, '
                'CC-BY 4.0) plus the cart PCB outline and shell holes (dimensions from HDR/HDR_Gameboy GB_Cartridge). '
                'Closed outline: the full standard DMG cart PCB.")')
    o.append(")")
    with open(os.path.join(HERE, f"{LIB}.pretty", f"{name}.kicad_mod"), "w") as fh:
        fh.write("\n".join(o) + "\n")


def write_arduinoboy_footprints():
    """Footprints reused from the Arduinoboy Pro v2 board (ArduinoboyProv2.brd, Eagle), which PCBWay built
    and assembled with these exact parts. Converted from Eagle (y up) to KiCad (y down); pads with Eagle
    rotation R90/R270 have width/height swapped."""
    def fp(name, descr, tags, attr, pads, fab, silk, crt, holes=(), ref_y=-3, val_y=3):
        o = [f'(footprint "{name}" (version 20221018) (generator "pcbnew")',
             '  (layer "F.Cu")', f'  (descr "{descr}")', f'  (tags "{tags}")', f'  (attr {attr})',
             f'  (fp_text reference "REF**" (at 0 {f(ref_y)}) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))',
             f'  (fp_text value "{name}" (at 0 {f(val_y)}) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))',
             '  (fp_text user "${REFERENCE}" (at 0 0) (layer "F.Fab") (effects (font (size 0.5 0.5) (thickness 0.08))))']
        for layer, w, segs in (("F.Fab", 0.1, fab), ("F.SilkS", 0.12, silk), ("F.CrtYd", 0.05, crt)):
            for x1, y1, x2, y2 in segs:
                o.append(f'  (fp_line (start {f(x1)} {f(y1)}) (end {f(x2)} {f(y2)}) (stroke (width {f(w)}) (type solid)) (layer "{layer}"))')
        for num, x, y, w, h, shape in pads:
            rr = " (roundrect_rratio 0.25)" if shape == "roundrect" else ""
            o.append(f'  (pad "{num}" smd {shape} (at {f(x)} {f(y)}) (size {f(w)} {f(h)}) '
                     f'(layers "F.Cu" "F.Paste" "F.Mask"){rr})')
        for x, y, d in holes:
            o.append(f'  (pad "" np_thru_hole circle (at {f(x)} {f(y)}) (size {f(d)} {f(d)}) (drill {f(d)}) '
                     '(layers "*.Cu" "*.Mask"))')
        o.append(")")
        with open(os.path.join(HERE, f"{LIB}.pretty", f"{name}.kicad_mod"), "w") as fh:
            fh.write("\n".join(o) + "\n")

    def box(x1, y1, x2, y2):
        return [(x1, y1, x2, y1), (x2, y1, x2, y2), (x2, y2, x1, y2), (x1, y2, x1, y1)]

    # TLP2361: SO-6 body, 5 leads (pin 2 absent), 1.27 mm pitch. Pin 1 top-left.
    fp("SO-6_TLP2361", "Toshiba SO6 (5-lead) optocoupler, TLP2361/TLP2366. Land pattern from Arduinoboy Pro v2.",
       "SO6 TLP2361 optocoupler", "smd",
       [("1", -2.9, -1.27, 1.7, 0.8, "rect"), ("3", -2.9, 1.27, 1.7, 0.8, "roundrect"),
        ("4", 2.9, 1.27, 1.7, 0.8, "roundrect"), ("5", 2.9, 0, 1.7, 0.8, "roundrect"),
        ("6", 2.9, -1.27, 1.7, 0.8, "roundrect")],
       box(-2.275, -1.85, 2.275, 1.85),
       [(-2.275, -1.85, 2.275, -1.85), (-2.275, 1.85, 2.275, 1.85), (-2.275, -0.6, -2.275, 0.6),
        (-3.75, -2.2, -2.0, -2.2)],
       box(-4.0, -2.1, 4.0, 2.1), ref_y=-3.0, val_y=3.0)

    # PJ-327C-4A: SMD 3.5 mm TRS jack. Plug opening faces -X; the nose (x -2.5..0) overhangs the board edge,
    # so put the origin on the board edge. Pad 1 = sleeve, 2 = tip, 3 = ring, 4 = unused (Arduinoboy Pro).
    fp("Jack_3.5mm_PJ-327C-4A", "Hroparts PJ-327C-4A SMD 3.5 mm TRS jack (LCSC C145813). Pads: 1 sleeve, 2 tip, "
       "3 ring, 4 unused. Origin = board edge; nose overhangs to -2.5 mm. From Arduinoboy Pro v2.",
       "audio jack 3.5mm TRS MIDI PJ-327C", "smd",
       [("1", 2.05, 3.475, 1.8, 2.55, "roundrect"), ("2", 8.95, 3.475, 1.8, 2.55, "roundrect"),
        ("3", 4.8, -3.475, 1.8, 2.55, "roundrect"), ("4", 10.6, -3.275, 1.8, 2.95, "roundrect")],
       box(0, -3, 11.8, 3) + box(-2.5, -2.5, 0, 2.5),
       [(0, -3, 3.65, -3), (6.03, -3, 9.37, -3), (11.8, -3, 11.8, 3), (11.8, 3, 10.16, 3), (7.78, 3, 3.18, 3),
        (0.95, 3, 0, 3), (0, 3, 0, -3)],
       box(-2.75, -5.0, 12.05, 5.0),
       holes=[(2.5, 0, 1.65), (8.5, 0, 1.7)], ref_y=-6.0, val_y=6.0)


def write_txs_bypass_footprint():
    """KiCad's TSSOP-20_4.4x6.5mm_P0.65mm plus a solder-bridge pad pair per TXS0108E channel under the body.

    A1..A8 (pins 1, 3-9) sit directly opposite B1..B8 (pins 20, 18-12). For each channel a copper strip,
    covered by solder mask, runs inward from the A pin and from the B pin to two small exposed pads with a
    0.4 mm gap between them. With U2 removed, a blob of solder across each gap connects An to Bn. The gaps
    alternate left/right of centre so neighbouring channels' exposed pads are not next to each other.
    """
    src = open(os.path.join(HERE, "fp_cache", "Package_SO.pretty", "TSSOP-20_4.4x6.5mm_P0.65mm.kicad_mod")).read()
    src = src.replace('(footprint "TSSOP-20_4.4x6.5mm_P0.65mm"', '(footprint "TSSOP-20_TXS0108E_Bypass"', 1)
    src = src.replace('(descr "', '(descr "TXS0108E with under-body bypass solder bridges (remove U2, bridge the 8 pad '
                      'pairs to connect An-Bn). Based on ', 1)
    body = src.rstrip()
    assert body.endswith(")")
    body = body[:-1]
    inner = 2.8625 - 1.475 / 2 + 0.075   # strips start just inside the pin pads (overlap 0.075)
    spot_w, spot_h, strip_w = 0.5, 0.35, 0.25
    pads = []
    for k, (a, b) in enumerate(zip([1, 3, 4, 5, 6, 7, 8, 9], [20, 18, 17, 16, 15, 14, 13, 12])):
        y = -2.925 + 0.65 * (a - 1)
        assert abs(y - (-2.925 + 0.65 * (20 - b))) < 1e-9
        g = -1.0 if k % 2 == 0 else 1.0
        ax, bx = g - 0.45, g + 0.45
        for num, x0, x1, spot in ((a, -inner, ax, ax), (b, bx, inner, bx)):
            pads.append(f'\t(pad "{num}" smd rect (at {f((x0 + x1) / 2)} {f(y)}) (size {f(abs(x1 - x0))} {f(strip_w)}) '
                        '(layers "F.Cu"))')
            pads.append(f'\t(pad "{num}" smd rect (at {f(spot)} {f(y)}) (size {f(spot_w)} {f(spot_h)}) '
                        '(layers "F.Cu" "F.Mask"))')
    pads.append('\t(fp_text user "BYPASS: remove U2, bridge pads" (at 0 4.6) (layer "F.Fab") '
                '(effects (font (size 0.5 0.5) (thickness 0.08))))')
    with open(os.path.join(HERE, f"{LIB}.pretty", "TSSOP-20_TXS0108E_Bypass.kicad_mod"), "w") as fh:
        fh.write(body + "\n" + "\n".join(pads) + "\n)\n")


PJ327 = "mgb:Jack_3.5mm_PJ-327C-4A"


def part_key(val, fpn):
    """Interchangeable stock item: both MIDI jacks are the same PJ-327C-4A part."""
    return ("PJ-327C-4A", fpn) if fpn == PJ327 else (val, fpn)


# Parts taken from the user's own Arduinoboy Pro v2 instead of bought. The user chose (2026-11-19) to buy
# everything else new; the TLP2361 and the PJ-327C-4A jack are sourced outside the Digi-Key order.
DONOR = {
    ("TLP2361", "mgb:SO-6_TLP2361"): 1,
    ("PJ-327C-4A", PJ327): 2,
}

# Everything else is bought, Digi-Key preferred. Digi-Key numbers are the cut-tape ones, checked in stock
# (2026-11-19); a bare MPN makes Digi-Key pick a full reel or report a duplicate, so fill them all in.
BUY = {  # part key -> (manufacturer, MPN, Digi-Key PN, note)
    ("Core2350B2", "mgb:Waveshare_Core2350B2"): ("Waveshare", "Core2350B2", "", "buy from Waveshare (+ FPC USB adapter)"),
    ("TXS0108EPWR", "mgb:TSSOP-20_TXS0108E_Bypass"): ("Texas Instruments", "TXS0108EPWR", "296-23011-1-ND",
                                                     "lifted off Amazon breakout boards (marked YF08E)"),
    ("BSS138", "Package_TO_SOT_SMD:SOT-23"): ("onsemi", "BSS138", "BSS138CT-ND", ""),
    ("BAV99", "Package_TO_SOT_SMD:SOT-23"): ("onsemi", "BAV99LT1G", "BAV99LT1GOSCT-ND", ""),
    ("SS14", "Diode_SMD:D_SMA"): ("onsemi", "SS14", "SS14CT-ND", ""),
    ("4x330R", "Resistor_SMD:R_Array_Convex_4x0603"): ("Panasonic", "EXB-38V331JV", "Y9331CT-ND",
                                                      "4 x 0603 elements in a 1206 convex body, isolated"),
    ("330", "Resistor_SMD:R_0603_1608Metric"): ("Yageo", "RC0603FR-07330RL", "", ""),
    ("5.1k", "Resistor_SMD:R_0603_1608Metric"): ("Yageo", "RC0603FR-075K1L", "311-5.10KHRCT-ND", ""),
    ("1k", "Resistor_SMD:R_0603_1608Metric"): ("Yageo", "RC0603FR-071KL", "311-1.00KHRCT-ND", ""),
    ("220", "Resistor_SMD:R_0603_1608Metric"): ("Yageo", "RC0603FR-07220RL", "311-220HRCT-ND", ""),
    ("100k", "Resistor_SMD:R_0603_1608Metric"): ("Yageo", "AC0603FR-07100KL", "311-100KLDCT-ND", ""),
    ("10k", "Potentiometer_SMD:Potentiometer_Bourns_TC33X_Vertical"): ("Bourns", "TC33X-2-103E", "TC33X-103ECT-ND", ""),
    ("10uF", "Capacitor_SMD:C_0805_2012Metric"): ("Taiyo Yuden", "TMK212BBJ106KG-T", "587-2985-1-ND",
                                                 "25 V X5R"),
    ("100nF", "Capacitor_SMD:C_0603_1608Metric"): ("KEMET", "C0603C104K5RACTU", "399-C0603C104K5RACTUCT-ND",
                                                  "50 V X7R"),
    ("10nF", "Capacitor_SMD:C_0603_1608Metric"): ("Murata", "GRT1885C1H103JA02D", "490-GRT1885C1H103JA02DCT-ND", "C0G, audio filter"),
    ("1uF", "Capacitor_SMD:C_1210_3225Metric"): ("Wurth Elektronik", "885012209047", "732-7744-1-ND", "X7R 50 V: ~1.65 V DC bias, little capacitance loss"),
    # 330 uF / 10 V polymer tantalum is only stocked in the 4.3 mm X case; HW-P4 allows 220-330 uF, so the
    # 220 uF / 10 V D case (7343-31, within the 3.1 mm limit) is ordered for these footprints.
    ("330uF 10V", "Capacitor_Tantalum_SMD:CP_EIA-7343-31_Kemet-D"): ("KEMET", "T520D227M010ATE018", "399-4045-1-ND",
                                                                      "optional hold-up: 220 uF 10 V polymer tantalum, D case (7343-31)"),
}


ORDER_BOARDS = 3   # boards to buy for (OSH Park makes them in threes)
ORDER_DNP = False  # also order the parts that are not fitted by default (the hold-up caps: ~$2 each, skipped)
ORDER_ELSEWHERE = {("TXS0108EPWR", "mgb:TSSOP-20_TXS0108E_Bypass")}  # bought outside Digi-Key
ORDER_SPARES = {   # extra per line beyond ORDER_BOARDS' worth: small parts get lost
    ("10uF", "Capacitor_SMD:C_0805_2012Metric"): 2,
    ("100nF", "Capacitor_SMD:C_0603_1608Metric"): 8,
    ("10nF", "Capacitor_SMD:C_0603_1608Metric"): 4,
    ("1uF", "Capacitor_SMD:C_1210_3225Metric"): 1,
    ("SS14", "Diode_SMD:D_SMA"): 1,
    ("BAV99", "Package_TO_SOT_SMD:SOT-23"): 2,
    ("BSS138", "Package_TO_SOT_SMD:SOT-23"): 2,
    ("5.1k", "Resistor_SMD:R_0603_1608Metric"): 13,  # 25 costs less than 20
    ("220", "Resistor_SMD:R_0603_1608Metric"): 7,
    ("1k", "Resistor_SMD:R_0603_1608Metric"): 16,  # 25 costs less than 20
    ("100k", "Resistor_SMD:R_0603_1608Metric"): 7,
    ("4x330R", "Resistor_SMD:R_Array_Convex_4x0603"): 2,
    ("10k", "Potentiometer_SMD:Potentiometer_Bourns_TC33X_Vertical"): 1,
}


def write_digikey_order(rows):
    """mgb_digikey_order.csv: parts to buy for ORDER_BOARDS boards plus spares (and the not-fitted parts if
    ORDER_DNP), in Digi-Key BOM Manager upload format (map the columns on upload; Digi-Key matches on
    Manufacturer Part Number when the Digi-Key number is blank)."""
    import csv
    path = os.path.join(HERE, f"{PROJECT}_digikey_order.csv")
    lines = []
    for (dnp, val, fpn), refs, buy in rows:
        if not buy or (dnp and not ORDER_DNP):
            continue
        mfr, mpn, dk, note = BUY[part_key(val, fpn)]
        if mfr == "Waveshare" or part_key(val, fpn) in ORDER_ELSEWHERE:
            continue   # not a Digi-Key part
        qty = buy * ORDER_BOARDS + ORDER_SPARES.get(part_key(val, fpn), 0)
        desc = f"{val} {fpn.split(':')[-1]}" + (f" ({note})" if note else "")
        lines.append([qty, mpn, mfr, dk, " ".join(refs), desc])
    with open(path, "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["Quantity", "Manufacturer Part Number", "Manufacturer", "Digi-Key Part Number",
                    "Customer Reference", "Description"])
        w.writerows(lines)


def write_bom():
    import csv, re
    rows = {}
    for i in INSTS:
        if i.sym in ("TestPoint", "SolderJumper_Open", "GB_Cart_Edge"):
            continue
        rows.setdefault((i.dnp, i.value, i.fp), set()).add(i.ref)
    def nk(r):
        m = re.match(r"([A-Z]+)(\d+)", r); return (m.group(1), int(m.group(2)))
    left = dict(DONOR)  # donor parts go to fitted lines first, then to DNP lines
    order = sorted(rows.items(), key=lambda kv: (kv[0][0], nk(min(kv[1], key=nk))))
    order_rows = []
    with open(os.path.join(HERE, f"{PROJECT}_bom.csv"), "w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["Qty", "Designators", "Value", "Footprint", "Fitted", "From Arduinoboy", "To buy",
                    "Manufacturer", "MPN", "Digi-Key PN", "Note"])
        for (dnp, val, fpn), refs in order:
            refs = sorted(refs, key=nk)
            k = part_key(val, fpn)
            take = min(len(refs), left.get(k, 0))
            left[k] = left.get(k, 0) - take
            buy = len(refs) - take
            mfr, mpn, dk, note = BUY.get(k, ("", "", "", "")) if buy else ("", "", "", "")
            if buy and k not in BUY:
                raise SystemExit(f"BOM: no purchase info for {val} {fpn} ({' '.join(refs)})")
            w.writerow([len(refs), " ".join(refs), val, fpn.split(":")[-1], "DNP" if dnp else "yes",
                        take or "", buy or "", mfr, mpn, dk, note])
            order_rows.append(((dnp, val, fpn), refs, buy))
    write_digikey_order(order_rows)


# Net classes and board rules (written into the .kicad_pro; KiCad fills in any setting not given here).
# Fab capability assumed: 0.15 mm track/space, 0.3 mm drill (standard JLCPCB/PCBWay 2-layer).
NETCLASSES = [  # name, track, clearance, via diameter, via drill
    ("Default", 0.2, 0.2, 0.6, 0.3),
    ("Power", 0.5, 0.2, 0.8, 0.4),
]
NETCLASS_PATTERNS = [("Power", n) for n in ("GND", "+5V_CART", "VBUS", "+3V3")]


def write_project():
    import json
    classes = []
    for name, tw, cl, vd, vdr in NETCLASSES:
        classes.append({"name": name, "clearance": cl, "track_width": tw, "via_diameter": vd, "via_drill": vdr,
                        "microvia_diameter": 0.3, "microvia_drill": 0.1, "diff_pair_width": 0.2,
                        "diff_pair_gap": 0.25, "diff_pair_via_gap": 0.25, "wire_width": 6, "bus_width": 12,
                        "line_style": 0, "pcb_color": "rgba(0, 0, 0, 0.000)",
                        "schematic_color": "rgba(0, 0, 0, 0.000)"})
    pro = {"meta": {"filename": f"{PROJECT}.kicad_pro", "version": 1},
           "sheets": [[ROOT_UUID, "Root"]], "text_variables": {},
           "board": {"design_settings": {
               "rules": {"min_clearance": 0.15, "min_track_width": 0.15, "min_via_diameter": 0.5,
                         "min_via_annular_width": 0.1, "min_through_hole_diameter": 0.3,
                         "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25,
                         "min_copper_edge_clearance": 0.3, "min_silk_clearance": 0.0},
               "track_widths": [0.0, 0.2, 0.3, 0.5],
               "via_dimensions": [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.6, "drill": 0.3},
                                  {"diameter": 0.8, "drill": 0.4}]}},
           "net_settings": {"meta": {"version": 3}, "classes": classes,
                            "netclass_patterns": [{"netclass": c, "pattern": p} for c, p in NETCLASS_PATTERNS]}}
    with open(os.path.join(HERE, f"{PROJECT}.kicad_pro"), "w") as fh:
        json.dump(pro, fh, indent=2)
        fh.write("\n")


def write_netlist():
    pin_info = {}
    for inst in INSTS:
        for p in SYMBOLS[inst.sym]["pins"]:
            if p[0] == inst.unit:
                pin_info[(inst.ref, p[1])] = (p[2], p[3])
    comps = {}
    for inst in INSTS:
        comps.setdefault(inst.ref, inst)
    o = ["(export (version \"E\")",
         f"  (design (source {q(PROJECT + '.kicad_sch')}) (date {q(DATE)}) (tool \"gen_kicad.py (KiCad netlist E)\")",
         f"    (sheet (number \"1\") (name \"/\") (tstamps \"/\")",
         f"      (title_block (title {q(TITLE)}) (company) (rev {q(REV)}) (date {q(DATE)}) (source {q(PROJECT + '.kicad_sch')}))))",
         "  (components"]

    def refkey(r):
        import re
        m = re.match(r"([A-Z]+)(\d+)", r)
        return (m.group(1), int(m.group(2)))

    for ref in sorted(comps, key=refkey):
        i = comps[ref]
        o.append(f"    (comp (ref {q(ref)})")
        o.append(f"      (value {q(i.value)})")
        o.append(f"      (footprint {q(i.fp)})")
        o.append(f"      (datasheet \"~\")")
        o.append(f"      (description {q(i.desc)})")
        o.append(f"      (fields (field (name \"Footprint\") {q(i.fp)}) (field (name \"Datasheet\") \"~\") "
                 f"(field (name \"Description\") {q(i.desc)})" + (f" (field (name \"LCSC\") {q(i.lcsc)})" if i.lcsc else "") + ")")
        o.append(f"      (libsource (lib {q(LIB)}) (part {q(i.sym)}) (description {q(SYMBOLS[i.sym]['desc'])}))")
        if i.dnp:
            o.append("      (property (name \"dnp\") (value \"\"))")
        o.append(f"      (property (name \"Sheetname\") (value \"Root\"))")
        o.append(f"      (property (name \"Sheetfile\") (value {q(PROJECT + '.kicad_sch')}))")
        o.append(f"      (sheetpath (names \"/\") (tstamps \"/\"))")
        o.append(f"      (tstamps {q(i.uuid)}))")
    o.append("  )")
    o.append("  (nets")
    code = 0
    for name in sorted(final_nets, key=lambda n: (n.startswith("/"), n)):
        code += 1
        o.append(f"    (net (code {q(code)}) (name {q(name)})")
        for ref, num in final_nets[name]:
            pname, ptype = pin_info[(ref, num)]
            o.append(f"      (node (ref {q(ref)}) (pin {q(num)}) (pinfunction {q(pname)}) (pintype {q(ptype)}))")
        o[-1] += ")"
    # unconnected pins, as KiCad emits them
    for (ref, num), net in sorted(extracted.items(), key=lambda kv: (refkey(kv[0][0]), kv[0][1])):
        if net is None:
            code += 1
            pname, ptype = pin_info[(ref, num)]
            o.append(f"    (net (code {q(code)}) (name {q(f'unconnected-({ref}-{pname}-Pad{num})')})")
            o.append(f"      (node (ref {q(ref)}) (pin {q(num)}) (pinfunction {q(pname)}) (pintype {q(ptype)}+no_connect)))")
    o.append("  )")
    o.append(")")
    with open(os.path.join(HERE, f"{PROJECT}.net"), "w") as fh:
        fh.write("\n".join(o) + "\n")


write_schematic()
write_core_footprint()
write_edge_footprint()
write_edge_footprint(outline=True)
write_arduinoboy_footprints()
write_txs_bypass_footprint()
write_symlib()
write_project()
write_netlist()
write_bom()

n_comp = len({i.ref for i in INSTS})
print(f"OK: {n_comp} components, {len(final_nets)} nets, "
      f"{sum(1 for v in extracted.values() if v is None)} no-connect pins, "
      f"{len(WIRES)} wires, {len(LABELS)} labels, {len(POWER_INSTS)} power symbols")
