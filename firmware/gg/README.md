# mGB cart Game Gear emulator

A Game Gear game runs on the cart's RP2350 (SMS Plus, from [pico-smsplus](https://github.com/fhoedemakers/pico-smsplus),
GPL-3.0, submodule), and the Game Boy is its screen, speaker and buttons. The Game Gear screen is 160x144, the
Game Boy's size.

- **Game Boy Color / Analogue Pocket in GBC mode:** hi-color, every line with its own 3 palettes (`hicolor.c`),
  ~30 fps on screen while the game runs at 60.
- **DMG:** 160x72 grayscale with every line shown twice.

A Master System ROM also runs; it shows the middle 160x144 of its 256x192 picture.

## Build and flash

```sh
./build.sh path/to/game.gg      # needs RGBDS and the Pico SDK / Arm toolchain (see build.sh)
```

Output `build/mgb_gg.uf2`. Game ROMs are not part of the repository. Flash by holding BOOTSEL while plugging in,
then copying the UF2 to the RP2350 drive. A 1200 baud touch on the console works only in the first 2 s after
the firmware starts: after that its watchdog is running and brings the firmware back before the BOOTSEL drive
appears.

## How it works

The display is the Doom display ROM (`../doom/gbrom/doom_gb.asm`) and its frame protocol, unchanged (retitled
by `build.sh`). The emulator keeps each line's 32-color palette with its pixels (games change colors
mid-frame); core 1 fits the newest complete frame to Game Boy tiles and line palettes and publishes it.

Buttons: D-pad; B = button 1, A = button 2; Start = Start. Sound: the SN76489 at 32 kHz, mixed to mono, on VIN
(close JP1).

## Console

`s` status, `+`/`-` volume, `r` reset the game, `R` reset the Game Boy, `l` last crash, `h` help.

## Not done

Save states (SMS Plus writes them through FatFs; `ff.h` is a stand-in and the calls fail); battery saves.
