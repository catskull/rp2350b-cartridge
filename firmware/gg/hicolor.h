// Game Boy picture packing (see hicolor.c): formats of the Doom display ROM (firmware/doom/gbrom/doom_gb.asm).
#ifndef HICOLOR_H
#define HICOLOR_H
#include <stdint.h>

#define GB_FRAME_BYTES (360 * 16)            // 20x18 tiles, 2bpp
#define GB_HC_ATTR     0x1680                // CGB frame: the 18 x 32 attribute map
#define GB_HC_PALPTR   0x18c0                // in a cart frame buffer: where its line palettes are (2 bytes)
#define GB_HC_TAG      0x18c2                // in a cart frame buffer: the frame number, written last
#define GB_HC_PAL      0x18c0                // in a packed frame: the line palettes
#define GB_HC_PAL_LINE 24
#define GB_HC_PAL_BYTES (144 * GB_HC_PAL_LINE)
#define GB_HC_BYTES    (GB_HC_PAL + GB_HC_PAL_BYTES)
#define GB_HC_BUF0     0x1000                // cart addresses: CGB frame buffers (even / odd frame numbers)
#define GB_HC_BUF1     0x4000
#define GB_DMG_BYTES   (180 * 16)            // DMG frame (160x72), at 4000 / 6000

void hicolor_tile_row(uint8_t *buf, int ty, const uint8_t rows[8][160][3]);   // tile row ty of a CGB frame
void dmg_gray_line(uint8_t *buf, int gy, const uint8_t *a, const uint8_t *b); // DMG line gy from 2 RGB lines
void gb_gray_palettes(uint8_t out[64]);

#endif
