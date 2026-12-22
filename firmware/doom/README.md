# Doom on the mGB cart

Shareware Doom runs on the cart's RP2350 and uses the Game Boy as its screen, speaker and buttons. It's based on
[rp2040-doom](https://github.com/kilograham/rp2040-doom) (GPL-2.0; submodule, with our changes in
`patches/rp2040-doom-gameboy.patch`). Close JP1 for VIN sound.

Licence: the patch and `src/gb_video.c` are derived from rp2040-doom and stay GPL-2.0-or-later (`COPYING`), and so
is the built firmware. The other files here are Unlicense, like the rest of the repository.

- **Game Boy Color / Analogue Pocket in GBC mode:** 160x144 hi-color (3 palettes of 4 colors for every line),
  ~30 fps, Doom's own status bar.
- **DMG / Pocket in GB mode:** 160x72 grayscale with every line shown twice; the HUD shows numbers only.

## Build and flash

```sh
./build.sh          # applies the patch, builds gbrom/ (RGBDS) and build/src/doom_tiny_gb.uf2
```

Copy the UF2 to the RP2350 drive. BOOTSEL works, or a 1200 baud touch on the console port: the firmware keeps
USB up for 2 s at every boot, so it can always be reflashed. To change rp2040-doom, edit inside the submodule, then
`git -C rp2040-doom diff > patches/rp2040-doom-gameboy.patch`.

## Controls

| Button | In game | In menus |
|---|---|---|
| D-pad | move / turn (always run) | navigate |
| A | fire | select, "yes" |
| B | use (doors, switches) | back, "no" |
| Start | menu | close menu |
| Select (hold) | strafe with left / right | |
| Select + A | next weapon | |
| Select + B | automap | |

## Console (USB serial)

`s` status (frames, render time, buttons, cart VCC), `l` last reboot (watchdog / fault) and boot stages,
`a` line palettes and attribute map, `+`/`-` audio gain, `r` reset the Game Boy.

## How it works

- `src/gb_cart.c`: the bus engine (from the bring-up firmware) plus PIO write capture, two interrupts on core 1
  (one empties the write FIFO at once, a lower one serves the frame requests), VIN audio from Doom's mixer (PWM,
  49716 Hz, dither + noise shaping), cart VCC watch, diagnostics. CGB frames are rendered one ahead in private RAM
  and published on request: tiles + attributes into buffer n & 1, line palettes into one of 3 palette buffers.
- `src/gb_video.c`: rp2040-doom's `i_video.c` with the VGA output replaced. Each frame is composed line by line
  and scaled to 160x144. CGB: each tile row's 20 tiles are grouped into 3 color channels (k-means on the tile
  means); for every line and channel, 4 colors are the means of 4 brightness bands of its pixels, and each
  pixel takes the nearest. The RP2350 runs at 250 MHz (1.20 V, flash at clk_sys / 3) so this keeps up at 30 fps. DMG: 160x72
  grayscale, and in a level a small number HUD in place of the status bar (unreadable at that size).
- `gbrom/doom_gb.asm`: the Game Boy side. CGB: double speed, and in every HBlank one HBlank-DMA block of the next
  frame (into the VRAM bank not on screen) followed by the next line's 3 palettes (24 bytes); 70 GDMA blocks in
  each VBlank; a new frame every 2 Game Boy frames, flipped in VBlank. HBlanks are polled (an HBlank DMA block
  due while the CPU is halted is skipped). On a DMG it requests half-height frames instead
  and copies them with the CPU (stack pointer aimed at the cart, 10 bytes per HBlank plus VBlank bursts) into one of
  two tile sets, while moving SCY every line so each background line shows twice.
