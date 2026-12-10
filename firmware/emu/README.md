# mGB cart Game Boy emulator

A Game Boy game runs in an emulator on the cart's RP2350
([Peanut-GB](https://github.com/deltabeard/Peanut-GB) + minigb_apu, MIT), and the real Game Boy is its screen,
speaker and buttons. The real Game Boy draws the game natively: full 160x144 at 60 fps, on a DMG, GBC or
Analogue Pocket (the display ROM is DMG-only, so colour consoles use their DMG compatibility palettes).

## Build and flash

```sh
./build.sh                      # default game: Libbet and the Magic Floor (zlib licence), downloaded to roms/
./build.sh path/to/game.gb      # any DMG game: ROM only, MBC1, MBC2, MBC3, MBC5
```

Output `build/mgb_emu.uf2`. Flash by opening the console at 1200 baud (reboots into BOOTSEL) or by holding
BOOTSEL while plugging in, then copying the UF2 to the RP2350 drive. Game ROMs are not part of the repository.

## How the display works

The cart does not send pixels. After each emulated frame it writes a small Game Boy program into cart memory
(`make_program()` in `main.c`) that brings the real Game Boy's video state up to date:

- the VRAM bytes that changed since the last program, as `ld hl` / `ld a` / `ld [hl+],a`, within a VBlank
  cycle budget (anything left over goes in the next frame);
- the sprites, by OAM DMA straight from cart memory (`$3E00`);
- the LCD, scroll, window and palette registers for line 0;
- one STAT handler for every line where the game changed one of those registers mid-frame (taken from the
  emulator's per-line register values): Super Mario Land's fixed status bar, windows, wave effects.

When the game has its LCD off (loading) or too much changed at once, the program turns the real LCD off and
copies the whole 8 KB VRAM instead (`Bulk`). The display ROM (`gbrom/native.asm`) only runs program n in its
VBlank and jumps to the program's line handlers on LY = LYC; then it writes `$3000` = n, and the cart emulates
the next frame and writes program n + 1. The emulator therefore runs in lockstep with the real Game Boy.

Buttons: written to `$2000` on every change. Sound: the emulated APU at 32768 Hz, on VIN, with the playback rate
trimmed to the real Game Boy's frame rate.

## Boot logo

`gbrom/logo.txt` (48 x 8, `#` = black) replaces the Nintendo logo in the boot animation. The boot ROM reads the
header logo twice: once to draw it, then ~2 s later to check it (a mismatch locks the console). The cart serves
the custom logo for the first 700 ms after the start and the real one after that. The Analogue Pocket checks the
logo itself ~31 ms after power-on, after reading `7F08`, `7F09`, `7F03`, `7FFF`; the cart watches the address bus
in that window and puts the real logo back as soon as it sees a ROM read past the header, which a boot ROM never
does. (The Pocket doesn't show the cartridge logo.)

## Console

`s` status (emulation time, VRAM bytes written, line handlers, full copies, audio, boot logo), `+`/`-` volume,
`r` reset the game, `R` reset the Game Boy, `t` address-bus trace after the last start, `l` last crash, `h` help.

## Not done

Saves are not kept across power cycles; GBC-only games (Peanut-GB emulates the DMG); mid-frame VRAM / OAM
changes (only registers are mirrored per line).
