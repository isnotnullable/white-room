/* SPDX-License-Identifier: MIT */
/* Paper sizes, page layout and PDF pages. ISO sizes are from ISO 216, the
 * PDF structure from ISO 32000-1. */
#include "ie/ie_print.h"

#include "deflate.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MM 25.4

static const ie_paper PAPERS[] = {
    { "A0", 841, 1189 }, { "A1", 594, 841 }, { "A2", 420, 594 }, { "A3", 297, 420 }, { "A4", 210, 297 },
    { "A5", 148, 210 }, { "A6", 105, 148 }, { "A7", 74, 105 },
    { "B3", 353, 500 }, { "B4", 250, 353 }, { "B5", 176, 250 },
    { "Letter", 215.9f, 279.4f }, { "Legal", 215.9f, 355.6f }, { "Tabloid", 279.4f, 431.8f },
    { "Photo 4 x 6 in", 101.6f, 152.4f }, { "Photo 5 x 7 in", 127, 177.8f }, { "Photo 8 x 10 in", 203.2f, 254 },
};

int ie_paper_count(void) { return (int)(sizeof PAPERS / sizeof PAPERS[0]); }
const ie_paper *ie_paper_at(int i) { return i >= 0 && i < ie_paper_count() ? &PAPERS[i] : NULL; }

int ie_paper_find(const char *name) {
    for (int i = 0; i < ie_paper_count(); i++) if (!strcmp(PAPERS[i].name, name)) return i;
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
    *first = a; *count = b - a;
    *to = at + a * px; *len = (b - a) * px;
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
        cx = (x0 + x1) / 2; cy = (y0 + y1) / 2;
    } else if (s->fit == IE_PRINT_SCALE) dpi = dpi * 100 / at_least(s->percent, 0.1);
    p.dpi = dpi;
    p.w = w * MM / dpi; p.h = h * MM / dpi;
    p.x = cx - p.w / 2; p.y = cy - p.h / 2;
    const double slack = 0.05;             /* rounding to whole pixels is no loss */
    p.cut = p.x < page->x0 - slack || p.y < page->y0 - slack || p.x + p.w > page->x1 + slack || p.y + p.h > page->y1 + slack;
    clip(p.x, p.w, w, page->w, &p.sx, &p.sw, &p.px, &p.pw);
    clip(p.y, p.h, h, page->h, &p.sy, &p.sh, &p.py, &p.ph);
    if (!p.sw || !p.sh) p.sw = p.sh = 0;
    return p;
}

/* ---- PDF ---- */

static void put(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }

/* Without printf, whose decimal point depends on the locale. */
static void put_num(ie_buf *b, double v) {
    char s[48];
    const long long n = llrint(fabs(v) * 10000.0);
    snprintf(s, sizeof s, "%s%lld.%04lld ", v < 0 && n ? "-" : "", n / 10000, n % 10000);
    put(b, s);
}

enum { OBJECTS = 6 };

static void begin(ie_buf *b, size_t *at, int id) {
    char s[32];
    at[id] = b->len;
    snprintf(s, sizeof s, "%d 0 obj\n", id);
    put(b, s);
}

/* UTF-8 to UTF-16 in hexadecimal, which needs no escapes. */
static void put_text(ie_buf *b, const char *text) {
    char s[16];
    put(b, "<FEFF");
    for (const uint8_t *p = (const uint8_t *)text; *p;) {
        uint32_t c = *p++;
        const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3Fu >> more;
        for (int i = 0; i < more && (*p & 0xC0) == 0x80; i++) c = c << 6 | (*p++ & 63u);
        if (c >= 0x10000) snprintf(s, sizeof s, "%04X%04X", (unsigned)(0xD800 | ((c - 0x10000) >> 10 & 1023)), (unsigned)(0xDC00 | (c & 1023)));
        else snprintf(s, sizeof s, "%04X", (unsigned)c);
        put(b, s);
    }
    put(b, ">");
}

bool ie_print_pdf(const ie_print_page *page, const ie_print_place *at, uint8_t *rgb, int w, int h, bool smooth, const char *title, ie_buf *out) {
    if (w < 1 || h < 1 || (size_t)w * (size_t)h > INT_MAX / 3) return false;
    const double pt = 72 / MM;
    size_t pos[OBJECTS + 1];
    char s[160];
    const size_t row = (size_t)w * 3;
    for (int y = 0; y < h; y++) {          /* differences pack better */
        uint8_t *r = rgb + (size_t)y * row;
        for (size_t i = row - 1; i >= 3; i--) r[i] = (uint8_t)(r[i] - r[i - 3]);
    }
    int zn = 0;
    uint8_t *z = ie_zlib_compress(rgb, (int)(row * (size_t)h), &zn, 8);
    if (!z) return false;

    put(out, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    begin(out, pos, 1); put(out, "<< /Type /Catalog /Pages 2 0 R /ViewerPreferences << /PrintScaling /None >> >>\nendobj\n");
    begin(out, pos, 2); put(out, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    begin(out, pos, 3); put(out, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ");
    put_num(out, page->w * pt); put_num(out, page->h * pt);
    put(out, "] /Resources << /XObject << /Im 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");
    ie_buf draw;                           /* PDF counts from the bottom of the page */
    memset(&draw, 0, sizeof draw);
    put(&draw, "q ");
    put_num(&draw, at->pw * pt); put(&draw, "0 0 "); put_num(&draw, at->ph * pt);
    put_num(&draw, at->px * pt); put_num(&draw, (page->h - at->py - at->ph) * pt);
    put(&draw, "cm /Im Do Q\n");
    begin(out, pos, 4);
    snprintf(s, sizeof s, "<< /Length %d >>\nstream\n", (int)draw.len);
    put(out, s);
    ie_buf_append(out, draw.data, draw.len);
    put(out, "endstream\nendobj\n");
    begin(out, pos, 5);
    snprintf(s, sizeof s, "<< /Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Interpolate %s\n", w, h, smooth ? "true" : "false");
    put(out, s);
    snprintf(s, sizeof s, "/ColorSpace /DeviceRGB /Filter /FlateDecode /DecodeParms << /Predictor 2 /Colors 3 /Columns %d >> /Length %d >>\nstream\n", w, zn);
    put(out, s);
    ie_buf_append(out, z, (size_t)zn);
    free(z);
    put(out, "\nendstream\nendobj\n");
    begin(out, pos, 6); put(out, "<< /Title "); put_text(out, title ? title : ""); put(out, " >>\nendobj\n");
    const size_t xref = out->len;
    snprintf(s, sizeof s, "xref\n0 %d\n0000000000 65535 f \n", OBJECTS + 1);
    put(out, s);
    for (int i = 1; i <= OBJECTS; i++) { snprintf(s, sizeof s, "%010lu 00000 n \n", (unsigned long)pos[i]); put(out, s); }
    snprintf(s, sizeof s, "trailer\n<< /Size %d /Root 1 0 R /Info 6 0 R >>\nstartxref\n%lu\n%%%%EOF\n", OBJECTS + 1, (unsigned long)xref);
    put(out, s);
    const bool ok = !out->failed && !draw.failed;
    ie_buf_free(&draw);
    return ok;
}
