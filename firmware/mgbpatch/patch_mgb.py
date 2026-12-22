#!/usr/bin/env python3
"""Binary-patch mGB 1.3.3 to read MIDI from the cart register interface (SPEC 7.2, build path MGB-5 (c)).

  python3 patch_mgb.py [--vin] [in.gb] [out.gb]
      defaults: ../roms/mGB_1_3_3.gb -> build/mGB_1_3_3_cart.gb (or build/mGB_1_3_3_cart_vin.gb with --vin)
      The default input is downloaded from trash80's mGB repository (GPL-2.0, https://github.com/trash80/mGB)
      the first time and checked against its SHA-256. It is not part of this repository.

MGB-1: _asmUpdateMidiBuffer (2DFF) is called once per main-loop pass and takes one byte from the link-port
       ring buffer. Its first 4 bytes become a jump to a hook in unused bank-1 space (7E00), which reads the
       cart MIDI register (7FF0). A byte other than FD goes straight to mGB's own byte handler (2E13, the
       "bit 7,a" after the ring-buffer load, with bc pushed as it expects). FD (empty) runs the replaced
       instructions and carries on into the original ring-buffer code, so link-port / Arduinoboy MIDI still
       works (MGB-2: the SIO interrupt is untouched).
MGB-4: the on-screen version (versionnumber[7], blank in 1.3.3) gets a "C" for cart ("V" for the VIN build).
MGB-3: only with --vin: the one NR50 write (main(), 2778: ld a,#0x77) becomes FF, mixing cart VIN into both
       outputs. It is a separate ROM because with the VIN jumper (JP1) open the pin floats and mixing it in
       only adds noise.

Addresses come from mGB.map / mGB.lst in trash80's mGB_1_3_3-source.zip; every patched site is checked
against the expected original bytes first.
"""
import hashlib
import os
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
MGB_URL = "https://raw.githubusercontent.com/trash80/mGB/197b3b596064fbbbd1e2038bb829601c30c2c14e/Releases/mGB_1_3_3.gb"
MGB_SHA256 = "f1404637569a01481e3569bbb12fb55eb18bb426da9390611bc9f7bdc6d0563a"


def fetch_mgb(path):
    """Download mGB 1.3.3 to path (if it isn't there) and check it."""
    if not os.path.exists(path):
        print(f"downloading mGB 1.3.3 from {MGB_URL}")
        data = urllib.request.urlopen(MGB_URL, timeout=60).read()
        if hashlib.sha256(data).hexdigest() != MGB_SHA256:
            raise SystemExit("downloaded mGB ROM: SHA-256 mismatch")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

ROM_LEN = 0x10000
HOOK = 0x7E00                       # bank 1: data ends at 71A7, the rest is FF filler
UPDATE_MIDI = 0x2DFF                # _asmUpdateMidiBuffer
UPDATE_MIDI_CONT = 0x2E03           # after "push bc; ld hl,_midiDataWritePosition"
HANDLE_BYTE = 0x2E13                # "bit 7,a" with the byte in a
MIDI_POP, MIDI_EMPTY = 0x7FF0, 0xFD
TILE_C, TILE_V = 13, 32             # mGB font: 11 = A ("OCTAVE" = 25,13,30,11,32,15 in helpdata)
NR50_IMM = 0x2779                   # immediate of "ld a,#0x77" before "ldh (0x24),a" in main()


def le(v):
    return [v & 0xFF, v >> 8]


PATCHES = [
    # (address, original bytes, new bytes, what)
    (UPDATE_MIDI, [0xC5, 0x21, 0xA1, 0xC0],          # push bc / ld hl,_midiDataWritePosition (C0A1)
     [0xC3, *le(HOOK), 0x00],                         # jp HOOK / nop
     "hook _asmUpdateMidiBuffer"),
    (HANDLE_BYTE, [0xCB, 0x7F], [0xCB, 0x7F], "check: byte handler starts with bit 7,a"),
    (HOOK, [0xFF] * 16,
     [0xC5,                                           # push bc
      0xFA, *le(MIDI_POP),                            # ld a,(7FF0)
      0xFE, MIDI_EMPTY,                               # cp FD
      0xC2, *le(HANDLE_BYTE),                         # jp nz, handler
      0x21, 0xA1, 0xC0,                               # ld hl,_midiDataWritePosition
      0xC3, *le(UPDATE_MIDI_CONT),                    # jp back into the ring-buffer code
      0xFF],
     "cart MIDI hook"),
]


def find_version_blank(d):
    """versionnumber[7] = 0 in main(): ld de,#_versionnumber+7 (C83B) / ld a,#0x00 / ld (de),a."""
    pat = bytes([0x11, 0x3B, 0xC8, 0x3E, 0x00, 0x12])
    i = d.find(pat)
    if i < 0 or d.find(pat, i + 1) >= 0:
        raise SystemExit("version-number init not found exactly once")
    return i + 4                    # the immediate of ld a,#0x00


def main():
    args = sys.argv[1:]
    vin = "--vin" in args
    args = [a for a in args if a != "--vin"]
    src = args[0] if args else os.path.join(HERE, "..", "roms", "mGB_1_3_3.gb")
    if not args:
        fetch_mgb(src)
    dst = args[1] if len(args) > 1 else os.path.join(HERE, "build", f"mGB_1_3_3_cart{'_vin' if vin else ''}.gb")
    d = bytearray(open(src, "rb").read())
    if len(d) != ROM_LEN or d[0x147] != 0x02:
        raise SystemExit(f"{src}: not the 64 KB MBC1+RAM mGB 1.3.3 ROM")
    if (sum(d) - d[0x14E] - d[0x14F]) & 0xFFFF != (d[0x14E] << 8 | d[0x14F]):
        raise SystemExit(f"{src}: global checksum wrong, not an unmodified ROM")

    for addr, old, new, what in PATCHES:
        if list(d[addr:addr + len(old)]) != old:
            raise SystemExit(f"{what} at {addr:04X}: expected {bytes(old).hex(' ')}, "
                             f"found {d[addr:addr + len(old)].hex(' ')}")
        d[addr:addr + len(new)] = bytes(new)
        print(f"{addr:04X} {what}: {bytes(new).hex(' ')}")
    patches = PATCHES + ([(NR50_IMM - 1, [0x3E, 0x77, 0xE0, 0x24], [0x3E, 0xFF, 0xE0, 0x24],
                           "NR50 = FF (VIN to both outputs)")] if vin else [])
    for addr, old, new, what in patches[len(PATCHES):]:
        if list(d[addr:addr + len(old)]) != old:
            raise SystemExit(f"{what} at {addr:04X}: expected {bytes(old).hex(' ')}, "
                             f"found {d[addr:addr + len(old)].hex(' ')}")
        d[addr:addr + len(new)] = bytes(new)
        print(f"{addr:04X} {what}: {bytes(new).hex(' ')}")
    v = find_version_blank(d)
    d[v] = TILE_V if vin else TILE_C
    print(f"{v:04X} version marker: {'V' if vin else 'C'}")

    gsum = (sum(d) - d[0x14E] - d[0x14F]) & 0xFFFF   # header untouched, so only the global checksum changes
    d[0x14E], d[0x14F] = gsum >> 8, gsum & 0xFF
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    open(dst, "wb").write(d)
    print(f"wrote {dst} (global checksum {gsum:04X})")


if __name__ == "__main__":
    main()
