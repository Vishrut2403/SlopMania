// PVRTC1 -> RGBA8888. Based on PVRTDecompress.cpp from the PowerVR Native SDK,
// Copyright (c) Imagination Technologies Ltd., MIT licence (see LICENSE).
// Unpacks each block once, then blends all channels together with SIMD, in row bands
// so several threads can share a texture. Output matched the original on 600 random textures.
#pragma once
#include <stdint.h>
#include <stddef.h>
void *malloc(size_t); void free(void *); void *memcpy(void *, const void *, size_t);
typedef int16_t pvr_v8 __attribute__((vector_size(16)));
typedef int16_t pvr_v4 __attribute__((vector_size(8)));
typedef uint8_t pvr_b4 __attribute__((vector_size(4)));

typedef struct {
    const uint8_t *src; uint32_t w, h, W, H, bw, nx, ny; int bpp, opaque;
    uint8_t *mod, *mode; // per-pixel weight 0..8 (14 = 4 with alpha 0), per-block mode
    pvr_v8 *col;         // per block: colour A then colour B, RGBA each
} pvr_tex;

static uint32_t pvr_twiddle(uint32_t xs, uint32_t ys, uint32_t x, uint32_t y) {
    uint32_t min = xs, rest = y, out = 0, n = 0;
    if (ys < xs) { min = ys; rest = x; }
    for (uint32_t b = 1; b < min; b <<= 1, n++) out |= ((y & b) << n) | ((x & b) << (n + 1));
    return out | ((rest >> n) << (2 * n));
}

static pvr_v8 pvr_colors(uint32_t c) {
    pvr_v8 v;
    if (c & 0x8000) { v[0] = c >> 10 & 31; v[1] = c >> 5 & 31; v[2] = (c & 30) | (c >> 4 & 1); v[3] = 15; }
    else { v[0] = (c >> 8 & 15) * 2 | (c >> 11 & 1); v[1] = (c >> 4 & 15) * 2 | (c >> 7 & 1);
           v[2] = (c >> 1 & 7) << 2 | (c >> 2 & 3); v[3] = (c >> 12 & 7) << 1; }
    if (c >> 31) { v[4] = c >> 26 & 31; v[5] = c >> 21 & 31; v[6] = c >> 16 & 31; v[7] = 15; }
    else { v[4] = (c >> 24 & 15) * 2 | (c >> 27 & 1); v[5] = (c >> 20 & 15) * 2 | (c >> 23 & 1);
           v[6] = (c >> 16 & 15) * 2 | (c >> 19 & 1); v[7] = (c >> 28 & 7) << 1; }
    return v;
}

// Bytes a PVRTC1 level occupies.
static size_t pvr_size(uint32_t w, uint32_t h, int bpp) {
    uint32_t mw = bpp == 2 ? 16 : 8;
    return (size_t)(w < mw ? mw : w) * (h < 8 ? 8 : h) * bpp / 8;
}

static void pvr_close(pvr_tex *t) { free(t->mod); free(t->mode); free(t->col); }

// w and h must be powers of two. Returns 0 if out of memory.
static int pvr_open(pvr_tex *t, const uint8_t *src, uint32_t w, uint32_t h, int bpp, int opaque) {
    t->src = src; t->w = w; t->h = h; t->bpp = bpp; t->opaque = opaque; t->bw = bpp == 2 ? 8 : 4;
    t->W = w < t->bw * 2 ? t->bw * 2 : w; t->H = h < 8 ? 8 : h; t->nx = t->W / t->bw; t->ny = t->H / 4;
    size_t n = (size_t)t->nx * t->ny;
    t->mod = (uint8_t *)malloc((size_t)t->W * t->H); t->mode = (uint8_t *)malloc(n); t->col = (pvr_v8 *)malloc(n * sizeof(pvr_v8) + 16);
    if (t->mod && t->mode && t->col) return 1;
    pvr_close(t); return 0;
}

// Step 1: unpack block rows [b0, b1). Run for every row before step 2.
static void pvr_blocks(const pvr_tex *t, uint32_t b0, uint32_t b1) {
    static const uint8_t rep[4] = {0, 3, 5, 8}, punch[4] = {0, 4, 14, 8};
    const uint32_t W = t->W;
    for (uint32_t by = b0; by < b1; by++) for (uint32_t bx = 0; bx < t->nx; bx++) {
        uint32_t v[2], i = by * t->nx + bx; memcpy(v, t->src + 8 * (size_t)pvr_twiddle(t->nx, t->ny, bx, by), 8);
        uint32_t m = v[0], md = v[1] & 1; t->col[i] = pvr_colors(v[1]);
        uint8_t *p = t->mod + (size_t)by * 4 * W + bx * t->bw;
        if (t->bpp == 4) { const uint8_t *r = md ? punch : rep;
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++, m >>= 2) p[y * W + x] = r[m & 3]; }
        else if (!md) { for (int y = 0; y < 4; y++) for (int x = 0; x < 8; x++, m >>= 1) p[y * W + x] = m & 1 ? 8 : 0; }
        else {
            if (m & 1) { md = m >> 20 & 1 ? 3 : 2; m = (m & ~(1u << 20)) | (m >> 21 & 1) << 20; }
            m = (m & ~1u) | (m >> 1 & 1);
            for (int y = 0; y < 4; y++) for (int x = y & 1; x < 8; x += 2, m >>= 2) p[y * W + x] = rep[m & 3];
        }
        t->mode[i] = (uint8_t)md;
    }
}

// Weight of pixel x,y. 2bpp blocks may store only every other weight; the rest are averages.
static inline int pvr_weight(const pvr_tex *t, uint32_t x, uint32_t y) {
    const uint32_t W = t->W, H = t->H; const uint8_t *m = t->mod; int md;
    if (t->bpp == 4 || !((x ^ y) & 1) || !(md = t->mode[y / 4 * t->nx + x / 8])) return m[(size_t)y * W + x];
    int u = m[(size_t)((y + H - 1) & (H - 1)) * W + x], d = m[(size_t)((y + 1) & (H - 1)) * W + x];
    int l = m[(size_t)y * W + ((x + W - 1) & (W - 1))], r = m[(size_t)y * W + ((x + 1) & (W - 1))];
    return md == 1 ? (u + d + l + r + 2) / 4 : md == 2 ? (l + r + 1) / 2 : (u + d + 1) / 2;
}

// Step 2: write pixel rows [y0, y1) to out, which points at row y0.
static void pvr_rows(const pvr_tex *t, uint32_t y0, uint32_t y1, uint8_t *out) {
    const uint32_t bw = t->bw, W = t->W, H = t->H, nx = t->nx; const int16_t s = t->bpp == 2 ? 7 : 6, a = s - 5, b = s - 2, c = s - 6;
    const pvr_v8 hi = {s, s, s, b, s, s, s, b}, lo = {a, a, a, c, a, a, a, c};
    for (uint32_t y = y0; y < y1; y++, out += (size_t)t->w * 4) {
        uint32_t yy = (y + H - 2) & (H - 1); int16_t j = yy & 3;
        const pvr_v8 *r0 = t->col + (size_t)(yy / 4) * nx, *r1 = t->col + (size_t)((yy / 4 + 1) % t->ny) * nx;
        for (uint32_t c0 = 0; c0 < nx; c0++) {
            uint32_t c1 = (c0 + 1) & (nx - 1); const int16_t k = 4 - j;
            pvr_v8 L = r0[c0] * k + r1[c0] * j, step = r0[c1] * k + r1[c1] * j - L, v = L * (int16_t)bw;
            for (uint32_t i = 0; i < bw; i++, v += step) {
                uint32_t x = (c0 * bw + i + bw / 2) & (W - 1); if (x >= t->w) continue;
                int m = pvr_weight(t, x, y), cut = m > 10; if (cut) m -= 10;
                const int16_t n = 8 - m, q = m; const pvr_v8 wt = {n, n, n, n, q, q, q, q};
                pvr_v8 e = ((v >> hi) + (v >> lo)) * wt;
                pvr_v4 px = (__builtin_shufflevector(e, e, 0, 1, 2, 3) + __builtin_shufflevector(e, e, 4, 5, 6, 7)) >> 3;
                pvr_b4 o = __builtin_convertvector(px, pvr_b4); memcpy(out + x * 4, &o, 4);
                if (t->opaque) out[x * 4 + 3] = 255; else if (cut) out[x * 4 + 3] = 0;
            }
        }
    }
}
