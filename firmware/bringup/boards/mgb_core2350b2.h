// Waveshare Core2350B2 on the mGB cart: RP2350B (QFN-80, GPIO0-47), 16 MB flash, 8 MB PSRAM (CS on GPIO47).
// No default UART/I2C/SPI: GPIO0-31 belong to the cart bus (SPEC 4.5), so nothing may claim them by default.

#ifndef _BOARDS_MGB_CORE2350B2_H
#define _BOARDS_MGB_CORE2350B2_H

pico_board_cmake_set(PICO_PLATFORM, rp2350)

#define MGB_CORE2350B2

#define PICO_RP2350A 0                       // RP2350B: 48 GPIOs

#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 39
#endif

#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

pico_board_cmake_set_default(PICO_FLASH_SIZE_BYTES, (16 * 1024 * 1024))
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

// Modules may be the A2 stepping (SPEC 9.1).
pico_board_cmake_set_default(PICO_RP2350_A2_SUPPORTED, 1)
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif
