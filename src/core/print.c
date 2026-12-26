/* SPDX-License-Identifier: MIT */
/* Paper sizes and page layout. ISO sizes are from ISO 216. */
#include "ie/ie_print.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MM 25.4

static const ie_paper PAPERS[] = {
    { "A0", 841, 1189 },
    { "A1", 594, 841 },
    { "A2", 420, 594 },
    { "A3", 297, 420 },
    { "A4", 210, 297 },
    { "A5", 148, 210 },
    { "A6", 105, 148 },
    { "A7", 74, 105 },
    { "B3", 353, 500 },
    { "B4", 250, 353 },
    { "B5", 176, 250 },
    { "Letter", 215.9f, 279.4f },
    { "Legal", 215.9f, 355.6f },
    { "Tabloid", 279.4f, 431.8f },
    { "Photo 4 x 6 in", 101.6f, 152.4f },
    { "Photo 5 x 7 in", 127, 177.8f },
    { "Photo 8 x 10 in", 203.2f, 254 },
};

int ie_paper_count(void) { return (int)(sizeof PAPERS / sizeof PAPERS[0]); }
const ie_paper *ie_paper_at(int i) { return i >= 0 && i < ie_paper_count() ? &PAPERS[i] : NULL; }

int ie_paper_find(const char *name) {
    for (int i = 0; i < ie_paper_count(); i++)
        if (!strcmp(PAPERS[i].name, name)) return i;
    return -1;
}

int ie_mm_to_px(double mm, double dpi) {
    const double v = floor(mm / MM * dpi + 0.5);
    return v >= 1 ? v < INT_MAX ? (int)v : INT_MAX : 1;
}

int ie_paper_match(int w, int h, double dpi, bool *landscape) {
    if (landscape) *landscape = w > h;
    if (!(dpi > 0)) return -1;
    const int a = w < h ? w : h, b = w < h ? h : w;
    /* Programs round these sizes differently. */
    for (int i = 0; i < ie_paper_count(); i++)
        if (abs(ie_mm_to_px(PAPERS[i].w, dpi) - a) <= 1 && abs(ie_mm_to_px(PAPERS[i].h, dpi) - b) <= 1) return i;
    return -1;
}

static double at_least(double v, double lo) { return v > lo ? v : lo; }
static double at_most(double v, double hi) { return v < hi ? v : hi; }

/* The pixels from one side that lie on the page, and where they go. */
static void clip(double at, double size, int n, double page, int *first, int *count, double *to, double *len) {
    const double px = size / n;
    int a = (int)floor(at_most(at_least(-at / px, 0), n)), b = (int)ceil(at_most(at_least((page - at) / px, 0), n));
    if (b < a) b = a;
    *first = a;
    *count = b - a;
    *to = at + a * px;
    *len = (b - a) * px;
}

ie_print_place ie_print_layout(const ie_print_page *page, int w, int h, double dpi, const ie_print_setup *s) {
    ie_print_place p;
    memset(&p, 0, sizeof p);
    if (w < 1 || h < 1) return p;
    if (!(dpi > 0)) dpi = IE_PRINT_DPI;
    double cx = page->w / 2, cy = page->h / 2;
    if (s->fit == IE_PRINT_PAGE) {
        const double m = at_least(s->margin, 0);
        const double x0 = at_least(page->x0, m), y0 = at_least(page->y0, m);
        const double x1 = at_most(page->x1, page->w - m), y1 = at_most(page->y1, page->h - m);
        /* Margins that leave nothing still print something. */
        const double aw = at_least(x1 - x0, 1), ah = at_least(y1 - y0, 1);
        dpi = at_least(w * MM / aw, h * MM / ah);
        cx = (x0 + x1) / 2;
        cy = (y0 + y1) / 2;
    } else if (s->fit == IE_PRINT_SCALE)
        dpi = dpi * 100 / at_least(s->percent, 0.1);
    p.dpi = dpi;
    p.w = w * MM / dpi;
    p.h = h * MM / dpi;
    p.x = cx - p.w / 2;
    p.y = cy - p.h / 2;
    const double slack = 0.05; /* rounding to whole pixels is no loss */
    p.cut = p.x < page->x0 - slack || p.y < page->y0 - slack || p.x + p.w > page->x1 + slack ||
            p.y + p.h > page->y1 + slack;
    clip(p.x, p.w, w, page->w, &p.sx, &p.sw, &p.px, &p.pw);
    clip(p.y, p.h, h, page->h, &p.sy, &p.sh, &p.py, &p.ph);
    if (!p.sw || !p.sh) p.sw = p.sh = 0;
    return p;
}
