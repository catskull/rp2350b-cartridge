# Doom on the mGB cart

Shareware Doom runs on the cart's RP2350 and uses the Game Boy as its screen, speaker and buttons. It's based on
[rp2040-doom](https://github.com/kilograham/rp2040-doom) (GPL-2.0; submodule, with our changes in
`patches/rp2040-doom-gameboy.patch`). Close JP1 for VIN sound.

- **Game Boy Color / Analogue Pocket in GBC mode:** 160x144 in color (8 palettes, one per tile), ~20 fps.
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
`a` palettes and attribute map, `+`/`-` audio gain, `r` reset the Game Boy.

## How it works

- `src/gb_cart.c`: the bus engine (from the bring-up firmware) plus PIO write capture, the frame request interrupt
  on core 1, VIN audio from Doom's mixer (PWM, 49716 Hz, dither + noise shaping), cart VCC watch, diagnostics.
- `src/gb_video.c`: rp2040-doom's `i_video.c` with the VGA output replaced. Each frame is composed line by line,
  scaled to 160 pixels wide, and turned into 360 tiles plus a CGB attribute map (one of 8 color ramps per tile).
  In a level, the cart draws its own HUD in place of Doom's status bar.
- `gbrom/doom_gb.asm`: the Game Boy side. It requests frames, copies them with HBlank DMA into the VRAM bank
  that isn't on screen, flips in VBlank, and sends the buttons. On a DMG it requests half-height frames instead
  and copies them with the CPU (stack pointer aimed at the cart, 10 bytes per HBlank plus VBlank bursts) into one of
  two tile sets, while moving SCY every line so each background line shows twice.
