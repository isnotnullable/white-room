/* SPDX-License-Identifier: MIT */
#include "ie/ie_font.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "truetype.h"

struct ie_font {
    tt_font *tt;
};

ie_font *ie_font_open(const uint8_t *data, size_t len, int index) {
    ie_font *f = (ie_font *)calloc(1, sizeof *f);
    if (f) f->tt = tt_open(data, len, index);
    if (f && !f->tt) {
        free(f);
        f = NULL;
    }
    return f;
}

void ie_font_close(ie_font *f) {
    if (!f) return;
    tt_close(f->tt);
    free(f);
}

/* Spaces, controls and marks that only steer the layout. */
static bool leaves_no_mark(uint32_t c) {
    static const uint32_t NONE[][2] = {
        { 0x0000, 0x0020 }, { 0x007F, 0x00A0 }, { 0x00AD, 0x00AD }, { 0x034F, 0x034F }, { 0x061C, 0x061C },
        { 0x115F, 0x1160 }, { 0x1680, 0x1680 }, { 0x17B4, 0x17B5 }, { 0x180B, 0x180F }, { 0x2000, 0x200F },
        { 0x2028, 0x202F }, { 0x205F, 0x206F }, { 0x3000, 0x3000 }, { 0x3164, 0x3164 }, { 0xD800, 0xDFFF },
        { 0xFE00, 0xFE0F }, { 0xFEFF, 0xFEFF }, { 0xFFA0, 0xFFA0 }, { 0xFFF0, 0xFFFB }, { 0xFFFE, 0xFFFF }
    };
    for (size_t i = 0; i < sizeof NONE / sizeof *NONE; i++)
        if (c >= NONE[i][0] && c <= NONE[i][1]) return true;
    return false;
}

size_t ie_font_chars(const ie_font *f, uint32_t *out, size_t cap) {
    /* The planes in use: letters and symbols, ideographs, and private icons. */
    static const uint32_t PARTS[][2] = { { 'A', 'Z' }, { 'a', 'z' },      { '0', '9' },
                                         { '!', '/' }, { ':', '@' },      { '[', '`' },
                                         { '{', '~' }, { 0xA1, 0x3FFFF }, { 0xF0000, 0xFFFFD } };
    size_t n = 0;
    for (size_t p = 0; p < sizeof PARTS / sizeof *PARTS; p++)
        for (uint32_t c = PARTS[p][0]; c <= PARTS[p][1]; c++) {
            if (tt_glyph(f->tt, c) <= 0 || leaves_no_mark(c)) continue;
            /* The space, and those that have been listed under their key already. */
            if (c >= 0xF020 && c <= 0xF0FF && tt_symbolic(f->tt) && (c == 0xF020 || !leaves_no_mark(c - 0xF000)))
                continue;
            if (n < cap) out[n] = c;
            n++;
        }
    return n;
}

bool ie_font_can_write(const ie_font *f, const char *utf8) {
    if (tt_symbolic(f->tt)) return false;
    while (*utf8) {
        const uint32_t c = tt_next_char(&utf8);
        if (c != ' ' && tt_glyph(f->tt, c) <= 0) return false;
    }
    return true;
}

/* One glyph with its origin at x, y. Overlaps keep the stronger value. */
static void put(const tt_font *f, float size, int glyph, float x, float y, uint8_t *out, int w, int h, int stride) {
    if (!(fabsf(x) < 1e6f && fabsf(y) < 1e6f)) return;
    const int bx = (int)floorf(x), by = (int)floorf(y);
    int x0, y0, x1, y1;
    tt_box(f, size, glyph, x - (float)bx, y - (float)by, &x0, &y0, &x1, &y1);
    if (x0 >= x1 || y0 >= y1 || bx + x0 >= w || bx + x1 <= 0 || by + y0 >= h || by + y1 <= 0) return;
    const int64_t gw = (int64_t)x1 - x0, gh = (int64_t)y1 - y0;
    if (gw > 8192 || gh > 8192 || gw * gh > 1 << 24) return; /* no letter, but a damaged one */
    uint8_t *one = (uint8_t *)calloc((size_t)gw, (size_t)gh);
    if (!one) return;
    tt_draw(f, size, glyph, x - (float)bx, y - (float)by, one, (int)gw, (int)gh, (int)gw);
    for (int j = 0; j < (int)gh; j++) {
        const int oy = by + y0 + j;
        if (oy < 0 || oy >= h) continue;
        for (int i = 0; i < (int)gw; i++) {
            const int ox = bx + x0 + i;
            if (ox < 0 || ox >= w) continue;
            const uint8_t v = one[(size_t)j * (size_t)gw + (size_t)i];
            uint8_t *o = out + (size_t)oy * (size_t)stride + (size_t)ox;
            if (v > *o) *o = v;
        }
    }
    free(one);
}

/* The baseline that puts ascent and descent in the middle, moved as far as
 * needed to keep the ink from y0 to y1 inside. Not every font's ascent and
 * descent say where its ink is. */
static float baseline(const tt_font *f, float size, int y0, int y1, int h) {
    float asc, desc, line;
    tt_metrics(f, size, &asc, &desc, &line);
    float y = roundf(((float)h + asc + desc) * 0.5f);
    if (y + (float)y1 > (float)h) y = (float)(h - y1);
    if (y + (float)y0 < 0) y = (float)-y0;
    return y;
}

float ie_font_line(const ie_font *f, float size, const char *utf8, float x, uint8_t *out, int w, int h, int stride) {
    if (!(size > 0 && size < 4096) || w <= 0 || h <= 0) return x;
    int y0 = 0, y1 = 0;
    for (int turn = 0; turn < 2; turn++) {
        y0 = y1 = 0;
        for (const char *p = utf8; *p;) {
            int a, b, c, d;
            tt_box(f->tt, size, tt_glyph(f->tt, tt_next_char(&p)), 0, 0, &a, &b, &c, &d);
            if (a >= c || b >= d) continue;
            if (b < y0) y0 = b;
            if (d > y1) y1 = d;
        }
        if (y1 - y0 <= h) break;
        size *= (float)h / (float)(y1 - y0 + 1);
    }
    const float y = baseline(f->tt, size, y0, y1, h);
    for (const char *p = utf8; *p;) {
        const int g = tt_glyph(f->tt, tt_next_char(&p));
        const char *q = p;
        put(f->tt, size, g, x, y, out, w, h, stride);
        x += tt_advance(f->tt, size, g, *q ? tt_glyph(f->tt, tt_next_char(&q)) : 0);
    }
    return x;
}

void ie_font_cell(const ie_font *f, float size, uint32_t c, uint8_t *out, int w, int h, int stride) {
    const int g = tt_glyph(f->tt, c);
    int x0, y0, x1, y1;
    if (g <= 0 || !(size > 0 && size < 4096) || w <= 0 || h <= 0) return;
    tt_box(f->tt, size, g, 0, 0, &x0, &y0, &x1, &y1);
    if (x0 >= x1 || y0 >= y1) return;
    if (x1 - x0 > w || y1 - y0 > h) {
        size *= fminf((float)w / (float)(x1 - x0 + 1), (float)h / (float)(y1 - y0 + 1));
        tt_box(f->tt, size, g, 0, 0, &x0, &y0, &x1, &y1);
    }
    put(f->tt, size, g, roundf((float)(w - x0 - x1) * 0.5f), baseline(f->tt, size, y0, y1, h), out, w, h, stride);
}
