/* SPDX-License-Identifier: MIT */
/* Paper sizes, the resolution in files, page layout and PDF pages. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_print.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 0.01)

static void test_papers(void) {
    static const struct {
        const char *name;
        int dpi, w, h;
    } WANT[] = { { "A4", 72, 595, 842 },       { "A4", 96, 794, 1123 },        { "A4", 150, 1240, 1754 },
                 { "A4", 300, 2480, 3508 },    { "A4", 600, 4961, 7016 },      { "A5", 300, 1748, 2480 },
                 { "A3", 300, 3508, 4961 },    { "A6", 300, 1240, 1748 },      { "Letter", 300, 2550, 3300 },
                 { "Legal", 300, 2550, 4200 }, { "Tabloid", 300, 3300, 5100 }, { "Photo 4 x 6 in", 300, 1200, 1800 } };
    for (size_t i = 0; i < sizeof WANT / sizeof *WANT; i++) {
        const int at = ie_paper_find(WANT[i].name);
        const ie_paper *p = ie_paper_at(at);
        CHECK(p && ie_mm_to_px(p->w, WANT[i].dpi) == WANT[i].w && ie_mm_to_px(p->h, WANT[i].dpi) == WANT[i].h);
        bool wide = true;
        CHECK(ie_paper_match(WANT[i].w, WANT[i].h, WANT[i].dpi, &wide) == at && !wide);
        CHECK(ie_paper_match(WANT[i].h, WANT[i].w, WANT[i].dpi, &wide) == at && wide);
    }
    CHECK(!ie_paper_at(-1) && !ie_paper_at(ie_paper_count()) && ie_paper_find("A44") == -1);
    CHECK(ie_paper_match(2480, 3508, 0, NULL) == -1 && ie_paper_match(1920, 1080, 300, NULL) == -1);
}

static ie_doc *small(void) {
    const uint8_t c[4] = { 200, 100, 50, 255 };
    ie_doc *d = ie_doc_new(40, 30);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", c));
    return d;
}

static void test_files(void) {
    static const ie_file_kind KEEP[] = {
        IE_FILE_PNG, IE_FILE_JPEG, IE_FILE_BMP, IE_FILE_TIFF, IE_FILE_PSD, IE_FILE_ORA
    };
    static const int DPI[] = { 0, 72, 96, 150, 300, 600, 1200 };
    for (size_t k = 0; k < sizeof KEEP / sizeof *KEEP; k++)
        for (size_t i = 0; i < sizeof DPI / sizeof *DPI; i++) {
            ie_doc *d = small();
            ie_doc_set_dpi(d, DPI[i]);
            ie_buf b;
            memset(&b, 0, sizeof b);
            CHECK(ie_io_encode(d, KEEP[k], &b, NULL, NULL, 0));
            bool simplified = true;
            ie_doc *e = ie_io_decode(b.data, b.len, NULL, &simplified, NULL, 0);
            const double want = DPI[i] == 0 && KEEP[k] == IE_FILE_PSD ? 72 : DPI[i]; /* a PSD always says something */
            CHECK(e && !simplified && ie_doc_dpi(e) == want && !ie_doc_modified(e) && ie_doc_width(e) == 40);
            uint8_t p[4] = { 0, 0, 0, 0 };
            CHECK(e && ie_doc_pick(e, 5, 5, p) && abs(p[0] - 200) < 3 && abs(p[2] - 50) < 3);
            /* Files that end anywhere must not be read past their end. */
            for (size_t n = 0; n < b.len && n < 200; n++) {
                uint8_t *cut = malloc(n ? n : 1);
                memcpy(cut, b.data, n);
                ie_doc_free(ie_io_decode(cut, n, NULL, NULL, NULL, 0));
                free(cut);
            }
            ie_doc_free(e);
            ie_buf_free(&b);
            ie_doc_free(d);
        }
}

static void test_doc(void) {
    ie_doc *d = small();
    CHECK(ie_doc_dpi(d) == 0 && !ie_doc_modified(d));
    ie_doc_set_dpi(d, 299.9994);
    CHECK(ie_doc_dpi(d) == 300 && ie_doc_modified(d));
    ie_doc_mark_saved(d);
    CHECK(!ie_doc_modified(d));
    CHECK(ie_doc_scale_image(d, 20, 15, IE_FILTER_SMOOTH) && ie_doc_dpi(d) == 300);
    ie_doc_set_dpi(d, 118 * 2.54);
    CHECK(NEAR(ie_doc_dpi(d), 299.72));
    ie_doc_set_dpi(d, -5);
    CHECK(ie_doc_dpi(d) == 0);
    ie_doc_set_dpi(d, 1e9);
    CHECK(ie_doc_dpi(d) == 0);
    ie_doc_set_dpi(d, NAN);
    CHECK(ie_doc_dpi(d) == 0);
    ie_doc_free(d);
}

static void test_layout(void) {
    const ie_print_page a4 = { 210, 297, 5, 5, 205, 292 }, bare = { 210, 297, 0, 0, 210, 297 };
    ie_print_setup s = { IE_PRINT_ACTUAL, 100, 10 };
    /* A page-sized image lies on the page exactly, though the printer cannot reach its edges. */
    ie_print_place p = ie_print_layout(&a4, 2480, 3508, 300, &s);
    CHECK(fabs(p.x) < 0.05 && fabs(p.y) < 0.05 && fabs(p.w - 210) < 0.1 && fabs(p.h - 297) < 0.1 && p.cut);
    CHECK(p.sw == 2480 && p.sh == 3508);
    CHECK(!ie_print_layout(&bare, 2480, 3508, 300, &s).cut);
    /* Two inches of 300 DPI are two inches, in the middle. */
    p = ie_print_layout(&a4, 600, 600, 300, &s);
    CHECK(NEAR(p.w, 50.8) && NEAR(p.x, 105 - 25.4) && NEAR(p.y, 148.5 - 25.4) && !p.cut && p.sx == 0 && p.sw == 600);
    s.fit = IE_PRINT_SCALE;
    s.percent = 50;
    p = ie_print_layout(&a4, 600, 600, 300, &s);
    CHECK(NEAR(p.w, 25.4) && NEAR(p.dpi, 600));
    /* Too large: only what lands on the paper is used. */
    s.fit = IE_PRINT_ACTUAL;
    p = ie_print_layout(&a4, 6000, 6000, 300, &s);
    CHECK(p.cut && p.sx > 1700 && p.sw < 2490 && p.px <= 0 && p.px + p.pw >= 210 && p.px > -0.1 && p.px + p.pw < 210.1);
    CHECK(NEAR(p.x + p.sx * 25.4 / 300, p.px));
    /* Without a resolution. */
    CHECK(NEAR(ie_print_layout(&a4, 960, 960, 0, &s).w, 254));
    /* Between the margins, whichever side is the tight one. */
    s.fit = IE_PRINT_PAGE;
    s.margin = 10;
    p = ie_print_layout(&a4, 1000, 100, 300, &s);
    CHECK(NEAR(p.w, 190) && NEAR(p.h, 19) && NEAR(p.x, 10) && !p.cut);
    p = ie_print_layout(&a4, 100, 1000, 0, &s);
    CHECK(NEAR(p.h, 277) && NEAR(p.y, 10) && !p.cut);
    s.margin = 0; /* the printer's own edges remain */
    p = ie_print_layout(&a4, 1000, 100, 300, &s);
    CHECK(NEAR(p.w, 200) && NEAR(p.x, 5) && !p.cut);
    s.margin = 500;
    p = ie_print_layout(&a4, 10, 10, 300, &s);
    CHECK(p.w > 0 && p.w < 2 && p.sw == 10);
}

static void test_pdf(void) {
    const ie_print_page a4 = { 297, 210, 0, 0, 297, 210 };
    const ie_print_setup s = { IE_PRINT_ACTUAL, 100, 0 };
    const ie_print_place p = ie_print_layout(&a4, 300, 150, 150, &s);
    uint8_t *rgb = malloc(300 * 150 * 3);
    for (int i = 0; i < 300 * 150 * 3; i++) rgb[i] = (uint8_t)(i * 7);
    ie_buf b;
    memset(&b, 0, sizeof b);
    CHECK(ie_print_pdf(&a4, &p, rgb, 300, 150, true, "Bl\xC3\xBCte) \xF0\x9F\x8E\xA8", &b));
    ie_buf_append(&b, "", 1);
    CHECK(!memcmp(b.data, "%PDF-1.4", 8) && b.len > 1000);
    CHECK(strstr((char *)b.data, "/MediaBox [0 0 841.8898 595.2756 ]"));
    /* Two inches by one, in the middle, counted from below. */
    CHECK(strstr((char *)b.data, "q 144.0000 0 0 72.0000 348.9449 261.6378 cm /Im Do Q"));
    ie_buf_free(&b);
    free(rgb);
}

/* Like strstr, for data with zeros in it. */
static const char *find(const ie_buf *b, size_t from, const char *what) {
    const size_t n = strlen(what);
    for (size_t i = from; i + n <= b->len; i++)
        if (!memcmp(b->data + i, what, n)) return (const char *)b->data + i;
    return NULL;
}

/* What stands after a word in an object of a PDF file, or -1. */
static long pdf_value(const ie_buf *b, size_t at, const char *key) {
    const char *end = find(b, at, ">>\n"), *k = find(b, at, key);
    return k && k < end ? strtol(k + strlen(key), NULL, 10) : -1;
}

static void le(uint8_t *p, size_t v, int n) {
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

/* The same data and prediction are allowed in a TIFF, which the editor reads. */
static ie_doc *pdf_picture(const ie_buf *b, size_t at) {
    const long w = pdf_value(b, at, "/Width "), h = pdf_value(b, at, "/Height "), len = pdf_value(b, at, "/Length "),
               comps = pdf_value(b, at, "/Colors ");
    const uint8_t *data = (const uint8_t *)find(b, at, "stream\n") + 7;
    if (w < 1 || h < 1 || len < 1 || comps < 1 || (size_t)(data - b->data) + (size_t)len > b->len) return NULL;
    const size_t tags[][3] = { { 256, 1, (size_t)w },
                               { 257, 1, (size_t)h },
                               { 258, 1, 8 },
                               { 259, 1, 8 },
                               { 262, 1, comps == 3 ? 2 : 1 },
                               { 273, 1, 256 },
                               { 277, 1, (size_t)comps },
                               { 278, 1, (size_t)h },
                               { 279, 1, (size_t)len },
                               { 317, 1, 2 } };
    enum { N = sizeof tags / sizeof *tags };
    uint8_t *t = calloc(1, 256 + (size_t)len);
    memcpy(t, "II*\0\x08\0\0\0", 8);
    le(t + 8, N, 2);
    for (size_t i = 0; i < N; i++) {
        le(t + 10 + i * 12, tags[i][0], 2);
        le(t + 12 + i * 12, 4, 2);
        le(t + 14 + i * 12, tags[i][1], 4);
        le(t + 18 + i * 12, tags[i][2], 4);
    }
    if (comps == 3) {
        le(t + 34 + 4, 3, 4);
        le(t + 34 + 2, 3, 2);
        le(t + 34 + 8, 200, 4);
        for (int i = 0; i < 3; i++) le(t + 200 + i * 2, 8, 2);
    }
    memcpy(t + 256, data, (size_t)len);
    ie_doc *d = ie_io_decode(t, 256 + (size_t)len, NULL, NULL, NULL, 0);
    free(t);
    return d;
}

/* Finds each object through the table at the end, like a reader does. */
static int pdf_objects(const ie_buf *b, size_t at[16]) {
    const char *s = (const char *)b->data, *start = find(b, 0, "startxref\n");
    CHECK(start && !strcmp(s + b->len - 7, "\n%%EOF\n"));
    if (!start) return 0;
    const char *table = s + strtol(start + 10, NULL, 10);
    CHECK(!strncmp(table, "xref\n0 ", 7));
    const int n = atoi(table + 7);
    const char *line = strchr(table + 7, '\n') + 1;
    for (int i = 0; i < n && i < 16; i++, line += 20) {
        char want[16];
        at[i] = (size_t)strtol(line, NULL, 10);
        snprintf(want, sizeof want, "%d 0 obj\n", i);
        CHECK(line[19] == '\n' && line[17] == (i ? 'n' : 'f') && (!i || !strncmp(s + at[i], want, strlen(want))));
    }
    return n;
}

static ie_buf export_pdf(const uint8_t *px, int w, int h, double dpi) {
    ie_doc *d = ie_doc_new(w, h);
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    p.opacity = 1;
    p.visible = true;
    CHECK(d && ie_doc_load_layer(d, &p, 0, 0, w, h, px));
    ie_doc_set_dpi(d, dpi);
    ie_buf b;
    memset(&b, 0, sizeof b);
    bool whole = true;
    char err[200] = "";
    CHECK(ie_io_encode(d, IE_FILE_PDF, &b, &whole, err, sizeof err) && !whole); /* no way back, so not saved */
    CHECK(!ie_io_decode(b.data, b.len, NULL, NULL, err, sizeof err) && strstr(err, "PDF"));
    CHECK(!ie_io_import_layer(d, b.data, b.len, "In", err, sizeof err) && strstr(err, "PDF"));
    ie_buf_append(&b, "", 1); /* so that numbers end */
    b.len--;
    ie_doc_free(d);
    return b;
}

static void test_pdf_export(void) {
    enum { W = 60, H = 30 };
    uint8_t *px = malloc(W * H * 4), c[4];
    size_t at[16];
    CHECK(ie_io_kind_from_path("a.PDF") == IE_FILE_PDF);
    /* 0: opaque, 1: with transparency, 2: grey. */
    for (int k = 0; k < 3; k++) {
        for (int i = 0; i < W * H; i++) {
            const int x = i % W, y = i / W;
            px[i * 4] = (uint8_t)(x * 4);
            px[i * 4 + 1] = (uint8_t)(k == 2 ? x * 4 : y * 8);
            px[i * 4 + 2] = (uint8_t)(k == 2 ? x * 4 : (x * y) & 255);
            px[i * 4 + 3] = (uint8_t)(k != 1 ? 255 : y < 3 || x < 5 ? 0 : 55 + y * 5);
        }
        ie_buf b = export_pdf(px, W, H, 150);
        CHECK(!memcmp(b.data, "%PDF-1.4\n", 9) && find(&b, 0, "/MediaBox [0 0 28.8000 14.4000 ]"));
        CHECK(find(&b, 0, "q 28.8000 0 0 14.4000 0.0000 0.0000 cm /Im Do Q"));
        CHECK(pdf_objects(&b, at) == (k == 1 ? 8 : 7));
        CHECK(pdf_value(&b, at[5], "/Colors ") == (k == 2 ? 1 : 3) &&
              pdf_value(&b, at[5], "/SMask ") == (k == 1 ? 7 : -1));
        ie_doc *colour = pdf_picture(&b, at[5]), *mask = k == 1 ? pdf_picture(&b, at[7]) : NULL;
        CHECK(colour && ie_doc_width(colour) == W && ie_doc_height(colour) == H && (k != 1 || mask));
        for (int i = 0; colour && i < W * H; i++) {
            const int x = i % W, y = i / W, a = px[i * 4 + 3];
            if (mask) CHECK(ie_doc_pick(mask, x, y, c) && c[0] == a);
            CHECK(ie_doc_pick(colour, x, y, c));
            /* Clear pixels continue their surroundings, here from below and the right. */
            const uint8_t *want = px + ((k == 1 && y < 3 ? 3 : y) * W + (k == 1 && x < 5 ? 5 : x)) * 4;
            CHECK(!memcmp(c, want, 3));
        }
        ie_doc_free(colour);
        ie_doc_free(mask);
        ie_buf_free(&b);
    }
    /* Nothing visible, and an image that does not say its resolution. */
    memset(px, 0, W * H * 4);
    ie_buf b = export_pdf(px, W, H, 0);
    CHECK(pdf_objects(&b, at) == 8 && find(&b, 0, "/MediaBox [0 0 45.0000 22.5000 ]"));
    ie_buf_free(&b);
    free(px);
    /* Pages that would be too small or too large for readers. */
    px = calloc(IE_DOC_MAX_SIDE, 4);
    b = export_pdf(px, 1, 1, 300);
    CHECK(find(&b, 0, "/MediaBox [0 0 3.0000 3.0000 ]"));
    ie_buf_free(&b);
    b = export_pdf(px, IE_DOC_MAX_SIDE / 4, 4, 18); /* 16384 points */
    CHECK(!memcmp(b.data, "%PDF-1.6\n", 9) && find(&b, 0, "/MediaBox [0 0 14400.0000 14.0625 ] /UserUnit 1.1378 "));
    ie_buf_free(&b);
    free(px);
}

int main(void) {
    test_papers();
    test_files();
    test_doc();
    test_layout();
    test_pdf();
    test_pdf_export();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
