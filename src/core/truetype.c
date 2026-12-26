/* SPDX-License-Identifier: MIT */
#include <math.h>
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

/* v is in pixels of the upright picture times `unit`. The rasterizer takes
 * 16-bit coordinates, so the mapped points are stored in as fine a step as the
 * size of the whole allows. */
static bool draw_vertices(const stbtt_vertex *v, int n, double unit, const double m[6], int box[4], uint8_t *out) {
    double lo[2] = { 1e30, 1e30 }, hi[2] = { -1e30, -1e30 };
    for (int i = 0; i < n; i++) {
        const int pts = v[i].type == STBTT_vcubic ? 3 : v[i].type == STBTT_vcurve ? 2 : 1;
        const short xy[3][2] = { { v[i].x, v[i].y }, { v[i].cx, v[i].cy }, { v[i].cx1, v[i].cy1 } };
        for (int k = 0; k < pts; k++) {
            const double x = xy[k][0] * unit, y = xy[k][1] * unit;
            for (int a = 0; a < 2; a++) {
                const double q = m[a * 3] * x + m[a * 3 + 1] * y + m[a * 3 + 2];
                if (q < lo[a]) lo[a] = q;
                if (q > hi[a]) hi[a] = q;
            }
        }
    }
    if (!(lo[0] < hi[0] && lo[1] < hi[1] && lo[0] > -1e7 && lo[1] > -1e7 && hi[0] < 1e7 && hi[1] < 1e7)) return false;
    box[0] = (int)floor(lo[0]);
    box[1] = (int)floor(lo[1]);
    box[2] = (int)ceil(hi[0]);
    box[3] = (int)ceil(hi[1]);
    if (!out) return true;
    const int w = box[2] - box[0], h = box[3] - box[1];
    const double span = w > h ? w : h;
    if (span > 16000) return false;
    const double step = span * 64 < 32000 ? 64 : 32000 / span;
    stbtt_vertex *q = (stbtt_vertex *)malloc((size_t)n * sizeof *q);
    if (!q) return false;
    for (int i = 0; i < n; i++) {
        q[i] = v[i];
        short *to[3][2] = { { &q[i].x, &q[i].y }, { &q[i].cx, &q[i].cy }, { &q[i].cx1, &q[i].cy1 } };
        const short from[3][2] = { { v[i].x, v[i].y }, { v[i].cx, v[i].cy }, { v[i].cx1, v[i].cy1 } };
        const int pts = v[i].type == STBTT_vcubic ? 3 : v[i].type == STBTT_vcurve ? 2 : 1;
        for (int k = 0; k < pts; k++) {
            const double x = from[k][0] * unit, y = from[k][1] * unit;
            for (int a = 0; a < 2; a++)
                *to[k][a] = (short)lrint((m[a * 3] * x + m[a * 3 + 1] * y + m[a * 3 + 2] - box[a]) * step);
        }
    }
    stbtt__bitmap bm = { w, h, w, out };
    stbtt_Rasterize(&bm, 0.35f, q, n, (float)(1 / step), (float)(1 / step), 0, 0, 0, 0, 0, NULL);
    free(q);
    return true;
}

bool tt_draw_mapped(const tt_font *f, float size, int glyph, const double m[6], int box[4], uint8_t *out) {
    stbtt_vertex *v = NULL;
    const int n = stbtt_GetGlyphShape(&f->info, glyph, &v);
    /* Font units go up, pixels down. */
    const double s = scale(f, size), up[6] = { m[0], -m[1], m[2], m[3], -m[4], m[5] };
    const bool ok = n > 0 && draw_vertices(v, n, s, up, box, out);
    stbtt_FreeShape(&f->info, v);
    return ok;
}

bool tt_rect_mapped(double x0, double y0, double x1, double y1, const double m[6], int box[4], uint8_t *out) {
    /* In sixteenths of a pixel while that fits. */
    double far = fabs(x0);
    const double others[3] = { fabs(x1), fabs(y0), fabs(y1) };
    for (int i = 0; i < 3; i++)
        if (others[i] > far) far = others[i];
    const double k = far * 16 < 32000 ? 16 : 32000 / far;
    const short a = (short)lrint(x0 * k), b = (short)lrint(y0 * k), c = (short)lrint(x1 * k), d = (short)lrint(y1 * k);
    stbtt_vertex v[5];
    memset(v, 0, sizeof v);
    const short corner[5][2] = { { a, b }, { c, b }, { c, d }, { a, d }, { a, b } };
    for (int i = 0; i < 5; i++) {
        v[i].x = corner[i][0];
        v[i].y = corner[i][1];
        v[i].type = i ? STBTT_vline : STBTT_vmove;
    }
    return draw_vertices(v, 5, 1 / k, m, box, out);
}
