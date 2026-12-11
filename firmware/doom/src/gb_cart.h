// mGB cart side of the Game Boy Doom port: bus engine, frame requests, buttons, VIN audio, cart power.
#ifndef GB_CART_H
#define GB_CART_H

#include <stdint.h>
#include <stdbool.h>

#define GB_FRAME_BYTES (360 * 16)            // 20x18 tiles, 2bpp
// CGB hi-color frame (gbrom/doom_gb.asm): tiles, the 18 x 32 attribute map, then (rendered here; published apart)
// palettes 0-2 for each of the 144 lines
#define GB_HC_ATTR     0x1680
#define GB_HC_PALPTR   0x18c0                // in a cart frame buffer: where its line palettes are (2 bytes)
#define GB_HC_TAG      0x18c2                // in a cart frame buffer: the frame number, written last
#define GB_HC_PAL      0x18c0                // in the rendered frame: the line palettes
#define GB_HC_PAL_LINE 24
#define GB_HC_PAL_BYTES (144 * GB_HC_PAL_LINE)
#define GB_HC_BYTES    (GB_HC_PAL + GB_HC_PAL_BYTES)
#define GB_HC_BUF0     0x1000                // cart addresses: frame buffers (even / odd frame numbers)
#define GB_HC_BUF1     0x4000
#define GB_PALETTE_ADDR 0x3f80               // CGB BG palettes (64 bytes) in the ROM bank, read once at start

#ifdef __cplusplus
extern "C" {
#endif

extern const uint8_t gb_gamma[256];          // per color channel: lifts Doom's dark palette

void gb_cart_early_init(void);               // first thing in main(): bus released, Game Boy held in reset
void gb_cart_init(void);                     // after the clock is set: bus engine, power watch, audio pacing
void gb_cart_core1_init(void);               // on core 1: frame request / button interrupt
void gb_render_frame(uint8_t *buf, uint8_t bank_attr, bool dmg);   // gb_video.c: the current Doom frame, see there
void gb_palette_bytes(uint8_t out[64]);      // gb_video.c: the 8 CGB palettes
uint8_t gb_cart_buttons(void);               // 1 = pressed: 0 A, 1 B, 2 Select, 3 Start, 4 R, 5 L, 6 U, 7 D
void gb_cart_poll(void);                     // from the game loop: console commands
void gb_stage(uint32_t n);                   // boot / run stage, kept across a watchdog reboot (console l)
void gb_watchdog(void);                      // from the game loop and the sound update (they run when alive)
void gb_flash_begin(void);                   // around flash erase/program (saved games)
void gb_flash_end(void);

struct audio_buffer_pool;
void gb_audio_init(struct audio_buffer_pool *pool);   // Doom's mixed output (stereo s16, 49716 Hz) -> VIN

#ifdef __cplusplus
}
#endif
#endif
