/* SPDX-License-Identifier: MIT */
/* Fax compression in TIFF files. Source: ITU-T recommendations T.4 (run length
 * and two-dimensional codes) and T.6, and section 10 and 11 of TIFF 6.0. */
#include "ccitt.h"

#include <stdlib.h>
#include <string.h>

/* The code words of T.4, tables 2, 3a and 3b, as text. Entry i of the first 64
 * is a run of i, the rest are 64, 128, ... */
static const char *const WHITE[64 + 27] = {
    "00110101",  "000111",    "0111",      "1000",      "1011",      "1100",      "1110",      "1111",      "10011",
    "10100",     "00111",     "01000",     "001000",    "000011",    "110100",    "110101",    "101010",    "101011",
    "0100111",   "0001100",   "0001000",   "0010111",   "0000011",   "0000100",   "0101000",   "0101011",   "0010011",
    "0100100",   "0011000",   "00000010",  "00000011",  "00011010",  "00011011",  "00010010",  "00010011",  "00010100",
    "00010101",  "00010110",  "00010111",  "00101000",  "00101001",  "00101010",  "00101011",  "00101100",  "00101101",
    "00000100",  "00000101",  "00001010",  "00001011",  "01010010",  "01010011",  "01010100",  "01010101",  "00100100",
    "00100101",  "01011000",  "01011001",  "01011010",  "01011011",  "01001010",  "01001011",  "00110010",  "00110011",
    "00110100",  "11011",     "10010",     "010111",    "0110111",   "00110110",  "00110111",  "01100100",  "01100101",
    "01101000",  "01100111",  "011001100", "011001101", "011010010", "011010011", "011010100", "011010101", "011010110",
    "011010111", "011011000", "011011001", "011011010", "011011011", "010011000", "010011001", "010011010", "011000",
    "010011011"
};
static const char *const BLACK[64 + 27] = { "0000110111",
                                            "010",
                                            "11",
                                            "10",
                                            "011",
                                            "0011",
                                            "0010",
                                            "00011",
                                            "000101",
                                            "000100",
                                            "0000100",
                                            "0000101",
                                            "0000111",
                                            "00000100",
                                            "00000111",
                                            "000011000",
                                            "0000010111",
                                            "0000011000",
                                            "0000001000",
                                            "00001100111",
                                            "00001101000",
                                            "00001101100",
                                            "00000110111",
                                            "00000101000",
                                            "00000010111",
                                            "00000011000",
                                            "000011001010",
                                            "000011001011",
                                            "000011001100",
                                            "000011001101",
                                            "000001101000",
                                            "000001101001",
                                            "000001101010",
                                            "000001101011",
                                            "000011010010",
                                            "000011010011",
                                            "000011010100",
                                            "000011010101",
                                            "000011010110",
                                            "000011010111",
                                            "000001101100",
                                            "000001101101",
                                            "000011011010",
                                            "000011011011",
                                            "000001010100",
                                            "000001010101",
                                            "000001010110",
                                            "000001010111",
                                            "000001100100",
                                            "000001100101",
                                            "000001010010",
                                            "000001010011",
                                            "000000100100",
                                            "000000110111",
                                            "000000111000",
                                            "000000100111",
                                            "000000101000",
                                            "000001011000",
                                            "000001011001",
                                            "000000101011",
                                            "000000101100",
                                            "000001011010",
                                            "000001100110",
                                            "000001100111",
                                            "0000001111",
                                            "000011001000",
                                            "000011001001",
                                            "000001011011",
                                            "000000110011",
                                            "000000110100",
                                            "000000110101",
                                            "0000001101100",
                                            "0000001101101",
                                            "0000001001010",
                                            "0000001001011",
                                            "0000001001100",
                                            "0000001001101",
                                            "0000001110010",
                                            "0000001110011",
                                            "0000001110100",
                                            "0000001110101",
                                            "0000001110110",
                                            "0000001110111",
                                            "0000001010010",
                                            "0000001010011",
                                            "0000001010100",
                                            "0000001010101",
                                            "0000001011010",
                                            "0000001011011",
                                            "0000001100100",
                                            "0000001100101" };
static const char *const LONG[13] = { /* 1792, 1856, ... for both colours */
                                      "00000001000",  "00000001100",  "00000001101",  "000000010010", "000000010011",
                                      "000000010100", "000000010101", "000000010110", "000000010111", "000000011100",
                                      "000000011101", "000000011110", "000000011111"
};

typedef struct code {
    int16_t run;
    int8_t len;
} code;
static code g_tab[2][1 << 13];

static void enter(int colour, const char *s, int run) {
    int v = 0, n = 0;
    for (; *s; s++, n++) v = v << 1 | (*s - '0');
    for (int i = 0; i < 1 << (13 - n); i++) {
        code *c = &g_tab[colour][(v << (13 - n)) + i];
        c->run = (int16_t)run;
        c->len = (int8_t)n;
    }
}
static void tables(void) {
    static bool ready = false;
    if (ready) return;
    for (int i = 0; i < 64 + 27; i++) {
        const int run = i < 64 ? i : (i - 63) * 64;
        enter(0, WHITE[i], run);
        enter(1, BLACK[i], run);
    }
    for (int i = 0; i < 13; i++) {
        enter(0, LONG[i], 1792 + i * 64);
        enter(1, LONG[i], 1792 + i * 64);
    }
    ready = true;
}

typedef struct rd {
    const uint8_t *d;
    size_t bits, at;
    bool lsb;
} rd;
static int bit(const rd *r, size_t i) {
    if (i >= r->bits) return 0;
    const uint8_t b = r->d[i >> 3];
    return r->lsb ? b >> (i & 7) & 1 : b >> (7 - (i & 7)) & 1;
}
static int peek(const rd *r, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) v = v << 1 | bit(r, r->at + (size_t)i);
    return v;
}
static int run(rd *r, int colour) { /* -1 on damage */
    int total = 0;
    for (;;) {
        const code c = g_tab[colour][peek(r, 13)];
        if (!c.len || r->at >= r->bits) return -1;
        r->at += (size_t)c.len;
        total += c.run;
        if (c.run < 64) return total;
        if (total > 1 << 20) return -1;
    }
}

/* Lines are kept as the positions where the colour changes, starting from
 * white, and end with several copies of the width. */
static bool line_1d(rd *r, int *cur, int w) {
    int x = 0, n = 0, colour = 0;
    while (x < w) {
        const int k = run(r, colour);
        if (k < 0) break;
        x = x + k > w ? w : x + k;
        cur[n++] = x;
        colour ^= 1;
        if (n > w) break; /* only damage has this many runs */
    }
    for (int i = 0; i < 4; i++) cur[n++] = w;
    return x >= w;
}

static bool line_2d(rd *r, const int *ref, int *cur, int w) {
    int a0 = -1, n = 0, colour = 0, seen = 0;
    bool ok = true;
    while (a0 < w) {
        while (ref[seen] < w && ref[seen] <= a0) seen++;
        const int k = seen + ((seen & 1) != colour); /* b1: first change right of a0 to the other colour */
        const int b1 = ref[k], b2 = b1 < w ? ref[k + 1] : w;
        const int v = peek(r, 7);
        int move;
        if (r->at >= r->bits) {
            ok = false;
            break;
        }
        if (v >> 6 == 1) {
            r->at += 1;
            move = 0;
        } else if (v >> 4 == 3) {
            r->at += 3;
            move = 1;
        } else if (v >> 4 == 2) {
            r->at += 3;
            move = -1;
        } else if (v >> 1 == 3) {
            r->at += 6;
            move = 2;
        } else if (v >> 1 == 2) {
            r->at += 6;
            move = -2;
        } else if (v == 3) {
            r->at += 7;
            move = 3;
        } else if (v == 2) {
            r->at += 7;
            move = -3;
        } else if (v >> 3 == 1) {
            r->at += 4;
            a0 = b2;
            continue;
        }                       /* pass */
        else if (v >> 4 == 1) { /* horizontal */
            r->at += 3;
            const int one = run(r, colour), two = one < 0 ? -1 : run(r, colour ^ 1);
            if (two < 0) {
                ok = false;
                break;
            }
            const int from = a0 < 0 ? 0 : a0;
            const int a1 = from + one > w ? w : from + one, a2 = a1 + two > w ? w : a1 + two;
            cur[n++] = a1;
            cur[n++] = a2;
            a0 = a2;
            if (n > w) {
                ok = a0 >= w;
                break;
            }
            continue;
        } else {
            ok = false;
            break;
        } /* the end of the data, or damage */
        int a1 = b1 + move;
        if (a1 < a0 || a1 < 0) a1 = a0 < 0 ? 0 : a0;
        if (a1 > w) a1 = w;
        cur[n++] = a1;
        a0 = a1;
        colour ^= 1;
        if (n > w) {
            ok = a0 >= w;
            break;
        }
    }
    for (int i = 0; i < 4; i++) cur[n++] = w;
    return ok;
}

static void paint(uint8_t *row, const int *cur, int w) {
    for (int i = 0; cur[i] < w; i += 2)
        for (int x = cur[i]; x < cur[i + 1]; x++) row[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
}

/* Skips fill bits and the end-of-line code, if one is next. */
static bool skip_eol(rd *r) {
    size_t i = r->at;
    int zeros = 0;
    while (i < r->bits && !bit(r, i)) {
        i++;
        zeros++;
    }
    if (zeros < 11 || i >= r->bits) return false;
    r->at = i + 1;
    return true;
}

bool ccitt_decode(const uint8_t *d, size_t n, ccitt_kind kind, bool two_d, bool lsb, int w, int h, uint8_t *out) {
    tables();
    int *ref = (int *)malloc(((size_t)w + 12) * 2 * sizeof *ref);
    if (!ref || n > SIZE_MAX / 8) {
        free(ref);
        return false;
    }
    int *cur = ref + w + 12, *base = ref;
    for (int i = 0; i < 4; i++) ref[i] = w;
    rd r = { d, n * 8, 0, lsb };
    const size_t stride = ((size_t)w + 7) / 8;
    int y = 0;
    for (; y < h && r.at < r.bits; y++) {
        bool ok, flat = kind != CCITT_G4;
        if (kind == CCITT_RLE) r.at = (r.at + 7) & ~(size_t)7;
        if (kind == CCITT_G3) {
            const bool eol = skip_eol(&r);
            if (two_d) {
                if (!eol) break;
                flat = bit(&r, r.at++) != 0;
            }
        }
        ok = flat ? line_1d(&r, cur, w) : line_2d(&r, ref, cur, w);
        if (!ok && kind != CCITT_G3) break;
        if (!ok) { /* a fax finds its way again at the next end of line */
            while (r.at < r.bits && peek(&r, 12) != 1) r.at++;
            if (r.at >= r.bits) break;
        }
        paint(out + stride * (size_t)y, cur, w);
        int *t = ref;
        ref = cur;
        cur = t;
    }
    free(base);
    return y > 0;
}
