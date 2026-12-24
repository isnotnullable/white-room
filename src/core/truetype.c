/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imgui/imstb_truetype.h"

#include "truetype.h"

struct tt_font { stbtt_fontinfo info; };

tt_font *tt_open(const uint8_t *data, size_t len, int index) {
    if (!data || len < 12) return NULL;
    const int at = stbtt_GetFontOffsetForIndex(data, index);
    tt_font *f = at >= 0 && (size_t)at + 12 <= len ? (tt_font *)calloc(1, sizeof *f) : NULL;
    if (f && !stbtt_InitFont(&f->info, data, at)) { free(f); f = NULL; }
    return f;
}
void tt_close(tt_font *f) { free(f); }

static float scale(const tt_font *f, float size) { return stbtt_ScaleForMappingEmToPixels(&f->info, size); }

void tt_metrics(const tt_font *f, float size, float *ascent, float *descent, float *line) {
    int a, d, g;
    stbtt_GetFontVMetrics(&f->info, &a, &d, &g);
    const float s = scale(f, size);
    *ascent = (float)a * s; *descent = (float)d * s; *line = (float)(a - d + g) * s;
}
int tt_glyph(const tt_font *f, uint32_t c) { return stbtt_FindGlyphIndex(&f->info, (int)c); }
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
