// RGBA8888 -> ETC2, tuned for speed: ETC1-style colour blocks plus EAC alpha.
#pragma once
#include <stdint.h>
typedef uint8_t etc_b16 __attribute__((vector_size(16)));
typedef int32_t etc_i8 __attribute__((vector_size(32)));
static const int16_t etc_mod[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};

static void etc_put(uint8_t *o, uint32_t v) { o[0] = v >> 24; o[1] = v >> 16; o[2] = v >> 8; o[3] = v; }

// 16 pixels, row by row, to one 8-byte colour block.
static void etc_color(const uint8_t px[64], uint8_t *out) {
    // Halves of the block: left/right, then top/bottom.
    static const uint8_t half[2][2][8] = {{{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}}, {{0, 1, 2, 3, 4, 5, 6, 7}, {8, 9, 10, 11, 12, 13, 14, 15}}};
    int64_t best = INT64_MAX; uint32_t top = 0, bits = 0;
    for (int flip = 0; flip < 2; flip++) {
        int avg[2][3] = {{0}}, q[2][3], base[2][3], diff = 1; int64_t total = 0; uint32_t word = 0, idx = 0;
        for (int s = 0; s < 2; s++) for (int i = 0; i < 8; i++) for (int c = 0; c < 3; c++) avg[s][c] += px[half[flip][s][i] * 4 + c];
        for (int s = 0; s < 2; s++) for (int c = 0; c < 3; c++) q[s][c] = (avg[s][c] * 31 + 1020) / 2040;
        for (int c = 0; c < 3; c++) { int d = q[1][c] - q[0][c]; if (d < -4 || d > 3) diff = 0; }
        for (int s = 0; s < 2; s++) for (int c = 0; c < 3; c++) {
            if (diff) base[s][c] = q[s][c] << 3 | q[s][c] >> 2;
            else { q[s][c] = (avg[s][c] * 15 + 1020) / 2040; base[s][c] = q[s][c] * 17; } }
        for (int c = 0; c < 3; c++) word |= (uint32_t)(diff ? q[0][c] << 3 | ((q[1][c] - q[0][c]) & 7) : q[0][c] << 4 | q[1][c]) << (24 - 8 * c);
        for (int s = 0; s < 2; s++) {
            etc_i8 sum; int64_t sq = 0, bc = INT64_MAX; int bt = 0; const uint8_t *hp = half[flip][s];
            for (int i = 0; i < 8; i++) { int t = 0; for (int c = 0; c < 3; c++) { int d = px[hp[i] * 4 + c] - base[s][c]; t += d; sq += d * d; } sum[i] = t; }
            etc_i8 neg = sum >> 31, a = (sum ^ neg) - neg;
            // Error for modifier m is sum(d*d) - 2*m*sum(d) + 3*m*m, so only the last two terms vary.
            int top_a = 0, k1 = 0; for (int i = 0; i < 8; i++) if (a[i] > top_a) top_a = a[i];
            while (k1 < 7 && 3 * etc_mod[k1][1] < top_a) k1++; // stronger tables than this only overshoot
            for (int k = k1 > 3 ? k1 - 3 : 0; k <= k1; k++) { int lo = etc_mod[k][0], hi = etc_mod[k][1];
                etc_i8 big = 2 * a > 3 * (lo + hi), m = lo + (big & (hi - lo)), e = m * (3 * m - 2 * a);
                int64_t cost = 0; for (int i = 0; i < 8; i++) cost += e[i];
                if (cost < bc) { bc = cost; bt = k; } }
            total += sq + bc; word |= (uint32_t)bt << (s ? 2 : 5);
            for (int i = 0; i < 8; i++) { int p = hp[i], bit = (p & 3) * 4 + (p >> 2);
                idx |= (uint32_t)(2 * a[i] > 3 * (etc_mod[bt][0] + etc_mod[bt][1])) << bit | (uint32_t)(sum[i] < 0) << (bit + 16); }
        }
        if (total < best) { best = total; top = word | (uint32_t)diff << 1 | (uint32_t)flip; bits = idx; }
    }
    etc_put(out, top); etc_put(out + 4, bits);
}

// Alpha of 16 pixels to one 8-byte EAC block.
static void etc_alpha(const uint8_t px[64], uint8_t *out) {
    static const int8_t tab[4][8] = {{-3, -6, -9, -15, 2, 5, 8, 14}, {-2, -4, -6, -13, 1, 3, 5, 12}, {-1, -2, -3, -10, 0, 1, 2, 9}, {-3, -5, -7, -9, 2, 4, 6, 8}};
    static const uint8_t num[4] = {0, 3, 13, 15};
    etc_b16 v, bestk = {0}; int lo = 255, hi = 0;
    for (int i = 0; i < 16; i++) { int a = px[((i & 3) * 4 + i / 4) * 4 + 3]; v[i] = a; if (a < lo) lo = a; if (a > hi) hi = a; } // column by column
    int best = INT32_MAX, bb = lo, bm = 1, bn = 13; uint64_t bits = 0;
    if (lo == hi) bestk += 4; // flat block: index 4 of table 13 is +0
    else for (int t = 0; t < 4 && best; t++) {
        const int span = tab[t][7] - tab[t][3], m0 = (hi - lo + span / 2) / span;
        for (int m = m0 > 1 ? m0 : 1; m <= m0 + 1 && m < 16; m++) {
            int base = (lo + hi - (tab[t][7] + tab[t][3]) * m) / 2, err = 0; etc_b16 near = ~(etc_b16){0}, idx = {0};
            base = base < 0 ? 0 : base > 255 ? 255 : base;
            for (int k = 0; k < 8; k++) { int c = base + tab[t][k] * m; c = c < 0 ? 0 : c > 255 ? 255 : c;
                const etc_b16 q = (etc_b16){0} + (uint8_t)c, up = (etc_b16)(v > q), d = ((v - q) & up) | ((q - v) & ~up), hit = (etc_b16)(d < near);
                near = (d & hit) | (near & ~hit); idx = ((uint8_t)k & hit) | (idx & ~hit); }
            for (int i = 0; i < 16; i++) err += near[i] * near[i];
            if (err < best) { best = err; bb = base; bm = m; bn = num[t]; bestk = idx; }
        }
    }
    for (int i = 0; i < 16; i++) bits = bits << 3 | bestk[i];
    out[0] = bb; out[1] = bm << 4 | bn; for (int i = 0; i < 6; i++) out[2 + i] = bits >> (40 - 8 * i);
}

static size_t etc_size(uint32_t w, uint32_t h, int alpha) { return (size_t)((w + 3) / 4) * ((h + 3) / 4) * (alpha ? 16 : 8); }

// Encode up to 4 pixel rows (w wide) into one row of blocks. Edges repeat the last pixel.
static void etc_row(const uint8_t *rgba, uint32_t w, uint32_t rows, int alpha, uint8_t *out) {
    for (uint32_t bx = 0; bx < w; bx += 4) { uint8_t px[64];
        for (uint32_t y = 0; y < 4; y++) for (uint32_t x = 0; x < 4; x++) {
            uint32_t sx = bx + x < w ? bx + x : w - 1, sy = y < rows ? y : rows - 1; memcpy(px + (y * 4 + x) * 4, rgba + ((size_t)sy * w + sx) * 4, 4); }
        if (alpha) { etc_alpha(px, out); out += 8; }
        etc_color(px, out); out += 8; }
}
