/* SPDX-License-Identifier: MIT */
/* Text to pixels: one glyph per character, left to right, with the font's
 * kerning. No shaping, so scripts that join or reorder letters come out plain. */
#include "doc_internal.h"
#include "truetype.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

bool ie_font_ok(const uint8_t *font, size_t len, int index) {
    tt_font *f = tt_open(font, len, index);
    const bool ok = f && tt_glyph(f, 'A') > 0;
    tt_close(f);
    return ok;
}

/* Next character; damaged bytes read as U+FFFD. */
static uint32_t next_char(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    const int n = s[0] < 0x80 ? 1 : (s[0] & 0xE0) == 0xC0 ? 2 : (s[0] & 0xF0) == 0xE0 ? 3 : (s[0] & 0xF8) == 0xF0 ? 4 : 0;
    uint32_t c = n == 1 ? s[0] : n ? s[0] & (0x7Fu >> n) : 0;
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *p += i; return 0xFFFD; }
        c = c << 6 | (s[i] & 0x3F);
    }
    *p += n ? n : 1;
    return n ? c : 0xFFFD;
}

typedef struct glyph { int id; double x, y; } glyph;

layer_px *doc_text_render(const ie_doc *d, const ie_text *t, const uint8_t *font, size_t len, int index) {
    if (!(t->size >= 1 && t->size <= 4096) || !(t->line > 0 && t->line <= 10) || !(fabs(t->x) < 1e6 && fabs(t->y) < 1e6)) return NULL;
    tt_font *f = tt_open(font, len, index);
    layer_px *px = f ? doc_px_new(IE_FMT_RGBA8) : NULL;
    glyph *g = px ? (glyph *)malloc(IE_TEXT_MAX * sizeof *g) : NULL;
    uint8_t *cov = NULL, *one = NULL, *rgba = NULL;
    bool ok = g != NULL;
    int n = 0;
    if (ok) {
        float asc, desc, line;
        tt_metrics(f, t->size, &asc, &desc, &line);
        double y = t->y;
        const char *p = t->text;
        for (;;) {                                    /* one line per turn */
            const int first = n;
            double x = 0;
            while (*p && *p != '\n') {
                const char *q = p;
                uint32_t c = next_char(&q);
                p = q;
                if (c == '\r') continue;
                if (c == '\t') c = ' ';
                const int id = tt_glyph(f, c);
                const uint32_t nc = *q && *q != '\n' ? next_char(&q) : 0;
                g[n].id = id; g[n].x = x; g[n].y = y;
                n++;
                x += tt_advance(f, t->size, id, nc ? tt_glyph(f, nc) : 0);
            }
            const double shift = t->x - (t->align == 1 ? x / 2 : t->align == 2 ? x : 0);
            for (int i = first; i < n; i++) g[i].x += shift;
            if (!*p) break;
            p++;
            y += (double)line * t->line;
        }
        int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30), mw = 0, mh = 0;
        for (int i = 0; i < n; i++) {
            const int bx = (int)floor(g[i].x), by = (int)floor(g[i].y);
            int a, b, c, e;
            tt_box(f, t->size, g[i].id, (float)(g[i].x - bx), (float)(g[i].y - by), &a, &b, &c, &e);
            if (a >= c || b >= e) continue;
            if (bx + a < x0) x0 = bx + a;
            if (by + b < y0) y0 = by + b;
            if (bx + c > x1) x1 = bx + c;
            if (by + e > y1) y1 = by + e;
            if (c - a > mw) mw = c - a;
            if (e - b > mh) mh = e - b;
        }
        if (x0 < x1) {
            const int64_t w = (int64_t)x1 - x0, h = (int64_t)y1 - y0;
            ok = w * h <= IE_DOC_MAX_PIXELS && (int64_t)mw * mh <= IE_DOC_MAX_PIXELS;
            if (ok) {
                cov = (uint8_t *)calloc((size_t)w, (size_t)h);
                one = (uint8_t *)malloc((size_t)mw * (size_t)mh);
                rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
                ok = cov && one && rgba;
            }
            for (int i = 0; ok && i < n; i++) {
                const int bx = (int)floor(g[i].x), by = (int)floor(g[i].y);
                const float fx = (float)(g[i].x - bx), fy = (float)(g[i].y - by);
                int a, b, c, e;
                tt_box(f, t->size, g[i].id, fx, fy, &a, &b, &c, &e);
                if (a >= c || b >= e) continue;
                const int gw = c - a, gh = e - b;
                memset(one, 0, (size_t)gw * (size_t)gh);
                tt_draw(f, t->size, g[i].id, fx, fy, one, gw, gh, gw);
                for (int y2 = 0; y2 < gh; y2++) {     /* neighbours may overlap: keep the stronger */
                    uint8_t *o = cov + (size_t)(by + b + y2 - y0) * (size_t)w + (size_t)(bx + a - x0);
                    const uint8_t *s = one + (size_t)y2 * (size_t)gw;
                    for (int x2 = 0; x2 < gw; x2++) if (s[x2] > o[x2]) o[x2] = s[x2];
                }
            }
            for (size_t i = 0; ok && i < (size_t)w * (size_t)h; i++) { memcpy(rgba + i * 4, t->rgb, 3); rgba[i * 4 + 3] = cov[i]; }
            ok = ok && doc_px_fill(d, px, x0, y0, (int)w, (int)h, rgba);
        }
    }
    free(cov); free(one); free(rgba); free(g);
    tt_close(f);
    if (ok) return px;
    doc_px_unref(px);
    return NULL;
}
