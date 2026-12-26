/* SPDX-License-Identifier: MIT */
/* PDF files with one picture on one page, for printing and for export. The
 * structure is from ISO 32000-1. */
#include "ie/ie_print.h"

#include "deflate.h"
#include "formats.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The numbers of the objects in the file. The mask comes last, as it may be missing. */
enum { CATALOG = 1, PAGES, PAGE, DRAWING, PICTURE, INFO, MASK, OBJECTS = MASK };

typedef struct pdf_file {
    ie_buf *b;
    size_t at[OBJECTS + 1];
} pdf_file;

typedef struct pdf_page {
    double w, h;         /* points of 1/72 inch */
    double x, y, pw, ph; /* where the picture goes, counted from below */
    bool actual_size;    /* ask the reader not to fit the page to the paper */
    const char *title;   /* UTF-8, or NULL */
} pdf_page;

typedef struct pdf_picture {
    uint8_t *px;     /* w*h*comps bytes, changed on the way */
    uint8_t *alpha;  /* w*h bytes, changed on the way, or NULL */
    int w, h, comps; /* 1 grey, 3 RGB */
    bool smooth;     /* soft steps between pixels when enlarged */
} pdf_picture;

static void put(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }

static void put_int(ie_buf *b, const char *before, size_t v) {
    char s[32];
    snprintf(s, sizeof s, "%lu ", (unsigned long)v);
    put(b, before);
    put(b, s);
}

/* Without printf, whose decimal point depends on the locale. */
static void put_num(ie_buf *b, double v) {
    char s[48];
    const long long n = llrint(fabs(v) * 10000.0);
    snprintf(s, sizeof s, "%s%lld.%04lld ", v < 0 && n ? "-" : "", n / 10000, n % 10000);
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
        if (c >= 0x10000)
            snprintf(s, sizeof s, "%04X%04X", (unsigned)(0xD800 | ((c - 0x10000) >> 10 & 1023)),
                     (unsigned)(0xDC00 | (c & 1023)));
        else
            snprintf(s, sizeof s, "%04X", (unsigned)c);
        put(b, s);
    }
    put(b, ">");
}

static void begin(pdf_file *f, int id) {
    f->at[id] = f->b->len;
    put_int(f->b, "", (size_t)id);
    put(f->b, "0 obj\n");
}

static bool put_picture(pdf_file *f, int id, uint8_t *px, int w, int h, int comps, bool smooth, bool masked) {
    const size_t row = (size_t)w * (size_t)comps, step = (size_t)comps;
    if ((size_t)h > INT_MAX / row) return false;
    for (int y = 0; y < h; y++) { /* differences pack better */
        uint8_t *r = px + (size_t)y * row;
        for (size_t i = row - 1; i >= step; i--) r[i] = (uint8_t)(r[i] - r[i - step]);
    }
    int zn = 0;
    uint8_t *z = ie_zlib_compress(px, (int)(row * (size_t)h), &zn, 8);
    if (!z) return false;
    ie_buf *b = f->b;
    begin(f, id);
    put_int(b, "<< /Type /XObject /Subtype /Image /Width ", (size_t)w);
    put_int(b, "/Height ", (size_t)h);
    put(b, "/BitsPerComponent 8 ");
    if (smooth) put(b, "/Interpolate true ");
    if (masked) {
        put_int(b, "/SMask ", MASK);
        put(b, "0 R ");
    }
    put(b, comps == 1 ? "/ColorSpace /DeviceGray " : "/ColorSpace /DeviceRGB ");
    put_int(b, "/Filter /FlateDecode /DecodeParms << /Predictor 2 /Colors ", (size_t)comps);
    put_int(b, "/Columns ", (size_t)w);
    put_int(b, ">> /Length ", (size_t)zn);
    put(b, ">>\nstream\n");
    ie_buf_append(b, z, (size_t)zn);
    free(z);
    put(b, "\nendstream\nendobj\n");
    return true;
}

static bool write_pdf(const pdf_page *page, const pdf_picture *pic, ie_buf *out) {
    /* A page has at most 14400 units on a side. Larger ones need larger units,
     * which came with version 1.6. */
    const double side = page->w > page->h ? page->w : page->h, unit = side > 14400 ? side / 14400 : 1;
    const int objects = pic->alpha ? MASK : INFO;
    pdf_file f;
    memset(&f, 0, sizeof f);
    f.b = out;
    put(out, unit > 1 ? "%PDF-1.6\n" : "%PDF-1.4\n");
    put(out, "%\xE2\xE3\xCF\xD3\n");
    begin(&f, CATALOG);
    put(out, "<< /Type /Catalog /Pages 2 0 R ");
    if (page->actual_size) put(out, "/ViewerPreferences << /PrintScaling /None >> ");
    put(out, ">>\nendobj\n");
    begin(&f, PAGES);
    put(out, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
    begin(&f, PAGE);
    put(out, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ");
    put_num(out, page->w / unit);
    put_num(out, page->h / unit);
    put(out, "] ");
    if (unit > 1) {
        put(out, "/UserUnit ");
        put_num(out, unit);
    }
    if (pic->alpha) put(out, "/Group << /S /Transparency /CS /DeviceRGB >> ");
    put(out, "/Resources << /XObject << /Im 5 0 R >> >> /Contents 4 0 R >>\nendobj\n");

    ie_buf draw;
    memset(&draw, 0, sizeof draw);
    put(&draw, "q ");
    put_num(&draw, page->pw / unit);
    put(&draw, "0 0 ");
    put_num(&draw, page->ph / unit);
    put_num(&draw, page->x / unit);
    put_num(&draw, page->y / unit);
    put(&draw, "cm /Im Do Q\n");
    begin(&f, DRAWING);
    put_int(out, "<< /Length ", draw.len);
    put(out, ">>\nstream\n");
    ie_buf_append(out, draw.data, draw.len);
    put(out, "endstream\nendobj\n");
    const bool drawn = !draw.failed;
    ie_buf_free(&draw);

    if (!drawn || !put_picture(&f, PICTURE, pic->px, pic->w, pic->h, pic->comps, pic->smooth, pic->alpha != NULL))
        return false;
    begin(&f, INFO);
    put(out, "<< /Producer (White Room) ");
    if (page->title) {
        put(out, "/Title ");
        put_text(out, page->title);
    }
    put(out, " >>\nendobj\n");
    if (pic->alpha && !put_picture(&f, MASK, pic->alpha, pic->w, pic->h, 1, pic->smooth, false)) return false;

    const size_t xref = out->len;
    char s[32];
    put_int(out, "xref\n0 ", (size_t)objects + 1);
    put(out, "\n0000000000 65535 f \n");
    for (int i = 1; i <= objects; i++) {
        snprintf(s, sizeof s, "%010lu 00000 n \n", (unsigned long)f.at[i]);
        put(out, s);
    }
    put_int(out, "trailer\n<< /Size ", (size_t)objects + 1);
    put(out, "/Root 1 0 R /Info 6 0 R >>\n");
    put_int(out, "startxref\n", xref);
    put(out, "\n%%EOF\n");
    return !out->failed;
}

bool ie_print_pdf(const ie_print_page *page, const ie_print_place *at, uint8_t *rgb, int w, int h, bool smooth,
                  const char *title, ie_buf *out) {
    if (w < 1 || h < 1) return false;
    const double pt = 72 / 25.4;
    const pdf_page p = { page->w * pt, page->h * pt, at->px * pt, (page->h - at->py - at->ph) * pt,
                         at->pw * pt,  at->ph * pt,  true,        title ? title : "" };
    const pdf_picture pic = { rgb, NULL, w, h, 3, smooth };
    return write_pdf(&p, &pic, out);
}

/* Give clear pixels the colour of a neighbour. Readers that shrink the picture
 * average colours and transparency apart, and whatever is stored here would
 * show as a dark rim. */
static void colour_clear_pixels(uint8_t *px, int w, int h) {
    const size_t row = (size_t)w * 4;
    int first = -1; /* row with something in it */
    for (int y = 0; y < h; y++) {
        uint8_t *r = px + (size_t)y * row;
        int from = -1;
        for (int x = 0; x < w; x++) {
            if (r[x * 4 + 3]) {
                if (from < 0)
                    for (int i = 0; i < x; i++) memcpy(r + i * 4, r + x * 4, 3);
                from = x;
            } else if (from >= 0)
                memcpy(r + x * 4, r + from * 4, 3);
        }
        if (from >= 0) {
            if (first < 0) first = y;
        } else if (first >= 0)
            for (int x = 0; x < w; x++) memcpy(r + x * 4, r + x * 4 - row, 3);
    }
    for (int y = first - 1; y >= 0; y--) {
        uint8_t *r = px + (size_t)y * row;
        for (int x = 0; x < w; x++) memcpy(r + x * 4, r + x * 4 + row, 3);
    }
}

bool pdf_encode(uint8_t *px, int w, int h, double dpi, ie_buf *out) {
    if (w < 1 || h < 1) return false;
    const size_t n = (size_t)w * (size_t)h;
    bool clear = false, grey = true;
    for (size_t i = 0; i < n && !clear; i++) clear = px[i * 4 + 3] != 255;
    uint8_t *alpha = clear ? (uint8_t *)malloc(n) : NULL;
    if (clear && !alpha) return false;
    if (clear) {
        colour_clear_pixels(px, w, h);
        for (size_t i = 0; i < n; i++) alpha[i] = px[i * 4 + 3];
    }
    for (size_t i = 0; i < n && grey; i++) grey = px[i * 4] == px[i * 4 + 1] && px[i * 4] == px[i * 4 + 2];
    if (grey)
        for (size_t i = 0; i < n; i++) px[i] = px[i * 4];
    else
        for (size_t i = 0; i < n; i++) memmove(px + i * 3, px + i * 4, 3);

    if (!(dpi > 0)) dpi = IE_PRINT_DPI;
    double k = 72 / dpi;
    const int small = w < h ? w : h;
    if (small * k < 3) k = 3.0 / small; /* the smallest page that readers take */
    const pdf_page page = { w * k, h * k, 0, 0, w * k, h * k, false, NULL };
    const pdf_picture pic = { px, alpha, w, h, grey ? 1 : 3, false };
    const bool ok = write_pdf(&page, &pic, out);
    free(alpha);
    return ok;
}
