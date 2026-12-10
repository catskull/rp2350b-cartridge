#!/usr/bin/env python3
"""Tile set for the gamepad ROM: 256 tiles, 2bpp, written to build/tiles.bin.

  0-31    graphics (below)
  32-127  ASCII, from font8x8_basic.h (public domain, Daniel Hepper / IBM VGA)
  128-255 the same 128 tiles inverted (color c -> 3 - c): the cart sets bit 7 to highlight a cell
"""
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

# 8x8, one character per pixel: ' ' color 0 (background), '+' 1, '*' 2, '#' 3 (text)
GRAPHICS = {
    1: [  # meter segment, off
        "        ",
        " ++++++ ",
        " +    + ",
        " +    + ",
        " +    + ",
        " +    + ",
        " ++++++ ",
        "        "],
    2: [  # meter segment, on
        "        ",
        " ###### ",
        " #****# ",
        " #****# ",
        " #****# ",
        " #****# ",
        " ###### ",
        "        "],
    3: [  # meter segment, near full scale
        "        ",
        " ###### ",
        " ###### ",
        " ###### ",
        " ###### ",
        " ###### ",
        " ###### ",
        "        "],
    4: [  # up
        "        ",
        "   ##   ",
        "  ####  ",
        " ###### ",
        "########",
        "   ##   ",
        "   ##   ",
        "        "],
    5: [  # down
        "        ",
        "   ##   ",
        "   ##   ",
        "########",
        " ###### ",
        "  ####  ",
        "   ##   ",
        "        "],
    6: [  # left
        "   #    ",
        "  ##    ",
        " ###### ",
        "####### ",
        " ###### ",
        "  ##    ",
        "   #    ",
        "        "],
    7: [  # right
        "    #   ",
        "    ##  ",
        " ###### ",
        " #######",
        " ###### ",
        "    ##  ",
        "    #   ",
        "        "],
    8: [  # rule
        "        ",
        "        ",
        "        ",
        "++++++++",
        "        ",
        "        ",
        "        ",
        "        "],
    9: [  # solid
        "########",
        "########",
        "########",
        "########",
        "########",
        "########",
        "########",
        "########"],
}

COLOR = {" ": 0, "+": 1, "*": 2, "#": 3}


def font():
    src = (HERE / "font8x8_basic.h").read_text()
    rows = re.findall(r"\{\s*((?:0x[0-9A-Fa-f]{2},?\s*){8})\}", src)
    assert len(rows) == 128, len(rows)
    out = []
    for r in rows:
        bytes8 = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", r)]
        # font8x8: bit 0 is the leftmost pixel
        out.append([[3 if b >> x & 1 else 0 for x in range(8)] for b in bytes8])
    return out


def encode(px):
    data = bytearray()
    for row in px:
        lo = hi = 0
        for x, c in enumerate(row):
            lo |= (c & 1) << (7 - x)
            hi |= (c >> 1) << (7 - x)
        data += bytes([lo, hi])
    return data


def main():
    glyphs = font()
    tiles = []
    for n in range(128):
        if n in GRAPHICS:
            px = [[COLOR[ch] for ch in row] for row in GRAPHICS[n]]
        elif n >= 32:
            px = glyphs[n]
        else:
            px = [[0] * 8 for _ in range(8)]
        tiles.append(px)
    tiles += [[[3 - c for c in row] for row in t] for t in tiles]
    out = Path(sys.argv[1])
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(b"".join(encode(t) for t in tiles))


if __name__ == "__main__":
    main()
