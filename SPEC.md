# mGB Cart: RP2350B Game Boy cartridge specification

Status: draft v0.1 (2026-11-18). Prototype revision **A**.

This document is the handoff spec. Requirements have IDs (`HW-`, `FW-`, `MGB-`, `TST-`) so you can cite them. **MUST** means required for rev A, **SHOULD** means strongly preferred, and **MAY** means optional or experimental. Items marked ⚠ have not been verified. Confirm them before relying on them.

---

## 1. Goal and scope

A Game Boy cartridge built around a single RP2350B. Its job, in priority order:

1. **Run mGB** (https://github.com/trash80/mGB). The cart also acts as the MIDI interface (USB-MIDI and DIN MIDI in), so no Arduinoboy or link cable is needed.
2. **Run other Game Boy ROMs**, within the limits in §6.
3. **Feed audio into the Game Boy's mixer** through cart pin 31 (VIN), for experiments.

Target consoles: DMG, MGB (Pocket), CGB, and the AGB in Game Boy mode. Super Game Boy is a stretch goal.

## 2. Hard constraints (do not change without asking the owner)

- **C-1** Use exactly one MCU: an RP2350B on a **Waveshare Core2350B2** module (16 MB flash, **8 MB PSRAM**). Use no other processors, CPLDs or FPGAs.
- **C-2** Use level shifters only where strictly necessary. The only allowed shifter part is the **TI TXS0108E**.
- **C-3** For the prototype, provide USB through Waveshare's **FPC USB adapter board**. The cart PCB has no USB connector.

## 3. Background facts (verified 2026-11-18)

| Fact | Source |
|---|---|
| mGB 1.3.3 ROM: header cart type `0x02` (MBC1+RAM), ROM `0x01` (64 KB), RAM `0x03` (32 KB, 4 banks), CGB flag `0x80` | `mGB.gb` header |
| mGB uses only ROM banks 0–1. Bank 1 data ends at `0x71A7`, so `0x7200–0x7FFF` is `0xFF` filler. Banks 2–3 are empty. | `mGB.gb` |
| mGB gets MIDI over the link port. A serial interrupt (SIO) fills `serialBuffer[256]`, and `_asmUpdateMidiBuffer` drains it from the main loop. | `Source/mGBASMMidiFunctions.s:1`, `Source/mGBASMFunctions.s:2` |
| mGB calls `cpu_fast()`, so it runs in **double-speed mode on CGB/AGB**. | `Source/mGB.c` `main()` |
| mGB writes `NR50_REG = 0x77`, so VIN is **not** routed to the outputs. | `Source/mGB.c:32` |
| mGB saves its presets to cart save RAM using MBC1 RAM enable. | `Source/mGBMemoryFunctions.c` |
| mGB is built with the old `gbdk-n` (git submodule). | `Source/Makefile` |
| RP2350 digital GPIOs are officially 5V tolerant on the **A4 revision**, provided IOVDD is powered. The analog-capable GPIOs (**GPIO40–47** on the RP2350B) are **not** 5V tolerant. | Raspberry Pi A4 announcement and datasheet |
| Core2350B: GPIO0–47 brought out on headers (P1: 0–14, P3: 15–29, P4: 30–44, P2: 45–47 + USB/SWD/RUN/BOOTSEL/VBUS/3V3/3V3_EN). LED on GPIO39. PSRAM chip select on GPIO47 (also routed to P2 through R11, 0 Ω). ME6217C33 LDO (800 mA) fed straight from VBUS, with **no diode**. 12 MHz crystal. | Zephyr board docs, Waveshare schematic |

## 4. Hardware requirements

### 4.1 Power
- **HW-P1 (MUST)** Cart VCC (edge pin 1) → Schottky diode (SS14, BAT60A or similar, ≥500 mA) → module **VBUS**. This stops USB 5V (from the FPC adapter) back-feeding the Game Boy.
- **HW-P2 (MUST)** Power the TXS0108E's 5V side (**VCCB**) from cart VCC **before** the diode, so it follows the Game Boy's own supply. Power its 3.3V side (**VCCA**) from the module's 3V3.
- **HW-P3 (MUST)** Sense cart VCC: a divide-by-2 (5.1 kΩ / 5.1 kΩ) from cart VCC (before the diode) to **GPIO44** (ADC4), giving 2.5 V at 5 V (2.75 V at 5.5 V). Add a 100 nF cap on the analog pin.
- **HW-P4 (SHOULD)** Add footprints for bulk hold-up capacitance on module VBUS, unpopulated by default, for flushing saves at power-off (see FW-S3). Implemented as three EIA 7343-31 (D case) footprints for polymer tantalum, 220–330 µF / 10 V each (≈660–1000 µF with all three), ≤3.1 mm tall to fit the cart's ≈6 mm internal clearance. At ≈50–80 mA, 1000 µF holds VBUS from ≈4.6 V to ≈3.5 V for ≈14–22 ms: enough to program ≈20–30 pages into a pre-erased flash slot, never enough for an erase. A large VBUS cap adds inrush at power-on; add a series resistor or soft-start if it dips the Game Boy's 5 V.
- **HW-P5 (MUST)** Decoupling: 100 nF on each TXS0108E supply pin, plus 10 µF bulk on cart VCC near the edge connector.
- **HW-P6 (dropped 2026-11-18)** No test points on the cart. Probe the parts' pads directly.
- Note: if USB 5V sags below cart VCC minus the diode drop (≈4.65 V), the Game Boy can push a little current into the USB host's 5V. That is acceptable for rev A. ⚠ Check whether the FPC adapter has its own VBUS diode.

### 4.2 Cart bus interface
Pinout of the 32-pin edge connector: 1 VCC, 2 CLK, 3 /WR, 4 /RD, 5 /CS, 6–21 A0–A15, 22–29 D0–D7, 30 /RST, 31 VIN, 32 GND. ⚠ Check against Pan Docs before layout.

- **HW-B1 (MUST)** Connect A0–A15, /RD, /WR, /CS, CLK and /RST **directly** (no shifter) to RP2350 digital pins, each through a **330 Ω series resistor** (220–470 Ω is acceptable; resistor arrays are fine). Place the resistors close to the edge connector.
- **HW-B2 (MUST)** Connect D0–D7 through **one TXS0108E**: B side (5V) to the edge, A side (3.3V) to the RP2350.
- **HW-B3 (MUST)** Drive TXS0108E **OE** from an RP2350 GPIO, with a **5.1 kΩ pull-down** so it powers up disabled.
- **HW-B4 (SHOULD)** Provide a bypass from each edge D-line to the matching RP2350 pin for an A/B test of a direct 3.3V data bus with the TXS0108E removed. Implemented as a solder-bridge pad pair per channel under the TXS0108E body (footprint `mgb:TSSOP-20_TXS0108E_Bypass`): remove U2, then bridge all 8 pairs. Note the bridged bus has no series resistance (unlike the 330 Ω address lines).
- **HW-B5 (MUST)** Never put a 5V-facing signal on GPIO40–47.
- **HW-B6 (MUST)** Put all bus pins inside one PIO 32-pin GPIO block (GPIO0–31), so a single `in pins, 32` captures the whole bus.
- **HW-B7 (MUST)** Keep traces between the edge, the TXS0108E and the module short (target < 30 mm). The TXS0108E's edge accelerators ring on long lines.
- **HW-B8 (MUST)** Add no pull-ups or pull-downs on the D lines on either side of the TXS0108E.
- **HW-B10 (MUST, added 2026-11-18)** Hold the Game Boy in reset until the cart is ready. Put a **BSS138** N-MOSFET on edge pin 30 (/RST): drain to pin 30, source to GND, gate pulled up to 3V3 through 5.1 kΩ, and gate driven by **GPIO30**. Reset is asserted as soon as the module powers up, and released when firmware drives GPIO30 low (FW-R5). /RST is open-drain on the console: only ever pull it low, never drive it high. GPIO28 still senses /RST through its 330 Ω resistor.

### 4.3 MIDI input (DIN)
- **HW-M1 (MUST)** Use a standard MIDI IN: 3.5 mm TRS jack (Type A, prototype-friendly) **or** a 5-pin DIN, through a 220 Ω resistor, a reverse-protection diode (one half of a **BAV99**), and a **TLP2361** optocoupler running at **3.3V**. Its totem-pole output drives **GPIO33 (UART0 RX)** directly, so no pull-up is needed. No level shifter is needed. This is the Arduinoboy Pro v2 MIDI-in circuit, including the PJ-327C-4A jack pinout (pad 1 sleeve, 2 tip, 3 ring).
- **HW-M2 (MAY)** No MIDI OUT on the cart. For tests, wire to **GPIO32 (UART0 TX)** on the module directly, with 33 Ω/10 Ω (MIDI 1.0 3.3V spec) off-board.

### 4.4 VIN audio injection (experimental)
- **HW-A1 (MUST)** Use PWM on **GPIO34**.
- **HW-A2 (MUST)** Signal chain, in order: 2-stage RC low-pass (1 kΩ + 10 nF, twice; ≈16 kHz cutoff) → 1 µF AC-coupling cap (X7R, 50 V, 1210: a 1 µF C0G isn't available, and the high voltage rating keeps the X7R's capacitance and distortion in check at ≈1.65 V DC bias) → 100 kΩ bleed resistor to GND on the cart side → 10 kΩ trimmer wired as a level divider → 1 kΩ series resistor → **solder jumper (default open)** → edge pin 31.
- **HW-A3 (MUST)** Return the audio ground to edge pin 32 (GND) by a direct path, away from the bus return currents.
- **HW-A4 (SHOULD)** Leave GPIO35–38 unrouted for a future I²S DAC that would replace the PWM (no pads on the cart; wire to the module).
- Note: the AGB uses pin 31 as the GBA-cart interrupt pin and does not mix VIN in GB mode. Leave the jumper open when testing on an AGB.

### 4.5 Pin map (rev A)

| GPIO | Signal | Notes |
|---|---|---|
| 0–15 | A0–A15 | 5V input, 330 Ω series |
| 16–23 | D0–D7 | TXS0108E A side (3.3V) |
| 24 | /WR | 5V input, 330 Ω |
| 25 | /RD | 5V input, 330 Ω |
| 26 | /CS | 5V input, 330 Ω |
| 27 | CLK (PHI) | 5V input, 330 Ω |
| 28 | /RST | 5V input, 330 Ω, sense only |
| 29 | TXS0108E OE | 5.1 kΩ pull-down |
| 32 | MIDI OUT (MAY) | UART0 TX, not broken out; wire to the module |
| 33 | MIDI IN | UART0 RX, from TLP2361 |
| 34 | VIN PWM | |
| 35–38 | Reserved (I²S) | |
| 39 | On-module LED | Firmware MAY use it for bench status (hidden inside the shell) |
| 40–43, 45, 46 | Free | 3.3V only (analog-capable) |
| 44 | Cart VCC sense | ADC4, divider (moved from GPIO40 for PCB routing) |
| 47 | PSRAM chip select | Do not use, and do not route the P2 pad |
| 30 | GB reset hold (HW-B10) | Drives Q1 gate (moved from GPIO41 for PCB routing) |
| 31 | Free | 5V-tolerant |
| USB D+/D−, SWD, RUN, BOOTSEL | Through FPC adapter / P2 | None of these are broken out on the cart; solder wires to the module's P2 pins if needed |

### 4.6 Controls and indicators
- **HW-U1 (dropped 2026-11-18)** No MENU button on the cart. GPIO30 is free; wire a button to the module directly if needed.
- **HW-U2 (dropped 2026-11-18)** No status LED on the cart: it would be hidden inside the shell. Use the on-module LED (GPIO39) for bench debugging.

### 4.7 Mechanical and PCB
- **HW-X1 (MUST)** The edge-connector section must match the standard DMG cart PCB outline and thickness, with ENIG or hard gold fingers and a chamfered edge. The edge fingers and the lower cart outline are in footprint `mgb:GB_Cart_DMG_32`: fingers from Gekkio's gekkio-kicad-libs (CC-BY 4.0), outline and the screw-post hole from HDR/HDR_Gameboy `GB_Cartridge`. The shell's locating-pin hole is omitted, because the RP2350 module uses that area; cut the locating pin off the shell. The outline is closed at the standard DMG cart size, so the whole board fits a stock shell. To let parts stick out (HW-X2), move the top edge up in `gen_kicad.py`. Board thickness: **0.8 mm** (decided 2026-11-19). That is what shell-fit DMG cart boards use: HDR's NintendoPCBs (the source of this outline) says to order all its boards at 0.8 mm, as do MouseBite Labs' MBC5 cart and other DMG/GBC cart projects, and an OSH Park cart notes 0.8 mm is needed to fit the slot. The 1.0 mm boards seen elsewhere (Gekkio's GB-BRK-CART and GB-LIVE32) are not built to sit in a stock shell. Not checked against a measured retail cart; measure a donor cart's board at the fingers if one is to hand.
- **HW-X2 (MUST)** The cart's lower half must fit a GB/GBC cart shell, so the AGB's mode switch is pressed and the cart gets 5V. The Core2350B, the jacks and the FPC can stick out of the top on rev A. The user will cut the top off the shell, so the MIDI jacks on the top edge (noses overhanging the board edge by 2.5 mm) and the FPC cable come out there.
- **HW-X3 (SHOULD)** Use a 2-layer PCB with a solid ground pour; 4 layers if routing the bus gets tight.
- **HW-X4 (MUST)** Mount the Core2350B2 on 2.54 mm headers or solder it directly; the choice is free. The FPC connector must stay accessible.

### 4.8 BOM (rev A, indicative)
Core2350B2 module + FPC USB adapter, TXS0108EPWR ×1, BSS138 ×1, SS14 ×1, TLP2361 ×1, BAV99 ×1, PJ-327C-4A 3.5 mm TRS jack ×1 (MIDI in), 4×330 Ω arrays ×6 (A0–A15, CLK, /WR, /RD, /CS, and /RST alone on the sixth, 3 elements unused), 10 kΩ SMD trimmer (Bourns TC33X-2-103E, 1.2 mm tall, Digi-Key TC33X-103ECT-ND), resistors and caps per above, optional 470–1000 µF cap. Sourcing: the user hand-assembles the boards. The TLP2361 and the PJ-327C-4A jack come from outside the Digi-Key order (the user's own Arduinoboy Pro v2 has one of each), the module from Waveshare, the TXS0108EPWR from Amazon breakout boards (genuine TI, marked YF08E, lifted off with hot air), and everything else is bought new from **Digi-Key** (decided 2026-11-19). `hardware/mgb_bom.csv` (generated) lists MPNs and cut-tape Digi-Key numbers, all checked in stock on 2026-11-19; `hardware/mgb_digikey_order.csv` (generated) is the Digi-Key upload for 3 boards plus spares. The optional hold-up caps are left out of the order (≈$2 each at low quantity); if fitted later, use 220 µF / 10 V KEMET T520D227M010ATE018 (D case, 7343-31, Digi-Key 399-4045-1-ND): the 330 µF / 10 V parts are only stocked in the 4.3 mm X case.

## 5. Firmware requirements

Use the Pico SDK 2.x in C, with TinyUSB (included in the SDK).

### 5.1 Bus engine
- **FW-B1 (MUST)** Core 1 is dedicated to the cart bus. All of its code and data run from **on-chip RAM** (no flash or XIP execution) and it never takes interrupts.
- **FW-B2 (MUST)** Use PIO to capture GPIO0–31 and to drive D0–D7. Drive D0–D7 **only** when /RD is low, /WR is high, and the address decodes to cart space: ROM `0x0000–0x7FFF`, or save RAM `0xA000–0xBFFF` with /CS low and RAM enabled. Release the bus as soon as any of those conditions goes false.
- **FW-B3 (MUST)** Meet the double-speed CGB timing (≈2.1 MHz bus) when the ROM is in on-chip RAM. Overclocking (e.g. 200–300 MHz, with a core-voltage bump if needed) is allowed. Make it a build-time constant and document it.
- **FW-B4 (MUST)** Latch writes on the rising edge of /WR for MBC registers (`0x0000–0x7FFF`) and save RAM (`0xA000–0xBFFF`).
- **FW-B5 (MUST)** Ignore bus traffic to `0xC000–0xFDFF`. That's the console's work RAM and echo RAM, which share this bus, and the cart must never drive it.
- **FW-B6 (MUST)** Keep TXS0108E OE low until the bus engine is running **and** cart VCC sense reads valid (> 4.3 V). Drive OE low again within 1 ms of cart VCC dropping below 4.3 V.

### 5.2 Memory tiers
- **FW-M1 (MUST)** Tier 1, on-chip RAM: ROMs ≤ ~384 KB (exact budget TBD after the firmware is sized), plus save RAM ≤ 32 KB. All supported consoles and speeds must work in this tier.
- **FW-M2 (SHOULD)** Tier 2, PSRAM: ROMs up to 8 MB served from PSRAM through XIP, with bank 0 (and, when possible, the most recently used banks) cached in on-chip RAM. **Best-effort:** target normal speed only, and report cache-miss failures over USB. Save RAM up to 128 KB lives in PSRAM.
- **FW-M3 (MUST)** At boot, serve bank 0 from on-chip RAM before anything else. Copy Tier 2 ROMs from flash to PSRAM in the background.

### 5.3 Mapper (MBC) support
- **FW-C1 (MUST)** No mapper (ROM only), MBC1 (including the 1 MB "MBC1M" multicart wiring as a stretch), MBC5.
- **FW-C2 (SHOULD)** MBC2 (built-in 512×4-bit RAM), MBC3 (without the real-time clock).
- **FW-C3 (MAY)** MBC3 real-time clock that counts only while powered (the time is lost at power-off). Emit a warning.
- **FW-C4 (WON'T)** Rumble, MBC7, Game Boy Camera, HuC1/HuC3, TAMA5, MMM01.
- **FW-C5 (MUST)** Pick the mapper from the ROM header (`0x147`). Allow an override in the ROM config.

### 5.4 Boot and ROM selection
- **FW-R1 (MUST)** From VBUS reaching 4.5 V to valid cart responses: **≤ 10 ms** (target ≤ 5 ms). Serve the Nintendo logo and header (`0x0100–0x014F`) from on-chip RAM as early as possible. Bring up core 1 and the PIO before USB, the PSRAM and anything else.
- **FW-R2 (MUST)** The selected ROM boots **directly** at power-on. No menu ROM chain-loads into the game, because the boot ROM fixes CGB vs DMG mode from the first header it reads. The default ROM is the patched mGB.
- **FW-R3 (MUST)** Change the selected ROM over USB (FW-U2). The change takes effect at the next power cycle.
- **FW-R4 (dropped 2026-11-18)** No MENU button, so no on-console selector ROM. ROM selection is over USB only (FW-R3).
- **FW-R5 (MUST, added 2026-11-18)** Hold the Game Boy in reset (GPIO30 high or undriven, HW-B10) until the bus engine is running, the TXS0108E is enabled and cart VCC is valid. Then drive GPIO30 low to release it. While reset is held, the ≤10 ms target in FW-R1 doesn't apply. Assert reset again when cart VCC drops below 4.3 V, so a browning-out CPU can't write stray data to save RAM.
- **FW-R6 (MAY)** Change ROMs without a power cycle: hold reset, swap the ROM, then release. The boot ROM re-reads the header, so CGB/DMG mode follows the new ROM.

### 5.5 Saves
- **FW-S1 (MUST)** Save RAM is mirrored in RAM: on-chip RAM for Tier 1, PSRAM for Tier 2.
- **FW-S2 (MUST)** Write save RAM to flash **≥ 1 s after the last save-RAM write**, on core 0, from RAM-resident code. Core 1 must not stall during flash programming: it runs from on-chip RAM, and the flash writes are coordinated so XIP lockout never affects it. Use a wear-levelled or A/B slot scheme with a CRC.
- **FW-S3 (SHOULD)** If cart VCC drops below 4.3 V with unsaved changes and the hold-up cap (HW-P4) is fitted, attempt an emergency flush. Otherwise, document that writes made within about 1 s of power-off can be lost.

### 5.6 USB (through the FPC adapter)
- **FW-U1 (MUST)** Present a composite USB device: **USB-MIDI** (1 in-port, 1 out-port), plus CDC for logs and commands.
- **FW-U2 (MUST)** Provide ROM management: either USB mass storage (drag-and-drop `.gb`/`.gbc` files plus a `config` file), or CDC commands (upload, list, select, delete, export saves). Pick one and document it; mass storage is preferred.
- **FW-U3 (MUST)** Run without USB attached, powered from the cart only.

### 5.7 MIDI routing
- **FW-D1 (MUST)** Merge USB-MIDI out and DIN MIDI in into one byte FIFO (≥ 1024 bytes). Strip active sensing (`0xFE`). Pass all other bytes through unchanged, including running status. *(Bring-up firmware also drops SysEx `F0…F7`, see §11.)*
- **FW-D2 (MUST)** Expose the FIFO through the cart register interface (§7), only while the cart is in **mGB mode** (set by the ROM config, defaulting to on for the mGB ROM).
- **FW-D3 (SHOULD)** Send the FIFO's overflow count and a byte-rate counter to the CDC log.
- **FW-D4 (MAY)** Echo DIN MIDI in to USB-MIDI in (so the host can monitor it).

### 5.8 VIN audio
- **FW-A1 (MUST)** Generate PWM on GPIO34 at an 8-bit sample rate (≥ 300 kHz carrier), fed by DMA from a sample buffer on core 0.
- **FW-A2 (SHOULD)** Provide a test tone (sine, about 440 Hz) and a silence mode, selectable over CDC.
- **FW-A3 (MAY)** Provide a USB audio class sink feeding the PWM. This is a stretch goal.

### 5.9 Power-state handling
- **FW-P1 (MUST)** If USB powers the module while cart VCC is absent, keep OE low, keep every bus pin as an input with no pulls, and keep USB functions running.
- **FW-P2 (MUST)** When cart VCC appears, enable the bus within 5 ms. The Game Boy reads the logo later than that.
- **FW-P3 (MUST)** Disable the internal pulls on GPIO0–28. ⚠ The RP2350 A2 revision has a pull-down erratum (E9), which is another reason to confirm the A4 revision.

## 6. Known limitations (accepted for rev A)

1. ROMs larger than the on-chip RAM tier (≈384 KB) are best-effort and likely fail in double-speed mode. Many 1–8 MB CGB games will not run reliably.
2. The MBC3 real-time clock does not keep time across power-off, so features like Pokémon G/S/C time events break.
3. Rumble, tilt, camera, infrared and other special mappers are unsupported.
4. Saves made within about 1 s of power-off can be lost unless the hold-up cap is fitted.
5. Changing the ROM requires a power cycle, unless FW-R6 (swap the ROM while holding the console in reset) is implemented.
6. VIN audio does not work on an AGB, and is noisy by nature.
7. Margins on the 3.3V side of the data bus are not guaranteed by any spec. The TXS0108E is fitted for this reason.
8. (The first board's module is A4, see §9.1; this applies only to an A2 module.) If the modules are the A2 stepping, the address and control inputs rely on 5V tolerance that Raspberry Pi only qualified on A4. Raspberry Pi says the GPIO circuitry is the same on both steppings. The 330 Ω resistors limit current during the short power-up window before the module's 3V3 is up.

## 7. mGB patch and cart register interface

### 7.1 Register interface (active only in mGB mode)
| Address | Access | Meaning |
|---|---|---|
| `0x7FF0` | Read | **MIDI data, pop.** Returns the next FIFO byte and removes it. Returns `0xFD` when the FIFO is empty (`0xFD` is an undefined MIDI status byte, so it never appears in a valid stream). |
| `0x7FF1` | Read | FIFO count, saturating at `0xFF`. Does not pop. |
| `0x7FF2` | Read | Interface version (`0x01`). |
| `0x7FF3` | Read | Status flags: bit0 USB connected, bit1 DIN active (byte seen < 1 s ago), bit7 overflow since last read (cleared on read). |
| `0x7FF4–0x7FFF` | Read | Reserved, return `0xFF`. |

- Decode the addresses regardless of the selected ROM bank. mGB only maps bank 1, and `0x7FF0–0x7FFF` is `0xFF` filler there.
- A read is a pop **only** when /RD is low and the address equals `0x7FF0`. Advance the pop on the rising edge of /RD (or when the address changes), so that a single CPU read pops exactly one byte. ~~⚠ Verify on hardware that the CPU makes no duplicate reads of `0x7FF0`.~~ Verified 2026-12-09 at normal speed: 98 bytes in, 98 popped (§11). Recheck in CGB double speed.

### 7.2 mGB changes (`MGB-`)
- **MGB-1 (MUST)** In `_asmUpdateMidiBuffer`, before draining the serial ring buffer, read `0x7FF0`. If the value is not `0xFD`, process it through the same path a ring-buffer byte takes. Otherwise fall through to the existing serial ring-buffer logic. Link-port and Arduinoboy input must keep working.
- **MGB-2 (MUST)** Keep the SIO interrupt enabled, for Arduinoboy compatibility.
- **MGB-3 (SHOULD)** Change `NR50_REG = 0x77` to `0xFF` (VIN to both outputs), or make it a menu toggle stored with the presets.
- **MGB-4 (MUST)** Change the version string to mark the build (e.g. `1.3.3-cart1`).
- **MGB-5 (MUST)** Choose a build path and document it: (a) build the existing source with `gbdk-n` (a pinned submodule, ideally in a container), or (b) port to GBDK-2020, or (c) binary-patch the 1.3.3 ROM. Option (a) is preferred. The resulting ROM must keep header type `0x02`, the RAM size, and a correct header checksum. **Chosen for now: (c)**, `firmware/mgbpatch/patch_mgb.py` (§11).
- **MGB-6 (SHOULD)** Read up to N bytes (e.g. 8) per `_asmUpdateMidiBuffer` call, or until `0xFD`, so that dense streams (e.g. pitch bend) don't lag.

## 8. Tests and acceptance (`TST-`)

- **TST-1** Power-up on DMG, MGB, CGB and AGB with the mGB ROM: the logo passes, mGB boots, and this holds for 20 consecutive power cycles on each console.
- **TST-2** Bus timing: use a logic analyser on CLK, /RD, A15 and D0–D7 to confirm data is valid before the CPU samples it, in double speed on CGB, with margin ≥ 30 ns. Record the measured margin.
- **TST-3** Bus contention: confirm the D-lines are never driven by the cart during work-RAM cycles (`0xC000–0xDFFF`) or /WR cycles.
- **TST-4** MIDI latency: from USB note-on to an audible note change, ≤ 2 ms on average and ≤ 4 ms maximum (measured with an audio-capture loopback). DIN MIDI: the same targets.
- **TST-5** MIDI throughput: a 100% dense 31,250-baud DIN stream for 60 s with zero FIFO overflows and no stuck notes.
- **TST-6** Saves: save mGB presets, wait 2 s, power-cycle, and confirm the presets are restored. Repeat 100 times. Also check that save data is intact after a USB ROM swap.
- **TST-7** Power isolation: with USB connected and the Game Boy off, cart VCC rises by < 0.2 V. With the Game Boy on and USB disconnected, nothing back-powers the FPC adapter's VBUS. Measure both.
- **TST-8** Compatibility: run at least 10 commercial or homebrew ROMs across ROM-only, MBC1, MBC3 and MBC5 in Tier 1, and at least 3 Tier 2 ROMs (≥1 MB). Record pass/fail per console and speed.
- **TST-9** VIN: the test tone is audible on DMG and CGB with the jumper closed and the mGB NR50 patch applied. Silence mode produces no audible PWM whine at max volume. AGB: no harm with the jumper open.
- **TST-10** Direct data bus A/B test: with the TXS0108E removed and the HW-B4 bypass pads bridged, repeat TST-1 and TST-2. Record whether 3.3V drive is reliable. This informs rev B.

## 9. Open questions (resolve before ordering rev A boards)
1. ~~Confirm the RP2350 revision on the purchased Core2350B2 modules.~~ Resolved 2026-12-09: the first assembled board's module is **A4** (bring-up firmware reads the boot ROM version, `rp2350_rom_version()` = 4), which is qualified for 5V. Check each further module the same way (`s` in the bring-up console).
2. ⚠ Confirm the edge-connector pinout against Pan Docs or an existing open cart design. (PCB thickness resolved: 0.8 mm, see HW-X1.)
3. ⚠ Does the FPC adapter have a VBUS diode?
4. ⚠ When does the CGB/AGB boot ROM first read the cart? Measure it; this sets the real budget for FW-R1.
5. Decide between mass storage and CDC for ROM management (FW-U2).

## 10. References
- mGB: https://github.com/trash80/mGB
- Core2350B (Zephyr board docs): https://docs.zephyrproject.org/latest/boards/waveshare/core2350b/doc/index.html
- Core2350B schematic: https://files.waveshare.com/wiki/Core2350B0/Core2350B.pdf
- RP2350 A4 and 5V tolerance: https://www.raspberrypi.com/news/rp2350-a4-rp2354-and-a-new-hacking-challenge/
- TXS0108E datasheet: https://www.ti.com/lit/ds/symlink/txs0108e.pdf
- Pan Docs (cart pinout, MBCs, NR50): https://gbdev.io/pandocs/

## 11. Bring-up log (rev A, board 1)

Results on the first hand-assembled board, 2026-12-09. Firmware: `firmware/bringup` (Pico SDK 2.3); test ROMs: `firmware/testrom` (RGBDS); mGB patch: `firmware/mgbpatch`.

**Verified**
- Module is RP2350B **A4** (§9.1). No shorts; D1, Q1, the VCC divider and the reset hold work: /RST is held low until firmware releases it.
- With USB connected and the Game Boy off, cart VCC reads 0.02 V: no back-feed through D1 (first half of TST-7).
- **Bus:** the cart test ROM (sums all 32 KB over the bus against the header checksum, pseudo-random fill above `$0800`) boots and loops with PASS climbing and FAIL 0: A0–A14 and D0–D7 through the TXS0108E are good.
- **mGB 1.3.3** boots and runs from the MBC1 engine, with save RAM (385 writes at first boot). Normal-speed bus only so far.
- **USB-MIDI:** composite CDC + MIDI device ("mGB Cart", test VID/PID `1209:0001`). Bytes reach the Game Boy through `0x7FF0`: 98 in, 98 popped by the MIDI monitor ROM, no duplicates, no overflow. Patched mGB plays notes from USB.
- **DIN MIDI (TRS):** works end to end into mGB. Tested with the Arduinoboy Pro reflashed as a USB-MIDI → serial MIDI adapter (`firmware/arduinoboy_midi_test`; its original firmware is backed up in `firmware/arduinoboy_backup`).

**Decisions and deviations**
- **Bus engine (PIO + DMA, FW-B2):** `gb_addr` (pio1) turns the address into a RAM pointer continuously (A14 = 0: a 64 KB image holding bank 0 and the live save-RAM window; A14 = 1: the switchable bank, base in its X register, so a bank switch is one FIFO write). Two chained DMA channels fetch the byte into `gb_data` (pio0), which drives D0–D7; `gb_oe` (pio0) enables the pins only for /RD low, /WR high and A15 low, or A000–BFFF with /CS low. The sampling rate is calibrated at boot so the DMA never falls behind (70 ns at 200 MHz). Address to data is ~80–145 ns, with no CPU in the path. Core 1 handles writes (latched on /WR rising), MBC1 banking and the MIDI register bytes. Deviations: save RAM reads return data even while RAM is disabled (a real cart returns open bus), and MBC1 mode-1 bank-0 or RAM-bank switches copy 16/8 KB (~20–40 µs). The first version was a core-1 polling loop (~100–250 ns), which was too slow for the Analogue Pocket. MBC1 and plain 32 KB ROMs only.
- **Clock:** 200 MHz at 1.15 V core (FW-B3 build-time constant `SYS_CLOCK_KHZ`); the read path is ~20 instructions, ~100–125 ns per loop.
- **mGB patch (MGB-5 option c):** `_asmUpdateMidiBuffer` (`2DFF`) jumps to a hook at `7E00` (free bank-1 space) that reads `0x7FF0` and hands any byte other than `FD` to mGB's own byte handler (`2E13`); otherwise the original link-port path runs (MGB-1, MGB-2). Version marker "C" on screen (MGB-4). MGB-3 (NR50 = `FF`) is a separate "mGB + VIN" ROM (marker "V"), because with JP1 open the VIN pin floats. MGB-6 not needed: mGB's main loop already drains one byte per pass with no lag observed.
- **SysEx dropped (beyond FW-D1):** mGB ignores `F0` but runs the SysEx data bytes through the last channel status as notes/CCs, and macOS sends a MIDI-CI discovery SysEx whenever the port opens. The firmware drops `F0…F7` (real-time bytes inside still pass).
- **Cart VCC thresholds:** start after 20 ms above 4.4 V, stop after 10 ms below 4.2 V. The 10 ms debounce is slower than FW-B6's 1 ms; revisit with the save-to-flash work.
- **Power:** without USB the module runs from cart VCC through D1, roughly 50 mA more than a normal cart. On worn batteries (DMG/Pocket) this gave a reset loop right after the boot logo; fresh batteries fixed it. The firmware keeps a power log (console `l`) for this.
- **VIN audio:** PWM on GPIO34, 781 kHz carrier. Plays a 440 Hz test tone or a mono synth on MIDI channel 6 (mGB uses 1–5) from a 32 kHz timer, or audio files streamed over the console (`firmware/tools/play_audio.py`, peak-normalised with a soft-limited boost). R17 (1 kΩ VIN series resistor) was replaced with a bridge on board 1 for more level.
- **USB audio (FW-A3):** the cart is also a UAC2 speaker ("mGB Cart", 48 kHz stereo 16-bit, test PID `1209:0002`), so macOS can play straight to it. Mixed to mono, automatic gain control (up to +24 dB) and a tanh limiter so sources use the whole 8-bit range, TPDF dither with first-order noise shaping. Samples go to the PWM from slice 11's wrap interrupt at 47,996 Hz with ~20 ms queued; FIFO-count feedback keeps macOS at the cart's rate (3-byte feedback format: macOS only). Using DMA for this did not work: a DMA timer lost ~2% of its requests next to the bus engine's channels (USB FIFO overflow, choppy audio), and a high-priority audio channel delayed bus reads enough to crash mGB on the Pocket. The DMA is now the bus engine's alone.
- **Firmware robustness:** RP2350-E5 (clear a DMA channel's enable bit before aborting it, or the abort can spin forever) applied to every DMA stop. Core 0 stack raised to 4 KB (the 2 KB default overflowed during USB audio). A 3 s watchdog and a hard-fault handler record the main-loop stage or fault PC across the reboot (console `l`). The ROM choice is saved in the last flash sector.

- **Analogue Pocket:** works with the PIO engine, including cart MIDI into mGB. The Pocket powers the cart in short bursts first (~110 ms, then again ~600 ms later), and at start-up reads the whole ROM linearly at ~0.3 µs per byte before running the game live from the cart. The polling engine couldn't keep up with that scan (blank screen). The cart serves as soon as cart VCC is seen (no start debounce) for consoles that read immediately. Cart /RST does reset the Pocket's Game Boy core (confirmed in GBC mode, mGB and Doom). The Pocket mixes cartridge VIN audio: streamed audio plays with the "mGB + VIN" ROM and JP1 closed.

**Doom (side project, `firmware/doom`)**
- Shareware Doom ([rp2040-doom](https://github.com/kilograham/rp2040-doom), submodule plus `patches/rp2040-doom-gameboy.patch`) runs on the RP2350 and uses the Game Boy as screen, speaker and buttons. Verified on the Analogue Pocket in GBC mode: hi-color, 30 fps, sound through VIN.
- Same PIO + DMA read engine; a fourth state machine captures writes, so no core watches the bus (Doom uses both). The Game Boy asks for frame n (write `3xxx`); CGB frames are asked for two ahead, and the cart publishes a frame rendered ahead in private RAM: tiles + attribute map into buffer n & 1 (`1000`/`4000`), the line palettes into one of 3 palette buffers, the frame number last. The display ROM copies it into the VRAM bank not on screen (2 Game Boy frames per Doom frame: 70 GDMA blocks per VBlank plus one HBlank-DMA block per line, at most 128 per run) and flips maps in VBlank. 360 unique tiles at `8000 + 16t`: LCDC.4 is switched at line 96 (rows 12-17 reach 240-255 at `8F00` and 256-359 at `9000`).
- Color: hi-color. The CPU runs in double speed and writes palettes 0-2 (24 bytes) in every HBlank after the HBlank-DMA block, so each line has its own 3 palettes; per tile row the cart groups the tiles into 3 channels and fits 4 colors per line and channel (brightness-band means, each pixel the nearest). The whole 320x200 screen is shown, Doom's status bar included. Menus are shown at 1.5:1 instead of 2:1. Lessons: halt skips an HBlank-DMA block due meanwhile (poll STAT instead); HALT with IME off can run the next byte twice; the HDMA length field is 7 bits (128 blocks); the palette index register (BCPS) write must land outside mode 3.
- Core 1 runs two interrupts: one empties the write FIFO immediately, a lower one renders (~20 ms per frame). Rendering inside the FIFO interrupt lost writes (a lost frame request stalled the Game Boy). The USB console is only touched from core 0 (Doom's sound update also runs on core 1; using TinyUSB from both cores wedged USB and then the game).
- DMG fallback (also verified on the Pocket in GB mode): 160x72 grayscale frames (180 tiles) with every line shown twice by changing SCY in each HBlank, copied by the CPU with SP aimed at the cart (`pop`, 10 bytes per HBlank plus VBlank bursts), double buffered in two disjoint tile sets (LCDC.4 and the map flip together). Interrupts off, all polled.
- Sound: Doom's 49716 Hz mix to the VIN PWM; the ROM sets NR50 = `FF`. Clock 250 MHz at 1.20 V with flash (QMI) at clk_sys / 3, RX delay 2, set before the clock is raised (stable in a 3-minute soak; Doom's own 270 MHz at 1.30 V crashed this module). At 200 MHz the per-pixel nearest-color search left Doom at ~15 fps.

**Gamepad (side project, `firmware/gamepad`)**
- The Game Boy as a USB controller and speaker: a composite device with a UAC2 48 kHz speaker played on VIN (the bring-up USB audio path), a game controller speaking the wired Switch Pro Controller protocol (its VID/PID and report descriptor, since Apple's GameController framework ignores generic HID gamepads), and the CDC console. Verified on macOS (GameController: "Switch Pro Controller", all buttons) and iOS.
- Same PIO + DMA read engine and write-capture state machine. The ROM writes the joypad to `2000` on every change and shows a 20 x 18 text screen the cart keeps at `3C00` (a third copied per VBlank). Mapping: A, B, D-pad as themselves, Select = X, Start = Y.

**Emulator (side project, `firmware/emu`)**
- A Game Boy game runs in an emulator on the RP2350 (Peanut-GB + minigb_apu as a submodule) and the real Game Boy draws it natively at 60 fps: after each emulated frame the cart writes a Game Boy program into cart memory (changed VRAM bytes within a VBlank cycle budget, OAM DMA from `3E00`, line-0 registers, and a STAT handler for each line where a register changed mid-frame). The display ROM runs program n in VBlank and acknowledges it (`3000` = n); the cart then emulates frame n + 1, so the emulator runs in lockstep with the real Game Boy. LCD-off frames (loading) are copied whole with the real LCD off. Verified with Super Mario Land on the Analogue Pocket: full speed, status bar via a line handler, sound on VIN.
- Custom boot logo: the cart serves its own logo for the boot ROM's first read and the real one before the check (~700 ms). The Analogue Pocket reads `7F08`, `7F09`, `7F03`, `7FFF` and then the logo ~31 ms after power-on and rejects a wrong one; the cart watches the address bus and restores the real logo on any ROM read past the header.

**Not done yet**
- CGB/AGB double speed (TST-2), save RAM to flash (FW-S2), mass storage / ROM upload (FW-U2), MBC3/MBC5, VIN audio on hardware (TST-9).
