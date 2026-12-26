/* SPDX-License-Identifier: MIT */
/* Text with several styles, in boxes, on paths and turned. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"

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

static uint8_t *g_font;
static size_t g_len;

static uint8_t *read_font(size_t *n) {
    static const char *const FONTS[] = { "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                         "C:/Windows/Fonts/arial.ttf", "/System/Library/Fonts/Supplemental/Arial.ttf" };
    for (int i = 0; i < 3; i++) {
        FILE *f = fopen(FONTS[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        const long len = ftell(f);
        rewind(f);
        uint8_t *p = len > 0 ? malloc((size_t)len) : NULL;
        const bool ok = p && fread(p, 1, (size_t)len, f) == (size_t)len;
        fclose(f);
        if (ok) {
            *n = (size_t)len;
            return p;
        }
        free(p);
    }
    return NULL;
}

static void plain(ie_text *t, const char *s) {
    memset(t, 0, sizeof *t);
    snprintf(t->text, sizeof t->text, "%s", s);
    snprintf(t->font, sizeof t->font, "Test Sans");
    t->x = 100;
    t->y = 150;
    t->size = 50;
    t->line = 1;
}

/* What is drawn of a colour channel over a clear document. */
typedef struct ink {
    int x0, y0, x1, y1, red, blue, all;
} ink;

static ink look(ie_doc *d) {
    ink k = { 100000, 100000, -1, -1, 0, 0, 0 };
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    CHECK(p && ie_doc_flatten(d, p));
    for (int y = 0; p && y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *q = p + ((size_t)y * w + x) * 4;
            if (q[3] < 128) continue;
            k.all++;
            k.red += q[0] > 200 && q[2] < 50;
            k.blue += q[2] > 200 && q[0] < 50;
            if (x < k.x0) k.x0 = x;
            if (y < k.y0) k.y0 = y;
            if (x + 1 > k.x1) k.x1 = x + 1;
            if (y + 1 > k.y1) k.y1 = y + 1;
        }
    free(p);
    return k;
}

static ink draw(ie_doc *d, const ie_text *t) {
    const int i = ie_doc_layer_count(d) > 0 && ie_doc_text(d, ie_doc_active(d)) ? ie_doc_active(d) : -1;
    CHECK(ie_doc_preview_text(d, i, t, g_font, g_len, 0));
    ie_doc_commit_preview(d, NULL);
    return look(d);
}

static void test_runs(void) {
    ie_text *t = malloc(sizeof *t);
    plain(t, "one two");
    ie_text_style s;
    ie_text_style_at(t, 0, &s);
    s.size = 80;
    s.rgb[0] = 255;
    CHECK(ie_text_set_style(t, 4, 7, IE_TEXT_SET_SIZE | IE_TEXT_SET_COLOUR, &s));
    CHECK(t->nruns == 2 && t->runs[1].start == 4 && t->size == 50);
    /* Typing before, inside and after keeps each style with its letters. */
    ie_text_replace(t, "a one two");
    CHECK(t->nruns == 2 && t->runs[1].start == 6);
    ie_text_replace(t, "a one twos");
    ie_text_style_at(t, 9, &s);
    CHECK(s.size == 80 && t->nruns == 2);
    ie_text_replace(t, "a one ");
    CHECK(t->nruns == 0 && t->size == 50);
    ie_text_replace(t, "a one two");
    s.flags = IE_TEXT_BOLD;
    CHECK(ie_text_set_style(t, 0, 1, IE_TEXT_SET_BOLD, &s) && t->nruns == 2);
    const int f = ie_text_font(t, "Other");
    s.font = (uint8_t)f;
    CHECK(f == 1 && ie_text_font(t, "Test Sans") == 0 && ie_text_set_style(t, 2, 5, IE_TEXT_SET_FONT, &s));
    CHECK(t->nfonts == 1 && !strcmp(ie_text_font_name(t, 1), "Other"));
    /* One style over everything goes back into the plain fields. */
    CHECK(ie_text_set_style(t, 0, 100, IE_TEXT_SET_FONT, &s) &&
          !strcmp(ie_text_font_name(t, t->runs[0].style.font), "Other"));
    s.flags = 0;
    CHECK(ie_text_set_style(t, 0, 100, IE_TEXT_SET_BOLD, &s) && t->nruns == 0 && t->nfonts == 0 && t->flags == 0);
    CHECK(!strcmp(t->font, "Other"));
    free(t);
}

static void test_drawing(void) {
    ie_doc *d = ie_doc_new(800, 500);
    ie_text *t = malloc(sizeof *t);
    plain(t, "HHHH");
    const ink a = draw(d, t);
    CHECK(a.all > 0 && a.x0 >= 100 && a.y1 <= 152);

    ie_text_style s;
    ie_text_style_at(t, 0, &s);
    s.rgb[0] = 255;
    CHECK(ie_text_set_style(t, 0, 2, IE_TEXT_SET_COLOUR, &s));
    s.rgb[0] = 0;
    s.rgb[2] = 255;
    s.size = 100;
    CHECK(ie_text_set_style(t, 2, 4, IE_TEXT_SET_COLOUR | IE_TEXT_SET_SIZE, &s));
    ink b = draw(d, t);
    CHECK(b.red > 0 && b.blue > b.red && b.y0 < a.y0 && b.x1 > a.x1);

    plain(t, "HHHH");
    t->spacing = 500;
    b = draw(d, t);
    CHECK(b.x1 - b.x0 > a.x1 - a.x0 + 70 && abs(b.all - a.all) < a.all / 10);
    t->spacing = 0;
    t->baseline = 20;
    b = draw(d, t);
    CHECK(abs(b.y0 - (a.y0 - 20)) <= 1);
    t->baseline = 0;
    t->flags = IE_TEXT_BOLD;
    CHECK(draw(d, t).all > a.all * 11 / 10);
    t->flags = IE_TEXT_ITALIC;
    b = draw(d, t);
    CHECK(b.x1 >= a.x1 + 5 && abs(b.all - a.all) < a.all / 8);
    t->flags = IE_TEXT_UNDERLINE;
    CHECK(draw(d, t).y1 > a.y1 + 3);
    t->flags = IE_TEXT_STRIKE;
    CHECK(draw(d, t).all > a.all);

    /* A box wraps words and hides what does not fit. */
    plain(t, "HH HH HH HH HH HH");
    t->box_w = 200;
    b = draw(d, t);
    CHECK(b.x0 >= 100 && b.x1 <= 301 && b.y0 >= 150 && b.y1 > 250);
    t->box_h = 70;
    CHECK(draw(d, t).y1 <= 221);
    t->box_h = 0;
    t->align = IE_ALIGN_RIGHT;
    CHECK(abs(draw(d, t).x1 - 300) <= 6);
    t->align = IE_ALIGN_JUSTIFY;
    ink j = draw(d, t);
    CHECK(abs(j.x1 - 300) <= 6 && j.x0 <= 108);
    plain(t, "H\nH");
    const ink two = draw(d, t);
    t->paragraph = 40;
    CHECK(abs(draw(d, t).y1 - (two.y1 + 40)) <= 1);

    /* On a path: a line down the page turns the letters. */
    plain(t, "HHHH");
    t->path_n = 2;
    ie_anchor line[2] = { { 400, 50, 400, 50, 400, 50, 0 }, { 400, 450, 400, 450, 400, 450, 0 } };
    memcpy(t->path, line, sizeof line);
    b = draw(d, t);
    CHECK(b.y0 >= 49 && b.x0 >= 399 && b.x1 <= 440 && b.y1 - b.y0 > (b.x1 - b.x0) * 2);
    t->path_flip = true;
    b = draw(d, t);
    CHECK(b.x1 <= 401 && b.y1 <= 451 && b.y0 > 250);
    t->path_flip = false;
    t->path_offset = 390; /* only what is still on the path shows */
    CHECK(draw(d, t).all < a.all / 2);
    t->align = IE_ALIGN_CENTRE;
    t->path_offset = 0;
    b = draw(d, t);
    CHECK(abs((b.y0 + b.y1) / 2 - 250) <= 6);

    /* Turning keeps it text, also after another edit. */
    plain(t, "HHHH");
    const ink flat = draw(d, t);
    const double turn[6] = { 0, -1, 400, 1, 0, 50 };
    CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH) && ie_doc_text(d, ie_doc_active(d)));
    const ink turned = look(d);
    *t = *ie_doc_text(d, ie_doc_active(d));
    CHECK(t->m[1] == -1 && t->m[2] == 1 && t->x == 250 && t->y == 150);
    b = draw(d, t);
    CHECK(abs(b.x0 - turned.x0) <= 1 && abs(b.y1 - turned.y1) <= 1 && abs(b.all - flat.all) < flat.all / 10);

    /* Sizes that make no sense change nothing. */
    t->box_w = -1;
    CHECK(!ie_doc_preview_text(d, ie_doc_active(d), t, g_font, g_len, 0));
    free(t);
    ie_doc_free(d);
}

static void test_carets(void) {
    ie_text *t = malloc(sizeof *t);
    ie_text_caret c[64];
    const ie_font_data f = { g_font, g_len, 0 };
    plain(t, "ab\ncd");
    int n = ie_text_carets(t, &f, 1, c, 64);
    CHECK(n == 6 && c[0].at == 0 && c[5].at == 5 && c[0].line == 0 && c[3].line == 1);
    CHECK(c[0].top[0] == 100 && c[0].top[1] < 150 && c[0].bottom[1] > 150);
    CHECK(c[1].top[0] == c[0].far_top[0] && c[2].far_top[0] == c[2].top[0] && c[3].top[0] == 100);
    plain(t, "");
    CHECK(ie_text_carets(t, &f, 1, c, 64) == 1 && c[0].top[0] == 100);
    plain(t, "a\n");
    CHECK(ie_text_carets(t, &f, 1, c, 64) == 3 && c[2].line == 1 && c[2].top[0] == 100);
    /* A box wraps the carets with the words. */
    plain(t, "HH HH");
    t->box_w = 100;
    n = ie_text_carets(t, &f, 1, c, 64);
    CHECK(n == 6 && c[3].line == 1 && c[3].top[0] == 100 && c[2].line == 0);
    /* On a path down the page the caret lies across it. */
    plain(t, "HH");
    t->path_n = 2;
    const ie_anchor line[2] = { { 400, 50, 400, 50, 400, 50, 0 }, { 400, 450, 400, 450, 400, 450, 0 } };
    memcpy(t->path, line, sizeof line);
    CHECK(ie_text_carets(t, &f, 1, c, 64) == 3 && fabs(c[0].top[1] - c[0].bottom[1]) < 0.01 &&
          c[1].top[1] > c[0].top[1]);
    free(t);
}

static void all_of_it(ie_text *t) {
    plain(t, "Hello styled\nworld");
    ie_text_style s;
    ie_text_style_at(t, 0, &s);
    s.size = 70;
    s.spacing = 12.5f;
    s.flags = IE_TEXT_ITALIC;
    s.font = (uint8_t)ie_text_font(t, "A \"font\" <with> signs: 1;2");
    CHECK(ie_text_set_style(t, 6, 12, IE_TEXT_SET_SIZE | IE_TEXT_SET_SPACING | IE_TEXT_SET_ITALIC | IE_TEXT_SET_FONT,
                            &s));
    t->paragraph = 7.25f;
    t->box_w = 300;
    t->box_h = 400;
    t->align = IE_ALIGN_JUSTIFY;
    t->m[0] = 1;
    t->m[1] = 0.25f;
    t->m[3] = 1;
}

static bool same_text(const ie_text *a, const ie_text *b) {
    bool ok = a && b && !strcmp(a->text, b->text) && !strcmp(a->font, b->font) && a->nruns == b->nruns &&
              a->nfonts == b->nfonts && a->box_w == b->box_w && a->box_h == b->box_h && a->paragraph == b->paragraph &&
              a->align == b->align && !memcmp(a->m, b->m, sizeof a->m) && a->path_n == b->path_n &&
              a->path_flip == b->path_flip && a->path_offset == b->path_offset;
    for (int i = 0; ok && i < a->nfonts; i++) ok = !strcmp(a->fonts[i], b->fonts[i]);
    for (int i = 0; ok && i < a->nruns; i++)
        ok = a->runs[i].start == b->runs[i].start && a->runs[i].style.size == b->runs[i].style.size &&
             a->runs[i].style.spacing == b->runs[i].style.spacing && a->runs[i].style.flags == b->runs[i].style.flags &&
             a->runs[i].style.font == b->runs[i].style.font;
    for (int i = 0; ok && i < a->path_n; i++) ok = a->path[i].x == b->path[i].x && a->path[i].out_y == b->path[i].out_y;
    return ok;
}

static void saved(ie_doc *d, ie_file_kind kind, ie_format fmt) {
    ie_buf o;
    memset(&o, 0, sizeof o);
    char err[200] = "";
    CHECK(ie_io_encode(d, kind, &o, NULL, err, sizeof err));
    bool simplified = false;
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified && ie_doc_format(e) == fmt);
    if (e && !same_text(ie_doc_text(d, ie_doc_active(d)), ie_doc_text(e, ie_doc_active(d)))) {
        const ie_text *a = ie_doc_text(d, ie_doc_active(d)), *b = ie_doc_text(e, ie_doc_active(d));
        printf("kind %d fmt %d: %p %p\n", kind, fmt, (void *)a, (void *)b);
        if (b)
            printf("%d/%d %d/%d [%s][%s] m %f/%f box %f/%f path %d/%d\n", a->nruns, b->nruns, a->nfonts, b->nfonts,
                   a->font, b->font, a->m[1], b->m[1], a->box_w, b->box_w, a->path_n, b->path_n);
        CHECK(false);
    }
    ie_doc_free(e);
    ie_buf_free(&o);
}

static void test_files(void) {
    static const ie_format DEPTHS[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    static const uint8_t white[4] = { 255, 255, 255, 255 };
    ie_text *t = malloc(sizeof *t);
    for (int k = 0; k < 3; k++) {
        ie_doc *d = ie_doc_new(640, 480);
        CHECK(ie_doc_load_solid_layer(d, "Background", white));
        if (DEPTHS[k] != IE_FMT_RGBA8) CHECK(ie_doc_set_format(d, DEPTHS[k]));
        all_of_it(t);
        CHECK(ie_doc_preview_text(d, -1, t, g_font, g_len, 0));
        ie_doc_commit_preview(d, NULL);
        saved(d, IE_FILE_ORA, DEPTHS[k]);
        /* Effects go on top of the text, and editing keeps them. */
        ie_layer_props p = *ie_doc_layer(d, 1);
        p.style.item[0].on = true;
        CHECK(ie_doc_set_props(d, 1, &p, "Effects"));
        t->path_n = 2;
        t->path[0] = (ie_anchor){ 50, 300, 50, 300, 200, 100, 0 };
        t->path[1] = (ie_anchor){ 600, 300, 400, 100, 600, 300, 0 };
        t->path_offset = 12;
        memset(t->m, 0, sizeof t->m);
        CHECK(ie_doc_preview_text(d, 1, t, g_font, g_len, 0));
        ie_doc_commit_preview(d, NULL);
        CHECK(ie_doc_layer(d, 1)->style.item[0].on);
        /* So do editable filters, and the text under them can still change. */
        p = *ie_doc_layer(d, 1);
        p.filters.count = 1;
        p.filters.item[0].effect.type = IE_EFFECT_GAUSSIAN;
        p.filters.item[0].effect.v[0] = 6;
        CHECK(ie_doc_set_props(d, 1, &p, "Filter"));
        uint8_t *before = malloc((size_t)640 * 480 * 4), *after = malloc((size_t)640 * 480 * 4);
        CHECK(before && after && ie_doc_flatten(d, before));

        t->path_offset += 40;
        CHECK(ie_doc_preview_text(d, 1, t, g_font, g_len, 0));
        ie_doc_commit_preview(d, NULL);
        CHECK(ie_doc_layer(d, 1)->filters.count == 1 && ie_doc_flatten(d, after));
        CHECK(memcmp(before, after, (size_t)640 * 480 * 4) != 0);
        free(before);
        free(after);
        saved(d, IE_FILE_ORA, DEPTHS[k]);
        ie_doc_free(d);

        d = ie_doc_new_infinite(white);
        if (DEPTHS[k] != IE_FMT_RGBA8) CHECK(ie_doc_set_format(d, DEPTHS[k]));
        all_of_it(t);
        CHECK(ie_doc_preview_text(d, -1, t, g_font, g_len, 0));
        ie_doc_commit_preview(d, NULL);
        saved(d, IE_FILE_IEM, DEPTHS[k]);
        ie_doc_free(d);
    }
    free(t);
}

int main(void) {
    g_font = read_font(&g_len);
    test_runs();
    if (g_font) {
        test_drawing();
        test_carets();
        test_files();
    } else
        printf("no known font on this machine: drawing not tested\n");
    free(g_font);
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
