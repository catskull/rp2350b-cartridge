// Game Boy picture packing for the Game Gear firmware: the same formats as the Doom display ROM
// (firmware/doom/gbrom/doom_gb.asm), and the same color fitting as firmware/doom/src/gb_video.c.
//
// CGB hi-color: 360 tiles (2bpp), the 18 x 32 attribute map (channel 0-2), then palettes 0-2 for each of the 144
// lines (24 bytes a line). Each tile row's 20 tiles are grouped into 3 channels by mean color (k-means); for each
// line and channel the 4 colors are the means of 4 brightness bands of that line's pixels in those tiles, and each
// pixel takes the nearest of the 4.
// DMG: 160x72 grayscale (the ROM shows every line twice), 180 tiles, 4x4 ordered dither.

#include <string.h>
#include "pico.h"
#include "hicolor.h"

#define NCH 3
#define LUMA(r, g, b) (((r) * 77 + (g) * 150 + (b) * 29) >> 8)

static inline uint16_t rgb555(int r, int g, int b) { return (uint16_t)((r >> 3) | (g >> 3) << 5 | (b >> 3) << 10); }

static inline int cdist(const uint8_t *p, const int *c) {   // weighted squared RGB distance
    int dr = p[0] - c[0], dg = p[1] - c[1], db = p[2] - c[2];
    return dr * dr * 3 + dg * dg * 4 + db * db * 2;
}

static inline uint8_t *tile_at(uint8_t *buf, int ty, int tx) { return buf + (ty * 20 + tx) * 16; }

void __not_in_flash_func(hicolor_tile_row)(uint8_t *buf, int ty, const uint8_t rows[8][160][3]) {
    // 1. tiles -> NCH channels: k-means on the tile means, seeded farthest-first
    static int mean[20][3], cen[NCH][3];
    for (int tx = 0; tx < 20; tx++) {
        int s0 = 0, s1 = 0, s2 = 0;
        for (int y = 0; y < 8; y++) {
            const uint8_t *px = rows[y][tx * 8];
            for (int i = 0; i < 8; i++, px += 3) { s0 += px[0]; s1 += px[1]; s2 += px[2]; }
        }
        mean[tx][0] = s0 >> 6; mean[tx][1] = s1 >> 6; mean[tx][2] = s2 >> 6;
    }
    uint8_t ch[20];
    {
        static uint8_t m8[20][3];
        for (int tx = 0; tx < 20; tx++) for (int c = 0; c < 3; c++) m8[tx][c] = (uint8_t)mean[tx][c];
        int far = 0, fd = -1;                    // first seed: the darkest tile; then the farthest from all seeds
        for (int tx = 0; tx < 20; tx++) { int l = LUMA(mean[tx][0], mean[tx][1], mean[tx][2]); if (fd < 0 || l < fd) { fd = l; far = tx; } }
        memcpy(cen[0], mean[far], sizeof cen[0]);
        for (int k = 1; k < NCH; k++) {
            int best = 0, bd = -1;
            for (int tx = 0; tx < 20; tx++) {
                int d = 1 << 30;
                for (int j = 0; j < k; j++) { int e = cdist(m8[tx], cen[j]); if (e < d) d = e; }
                if (d > bd) { bd = d; best = tx; }
            }
            memcpy(cen[k], mean[best], sizeof cen[k]);
        }
        for (int it = 0; it < 3; it++) {
            int acc[NCH][4] = {{0}};
            for (int tx = 0; tx < 20; tx++) {
                int b = 0, bd = 1 << 30;
                for (int k = 0; k < NCH; k++) { int e = cdist(m8[tx], cen[k]); if (e < bd) { bd = e; b = k; } }
                ch[tx] = (uint8_t)b;
                acc[b][0] += mean[tx][0]; acc[b][1] += mean[tx][1]; acc[b][2] += mean[tx][2]; acc[b][3]++;
            }
            for (int k = 0; k < NCH; k++)
                if (acc[k][3]) for (int c = 0; c < 3; c++) cen[k][c] = acc[k][c] / acc[k][3];
        }
    }
    for (int tx = 0; tx < 20; tx++) buf[GB_HC_ATTR + ty * 32 + tx] = ch[tx];

    // 2. each line and channel: 4 colors = the means of 4 brightness bands, each pixel the nearest
    for (int y = 0; y < 8; y++) {
        uint8_t *pal = buf + GB_HC_PAL + (ty * 8 + y) * GB_HC_PAL_LINE;
        static uint8_t idx[160], lum[160];
        const uint8_t *line = rows[y][0];
        for (int x = 0; x < 160; x++) lum[x] = (uint8_t)LUMA(line[3 * x], line[3 * x + 1], line[3 * x + 2]);
        for (int c = 0; c < NCH; c++) {
            int col[4][3] = {{0}};
            int lo = 255, hi = -1;
            for (int tx = 0; tx < 20; tx++)
                if (ch[tx] == c)
                    for (int x = tx * 8; x < tx * 8 + 8; x++) { int l = lum[x]; if (l < lo) lo = l; if (l > hi) hi = l; }
            if (hi >= 0) {
                int inv = (4 << 16) / (hi - lo + 1), acc[4][4] = {{0}};
                for (int tx = 0; tx < 20; tx++)
                    if (ch[tx] == c)
                        for (int x = tx * 8; x < tx * 8 + 8; x++) {
                            int b = ((lum[x] - lo) * inv) >> 16;
                            const uint8_t *p = line + 3 * x;
                            acc[b][0] += p[0]; acc[b][1] += p[1]; acc[b][2] += p[2]; acc[b][3]++;
                        }
                for (int k = 0; k < 4; k++) {
                    if (acc[k][3]) for (int q = 0; q < 3; q++) col[k][q] = acc[k][q] / acc[k][3];
                    else for (int q = 0; q < 3; q++) col[k][q] = lo + (hi - lo) * (2 * k + 1) / 8;   // unused: gray
                }
                for (int tx = 0; tx < 20; tx++)
                    if (ch[tx] == c)
                        for (int x = tx * 8; x < tx * 8 + 8; x++) {
                            const uint8_t *p = line + 3 * x;
                            int b = 0, bd = cdist(p, col[0]);
                            for (int k = 1; k < 4; k++) { int e = cdist(p, col[k]); if (e < bd) { bd = e; b = k; } }
                            idx[x] = (uint8_t)b;
                        }
            }
            for (int k = 0; k < 4; k++) {
                uint16_t v = rgb555(col[k][0], col[k][1], col[k][2]);
                pal[c * 8 + k * 2] = (uint8_t)v;
                pal[c * 8 + k * 2 + 1] = (uint8_t)(v >> 8);
            }
        }
        for (int tx = 0; tx < 20; tx++) {
            uint lo = 0, hi = 0;
            for (int i = 0; i < 8; i++) { uint b = idx[tx * 8 + i]; lo = (lo << 1) | (b & 1); hi = (hi << 1) | (b >> 1); }
            uint8_t *t = tile_at(buf, ty, tx);
            t[y * 2] = (uint8_t)lo;
            t[y * 2 + 1] = (uint8_t)hi;
        }
    }
}

static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

void __not_in_flash_func(dmg_gray_line)(uint8_t *buf, int gy, const uint8_t *a, const uint8_t *b) {
    uint8_t *row = tile_at(buf, gy >> 3, 0) + (gy & 7) * 2;
    const uint8_t *bay = bayer[gy & 3];
    for (int tx = 0; tx < 20; tx++) {
        uint lo = 0, hi = 0;
        for (int i = 0; i < 8; i++, a += 3, b += 3) {
            int l = (LUMA(a[0], a[1], a[2]) + LUMA(b[0], b[1], b[2])) >> 1;   // the line pair's mean
            uint level = (uint)(l * 3 + (bay[i & 3] * 2 + 1) * 8) >> 8;
            if (level > 3) level = 3;
            lo = (lo << 1) | (level & 1);
            hi = (hi << 1) | (level >> 1);
        }
        row[tx * 16] = (uint8_t)lo;
        row[tx * 16 + 1] = (uint8_t)hi;
    }
}

void gb_gray_palettes(uint8_t out[64]) {        // CGB palettes 0-7 before the first frame: gray
    for (int p = 0; p < 8; p++)
        for (int k = 0; k < 4; k++) {
            uint16_t v = rgb555(k * 0x55, k * 0x55, k * 0x55);
            out[p * 8 + k * 2] = (uint8_t)v;
            out[p * 8 + k * 2 + 1] = (uint8_t)(v >> 8);
        }
}
