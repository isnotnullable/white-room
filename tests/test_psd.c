/* SPDX-License-Identifier: MIT */
/* What a PSD keeps beyond pixels: text, shapes, layer effects, adjustments and
 * smart objects, what is said about the rest, and that damaged files are safe. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"
#include "ie/ie_shape.h"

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

#define W 160
#define H 120

static uint8_t *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *p = malloc(1 << 22);
    *n = p ? fread(p, 1, 1 << 22, f) : 0;
    fclose(f);
    return p;
}

static ie_doc *page(ie_format fmt) {
    ie_doc *d = ie_doc_new(W, H);
    CHECK(d && ie_doc_load_format(d, fmt));
    const uint8_t white[4] = { 255, 255, 255, 255 };
    CHECK(ie_doc_load_solid_layer(d, "Paper", white));
    ie_doc_set_active(d, 0);
    ie_doc_set_srgb_blending(d, fmt != IE_FMT_RGBA32F);
    ie_doc_mark_saved(d);
    return d;
}

static ie_doc *reopen(ie_doc *d, ie_buf *b, char *note, size_t cap, bool *simplified) {
    char saved[700] = "";
    bool whole = false;
    b->len = 0;
    CHECK(ie_io_encode(d, IE_FILE_PSD, b, &whole, saved, sizeof saved));
    ie_doc *e = ie_io_decode(b->data, b->len, "x", simplified, note, cap);
    CHECK(e != NULL);
    return e;
}

/* As a program that skips our own blocks and drops them would leave it. */
static void without(ie_buf *b, const char *key) {
    for (size_t i = 0; i + 8 < b->len; i++)
        if (!memcmp(b->data + i, "8BIM", 4) && !memcmp(b->data + i + 4, key, 4)) memcpy(b->data + i + 4, "xxxx", 4);
}

static bool same_look(ie_doc *a, ie_doc *b) {
    const size_t n = (size_t)W * H * 4;
    uint8_t *p = malloc(n), *q = malloc(n);
    bool ok = p && q && ie_doc_flatten(a, p) && ie_doc_flatten(b, q);
    for (size_t i = 0; ok && i < n; i++) ok = abs(p[i] - q[i]) <= 3;
    free(p);
    free(q);
    return ok;
}

static void test_text(const uint8_t *font, size_t len, ie_format fmt) {
    ie_doc *d = page(fmt);
    ie_text t;
    memset(&t, 0, sizeof t);
    snprintf(t.text, sizeof t.text, "Gr\xC3\xBC\xC3\x9F (one) \\\ntwo \xF0\x9F\x8E\xA8");
    snprintf(t.font, sizeof t.font, "DejaVu Sans");
    t.x = 80.25;
    t.y = 40.5;
    t.size = 18;
    t.line = 1.3f;
    t.align = IE_ALIGN_CENTRE;
    t.rgb[2] = 200;
    t.spacing = 40;
    ie_text_style s;
    ie_text_style_at(&t, 0, &s);
    s.flags = IE_TEXT_BOLD | IE_TEXT_UNDERLINE;
    s.rgb[0] = 220;
    CHECK(ie_text_set_style(&t, 0, 6, IE_TEXT_SET_BOLD | IE_TEXT_SET_UNDERLINE | IE_TEXT_SET_COLOUR, &s));
    CHECK(ie_doc_preview_text(d, -1, &t, font, len, 0));
    ie_doc_commit_preview(d, "Text");
    ie_buf b;
    memset(&b, 0, sizeof b);
    char note[700] = "";
    bool simplified = true;
    ie_doc *e = reopen(d, &b, note, sizeof note, &simplified);
    if (e) {
        const ie_text *u = ie_doc_text(e, 1);
        CHECK(!simplified && !note[0] && u && same_look(d, e));
        CHECK(u && !strcmp(u->text, t.text) && !strcmp(u->font, t.font) && u->x == t.x && u->y == t.y &&
              u->size == t.size && u->line == t.line && u->align == t.align && u->nruns == t.nruns &&
              u->spacing == t.spacing);
        ie_doc_free(e);
    }
    /* Without our block it comes back from the type layer. */
    without(&b, "wrLy");
    e = ie_io_decode(b.data, b.len, "x", &simplified, note, sizeof note);
    if (e) {
        const ie_text *u = ie_doc_text(e, 1);
        CHECK(u && !strcmp(u->text, t.text) && !strcmp(u->font, "DejaVuSans") && fabs(u->x - t.x) < 0.01 &&
              fabs(u->y - t.y) < 0.01 && fabsf(u->size - t.size) < 0.01f && u->align == IE_ALIGN_CENTRE);
        CHECK(u && u->nruns == 2 && u->runs[1].start == t.runs[1].start && (u->flags & IE_TEXT_BOLD) &&
              u->rgb[0] == 220 && u->runs[1].style.rgb[2] == 200 && fabsf(u->line - t.line) < 0.01f);
        ie_doc_free(e);
    }
    CHECK(e != NULL);
    ie_buf_free(&b);
    ie_doc_free(d);
}

static void test_shape(void) {
    ie_doc *d = page(IE_FMT_RGBA8);
    ie_anchor a[16];
    ie_shape s;
    memset(&s, 0, sizeof s);
    s.style.fill = s.style.stroke = true;
    s.style.fill_rgba[1] = s.style.fill_rgba[3] = 255;
    s.style.stroke_rgba[3] = 255;
    s.style.width = 3;
    s.n = ie_path_ellipse(a, 16, 20, 20, 100, 90);
    s.anchors = a;
    CHECK(ie_doc_preview_shape(d, -1, &s));
    ie_doc_commit_preview(d, "Shape");
    ie_buf b;
    memset(&b, 0, sizeof b);
    char note[700] = "", remark[700] = "";
    bool simplified = true, whole = false;
    ie_doc *e = reopen(d, &b, note, sizeof note, &simplified);
    CHECK(e && !simplified && ie_doc_shape(e, 1) && ie_doc_shape(e, 1)->n == s.n && same_look(d, e));
    ie_doc_free(e);
    CHECK(ie_io_encode(d, IE_FILE_PSD, &b, &whole, remark, sizeof remark) && whole && strstr(remark, "shapes"));
    ie_buf_free(&b);
    ie_doc_free(d);
}

static void test_adjustments(void) {
    for (int type = IE_ADJUST_BRIGHTNESS; type < IE_ADJUST_COUNT; type++) {
        ie_doc *d = page(IE_FMT_RGBA8);
        static const uint8_t colour[4] = { 180, 90, 40, 255 };
        CHECK(ie_doc_load_solid_layer(d, "Colour", colour));
        ie_doc_set_active(d, 1);
        ie_adjust a = ie_adjust_default((ie_adjust_type)type);
        if (type == IE_ADJUST_WHITE) a.v[0] = 0.4f;
        if (type == IE_ADJUST_BALANCE) a.v[3] = 0.3f;
        if (type == IE_ADJUST_VIBRANCE) a.v[0] = 0.5f;
        if (type == IE_ADJUST_EXPOSURE) a.v[0] = 0.5f;
        if (type == IE_ADJUST_MIXER) a.v[1] = 0.4f;
        if (type == IE_ADJUST_SELECTIVE) a.v[3] = 0.3f;
        a = ie_adjust_clean(&a);
        CHECK(ie_doc_add_adjustment(d, "A", &a));
        ie_buf b;
        memset(&b, 0, sizeof b);
        char note[700] = "";
        bool simplified = true;
        ie_doc *e = reopen(d, &b, note, sizeof note, &simplified);
        CHECK(e && !simplified);
        if (e) { /* the oldest kinds round to the 256 steps of their PSD blocks */
            const ie_adjust *q = &ie_doc_layer(e, 2)->adjust;
            bool near = q->type == a.type && q->npts == a.npts;
            for (int k = 0; k < IE_ADJUST_VALUES; k++) near = near && fabsf(q->v[k] - a.v[k]) <= 0.005f;
            CHECK(near);
        }
        ie_doc_free(e);
        /* Without our block, what other programs see stands for it. */
        without(&b, "wrAd");
        e = ie_io_decode(b.data, b.len, "x", &simplified, note, sizeof note);
        CHECK(e != NULL);
        if (e && type > IE_ADJUST_POSTERIZE) {
            const bool white = type == IE_ADJUST_WHITE; /* curves: the closest there is */
            CHECK(ie_doc_layer_kind(e, 2) == IE_LAYER_ADJUST &&
                  ie_doc_layer(e, 2)->adjust.type == (white ? IE_ADJUST_CURVES : type) && simplified);
            if (!white) {
                const ie_adjust *q = &ie_doc_layer(e, 2)->adjust;
                bool near = q->npts == a.npts;
                /* tint hue has no meaning without an amount */
                for (int k = 0; k < IE_ADJUST_VALUES; k++)
                    near = near && (fabsf(q->v[k] - a.v[k]) <= 0.0051f || (type == IE_ADJUST_MONO && k == 6));
                CHECK(near);
            }
        }
        ie_doc_free(e);
        ie_buf_free(&b);
        ie_doc_free(d);
    }
}

static void test_other_writer(const char *path) {
    size_t n = 0;
    uint8_t *data = read_file(path, &n);
    CHECK(data && n > 1000);
    if (!data) return;
    char note[700] = "";
    bool simplified = false;
    ie_doc *d = ie_io_decode(data, n, "x", &simplified, note, sizeof note);
    CHECK(d && simplified);
    CHECK(strstr(note, "warped") && strstr(note, "gradient") && strstr(note, "smart object") &&
          strstr(note, "adjustments close"));
    if (d) {
        const ie_text *t = ie_doc_text(d, 2);
        CHECK(t && !strcmp(t->text, "Hello\nbig World") && t->size == 12 && t->x == 20 && t->y == 30 &&
              t->align == IE_ALIGN_CENTRE && t->nruns == 3 && t->runs[1].start == 6 &&
              t->runs[1].style.rgb[0] == 200 && (t->runs[1].style.flags & IE_TEXT_BOLD));
        CHECK(!ie_doc_text(d, 3)); /* warped */
        const ie_style *s = &ie_doc_layer(d, 4)->style;
        CHECK(s->item[IE_STYLE_DROP_SHADOW].on && s->item[IE_STYLE_DROP_SHADOW].distance == 3 &&
              s->item[IE_STYLE_DROP_SHADOW].angle == 90 && s->item[IE_STYLE_STROKE].on &&
              s->item[IE_STYLE_STROKE].where == IE_STROKE_INSIDE);
        for (int i = 5, type = IE_ADJUST_BALANCE; i <= 12; i++) {
            static const int WANT[8] = { IE_ADJUST_BALANCE, IE_ADJUST_VIBRANCE, IE_ADJUST_EXPOSURE, IE_ADJUST_MONO,
                                         IE_ADJUST_FILTER,  IE_ADJUST_MIXER,    IE_ADJUST_SELECTIVE,
                                         IE_ADJUST_GRADIENT };
            type = WANT[i - 5];
            CHECK(ie_doc_layer_kind(d, i) == IE_LAYER_ADJUST && ie_doc_layer(d, i)->adjust.type == type);
        }
        /* The smart object stays with the file while its layer is left alone. */
        ie_buf b;
        memset(&b, 0, sizeof b);
        char remark[700] = "";
        bool whole = false;
        CHECK(ie_io_encode(d, IE_FILE_ORA, &b, &whole, remark, sizeof remark));
        ie_doc *p = ie_io_decode(b.data, b.len, "x", &simplified, remark, sizeof remark);
        CHECK(p != NULL);
        if (p) {
            ie_doc *e = reopen(p, &b, note, sizeof note, &simplified);
            CHECK(e && strstr(note, "smart object"));
            ie_doc_free(e);
            ie_doc_set_active(p, 1);
            const uint8_t blue[4] = { 0, 0, 255, 255 };
            CHECK(ie_doc_fill(p, 7, 8, blue, 0));
            b.len = 0;
            CHECK(ie_io_encode(p, IE_FILE_PSD, &b, &whole, remark, sizeof remark) && !whole &&
                  strstr(remark, "painted smart object"));
            ie_doc_free(p);
        }
        ie_buf_free(&b);
        ie_doc_free(d);
    }
    /* Cut short or with bytes changed, it opens or says why, and no more. */
    uint8_t *copy = malloc(n);
    unsigned seed = 1;
    for (int i = 0; copy && i < 4000; i++) {
        memcpy(copy, data, n);
        size_t len = n;
        if (i % 4 == 0)
            len = (size_t)i * n / 4000;
        else
            for (int k = 0; k < 1 + i % 7; k++) {
                seed = seed * 1103515245u + 12345u;
                copy[26 + seed % (n - 26)] = (uint8_t)(seed >> 16);
            }
        ie_doc_free(ie_io_decode(copy, len, "x", &simplified, note, sizeof note));
    }
    g_checks++;
    free(copy);
    free(data);
}

int main(int argc, char **argv) {
    static const char *const FONTS[] = { "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                         "C:/Windows/Fonts/arial.ttf", "/System/Library/Fonts/Supplemental/Arial.ttf" };
    uint8_t *font = NULL;
    size_t len = 0;
    for (size_t i = 0; !font && i < sizeof FONTS / sizeof *FONTS; i++) font = read_file(FONTS[i], &len);
    if (font) {
        test_text(font, len, IE_FMT_RGBA8);
        test_text(font, len, IE_FMT_RGBA16);
        test_text(font, len, IE_FMT_RGBA32F);
    } else
        fprintf(stderr, "No font found; text is not tested.\n");
    free(font);
    test_shape();
    test_adjustments();
    test_other_writer(argc > 1 ? argv[1] : "tests/fixtures/from-ag-psd.psd");
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
