// Game Boy display for the mGB cart: derived from rp2040-doom src/pico/i_video.c (GPL-2.0-or-later).
// The VGA scanvideo output is replaced by gb_render_frame(), which composes each 320x200 frame the same way
// (frame buffers + overlay patch lists), on request from the Game Boy, and packs it into 160x144 2bpp tiles.
// Palette entries are RGB565 of gamma-lifted colors.
//
// Copyright(C) 1993-1996 Id Software, Inc.
// Copyright(C) 2005-2014 Simon Howard
// Copyright(C) 2021-2022 Graham Sanderson
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// DESCRIPTION:
//	DOOM graphics stuff for Pico.
//

#if PICODOOM_RENDER_NEWHOPE
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <doom/r_data.h>
#include "doom/f_wipe.h"
#include "pico.h"

#include "config.h"
#include "d_loop.h"
#include "deh_str.h"
#include "doomtype.h"
#include "i_input.h"
#include "i_joystick.h"
#include "i_system.h"
#include "i_timer.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_config.h"
#include "m_misc.h"
#include "tables.h"
#include "v_diskicon.h"
#include "v_video.h"
#include "w_wad.h"
#include "z_zone.h"

#include "pico/multicore.h"
#include "pico/sync.h"
#include "pico/time.h"
#include "hardware/gpio.h"
#include "picodoom.h"
#include "image_decoder.h"
#if PICO_ON_DEVICE
#include "hardware/dma.h"
#include "hardware/structs/xip_ctrl.h"
#endif
#include "gb_cart.h"
#define PICO_SCANVIDEO_PIXEL_FROM_RGB8(r, g, b) ((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))   // RGB565

#define YELLOW_SUBMARINE 0
#define SUPPORT_TEXT 1
#if SUPPORT_TEXT
typedef struct __packed {
    const char * const name;
    const uint8_t * const data;
    const uint8_t w;
    const uint8_t h;
} txt_font_t;
#define TXT_SCREEN_W 80
#include "fonts/normal.h"

static uint16_t ega_colors[] = {
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x00, 0x00, 0x00),         // 0: Black
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x00, 0x00, 0xa8),         // 1: Blue
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x00, 0xa8, 0x00),         // 2: Green
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x00, 0xa8, 0xa8),         // 3: Cyan
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xa8, 0x00, 0x00),         // 4: Red
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xa8, 0x00, 0xa8),         // 5: Magenta
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xa8, 0x54, 0x00),         // 6: Brown
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xa8, 0xa8, 0xa8),         // 7: Grey
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x54, 0x54, 0x54),         // 8: Dark grey
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x54, 0x54, 0xfe),         // 9: Bright blue
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x54, 0xfe, 0x54),         // 10: Bright green
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0x54, 0xfe, 0xfe),         // 11: Bright cyan
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xfe, 0x54, 0x54),         // 12: Bright red
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xfe, 0x54, 0xfe),         // 13: Bright magenta
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xfe, 0xfe, 0x54),         // 14: Yellow
    PICO_SCANVIDEO_PIXEL_FROM_RGB8(0xfe, 0xfe, 0xfe),         // 15: Bright white
};
#endif

// todo temproarly turned this off because it causes a seeming bug in scanvideo (perhaps only with the new callback stuff) where the last repeated scanline of a pixel line is freed while shown
//  note it may just be that this happens anyway, but usually we are writing slower than the beam?
#define USE_INTERP PICO_ON_DEVICE
#if USE_INTERP
#include "hardware/interp.h"
#endif

CU_REGISTER_DEBUG_PINS(scanline_copy)
//CU_SELECT_DEBUG_PINS(scanline_copy)

static const patch_t *stbar;

volatile uint8_t interp_in_use;

#define USE_1280x1024x60 1

// display has been set up?

static boolean initialized = false;

boolean screenvisible = true;

//int vga_porch_flash = false;

//static int startup_delay = 1000;

// The screen buffer; this is modified to draw things to the screen
//pixel_t *I_VideoBuffer = NULL;
// Gamma correction level to use

boolean screensaver_mode = false;

isb_int8_t usegamma = 0;

// Joystick/gamepad hysteresis
unsigned int joywait = 0;

pixel_t *I_VideoBuffer; // todo can't have this

uint8_t __aligned(4) frame_buffer[2][SCREENWIDTH*MAIN_VIEWHEIGHT];
static uint16_t palette[256];
static uint16_t __scratch_x("shared_pal") shared_pal[NUM_SHARED_PALETTES][16];
static int8_t next_pal=-1;

semaphore_t render_frame_ready, display_frame_freed;
semaphore_t core1_launch;

uint8_t *text_screen_data;
static uint32_t *text_scanline_buffer_start;
static uint8_t *text_screen_cpy;
static uint8_t *text_font_cpy;


#if USE_INTERP
static interp_hw_save_t interp0_save, interp1_save;
static boolean interp_updated;
static boolean need_save;

static inline void interp_save_static(interp_hw_t *interp, interp_hw_save_t *saver) {
    saver->accum[0] = interp->accum[0];
    saver->accum[1] = interp->accum[1];
    saver->base[0] = interp->base[0];
    saver->base[1] = interp->base[1];
    saver->base[2] = interp->base[2];
    saver->ctrl[0] = interp->ctrl[0];
    saver->ctrl[1] = interp->ctrl[1];
}

static inline void interp_restore_static(interp_hw_t *interp, interp_hw_save_t *saver) {
    interp->accum[0] = saver->accum[0];
    interp->accum[1] = saver->accum[1];
    interp->base[0] = saver->base[0];
    interp->base[1] = saver->base[1];
    interp->base[2] = saver->base[2];
    interp->ctrl[0] = saver->ctrl[0];
    interp->ctrl[1] = saver->ctrl[1];
}
#endif

void I_ShutdownGraphics(void)
{
}

//
// I_StartFrame
//
void I_StartFrame (void)
{
    // er?
}

//
// Set the window title
//

void I_SetWindowTitle(const char *title)
{
//    window_title = title;
}

//
// I_SetPalette
//
void I_SetPaletteNum(int doompalette)
{
    next_pal = doompalette;
}

//
// I_FinishUpdate
//
void I_FinishUpdate (void)
{
}

uint8_t display_frame_index;
uint8_t display_overlay_index;
uint8_t display_video_type;

typedef void (*scanline_func)(uint32_t *dest, int scanline);

static void scanline_func_none(uint32_t *dest, int scanline);
static void scanline_func_double(uint32_t *dest, int scanline);
static void scanline_func_single(uint32_t *dest, int scanline);
static void scanline_func_wipe(uint32_t *dest, int scanline);

scanline_func scanline_funcs[] = {
        scanline_func_none,     // VIDEO_TYPE_NONE
        NULL,                   // VIDEO_TYPE_TEXT
        scanline_func_single,   // VIDEO_TYPE_SAVING
        scanline_func_double,   // VIDEO_TYPE_DOUBLE
        scanline_func_single,   // VIDEO_TYPE_SINGLE
        scanline_func_wipe,     // VIDEO_TYPE_WIPE
};

uint8_t *wipe_yoffsets; // position of start of y in each column
int16_t *wipe_yoffsets_raw;
uint32_t *wipe_linelookup; // offset of each line from start of screenbuffer (can be negative for FB 1 to FB 0)
uint8_t next_video_type;
uint8_t next_frame_index; // todo combine with video type?
uint8_t next_overlay_index;
#if !DEMO1_ONLY
uint8_t *next_video_scroll;
uint8_t *video_scroll;
#endif
volatile uint8_t wipe_min;

#pragma GCC push_options
#if PICO_ON_DEVICE
#pragma GCC optimize("O3")
#endif

static inline void palette_convert_scanline(uint32_t *dest, const uint8_t *src) {
#if USE_INTERP
    if (interp_updated != 1) {
                if (need_save) {
                    interp_save_static(interp0, &interp0_save);
                    interp_save_static(interp1, &interp1_save);
                }
                interp_config c = interp_default_config();
                interp_config_set_shift(&c, 0);
                interp_config_set_mask(&c, 0, 7);
                interp_set_config(interp0, 0, &c);
                interp_config_set_shift(&c, 16);
                interp_set_config(interp1, 0, &c);
                interp_config_set_shift(&c, 8);
                interp_config_set_cross_input(&c, true);
                interp_set_config(interp0, 1, &c);
                interp_config_set_shift(&c, 24);
                interp_set_config(interp1, 1, &c);
                uint32_t palette_div2 = ((uintptr_t)palette) >> 1;
                interp0->base[0] = palette_div2;
                interp0->base[1] = palette_div2;
                interp1->base[0] = palette_div2;
                interp1->base[1] = palette_div2;
                interp_updated = 1;
            }
            extern void palette8to16(uint32_t *dest, const uint8_t *src, uint words);
            palette8to16(dest, src, SCREENWIDTH);
//            dest[4] = (255-scanline) * 0x2000;
            dest += SCREENWIDTH / 2;
//            dest[-4] = (255-scanline) * 0x10001;
#else
    for (int i = 0; i < SCREENWIDTH; i += 2) {
        uint32_t val = palette[*src++];
        val |= (palette[*src++]) << 16;
        *dest++ = val;
    }
#endif
}
static void scanline_func_none(uint32_t *dest, int scanline) {
    memset(dest, 0, SCREENWIDTH * 2);
}


static void __scratch_x("scanlines") scanline_func_double(uint32_t *dest, int scanline) {
    if (scanline < MAIN_VIEWHEIGHT) {
        const uint8_t *src = frame_buffer[display_frame_index] + scanline * SCREENWIDTH;
//        if (scanline == 100) {
//            printf("SL %d %p\n", display_frame_index, &frame_buffer[display_frame_index]);
//        }
        palette_convert_scanline(dest, src);
    } else {
        // we expect everything to be overdrawn by statusbar so we do nothing
    }
}

static void __not_in_flash_func(scanline_func_single)(uint32_t *dest, int scanline) {
    uint8_t *src;
    if (scanline < MAIN_VIEWHEIGHT) {
        src = frame_buffer[display_frame_index] + scanline * SCREENWIDTH;
    } else {
        src = frame_buffer[display_frame_index^1] + (scanline - 32) * SCREENWIDTH;
    }
#if !DEMO1_ONLY
    if (video_scroll) {
        for(int i=SCREENWIDTH-1;i>0;i--) {
            src[i] = src[i-1];
        }
        src[0] = video_scroll[scanline];
    }
#endif
    palette_convert_scanline(dest, src);
}

static void scanline_func_wipe(uint32_t *dest, int scanline) {
    const uint8_t *src;
#if 0
    if (scanline < MAIN_VIEWHEIGHT) {
        src = frame_buffer[display_frame_index^1] + scanline * SCREENWIDTH;
    } else {
        src = frame_buffer[display_frame_index] + (scanline - 32) * SCREENWIDTH;
    }
    palette_convert_scanline(dest, src);
    return;
#endif
    if (scanline < MAIN_VIEWHEIGHT) {
        src = frame_buffer[display_frame_index];
    } else {
        src = frame_buffer[display_frame_index^1] - 32 * SCREENWIDTH;
    }
    assert(wipe_yoffsets && wipe_linelookup);
    uint16_t *d = (uint16_t *)dest;
    src += scanline * SCREENWIDTH;
    for (int i = 0; i < SCREENWIDTH; i++) {
        int rel = scanline - wipe_yoffsets[i];
        if (rel < 0) {
            d[i] = palette[src[i]];
        } else {
            const uint8_t *flip;
#if PICO_ON_DEVICE
            flip = (const uint8_t *)wipe_linelookup[rel];
#else
            flip = &frame_buffer[0][0] + wipe_linelookup[rel];
#endif
            // todo better protection here
            if (flip >= &frame_buffer[0][0] && flip < &frame_buffer[0][0] + 2 * SCREENWIDTH * MAIN_VIEWHEIGHT) {
                d[i] = palette[flip[i]];
            }
        }
    }
}

static inline uint draw_vpatch(uint16_t *dest, patch_t *patch, vpatchlist_t *vp, uint off) {
    int repeat = vp->entry.repeat;
    dest += vp->entry.x;
    int w = vpatch_width(patch);
    const uint8_t *data0 = vpatch_data(patch);
    const uint8_t *data = data0 + off;
    if (!vpatch_has_shared_palette(patch)) {
        const uint8_t *pal = vpatch_palette(patch);
        switch (vpatch_type(patch)) {
            case vp4_runs: {
                uint16_t *p = dest;
                uint16_t *pend = dest + w;
                uint8_t gap;
                while (0xff != (gap = *data++)) {
                    p += gap;
                    int len = *data++;
                    for (int i = 1; i < len; i += 2) {
                        uint v = *data++;
                        *p++ = palette[pal[v & 0xf]];
                        *p++ = palette[pal[v >> 4]];
                    }
                    if (len & 1) {
                        *p++ = palette[pal[(*data++) & 0xf]];
                    }
                    assert(p <= pend);
                    if (p == pend) break;
                }
                break;
            }
            case vp4_alpha: {
                uint16_t *p = dest;
                for (int i = 0; i < w / 2; i++) {
                    uint v = *data++;
                    if (v & 0xf) p[0] = palette[pal[v & 0xf]];
                    if (v >> 4) p[1] = palette[pal[v >> 4]];
                    p += 2;
                }
                if (w & 1) {
                    uint v = *data++;
                    if (v & 0xf) p[0] = palette[pal[v & 0xf]];
                }
                break;
            }
            case vp4_solid: {
                uint16_t *p = dest;
                for (int i = 0; i < w / 2; i++) {
                    uint v = *data++;
                    p[0] = palette[pal[v & 0xf]];
                    p[1] = palette[pal[v >> 4]];
                    p += 2;
                }
                if (w & 1) {
                    uint v = *data++;
                    p[0] = palette[pal[v & 0xf]];
                }
                break;
            }
            case vp6_runs: {
                uint16_t *p = dest;
                uint16_t *pend = dest + w;
                uint8_t gap;
                while (0xff != (gap = *data++)) {
                    p += gap;
                    int len = *data++;
                    for (int i = 3; i < len; i += 4) {
                        uint v = *data++;
                        v |= (*data++) << 8;
                        v |= (*data++) << 16;
                        *p++ = palette[pal[v & 0x3f]];
                        *p++ = palette[pal[(v >> 6) & 0x3f]];
                        *p++ = palette[pal[(v >> 12) & 0x3f]];
                        *p++ = palette[pal[(v >> 18) & 0x3f]];
                    }
                    len &= 3;
                    if (len--) {
                        uint v = *data++;
                        *p++ = palette[pal[v & 0x3f]];
                        if (len--) {
                            v >>= 6;
                            v |= (*data++) << 2;
                            *p++ = palette[pal[v & 0x3f]];
                            if (len--) {
                                v >>= 6;
                                v |= (*data++) << 4;
                                *p++ = palette[pal[v & 0x3f]];
                                assert(!len);
                            }
                        }
                    }
                    assert(p <= pend);
                    if (p == pend) break;
                }
                break;
            }
            case vp8_runs: {
                uint16_t *p = dest;
                uint16_t *pend = dest + w;
                uint8_t gap;
                while (0xff != (gap = *data++)) {
                    p += gap;
                    int len = *data++;
                    for (int i = 0; i < len; i++) {
                        *p++ = palette[pal[*data++]];
                    }
                    assert(p <= pend);
                    if (p == pend) break;
                }
                break;
            }
            case vp_border: {
                dest[0] = palette[*data++];
                uint16_t col = palette[*data++];
                for (int i = 1; i < w - 1; i++) dest[i] = col;
                dest[w-1] = palette[*data++];
                break;
            }
            default:
                assert(false);
                break;
        }
    } else {
        uint sp = vpatch_shared_palette(patch);
        uint16_t *pal16 = shared_pal[sp];
        assert(sp < NUM_SHARED_PALETTES);
        switch (vpatch_type(patch)) {
            case vp4_solid: {
#if PICO_ON_DEVICE
                if (patch == stbar) {
                    static const uint8_t *cached_data;
#if PICO_RP2040
                    static uint32_t __scratch_x("data_cache") data_cache[41];
#else
                    // short of scratch space on RP2350 for some reason, so lets put this in main RAM
                    static uint32_t data_cache[41];
#endif
                    int i = 0;
                    uint32_t *d = (uint32_t *) dest;
#define DMA_CHANNEL 11
                    if (cached_data == data) {
                        const uint8_t *source = (const uint8_t *) data_cache;
                        // we need to correct for the misalignment of data, because the XIP copy ignores the low 2 bits...
                        // the raw bitmap data is always misaligned by 3 (the size of the header in the case of stbar)
                        source += 3;
                        for (; source < (const uint8_t *) dma_hw->ch[DMA_CHANNEL].al1_write_addr; source++) {
                            uint32_t val = pal16[source[0] & 0xf];
                            val |= (pal16[source[0] >> 4]) << 16;
                            *d++ = val;
                        }
                        source -= 3;
                        i = (source - (const uint8_t *) data_cache);
                    }
                    if (true) {
                        //                        once = true;
                        xip_ctrl_hw->stream_ctr = 0;
                        // workaround yucky bug
#if !PICO_RP2350
                        (void) *(io_rw_32 *) XIP_NOCACHE_NOALLOC_BASE;
                        xip_ctrl_hw->stream_fifo;
#endif
                        dma_channel_abort(DMA_CHANNEL);
                        dma_channel_config c = dma_channel_get_default_config(DMA_CHANNEL);
                        channel_config_set_read_increment(&c, false);
                        channel_config_set_write_increment(&c, true);
                        channel_config_set_dreq(&c, DREQ_XIP_STREAM);
#if !PICO_RP2350
                        dma_channel_set_read_addr(DMA_CHANNEL, (void *) XIP_AUX_BASE, false);
#else
                        dma_channel_set_read_addr(DMA_CHANNEL, &xip_ctrl_hw->stream_fifo, false);
#endif
                        dma_channel_set_config(DMA_CHANNEL, &c, false);
                        cached_data = data + SCREENWIDTH / 2;
                        xip_ctrl_hw->stream_addr = (uintptr_t) cached_data;
                        xip_ctrl_hw->stream_ctr = 41;
                        __compiler_memory_barrier();
                        dma_channel_transfer_to_buffer_now(DMA_CHANNEL, data_cache, 41);
                    }
                    for (; i < SCREENWIDTH / 2; i++) {
                        uint32_t val = pal16[data[i] & 0xf];
                        val |= (pal16[data[i] >> 4]) << 16;
                        *d++ = val;
                    }
                    data += SCREENWIDTH / 2;
                    break; // early break from switch
                }
#endif
                if (((uintptr_t)dest)&3) {
                    uint16_t *p = dest;
                    for (int i = 0; i < w / 2; i++) {
                        uint v = *data++;
                        p[0] = pal16[v & 0xf];
                        p[1] = pal16[v >> 4];
                        p += 2;
                    }
                } else {
                    uint32_t *wide = (uint32_t *) dest;
                    for (int i = 0; i < w / 2; i++) {
                        uint v = *data++;
                        wide[i] = pal16[v & 0xf] | (pal16[v >> 4] << 16);
                    }
                }
                if (w & 1) {
                    uint v = *data++;
                    dest[w-1] = pal16[v & 0xf];
                }
                break;
            }
            case vp4_alpha: {
                uint16_t *p = dest;
                for (int i = 0; i < w / 2; i++) {
                    uint v = *data++;
                    if (v & 0xf) p[0] = pal16[v & 0xf];
                    if (v >> 4) p[1] = pal16[v >> 4];
                    p += 2;
                }
                if (w & 1) {
                    uint v = *data++;
                    if (v & 0xf) p[0] = pal16[v & 0xf];
                }
                break;
            }
            default:
                assert(false);
        }
    }
    if (repeat) {
        // we need them to be solid... which they are, but if not you'll just get some visual funk
        //assert(vpatch_type(patch) == vp4_solid);
        if (vp->entry.patch_handle == VPATCH_M_THERMM) w--; // hackity hack
        for(int i=0;i<repeat*w;i++) {
            dest[w+i] = dest[i];
        }
    }
    return data - data0;
}

// this is not in flash as quite large and only once per frame
void __noinline new_frame_init_overlays_palette_and_wipe() {
    // re-initialize our overlay drawing
    if (display_video_type >= FIRST_VIDEO_TYPE_WITH_OVERLAYS) {
        memset(vpatchlists->vpatch_next, 0, sizeof(vpatchlists->vpatch_next));
        memset(vpatchlists->vpatch_starters, 0, sizeof(vpatchlists->vpatch_starters));
        memset(vpatchlists->vpatch_doff, 0, sizeof(vpatchlists->vpatch_doff));
        vpatchlist_t *overlays = vpatchlists->overlays[display_overlay_index];
        // do it in reverse so our linked lists are in ascending order
        for (int i = overlays->header.size - 1; i > 0; i--) {
            assert(overlays[i].entry.y < count_of(vpatchlists->vpatch_starters));
            vpatchlists->vpatch_next[i] = vpatchlists->vpatch_starters[overlays[i].entry.y];
            vpatchlists->vpatch_starters[overlays[i].entry.y] = i;
        }
        if (next_pal != -1) {
            static const uint8_t *playpal;
            static bool calculate_palettes;
            if (!playpal) {
                lumpindex_t l = W_GetNumForName("PLAYPAL");
                playpal = W_CacheLumpNum(l, PU_STATIC);
                calculate_palettes = W_LumpLength(l) == 768;
            }
            if (!calculate_palettes || !next_pal) {
                const uint8_t *doompalette = playpal + next_pal * 768;
                for (int i = 0; i < 256; i++) {
                    int r = *doompalette++;
                    int g = *doompalette++;
                    int b = *doompalette++;
                    if (usegamma) {
                        r = gammatable[usegamma-1][r];
                        g = gammatable[usegamma-1][g];
                        b = gammatable[usegamma-1][b];
                    }
                    palette[i] = PICO_SCANVIDEO_PIXEL_FROM_RGB8(gb_gamma[r], gb_gamma[g], gb_gamma[b]);
                }
            } else {
                int mul, r0, g0, b0;
                if (next_pal < 9) {
                    mul = next_pal * 65536 / 9;
                    r0 = 255; g0 = b0 = 0;
                } else if (next_pal < 13) {
                    mul = (next_pal - 8) * 65536 / 8;
                    r0 = 215; g0 = 186; b0 = 69;
                } else {
                    mul = 65536 / 8;
                    r0 = b0 = 0; g0 = 256;
                }
                const uint8_t *doompalette = playpal;
                for (int i = 0; i < 256; i++) {
                    int r = *doompalette++;
                    int g = *doompalette++;
                    int b = *doompalette++;
                    r += ((r0 - r) * mul) >> 16;
                    g += ((g0 - g) * mul) >> 16;
                    b += ((b0 - b) * mul) >> 16;
                    palette[i] = PICO_SCANVIDEO_PIXEL_FROM_RGB8(gb_gamma[r], gb_gamma[g], gb_gamma[b]);
                }
            }
            next_pal = -1;
            assert(vpatch_type(stbar) == vp4_solid); // no transparent, no runs, 4 bpp
            for (int i = 0; i < NUM_SHARED_PALETTES; i++) {
                patch_t *patch = resolve_vpatch_handle(vpatch_for_shared_palette[i]);
                assert(vpatch_colorcount(patch) <= 16);
                assert(vpatch_has_shared_palette(patch));
                for (int j = 0; j < 16; j++) {
                    shared_pal[i][j] = palette[vpatch_palette(patch)[j]];
                }
            }
        }
        if (display_video_type == VIDEO_TYPE_WIPE) {
//            printf("WIPEMIN %d\n", wipe_min);
            if (wipe_min <= 200) {
                bool regular = display_overlay_index; // just happens to toggle every frame
                int new_wipe_min = 200;
                for (int i = 0; i < SCREENWIDTH; i++) {
                    int v;
                    if (wipe_yoffsets_raw[i] < 0) {
                        if (regular) {
                            wipe_yoffsets_raw[i]++;
                        }
                        v = 0;
                    } else {
                        int dy = (wipe_yoffsets_raw[i] < 16) ? (1 + wipe_yoffsets_raw[i] + regular) / 2 : 4;
                        if (wipe_yoffsets_raw[i] + dy > 200) {
                            v = 200;
                        } else {
                            wipe_yoffsets_raw[i] += dy;
                            v = wipe_yoffsets_raw[i];
                        }
                    }
                    wipe_yoffsets[i] = v;
                    if (v < new_wipe_min) new_wipe_min = v;
                }
                assert(new_wipe_min >= wipe_min);
                wipe_min = new_wipe_min;
            }
        }
    }
}

// this method moved out of scratchx because we didn't have quite enough space for core1 stack
void __no_inline_not_in_flash_func(new_frame_stuff)() {
    // this part of the per frame code is in RAM as it is needed during save
    if (sem_available(&render_frame_ready)) {
        sem_acquire_blocking(&render_frame_ready);
        display_video_type = next_video_type;
        display_frame_index = next_frame_index;
        display_overlay_index = next_overlay_index;
#if !DEMO1_ONLY
        video_scroll = next_video_scroll; // todo does this waste too much space
#endif
        sem_release(&display_frame_freed);
    } else {
#if !DEMO1_ONLY
        video_scroll = NULL;
#endif
    }
    if (display_video_type != VIDEO_TYPE_SAVING) {
        // this stuff is large (so in flash) and not needed in save move
        new_frame_init_overlays_palette_and_wipe();
    }
}

// ---------------------------------------------------------------- Game Boy output
// One frame: compose the lines exactly as the VGA scanline callback did, box-filter them down to 160 pixels
// wide (1 or 2 source lines per Game Boy line), then per 8x8 tile pick the closest of 8 color ramps (CGB BG
// palettes) and dither the tile's brightness onto that ramp with a 4x4 ordered dither (stable between frames).
// Three layouts:
//   level  3D view (lines 0-167) -> 160x120, and our own 160x24 HUD (health / ammo / armor / keys) below it,
//          instead of Doom's status bar, which is unreadable at half size
//   menu   x 40-279 -> 160 (1.5:1 instead of 2:1) so menu text is a third larger, all 200 lines
//   full   320x200 -> 160x144 (title, intermission, finale, wipes)
// Buffer: 360 tiles (16 bytes, 2bpp, color index = brightness 0-3), then the 18 x 32 attribute map.
// DMG: 160x72 grayscale (the ROM shows every line twice), 180 tiles, level view 60 lines + a 12-line HUD.

#include "doom/doomstat.h"
#include "doom/d_items.h"

// Colors (CGB): 8 palettes ("ramps", darkest .. brightest), and each tile uses the one that fits its mean color
// best, with ordered dither between the ramp's 4 colors by brightness. The ramps adapt to the scene: every
// frame, each pixel is counted towards the ramp color it was nearest to, and after the frame each color moves
// towards the mean of its pixels (one k-means step per frame, damped, so the palettes follow the scene without
// flicker). A ramp no tile chose is reseeded from the worst-fitting tile. The frame carries the 8 palettes it
// was drawn with; the ROM loads them with the map flip. In a level the HUD keeps fixed ramps: gray (labels),
// red (numbers), and blue / yellow while that key is held. They start as the fixed ramps below.
#define NRAMP 8
static const uint8_t FIXED_RGB[NRAMP][4][3] = {   // darkest .. brightest, in display (gamma-lifted) space
    {{0, 0, 0}, {0x55, 0x55, 0x55}, {0xaa, 0xaa, 0xaa}, {0xff, 0xff, 0xff}},   // 0 gray
    {{0, 0, 0}, {0x5e, 0x4c, 0x38}, {0xb0, 0x98, 0x78}, {0xff, 0xf0, 0xd8}},   // 1 tan
    {{0, 0, 0}, {0x50, 0x30, 0x10}, {0x9c, 0x64, 0x30}, {0xe8, 0xb0, 0x70}},   // 2 brown
    {{0, 0, 0}, {0x6c, 0x0c, 0x08}, {0xc8, 0x30, 0x20}, {0xff, 0x90, 0x70}},   // 3 red
    {{0, 0, 0}, {0x78, 0x40, 0x08}, {0xe0, 0x8c, 0x18}, {0xff, 0xe0, 0x70}},   // 4 orange / yellow
    {{0, 0, 0}, {0x28, 0x48, 0x18}, {0x58, 0x9c, 0x30}, {0xb8, 0xf0, 0x78}},   // 5 green
    {{0, 0, 0}, {0x20, 0x2c, 0x68}, {0x50, 0x68, 0xc8}, {0xb0, 0xc8, 0xff}},   // 6 blue
    {{0, 0, 0}, {0x3c, 0x3c, 0x1c}, {0x80, 0x78, 0x4c}, {0xd0, 0xc8, 0xa0}},   // 7 olive
};
enum { R_GRAY, R_TAN, R_BROWN, R_RED, R_ORANGE, R_GREEN, R_BLUE, R_OLIVE };
enum { S_GRAY, S_RED, S_BLUE, S_YELLOW };          // HUD palette slots in a level (fixed)

static uint8_t ramp_rgb[NRAMP][4][3];             // the palettes of the frame being drawn
static bool ramp_fixed[NRAMP];
typedef struct { uint32_t r, g, b, n; } col_acc_t;
static col_acc_t ramp_acc[NRAMP][4];              // this frame's pixels nearest each ramp color
static uint32_t ramp_tiles[NRAMP];
#define NWORST 8
static struct { int err; uint8_t c[3]; } worst[NWORST];   // worst-fitting tiles (for reseeding)

static uint16_t ramp_pos[NRAMP][256];             // luma -> position on the ramp, 0..768 (256 per step)
static uint8_t ramp_col[NRAMP][256][3];           // luma -> ramp color at that position
static bool tables_ready;

#define LUMA(r, g, b) (((r) * 77 + (g) * 150 + (b) * 29) >> 8)

static void gb_tables_init(void) {
    if (!tables_ready) memcpy(ramp_rgb, FIXED_RGB, sizeof ramp_rgb);
    for (int p = 0; p < NRAMP; p++) {
        int L[4];
        for (int k = 0; k < 4; k++) L[k] = LUMA(ramp_rgb[p][k][0], ramp_rgb[p][k][1], ramp_rgb[p][k][2]);
        for (int y = 0; y < 256; y++) {
            int pos;
            if (y <= L[0]) pos = 0;
            else if (y >= L[3]) pos = 768;
            else {
                int k = 0;
                while (y > L[k + 1]) k++;
                pos = k * 256 + (y - L[k]) * 256 / (L[k + 1] - L[k] ? L[k + 1] - L[k] : 1);
            }
            ramp_pos[p][y] = (uint16_t)pos;
            int k = pos >> 8, f = pos & 255;
            for (int c = 0; c < 3; c++) {
                int c0 = ramp_rgb[p][k][c], c1 = k < 3 ? ramp_rgb[p][k + 1][c] : c0;
                ramp_col[p][y][c] = (uint8_t)(c0 + ((c1 - c0) * f >> 8));
            }
        }
    }
    tables_ready = true;
}

void gb_palette_bytes(uint8_t out[64]) {         // CGB BG palettes 0-7, 15-bit BGR little endian
    if (!tables_ready) gb_tables_init();
    for (int p = 0; p < NRAMP; p++)
        for (int k = 0; k < 4; k++) {
            uint v = (ramp_rgb[p][k][0] >> 3) | (ramp_rgb[p][k][1] >> 3) << 5 | (ramp_rgb[p][k][2] >> 3) << 10;
            out[p * 8 + k * 2] = (uint8_t)v;
            out[p * 8 + k * 2 + 1] = (uint8_t)(v >> 8);
        }
}

static uint32_t __aligned(4) gb_line[SCREENWIDTH / 2 + 8];
static uint16_t acc_r[160], acc_g[160], acc_b[160];
static uint8_t rows[8][160][3];                   // one tile row of filtered RGB
static uint8_t hud[24][160];                      // HUD pixels: brightness 0-3
static uint8_t hud_ramp[3][20];
static uint8_t gb_bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

enum { MODE_FULL, MODE_LEVEL, MODE_MENU };

static void __not_in_flash_func(acc_line)(const uint16_t *line, int mode) {
    if (mode != MODE_MENU) {
        for (int x = 0; x < 160; x++) {
            uint p0 = line[2 * x], p1 = line[2 * x + 1];
            acc_r[x] += (p0 >> 11) + (p1 >> 11);
            acc_g[x] += ((p0 >> 5) & 63) + ((p1 >> 5) & 63);
            acc_b[x] += (p0 & 31) + (p1 & 31);
        }
    } else {                                     // 3 source pixels -> 2: (2a + b) / 3, (b + 2c) / 3
        const uint16_t *s = line + 40;
        for (int x = 0; x < 160; x += 2, s += 3) {
            uint a = s[0], b = s[1], c = s[2];
            acc_r[x] += 2 * (a >> 11) + (b >> 11);
            acc_g[x] += 2 * ((a >> 5) & 63) + ((b >> 5) & 63);
            acc_b[x] += 2 * (a & 31) + (b & 31);
            acc_r[x + 1] += (b >> 11) + 2 * (c >> 11);
            acc_g[x + 1] += ((b >> 5) & 63) + 2 * ((c >> 5) & 63);
            acc_b[x + 1] += (b & 31) + 2 * (c & 31);
        }
    }
}

static void __not_in_flash_func(emit_line)(int row, uint wsum) {   // accumulators -> rows[row], 8-bit RGB
    uint m5 = 255u * 65536u / (31u * wsum), m6 = 255u * 65536u / (63u * wsum);
    uint8_t *d = rows[row][0];
    for (int x = 0; x < 160; x++) {
        d[0] = (uint8_t)((acc_r[x] * m5) >> 16);
        d[1] = (uint8_t)((acc_g[x] * m6) >> 16);
        d[2] = (uint8_t)((acc_b[x] * m5) >> 16);
        d += 3;
        acc_r[x] = acc_g[x] = acc_b[x] = 0;
    }
}

static inline uint8_t *tile_at(uint8_t *buf, int ty, int tx) { return buf + (ty * 20 + tx) * 16; }

static void __not_in_flash_func(pack_tile_row)(uint8_t *buf, int ty, uint8_t bank_attr) {
    for (int tx = 0; tx < 20; tx++) {
        uint sr = 0, sg = 0, sb = 0;
        for (int y = 0; y < 8; y++) {
            const uint8_t *px = rows[y][tx * 8];
            for (int i = 0; i < 8; i++, px += 3) { sr += px[0]; sg += px[1]; sb += px[2]; }
        }
        int mr = sr >> 6, mg = sg >> 6, mb = sb >> 6, my = LUMA(mr, mg, mb);
        int best = 0, best_err = 1 << 30;
        for (int p = 0; p < NRAMP; p++) {
            const uint8_t *c = ramp_col[p][my];
            int dr = mr - c[0], dg = mg - c[1], db = mb - c[2];
            int e = (dr < 0 ? -dr : dr) + (dg < 0 ? -dg : dg) + (db < 0 ? -db : db);
            if (p == S_GRAY && ramp_fixed[p]) e -= 6;   // a little bias to gray: less color noise on neutral walls
            if (e < best_err) { best_err = e; best = p; }
        }
        bool learn = !ramp_fixed[best];
        if (learn) {
            ramp_tiles[best]++;
            int w = 0;                               // the worst fits, for reseeding unused ramps
            for (int i = 1; i < NWORST; i++) if (worst[i].err < worst[w].err) w = i;
            if (best_err > worst[w].err) {
                worst[w].err = best_err;
                worst[w].c[0] = (uint8_t)mr; worst[w].c[1] = (uint8_t)mg; worst[w].c[2] = (uint8_t)mb;
            }
        }
        col_acc_t *acc = ramp_acc[best];
        const uint16_t *pos = ramp_pos[best];
        uint8_t *t = tile_at(buf, ty, tx);
        for (int y = 0; y < 8; y++) {
            const uint8_t *px = rows[y][tx * 8];
            const uint8_t *bay = gb_bayer[y & 3];
            uint lo = 0, hi = 0;
            for (int i = 0; i < 8; i++, px += 3) {
                uint ps = pos[LUMA(px[0], px[1], px[2])];
                uint level = (ps + (bay[i & 3] * 2 + 1) * 8) >> 8;
                if (level > 3) level = 3;
                lo = (lo << 1) | (level & 1);
                hi = (hi << 1) | (level >> 1);
                if (learn) {
                    col_acc_t *a = &acc[(ps + 128) >> 8 > 3 ? 3 : (ps + 128) >> 8];
                    a->r += px[0]; a->g += px[1]; a->b += px[2]; a->n++;
                }
            }
            t[y * 2] = (uint8_t)lo;
            t[y * 2 + 1] = (uint8_t)hi;
        }
        buf[GB_FRAME_BYTES + ty * 32 + tx] = bank_attr | (uint8_t)best;
    }
}

// ---- HUD
static const uint8_t digit4x7[10][7] = {      // bit 3 = left
    {6, 9, 9, 9, 9, 9, 6}, {4, 12, 4, 4, 4, 4, 14}, {6, 9, 1, 2, 4, 8, 15}, {14, 1, 1, 6, 1, 1, 14},
    {9, 9, 9, 15, 1, 1, 1}, {15, 8, 14, 1, 1, 9, 6}, {6, 8, 8, 14, 9, 9, 6}, {15, 1, 2, 4, 4, 4, 4},
    {6, 9, 9, 6, 9, 9, 6}, {6, 9, 9, 7, 1, 1, 6}};
static const char glyph_chars[] = "HEALTMOR";
static const uint8_t glyph5x7[8][7] = {       // bit 4 = left
    {17, 17, 17, 31, 17, 17, 17}, {31, 16, 16, 30, 16, 16, 31}, {14, 17, 17, 31, 17, 17, 17},
    {16, 16, 16, 16, 16, 16, 31}, {31, 4, 4, 4, 4, 4, 4}, {17, 27, 21, 21, 17, 17, 17},
    {14, 17, 17, 17, 17, 17, 14}, {30, 17, 17, 30, 20, 18, 17}};

static void hud_text(int x, int y, const char *s, uint8_t level) {
    for (; *s; s++, x += 6) {
        const char *g = strchr(glyph_chars, *s);
        if (!g) continue;
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (glyph5x7[g - glyph_chars][r] & (16 >> c)) hud[y + r][x + c] = level;
    }
}

static void hud_number(int cx, int y, int v, int vs) {   // 2x-wide digits (vs: 1x / 2x tall), dark drop shadow
    char b[4];
    if (v < 0) v = 0;
    if (v > 999) v = 999;
    int n = 0;
    do { b[n++] = (char)(v % 10); v /= 10; } while (v);
    int w = n * 9 - 1, x0 = cx - w / 2;
    for (int pass = 0; pass < 2; pass++) {
        int off = pass ? 0 : 1;
        uint8_t level = pass ? 3 : 1;
        for (int i = 0; i < n; i++) {
            const uint8_t *d = digit4x7[(int)b[n - 1 - i]];
            for (int r = 0; r < 7 * vs; r++)
                for (int c = 0; c < 8; c++)
                    if (d[r / vs] & (8 >> (c >> 1))) {
                        int xx = x0 + i * 9 + c + off, yy = y + r + off;
                        if (xx < 160 && yy < 24) hud[yy][xx] = level;
                    }
        }
    }
}

static void hud_draw(uint8_t *buf, uint8_t bank_attr) {
    const player_t *pl = &players[consoleplayer];
    memset(hud, 0, sizeof hud);
    memset(hud_ramp, S_GRAY, sizeof hud_ramp);
    hud_text(6, 0, "HEALTH", 2);
    hud_text(48 + 12, 0, "AMMO", 2);
    hud_text(96 + 9, 0, "ARMOR", 2);
    hud_number(24, 9, pl->health, 2);
    int am = weaponinfo[pl->readyweapon].ammo;
    if (am != am_noammo) hud_number(72, 9, pl->ammo[am], 2);
    hud_number(120, 9, pl->armorpoints, 2);
    for (int r = 0; r < 3; r++) for (int tx = 0; tx < 18; tx++) if (r) hud_ramp[r][tx] = S_RED;
    static const uint8_t key_ramp[3] = {S_BLUE, S_YELLOW, S_RED};
    for (int k = 0; k < 3; k++) {             // blue / yellow / red: card or skull key
        if (!pl->cards[k] && !pl->cards[k + 3]) continue;   // (empty: gray, black)
        hud_ramp[k][18] = hud_ramp[k][19] = key_ramp[k];
        for (int y = 1; y < 7; y++)
            for (int x = 146; x < 158; x++) hud[k * 8 + y][x] = (y == 1 || y == 6 || x == 146 || x == 157) ? 2 : 3;
    }
    for (int r = 0; r < 3; r++)
        for (int tx = 0; tx < 20; tx++) {
            uint8_t *t = tile_at(buf, 15 + r, tx);
            for (int y = 0; y < 8; y++) {
                const uint8_t *px = &hud[r * 8 + y][tx * 8];
                uint lo = 0, hi = 0;
                for (int i = 0; i < 8; i++) { lo = (lo << 1) | (px[i] & 1); hi = (hi << 1) | (px[i] >> 1); }
                t[y * 2] = (uint8_t)lo;
                t[y * 2 + 1] = (uint8_t)hi;
            }
            buf[GB_FRAME_BYTES + (15 + r) * 32 + tx] = bank_attr | hud_ramp[r][tx];
        }
}

// ---- DMG (line doubled by the ROM): 160x72 grayscale, 180 tiles, no attribute map
static void __not_in_flash_func(pack_gray_line)(uint8_t *buf, int gy, const uint8_t *rgb) {
    uint8_t *row = tile_at(buf, gy >> 3, 0) + (gy & 7) * 2;
    const uint8_t *bay = gb_bayer[gy & 3];
    for (int tx = 0; tx < 20; tx++) {
        uint lo = 0, hi = 0;
        for (int i = 0; i < 8; i++, rgb += 3) {
            uint level = (LUMA(rgb[0], rgb[1], rgb[2]) * 3 + (bay[i & 3] * 2 + 1) * 8) >> 8;
            if (level > 3) level = 3;
            lo = (lo << 1) | (level & 1);
            hi = (hi << 1) | (level >> 1);
        }
        row[tx * 16] = (uint8_t)lo;
        row[tx * 16 + 1] = (uint8_t)hi;
    }
}

static void hud_draw_dmg(uint8_t *buf) {        // 160x12 at lines 60-71: numbers only (labels don't fit)
    const player_t *pl = &players[consoleplayer];
    memset(hud, 0, 12 * 160);
    hud_number(24, 2, pl->health, 1);
    int am = weaponinfo[pl->readyweapon].ammo;
    if (am != am_noammo) hud_number(72, 2, pl->ammo[am], 1);
    hud_number(120, 2, pl->armorpoints, 1);
    for (int k = 0; k < 3; k++) {               // blue / yellow / red, top to bottom (no color here)
        if (!pl->cards[k] && !pl->cards[k + 3]) continue;
        for (int y = 0; y < 3; y++)
            for (int x = 146; x < 158; x++) hud[k * 4 + y][x] = y == 1 && x > 147 && x < 156 ? 2 : 3;
    }
    for (int y = 0; y < 12; y++) {
        int gy = 60 + y;
        uint8_t *row = tile_at(buf, gy >> 3, 0) + (gy & 7) * 2;
        for (int tx = 0; tx < 20; tx++) {
            const uint8_t *px = &hud[y][tx * 8];
            uint lo = 0, hi = 0;
            for (int i = 0; i < 8; i++) { lo = (lo << 1) | (px[i] & 1); hi = (hi << 1) | (px[i] >> 1); }
            row[tx * 16] = (uint8_t)lo;
            row[tx * 16 + 1] = (uint8_t)hi;
        }
    }
}

static void fix_ramp(int slot, int r) {
    memcpy(ramp_rgb[slot], FIXED_RGB[r], sizeof ramp_rgb[slot]);
    ramp_fixed[slot] = true;
}

static void palettes_begin(int mode) {          // the HUD's fixed ramps, lookup tables, fresh statistics
    memset(ramp_fixed, 0, sizeof ramp_fixed);
    if (mode == MODE_LEVEL) {
        const player_t *pl = &players[consoleplayer];
        fix_ramp(S_GRAY, R_GRAY);
        fix_ramp(S_RED, R_RED);
        if (pl->cards[0] || pl->cards[3]) fix_ramp(S_BLUE, R_BLUE);
        if (pl->cards[1] || pl->cards[4]) fix_ramp(S_YELLOW, R_ORANGE);
    }
    gb_tables_init();
    memset(ramp_acc, 0, sizeof ramp_acc);
    memset(ramp_tiles, 0, sizeof ramp_tiles);
    for (int i = 0; i < NWORST; i++) worst[i].err = -1;
}

static void palettes_end(uint8_t *buf) {        // this frame's palettes into the buffer, then learn for the next
    gb_palette_bytes(buf + GB_PAL_OFFSET);
    for (int p = 0; p < NRAMP; p++) {
        if (ramp_fixed[p]) continue;
        uint8_t (*rp)[3] = ramp_rgb[p];
        if (!ramp_tiles[p]) {                    // unused: reseed around the worst-fitting tile's color
            int w = -1;
            for (int i = 0; i < NWORST; i++) if (worst[i].err > 0 && (w < 0 || worst[i].err > worst[w].err)) w = i;
            if (w < 0) continue;
            static const uint8_t scale[4] = {80, 160, 255, 255};   // x/256; the brightest lifted below
            for (int k = 0; k < 4; k++)
                for (int c = 0; c < 3; c++) {
                    int v = worst[w].c[c] * scale[k] >> 8;
                    if (k == 3) v = v + (255 - v) / 3;
                    rp[k][c] = (uint8_t)v;
                }
            worst[w].err = -1;
            continue;
        }
        for (int k = 0; k < 4; k++) {            // towards the mean of the pixels nearest each color (damped)
            const col_acc_t *a = &ramp_acc[p][k];
            if (!a->n) continue;
            uint32_t m[3] = {a->r / a->n, a->g / a->n, a->b / a->n};
            for (int c = 0; c < 3; c++) rp[k][c] = (uint8_t)((rp[k][c] + 3 * m[c] + 2) >> 2);
        }
        for (int i = 1; i < 4; i++)              // keep darkest .. brightest
            for (int j = i; j > 0 && LUMA(rp[j][0], rp[j][1], rp[j][2]) < LUMA(rp[j - 1][0], rp[j - 1][1], rp[j - 1][2]); j--) {
                uint8_t t[3];
                memcpy(t, rp[j], 3); memcpy(rp[j], rp[j - 1], 3); memcpy(rp[j - 1], t, 3);
            }
    }
}

void __not_in_flash_func(gb_render_frame)(uint8_t *buf, uint8_t bank_attr, bool dmg) {
    if (!tables_ready) gb_tables_init();
    if (!initialized) {
        memset(buf, 0, GB_BUFFER_BYTES);
        for (int ty = 0; ty < 18; ty++) for (int tx = 0; tx < 32; tx++) buf[GB_FRAME_BYTES + ty * 32 + tx] = bank_attr;
        gb_palette_bytes(buf + GB_PAL_OFFSET);
        return;
    }
#if USE_INTERP
    need_save = interp_in_use;
    interp_updated = 0;
#endif
    new_frame_stuff();
    if (display_video_type != VIDEO_TYPE_SAVING) {   // saving: flash is busy, keep the last frame
        int mode = menuactive ? MODE_MENU : display_video_type == VIDEO_TYPE_DOUBLE ? MODE_LEVEL : MODE_FULL;
        if (!dmg) palettes_begin(mode);
        int src_lines = mode == MODE_LEVEL ? MAIN_VIEWHEIGHT : SCREENHEIGHT;
        int out_lines = dmg ? (mode == MODE_LEVEL ? 60 : 72) : (mode == MODE_LEVEL ? 120 : 144);
        uint wline = mode == MODE_MENU ? 3 : 2;
        uint32_t *data = gb_line + 2;
        uint16_t *line = (uint16_t *)data;
        uint wsum = 0;
        for (int scanline = 0; scanline < src_lines; scanline++) {
            if (display_video_type != VIDEO_TYPE_TEXT) {
                scanline_funcs[display_video_type](data, scanline);
                if (display_video_type >= FIRST_VIDEO_TYPE_WITH_OVERLAYS) {
                    assert(scanline < count_of(vpatchlists->vpatch_starters));
                    int prev = 0;
                    for (int vp = vpatchlists->vpatch_starters[scanline]; vp;) {
                        int next = vpatchlists->vpatch_next[vp];
                        while (vpatchlists->vpatch_next[prev] && vpatchlists->vpatch_next[prev] < vp) {
                            prev = vpatchlists->vpatch_next[prev];
                        }
                        vpatchlists->vpatch_next[vp] = vpatchlists->vpatch_next[prev];
                        vpatchlists->vpatch_next[prev] = vp;
                        prev = vp;
                        vp = next;
                    }
                    vpatchlist_t *overlays = vpatchlists->overlays[display_overlay_index];
                    prev = 0;
                    for (int vp = vpatchlists->vpatch_next[prev]; vp; vp = vpatchlists->vpatch_next[prev]) {
                        patch_t *patch = resolve_vpatch_handle(overlays[vp].entry.patch_handle);
                        int yoff = scanline - overlays[vp].entry.y;
                        if (yoff < vpatch_height(patch)) {
                            vpatchlists->vpatch_doff[vp] = draw_vpatch(line, patch, &overlays[vp],
                                                                       vpatchlists->vpatch_doff[vp]);
                            prev = vp;
                        } else {
                            vpatchlists->vpatch_next[prev] = vpatchlists->vpatch_next[vp];
                        }
                    }
                }
            } else {
                memset(data, 0, SCREENWIDTH * 2);
            }
            acc_line(line, mode);
            wsum += wline;
            int gy = scanline * out_lines / src_lines;
            if ((scanline + 1) * out_lines / src_lines != gy || scanline == src_lines - 1) {
                emit_line(gy & 7, wsum);
                wsum = 0;
                if (dmg) pack_gray_line(buf, gy, rows[gy & 7][0]);
                else if ((gy & 7) == 7) pack_tile_row(buf, gy >> 3, bank_attr);
            }
        }
        if (mode == MODE_LEVEL) {
            if (dmg) hud_draw_dmg(buf);
            else hud_draw(buf, bank_attr);
        }
        if (!dmg) palettes_end(buf);
    }
#if USE_INTERP
    if (interp_updated && need_save) {
        interp_restore_static(interp0, &interp0_save);
        interp_restore_static(interp1, &interp1_save);
    }
#endif
}
#pragma GCC pop_options

static void core1() {
    gb_cart_core1_init();          // frame requests from the Game Boy are served by an interrupt on this core
    sem_release(&core1_launch);
    while (true) {
        pd_core1_loop();
        tight_loop_contents();
    }
}


#if PICO_RP2350
#include "hardware/structs/accessctrl.h"
#endif
void I_InitGraphics(void)
{
    stbar = resolve_vpatch_handle(VPATCH_STBAR);
    sem_init(&render_frame_ready, 0, 2);
    sem_init(&display_frame_freed, 1, 2);
    sem_init(&core1_launch, 0, 1);
    pd_init();
    multicore_launch_core1(core1);
    // wait for core1 launch as it may do malloc and we have no mutex around that
    sem_acquire_blocking(&core1_launch);
#if USE_ZONE_FOR_MALLOC
    disallow_core1_malloc = true;
#endif
#if PICO_RP2350
    hw_set_bits(&accessctrl_hw->xip_ctrl, ACCESSCTRL_PASSWORD_BITS | 0xff);
#endif
    initialized = true;
    gb_stage(5);
}

// Bind all variables controlling video options into the configuration
// file system.
void I_BindVideoVariables(void)
{
//    M_BindIntVariable("use_mouse",                 &usemouse);
//    M_BindIntVariable("fullscreen",                &fullscreen);
//    M_BindIntVariable("video_display",             &video_display);
//    M_BindIntVariable("aspect_ratio_correct",      &aspect_ratio_correct);
//    M_BindIntVariable("integer_scaling",           &integer_scaling);
//    M_BindIntVariable("vga_porch_flash",           &vga_porch_flash);
//    M_BindIntVariable("startup_delay",             &startup_delay);
//    M_BindIntVariable("fullscreen_width",          &fullscreen_width);
//    M_BindIntVariable("fullscreen_height",         &fullscreen_height);
//    M_BindIntVariable("force_software_renderer",   &force_software_renderer);
//    M_BindIntVariable("max_scaling_buffer_pixels", &max_scaling_buffer_pixels);
//    M_BindIntVariable("window_width",              &window_width);
//    M_BindIntVariable("window_height",             &window_height);
//    M_BindIntVariable("grabmouse",                 &grabmouse);
//    M_BindStringVariable("video_driver",           &video_driver);
//    M_BindStringVariable("window_position",        &window_position);
//    M_BindIntVariable("usegamma",                  &usegamma);
//    M_BindIntVariable("png_screenshots",           &png_screenshots);
}

//
// I_StartTic
//
void I_StartTic (void)
{
    if (!initialized)
    {
        return;
    }

    I_GetEvent();
//
//    if (usemouse && !nomouse && window_focused)
//    {
//        I_ReadMouse();
//    }
//
//    if (joywait < I_GetTime())
//    {
//        I_UpdateJoystick();
//    }
}


//
// I_UpdateNoBlit
//
void I_UpdateNoBlit (void)
{
    // what is this?
}

int I_GetPaletteIndex(int r, int g, int b)
{
    return 0;
}

#if !NO_USE_ENDDOOM
void I_Endoom(byte *endoom_data) {
#if SUPPORT_TEXT
    uint32_t size;
    uint8_t *wa = pd_get_work_area(&size);
    assert(size >=TEXT_SCANLINE_BUFFER_TOTAL_WORDS * 4 + 80*25*2 + 4096);
    text_screen_cpy = wa;
    text_font_cpy = text_screen_cpy + 80 * 25 * 2;
    text_scanline_buffer_start = (uint32_t *) (text_font_cpy + 4096);
#if 0
    static_assert(sizeof(normal_font_data) == 4096, "");
    memcpy(text_font_cpy, normal_font_data, sizeof(normal_font_data));
    memcpy(text_screen_cpy, endoom_data, 80 * 25 * 2);
#else
    static_assert(TEXT_SCANLINE_BUFFER_TOTAL_WORDS * 4 > 1024 + 512, "");
    uint8_t *tmp_buf = (uint8_t *)text_scanline_buffer_start;
    uint16_t *decoder = (uint16_t *)(tmp_buf + 512);
    th_bit_input bi;
    th_bit_input_init(&bi, normal_font_data_z);
    decode_data(text_font_cpy, 4096, &bi, decoder, 512, tmp_buf, 512);
    th_bit_input_init(&bi, endoom_data);
    // text
    decode_data(text_screen_cpy, 80*25, &bi, decoder, 512, tmp_buf, 512);
    // attr
    decode_data(text_screen_cpy+80*25, 80*25, &bi, decoder, 512, tmp_buf, 512);
    static_assert(TEXT_SCANLINE_BUFFER_TOTAL_WORDS * 4 > 80*25*2, "");
    // re-interlace the text & attr
    memcpy(tmp_buf, text_screen_cpy, 80*25*2);
    for(int i=0;i<80*25;i++) {
        text_screen_cpy[i*2] = tmp_buf[i];
        text_screen_cpy[i*2+1] = tmp_buf[80*25 + i];
    }
#endif
    text_screen_data = text_screen_cpy;
#endif
}
#endif

void I_GraphicsCheckCommandLine(void)
{
//    int i;
//
//    //!
//    // @category video
//    // @vanilla
//    //
//    // Disable blitting the screen.
//    //
//
//    noblit = M_CheckParm ("-noblit");
//
//    //!
//    // @category video
//    //
//    // Don't grab the mouse when running in windowed mode.
//    //
//
//    nograbmouse_override = M_ParmExists("-nograbmouse");
//
//    // default to fullscreen mode, allow override with command line
//    // nofullscreen because we love prboom
//
//    //!
//    // @category video
//    //
//    // Run in a window.
//    //
//
//    if (M_CheckParm("-window") || M_CheckParm("-nofullscreen"))
//    {
//        fullscreen = false;
//    }
//
//    //!
//    // @category video
//    //
//    // Run in fullscreen mode.
//    //
//
//    if (M_CheckParm("-fullscreen"))
//    {
//        fullscreen = true;
//    }
//
//    //!
//    // @category video
//    //
//    // Disable the mouse.
//    //
//
//    nomouse = M_CheckParm("-nomouse") > 0;
//
//    //!
//    // @category video
//    // @arg <x>
//    //
//    // Specify the screen width, in pixels. Implies -window.
//    //
//
//    i = M_CheckParmWithArgs("-width", 1);
//
//    if (i > 0)
//    {
//        window_width = atoi(myargv[i + 1]);
//        fullscreen = false;
//    }
//
//    //!
//    // @category video
//    // @arg <y>
//    //
//    // Specify the screen height, in pixels. Implies -window.
//    //
//
//    i = M_CheckParmWithArgs("-height", 1);
//
//    if (i > 0)
//    {
//        window_height = atoi(myargv[i + 1]);
//        fullscreen = false;
//    }
//
//    //!
//    // @category video
//    // @arg <WxY>
//    //
//    // Specify the dimensions of the window. Implies -window.
//    //
//
//    i = M_CheckParmWithArgs("-geometry", 1);
//
//    if (i > 0)
//    {
//        int w, h, s;
//
//        s = sscanf(myargv[i + 1], "%ix%i", &w, &h);
//        if (s == 2)
//        {
//            window_width = w;
//            window_height = h;
//            fullscreen = false;
//        }
//    }
//
//    //!
//    // @category video
//    //
//    // Don't scale up the screen. Implies -window.
//    //
//
//    if (M_CheckParm("-1"))
//    {
//        SetScaleFactor(1);
//    }
//
//    //!
//    // @category video
//    //
//    // Double up the screen to 2x its normal size. Implies -window.
//    //
//
//    if (M_CheckParm("-2"))
//    {
//        SetScaleFactor(2);
//    }
//
//    //!
//    // @category video
//    //
//    // Double up the screen to 3x its normal size. Implies -window.
//    //
//
//    if (M_CheckParm("-3"))
//    {
//        SetScaleFactor(3);
//    }
}

// Check if we have been invoked as a screensaver by xscreensaver.

void I_CheckIsScreensaver(void)
{
}

void I_DisplayFPSDots(boolean dots_on)
{
}
#endif
