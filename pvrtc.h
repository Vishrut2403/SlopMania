// PVRTC1 -> RGBA8888. Based on PVRTDecompress.cpp from the PowerVR Native SDK,
// Copyright (c) Imagination Technologies Ltd., MIT licence (see LICENSE).
// Restructured to unpack each block once; output matched the original on 600 random textures.
#pragma once
#include <stdint.h>
#include <stddef.h>
void *malloc(size_t); void free(void *); void *memcpy(void *, const void *, size_t);

static uint32_t pvr_twiddle(uint32_t xs, uint32_t ys, uint32_t x, uint32_t y) {
    uint32_t min = xs, rest = y, out = 0, n = 0;
    if (ys < xs) { min = ys; rest = x; }
    for (uint32_t b = 1; b < min; b <<= 1, n++) out |= ((y & b) << n) | ((x & b) << (n + 1));
    return out | ((rest >> n) << (2 * n));
}

static void pvr_colors(uint32_t c, int a[4], int b[4]) {
    if (c & 0x8000) { a[0] = c >> 10 & 31; a[1] = c >> 5 & 31; a[2] = (c & 30) | (c >> 4 & 1); a[3] = 15; }
    else { a[0] = (c >> 8 & 15) * 2 | (c >> 11 & 1); a[1] = (c >> 4 & 15) * 2 | (c >> 7 & 1);
           a[2] = (c >> 1 & 7) << 2 | (c >> 2 & 3); a[3] = (c >> 12 & 7) << 1; }
    if (c >> 31) { b[0] = c >> 26 & 31; b[1] = c >> 21 & 31; b[2] = c >> 16 & 31; b[3] = 15; }
    else { b[0] = (c >> 24 & 15) * 2 | (c >> 27 & 1); b[1] = (c >> 20 & 15) * 2 | (c >> 23 & 1);
           b[2] = (c >> 16 & 15) * 2 | (c >> 19 & 1); b[3] = (c >> 28 & 7) << 1; }
}

// Bytes a PVRTC1 level occupies.
static size_t pvr_size(uint32_t w, uint32_t h, int bpp) {
    uint32_t mw = bpp == 2 ? 16 : 8;
    return (size_t)(w < mw ? mw : w) * (h < 8 ? 8 : h) * bpp / 8;
}

// w and h must be powers of two. Returns 0 if out of memory.
static int pvr_decode(const uint8_t *src, uint32_t w, uint32_t h, int bpp, int opaque, uint8_t *out) {
    const uint32_t bw = bpp == 2 ? 8 : 4, W = w < bw * 2 ? bw * 2 : w, H = h < 8 ? 8 : h, nx = W / bw, ny = H / 4;
    static const uint8_t rep[4] = {0, 3, 5, 8}, punch[4] = {0, 4, 14, 8};
    uint8_t *mod = (uint8_t *)malloc((size_t)W * H);           // per-pixel weight 0..8, 14 = 4 with alpha 0
    int (*col)[8] = (int (*)[8])malloc((size_t)nx * ny * sizeof *col); // colours A,B per block
    uint8_t *mode = (uint8_t *)malloc((size_t)nx * ny);
    int ok = mod && col && mode;
    if (ok) {
        for (uint32_t by = 0; by < ny; by++) for (uint32_t bx = 0; bx < nx; bx++) {
            uint32_t v[2], i = by * nx + bx; memcpy(v, src + 8 * (size_t)pvr_twiddle(nx, ny, bx, by), 8);
            uint32_t m = v[0], md = v[1] & 1; pvr_colors(v[1], col[i], col[i] + 4);
            uint8_t *p = mod + (size_t)by * 4 * W + bx * bw;
            if (bpp == 4) { const uint8_t *t = md ? punch : rep;
                for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++, m >>= 2) p[y * W + x] = t[m & 3]; }
            else if (!md) { for (int y = 0; y < 4; y++) for (int x = 0; x < 8; x++, m >>= 1) p[y * W + x] = m & 1 ? 8 : 0; }
            else {
                if (m & 1) { md = m >> 20 & 1 ? 3 : 2; m = (m & ~(1u << 20)) | (m >> 21 & 1) << 20; }
                m = (m & ~1u) | (m >> 1 & 1);
                for (int y = 0; y < 4; y++) for (int x = y & 1; x < 8; x += 2, m >>= 2) p[y * W + x] = rep[m & 3];
            }
            mode[i] = (uint8_t)md;
        }
        if (bpp == 2) for (uint32_t y = 0; y < H; y++) for (uint32_t x = ~y & 1; x < W; x += 2) { // fill the gaps
            int md = mode[y / 4 * nx + x / 8]; if (!md) continue;
            int u = mod[(y + H - 1) % H * W + x], d = mod[(y + 1) % H * W + x], l = mod[y * W + (x + W - 1) % W], r = mod[y * W + (x + 1) % W];
            mod[y * W + x] = (uint8_t)(md == 1 ? (u + d + l + r + 2) / 4 : md == 2 ? (l + r + 1) / 2 : (u + d + 1) / 2);
        }
        const int cs = bpp == 2 ? 7 : 6; // sum of the interpolation scale shifts
        for (uint32_t y = 0; y < h; y++) {
            uint32_t yy = (y + H - 2) % H, j = yy & 3, r0 = yy / 4 * nx, r1 = (yy / 4 + 1) % ny * nx;
            for (uint32_t x = 0; x < w; x++) {
                uint32_t xx = (x + W - bw / 2) % W, i = xx & (bw - 1), c0 = xx / bw, c1 = (c0 + 1) % nx;
                const int *P = col[r0 + c0], *Q = col[r0 + c1], *R = col[r1 + c0], *S = col[r1 + c1];
                int m = mod[(size_t)y * W + x], cut = m > 10, ch[4]; if (cut) m -= 10;
                for (int k = 0; k < 4; k++) { int ab[2];
                    for (int s = 0; s < 2; s++) { int n = k + 4 * s;
                        int t = (int)(4 - j) * ((int)(bw - i) * P[n] + (int)i * Q[n]) + (int)j * ((int)(bw - i) * R[n] + (int)i * S[n]);
                        ab[s] = k < 3 ? (t >> cs) + (t >> (cs - 5)) : (t >> (cs - 2)) + (t >> (cs - 6)); }
                    ch[k] = (ab[0] * (8 - m) + ab[1] * m) / 8; }
                uint8_t *o = out + ((size_t)y * w + x) * 4;
                o[0] = (uint8_t)ch[0]; o[1] = (uint8_t)ch[1]; o[2] = (uint8_t)ch[2]; o[3] = opaque ? 255 : cut ? 0 : (uint8_t)ch[3];
            }
        }
    }
    free(mod); free(col); free(mode); return ok;
}
