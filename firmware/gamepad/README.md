# mGB cart gamepad

The Game Boy as a USB game controller and speaker. Plug the cart's USB into a phone, tablet or computer: it
shows up as an audio output called **mGB Cart** (played through the Game Boy's speaker over VIN) and as a game
controller (the Game Boy's buttons).

## Build and flash

```sh
./build.sh                # needs RGBDS (brew install rgbds) and the Pico SDK / Arm toolchain (see build.sh)
```

Output `build/mgb_gamepad.uf2`. Flash it by opening the console at 1200 baud (reboots into BOOTSEL) or by
holding BOOTSEL while plugging in, then copying the UF2 to the RP2350 drive.

## How it works

- **Controller:** speaks the wired Nintendo Switch Pro Controller protocol (`procon.c`) with its VID/PID
  (057E:2009), because Apple's GameController framework (iOS, iPadOS, macOS) does not pick up generic HID
  gamepads. Hosts that know the Pro Controller (Apple, SDL / Steam, Android, Switch) see a controller; the
  device strings stay "mGB Cart". The handshake, subcommands and SPI flash reads (calibration, colors) are
  answered from a small image built in `procon_init()`.
- **Buttons:** A, B and the D-pad as themselves, Select = X, Start = Y. Console `k`: the D-pad also drives
  the left stick.
- **Audio:** the bring-up firmware's UAC2 speaker (`../bringup/usb_audio.c`): 48 kHz stereo mixed to mono,
  AGC, 8-bit PWM on VIN with TPDF dither and noise shaping.
- **Game Boy side:** `gbrom/pad_gb.asm` (DMG and CGB) polls the joypad continuously and writes it to `$2000`
  on every change (and every 16 frames). The cart draws a 20 x 18 text screen at `$3C00` (USB / controller /
  audio state, a level meter, the buttons being sent) and the ROM copies a third of it per VBlank. Tiles:
  `gbrom/mktiles.py` (font8x8, public domain, plus a few graphics; bit 7 = inverted).
- **Bus:** the Doom firmware's PIO + DMA read engine and write capture (`../doom/src/gbbus.pio`), drained by
  the main loop.

## Console

`s` status, `a` audio AGC on/off, `k` D-pad also drives the left stick, `r` reset the Game Boy, `l` last crash,
`h` help.
