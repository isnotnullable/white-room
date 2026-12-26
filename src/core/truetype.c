/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imgui/imstb_truetype.h"

#include "truetype.h"

struct tt_font {
    stbtt_fontinfo info;
    bool symbolic;
};

/* stb_truetype trusts the file, so a cut-off one must not get that far. */
static bool tables_inside(uint8_t *data, size_t len, size_t at) {
    static const char USED[][5] = { "cmap", "loca", "head", "glyf", "hhea", "hmtx", "kern", "GPOS", "CFF ", "maxp" };
    const int n = ttUSHORT(data + at + 4);
    if (at + 12 + (size_t)n * 16 > len) return false;
    for (int i = 0; i < n; i++) {
        uint8_t *rec = data + at + 12 + (size_t)i * 16;
        const size_t from = ttULONG(rec + 8), size = ttULONG(rec + 12);
        for (size_t k = 0; k < sizeof USED / sizeof *USED; k++)
            if (!memcmp(rec, USED[k], 4) && (from > len || size > len - from)) return false;
    }
    return true;
}

tt_font *tt_open(const uint8_t *data, size_t len, int index) {
    if (!data || len < 12) return NULL;
    if (!memcmp(data, "ttcf", 4) && (index < 0 || index > 0xFFFF || 16 + (size_t)index * 4 > len)) return NULL;
    const int at = stbtt_GetFontOffsetForIndex(data, index);
    tt_font *f = at >= 0 && (size_t)at + 12 <= len && tables_inside((uint8_t *)data, len, (size_t)at)
                     ? (tt_font *)calloc(1, sizeof *f)
                     : NULL;
    if (f && !stbtt_InitFont(&f->info, data, at)) {
        free(f);
        f = NULL;
    }
    /* Symbol fonts keep the picture for a key 0xF000 higher. */
    if (f) f->symbolic = !stbtt_FindGlyphIndex(&f->info, 'A') && stbtt_FindGlyphIndex(&f->info, 0xF000 + 'A');
    return f;
}
void tt_close(tt_font *f) { free(f); }

static float scale(const tt_font *f, float size) { return stbtt_ScaleForMappingEmToPixels(&f->info, size); }

void tt_metrics(const tt_font *f, float size, float *ascent, float *descent, float *line) {
    int a, d, g;
    stbtt_GetFontVMetrics(&f->info, &a, &d, &g);
    const float s = scale(f, size);
    *ascent = (float)a * s;
    *descent = (float)d * s;
    *line = (float)(a - d + g) * s;
}
int tt_glyph(const tt_font *f, uint32_t c) {
    const int g = stbtt_FindGlyphIndex(&f->info, (int)c);
    return !g && f->symbolic && c >= 0x20 && c <= 0xFF ? stbtt_FindGlyphIndex(&f->info, (int)(0xF000 + c)) : g;
}
bool tt_symbolic(const tt_font *f) { return f->symbolic; }
uint32_t tt_next_char(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    const int n = s[0] < 0x80             ? 1
                  : (s[0] & 0xE0) == 0xC0 ? 2
                  : (s[0] & 0xF0) == 0xE0 ? 3
                  : (s[0] & 0xF8) == 0xF0 ? 4
                                          : 0;
    uint32_t c = n == 1 ? s[0] : n ? s[0] & (0x7Fu >> n) : 0;
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *p += i;
            return 0xFFFD;
        }
        c = c << 6 | (s[i] & 0x3F);
    }
    *p += n ? n : 1;
    return n ? c : 0xFFFD;
}
float tt_advance(const tt_font *f, float size, int glyph, int next) {
    int adv, lsb;
    stbtt_GetGlyphHMetrics(&f->info, glyph, &adv, &lsb);
    if (next > 0) adv += stbtt_GetGlyphKernAdvance(&f->info, glyph, next);
    return (float)adv * scale(f, size);
}
void tt_box(const tt_font *f, float size, int glyph, float fx, float fy, int *x0, int *y0, int *x1, int *y1) {
    const float s = scale(f, size);
    stbtt_GetGlyphBitmapBoxSubpixel(&f->info, glyph, s, s, fx, fy, x0, y0, x1, y1);
}
void tt_draw(const tt_font *f, float size, int glyph, float fx, float fy, uint8_t *out, int w, int h, int stride) {
    const float s = scale(f, size);
    stbtt_MakeGlyphBitmapSubpixel(&f->info, out, w, h, stride, s, s, fx, fy, glyph);
}
