/* SPDX-License-Identifier: MIT */
/* Dodge, burn, smudge and heal. With a folder as argument it also writes
 * pictures from before and after, to look at. */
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

static const char *g_out;

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
static ie_doc *doc_from(int w, int h, const uint8_t *rgba) {
    ie_doc *d = ie_doc_new(w, h);
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    memcpy(p.name, "Photo", 6);
    p.opacity = 1;
    p.visible = true;
    CHECK(d && ie_doc_load_layer(d, &p, 0, 0, w, h, rgba));
    return d;
}
static ie_doc *grey(int w, int h, int v) {
    const uint8_t c[4] = { (uint8_t)v, (uint8_t)v, (uint8_t)v, 255 };
    ie_doc *d = ie_doc_new(w, h);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", c));
    return d;
}
static int at(ie_doc *d, int x, int y, int c) {
    uint8_t p[4] = { 0, 0, 0, 0 };
    CHECK(ie_doc_pick(d, x, y, p));
    return p[c];
}
static ie_brush brush(ie_brush_mode m, float size, float hard, float opacity) {
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.mode = m;
    b.size = size;
    b.hardness = hard;
    b.opacity = opacity;
    b.rgb[0] = 255;
    return b;
}
static void stroke(ie_doc *d, const ie_brush *b, double x0, double y0, double x1, double y1) {
    CHECK(ie_doc_stroke_begin(d, b, x0, y0, 1));
    for (int i = 1; i <= 8; i++) ie_doc_stroke_to(d, x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8, 1);
    CHECK(ie_doc_stroke_end(d));
}
static void show(ie_doc *d, const char *name) {
    char path[600], err[200];
    ie_buf o;
    memset(&o, 0, sizeof o);
    if (!g_out) return;
    snprintf(path, sizeof path, "%s/%s.png", g_out, name);
    FILE *f = fopen(path, "wb");
    if (f && ie_io_encode(d, IE_FILE_PNG, &o, NULL, err, sizeof err)) fwrite(o.data, 1, o.len, f);
    if (f) fclose(f);
    ie_buf_free(&o);
}
static uint32_t rnd(uint32_t *s) {
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return *s;
}

/* Something like skin or plaster: slow changes of light and fine grain. */
static uint8_t *plaster(int w, int h, int grain) {
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    uint32_t s = 7;
    for (int y = 0; p && y < h; y++)
        for (int x = 0; x < w; x++) {
            const double l = 150 + 50 * sin(x * 0.011) + 30 * cos(y * 0.017),
                         n = grain ? (double)(rnd(&s) % (uint32_t)(2 * grain + 1)) - grain : 0;
            uint8_t *q = p + ((size_t)y * (size_t)w + (size_t)x) * 4;
            q[0] = (uint8_t)(l + n);
            q[1] = (uint8_t)(l * 0.8 + n);
            q[2] = (uint8_t)(l * 0.65 + n);
            q[3] = 255;
        }
    return p;
}
static void spot(uint8_t *p, int w, int h, double cx, double cy, double r) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (hypot(x + 0.5 - cx, y + 0.5 - cy) < r) {
                uint8_t *q = p + ((size_t)y * (size_t)w + (size_t)x) * 4;
                q[0] = 60;
                q[1] = 10;
                q[2] = 20;
            }
}
/* Root mean square and mean difference inside a rectangle. */
static double off(const uint8_t *a, const uint8_t *b, int w, int x0, int y0, int x1, int y1, double *mean) {
    double sq = 0, sum = 0;
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            for (int c = 0; c < 3; c++, n++) {
                const double v = a[((size_t)y * (size_t)w + (size_t)x) * 4 + (size_t)c] -
                                 b[((size_t)y * (size_t)w + (size_t)x) * 4 + (size_t)c];
                sq += v * v;
                sum += v;
            }
    if (mean) *mean = sum / n;
    return sqrt(sq / n);
}

static void test_tones(void) {
    static const ie_tones RANGE[3] = { IE_TONES_SHADOWS, IE_TONES_MID, IE_TONES_HIGHLIGHTS };
    int change[2][3][3];
    for (int m = 0; m < 2; m++)
        for (int r = 0; r < 3; r++)
            for (int t = 0; t < 3; t++) {
                const int v = t == 0 ? 40 : t == 1 ? 128 : 225;
                ie_doc *d = grey(200, 100, v);
                ie_brush b = brush(m ? IE_BRUSH_BURN : IE_BRUSH_DODGE, 40, 1, 1);
                b.tones = RANGE[r];
                b.keep_colour = t & 1;
                stroke(d, &b, 50, 50, 150, 50);
                change[m][r][t] = abs(at(d, 100, 50, 0) - v);
                CHECK(m ? at(d, 100, 50, 0) <= v : at(d, 100, 50, 0) >= v);
                CHECK(at(d, 100, 80, 0) == v && at(d, 10, 50, 0) == v);
                CHECK(at(d, 100, 50, 0) == at(d, 100, 50, 1) && at(d, 100, 50, 3) == 255);
                CHECK(ie_doc_undo(d) && at(d, 100, 50, 0) == v && !ie_doc_can_undo(d));
                ie_doc_free(d);
            }
    /* Each range changes its own tones most, compared with the other ranges. */
    for (int m = 0; m < 2; m++) {
        CHECK(change[m][0][0] > change[m][2][0] + 3 && change[m][2][2] > change[m][0][2] + 3);
        CHECK(change[m][1][1] > change[m][0][1] && change[m][1][1] > change[m][2][1] && change[m][1][1] > 15);
    }

    /* A stroke that crosses itself counts once, a second stroke adds up. */
    ie_doc *d = grey(200, 100, 128);
    ie_brush b = brush(IE_BRUSH_DODGE, 30, 1, 0.5f);
    stroke(d, &b, 50, 50, 150, 50);
    const int once = at(d, 100, 50, 0);
    CHECK(ie_doc_undo(d) && ie_doc_stroke_begin(d, &b, 50, 50, 1));
    for (int i = 0; i < 6; i++) ie_doc_stroke_to(d, i & 1 ? 50 : 150, 50, 1);
    CHECK(ie_doc_stroke_end(d) && at(d, 100, 50, 0) == once);
    stroke(d, &b, 50, 50, 150, 50);
    CHECK(at(d, 100, 50, 0) > once);
    ie_doc_free(d);

    /* The hue stays with keep_colour; clear pixels stay clear. */
    const uint8_t red[4] = { 200, 40, 40, 255 };
    for (int m = 0; m < 2; m++) {
        d = ie_doc_new(100, 100);
        CHECK(d && ie_doc_load_solid_layer(d, "Red", red));
        b = brush(m ? IE_BRUSH_BURN : IE_BRUSH_DODGE, 40, 1, 1);
        b.keep_colour = true;
        stroke(d, &b, 40, 50, 60, 50);
        CHECK(at(d, 50, 50, 1) == at(d, 50, 50, 2) && 2 * at(d, 50, 50, 0) > 5 * at(d, 50, 50, 1) &&
              at(d, 50, 50, 0) != 200);
        CHECK(ie_doc_add_layer(d, "Clear"));
        const uint8_t *none = (const uint8_t *)ie_tile_store_get(ie_doc_layer_store(d, 1), ie_key(0, 0, 0));
        stroke(d, &b, 40, 50, 60, 50);
        CHECK(!none && !ie_tile_store_get(ie_doc_layer_store(d, 1), ie_key(0, 0, 0)));
        ie_doc_free(d);
    }

    /* On a mask: burning hides more, dodging shows more. Inside a selection only. */
    d = grey(200, 100, 100);
    CHECK(ie_doc_add_mask(d, 0, IE_MASK_SHOW_ALL));
    ie_brush paint = brush(IE_BRUSH_PAINT, 300, 1, 1);
    paint.rgb[0] = paint.rgb[1] = paint.rgb[2] = 128;
    stroke(d, &paint, 100, 50, 101, 50);
    const int half = at(d, 100, 50, 3);
    CHECK(ie_doc_select_rect(d, 0, 0, 100, 100, IE_SEL_REPLACE));
    b = brush(IE_BRUSH_BURN, 40, 1, 1);
    stroke(d, &b, 60, 50, 140, 50);
    CHECK(at(d, 80, 50, 3) < half - 10 && at(d, 120, 50, 3) == half && half > 120 && half < 135);
    b.mode = IE_BRUSH_DODGE;
    CHECK(ie_doc_undo(d));
    stroke(d, &b, 60, 50, 140, 50);
    CHECK(at(d, 80, 50, 3) > half + 10 && at(d, 120, 50, 3) == half);
    ie_doc_free(d);
}

static void test_smudge(void) {
    /* Black on the left, white on the right, and a brush going right. */
    uint8_t *p = malloc(600 * 300 * 4);
    for (int i = 0; p && i < 600 * 300; i++) {
        const uint8_t v = i % 600 < 200 ? 0 : 255;
        memset(p + i * 4, v, 3);
        p[i * 4 + 3] = 255;
    }
    ie_doc *d = doc_from(600, 300, p);
    ie_brush b = brush(IE_BRUSH_SMUDGE, 40, 1, 1);
    CHECK(ie_doc_stroke_begin(d, &b, 150, 100, 1) && ie_doc_stroke_end(d)); /* a click moves nothing */
    uint8_t *q = flat(d);
    CHECK(!memcmp(p, q, 600 * 300 * 4));
    free(q);
    stroke(d, &b, 150, 100, 450, 100);
    CHECK(at(d, 400, 100, 0) == 0 && at(d, 400, 130, 0) == 255 &&
          at(d, 520, 100, 0) == 255); /* full strength carries on for ever */
    CHECK(!strcmp(ie_doc_undo_label(d), "Smudge") && ie_doc_undo(d));
    int reach[2] = { 0, 0 };
    for (int s = 0; s < 2; s++) {
        b.opacity = s ? 0.8f : 0.4f;
        stroke(d, &b, 150, 100, 450, 100);
        for (int x = 200; x < 440 && at(d, x, 100, 0) < 200; x++) reach[s]++;
        if (s) show(d, "smudge");
        CHECK(ie_doc_undo(d));
    }
    CHECK(reach[0] >= 4 && reach[1] > reach[0] * 2 && reach[1] < 200);
    /* An even area stays exactly even, also at the edge of the canvas. */
    b.opacity = 0.7f;
    b.hardness = 0.3f;
    stroke(d, &b, 590, 20, 620, 280);
    stroke(d, &b, 300, -30, 500, 40);
    q = flat(d);
    CHECK(!memcmp(p, q, 600 * 300 * 4));
    free(q);
    /* Not outside the selection. */
    CHECK(ie_doc_select_rect(d, 0, 0, 220, 300, IE_SEL_REPLACE));
    b.opacity = 1;
    stroke(d, &b, 150, 100, 450, 100);
    CHECK(at(d, 210, 100, 0) == 0 && at(d, 221, 100, 0) == 255);
    CHECK(ie_doc_select_none(d));
    /* Cancelled half way. */
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_undo(d) && !ie_doc_has_selection(d));
    ie_doc_stroke_begin(d, &b, 150, 200, 1);
    ie_doc_stroke_to(d, 300, 200, 1);
    ie_doc_stroke_to(d, 350, 200, 1);
    CHECK(at(d, 280, 200, 0) == 0);
    ie_doc_stroke_cancel(d);
    CHECK(at(d, 280, 200, 0) == 255);
    ie_doc_free(d);

    /* Colour drags into clear parts and clear parts into colour, without dark rims. */
    d = ie_doc_new(300, 100);
    const uint8_t red[4] = { 255, 0, 0, 255 };
    uint8_t *r = malloc(100 * 100 * 4);
    for (int i = 0; r && i < 100 * 100; i++) memcpy(r + i * 4, red, 4);
    ie_layer_props lp;
    memset(&lp, 0, sizeof lp);
    lp.opacity = 1;
    lp.visible = true;
    CHECK(ie_doc_load_layer(d, &lp, 0, 0, 100, 100, r));
    b.opacity = 0.8f;
    stroke(d, &b, 70, 30, 150, 30);
    CHECK(at(d, 108, 30, 3) > 100 && at(d, 108, 30, 0) >= 254 && at(d, 108, 30, 1) == 0);
    b.opacity = 0.5f;
    stroke(d, &b, 150, 75, 70, 75);
    CHECK(at(d, 92, 75, 3) < 200 && at(d, 92, 75, 3) > 0 && at(d, 92, 75, 0) >= 254);
    ie_doc_free(d);
    free(r);

    /* Over the seam of a seamless texture. */
    d = doc_from(600, 300, p);
    CHECK(ie_doc_set_wrap(d, true));
    b.opacity = 1;
    b.hardness = 1;
    stroke(d, &b, 550, 150, 650, 150);
    CHECK(at(d, 30, 150, 0) == 255 && at(d, 30, 180, 0) == 0);
    /* On a mask. */
    CHECK(ie_doc_set_wrap(d, false) && ie_doc_add_mask(d, 0, IE_MASK_SHOW_ALL));
    ie_brush paint = brush(IE_BRUSH_PAINT, 60, 1, 1);
    paint.rgb[0] = 0;
    stroke(d, &paint, 400, 50, 401, 50);
    CHECK(at(d, 400, 50, 3) == 0 && at(d, 460, 50, 3) == 255);
    stroke(d, &b, 400, 50, 480, 50);
    CHECK(at(d, 460, 50, 3) == 0);
    ie_doc_free(d);
    free(p);
}

static void test_heal(void) {
    enum { W = 700, H = 500 };
    uint8_t *clean = plaster(W, H, 6), *dirty = malloc(W * H * 4), *q;
    memcpy(dirty, clean, W * H * 4);
    spot(dirty, W, H, 300, 250, 14);
    spot(dirty, W, H, 345, 250, 9); /* must not be copied in */
    ie_doc *d = doc_from(W, H, dirty);
    show(d, "heal-before");
    double mean;
    ie_brush b = brush(IE_BRUSH_HEAL, 40, 0.8f, 1);
    CHECK(ie_doc_stroke_begin(d, &b, 300, 250, 1));
    CHECK(at(d, 300, 250, 0) > 100); /* marked in the meantime */
    CHECK(ie_doc_stroke_end(d) && !strcmp(ie_doc_undo_label(d), "Heal"));
    q = flat(d);
    CHECK(off(q, clean, W, 285, 235, 315, 265, &mean) < 8 && fabs(mean) < 1.5); /* grain on grain gives 5 */
    CHECK(off(q, clean, W, 285, 235, 315, 265, NULL) > 3);                      /* it has grain, too */
    CHECK(off(q, dirty, W, 0, 0, W, 228, NULL) == 0 && off(q, dirty, W, 325, 0, W, H, NULL) == 0);
    free(q);
    CHECK(ie_doc_undo(d));
    q = flat(d);
    CHECK(!memcmp(q, dirty, W * H * 4));
    free(q);

    /* A long scratch goes in pieces, with no seams between them. */
    memcpy(dirty, clean, W * H * 4);
    for (int i = 0; i < 670; i++)
        for (int k = 0; k < 4; k++) memset(dirty + ((i * 480 / 674 + k) * W + i + 10) * 4, 20, 3);
    ie_doc_free(d);
    d = doc_from(W, H, dirty);
    show(d, "scratch-before");
    b.size = 16;
    stroke(d, &b, 10, 0, 684, 480);
    show(d, "scratch-after");
    q = flat(d);
    CHECK(off(q, clean, W, 0, 0, W, H, &mean) < 1.6 && fabs(mean) < 0.05);
    int bad = 0;
    for (int i = 0; i < W * H; i++) bad += abs(q[i * 4] - clean[i * 4]) > 30;
    CHECK(bad == 0);
    free(q);
    ie_doc_free(d);

    /* From a chosen place that is darker: texture from there, light from here. */
    memcpy(dirty, clean, W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 450; x < W; x++)
            for (int c = 0; c < 3; c++) {
                uint8_t *v = &dirty[(y * W + x) * 4 + c];
                *v = (uint8_t)(*v / 2 + (x / 4 + y / 4) % 2 * 24); /* a checked pattern */
            }
    d = doc_from(W, H, dirty);
    b.size = 60;
    b.hardness = 0.7f;
    b.clone = true;
    b.clone_dx = 300;
    b.clone_dy = 0;
    CHECK(ie_doc_stroke_begin(d, &b, 220, 250, 1));
    const int copied = at(d, 220, 250, 0);
    CHECK(copied < 130 && ie_doc_stroke_end(d));
    show(d, "heal-source");
    q = flat(d);
    CHECK(off(q, clean, W, 205, 235, 235, 265, &mean) > 8 && fabs(mean) < 12 && at(d, 220, 250, 0) > copied + 30);
    free(q);
    /* A source off the canvas changes nothing. */
    CHECK(ie_doc_undo(d));
    b.clone_dx = 5000;
    stroke(d, &b, 220, 250, 260, 250);
    q = flat(d);
    CHECK(!memcmp(q, dirty, W * H * 4));
    free(q);
    /* Not outside the selection, and not on masks. */
    b.clone = false;
    CHECK(ie_doc_select_rect(d, 0, 0, 220, H, IE_SEL_REPLACE));
    stroke(d, &b, 220, 250, 221, 250);
    q = flat(d);
    CHECK(off(q, dirty, W, 220, 0, W, H, NULL) == 0 && off(q, dirty, W, 200, 240, 220, 260, NULL) > 1);
    free(q);
    CHECK(ie_doc_add_mask(d, 0, IE_MASK_SHOW_ALL) && !ie_doc_stroke_begin(d, &b, 100, 100, 1));
    ie_doc_free(d);

    /* Nothing to copy from: the whole of a small picture but a rim is covered. */
    uint8_t *tiny = plaster(60, 60, 0);
    spot(tiny, 60, 60, 30, 30, 20);
    d = doc_from(60, 60, tiny);
    b.size = 50;
    b.hardness = 1;
    stroke(d, &b, 30, 30, 30.5, 30);
    CHECK(abs(at(d, 30, 30, 0) - 190) < 30);
    b.size = 200;
    stroke(d, &b, 30, 30, 31, 30); /* no rim either: left alone */
    CHECK(abs(at(d, 30, 30, 0) - 190) < 30);
    ie_doc_free(d);
    free(tiny);

    /* Across the seam of a seamless texture. */
    memcpy(dirty, clean, W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            for (int c = 0; c < 3; c++) dirty[(y * W + x) * 4 + c] = (uint8_t)(120 + (clean[(y * W + x) * 4 + c] & 15));
    uint8_t *even = malloc(W * H * 4);
    memcpy(even, dirty, W * H * 4);
    spot(dirty, W, H, 0, 100, 12);
    spot(dirty, W, H, W, 100, 12);
    d = doc_from(W, H, dirty);
    CHECK(ie_doc_set_wrap(d, true));
    b.size = 36;
    stroke(d, &b, W, 100, W + 1, 100);
    q = flat(d);
    CHECK(off(q, even, W, 0, 85, 15, 115, NULL) < 10 && off(q, even, W, W - 15, 85, W, 115, NULL) < 10);
    free(q);
    ie_doc_free(d);
    free(even);

    /* A brush far larger than one piece. */
    memcpy(dirty, clean, W * H * 4);
    d = doc_from(W, H, dirty);
    b.size = 420;
    stroke(d, &b, 230, 250, 231, 250);
    show(d, "heal-large");
    q = flat(d);
    CHECK(off(q, clean, W, 30, 50, 430, 450, &mean) < 30);
    CHECK(abs(q[(250 * W + 230) * 4] - q[(250 * W + 231) * 4]) + abs(q[(250 * W + 233) * 4] - q[(250 * W + 234) * 4]) +
              abs(q[(252 * W + 230) * 4] - q[(252 * W + 231) * 4]) >
          3); /* grain in the middle */
    free(q);
    ie_doc_free(d);
    free(clean);
    free(dirty);
}

static void test_infinite(void) {
    enum { W = 700, H = 500 };
    uint8_t *clean = plaster(W, H, 6), *dirty = malloc(W * H * 4);
    memcpy(dirty, clean, W * H * 4);
    spot(dirty, W, H, 300, 250, 12);
    ie_doc *b0 = doc_from(W, H, dirty), *d = ie_doc_to_infinite(b0);
    CHECK(d != NULL);
    const int32_t start = ie_doc_view(d)->node; /* its corner is the picture's */
    double k, x, y;
    ie_view_resize(d, W, H);
    ie_view_home(d);
    CHECK(ie_view_from(d, start, &k, &x, &y) && k == 1);
    const int X = (int)x, Y = (int)y;
    const int home = at(d, X + 100, Y + 100, 0);
    CHECK(home == dirty[(100 * W + 100) * 4]);
    ie_brush b = brush(IE_BRUSH_HEAL, 36, 1, 1);
    stroke(d, &b, X + 300, Y + 250, X + 301, Y + 250);
    CHECK(at(d, X + 300, Y + 250, 0) > 100 && at(d, X + 300, Y + 250, 3) == 255 &&
          abs(at(d, X + 300, Y + 250, 0) - clean[(250 * W + 300) * 4]) < 20);
    CHECK(ie_doc_undo(d) && at(d, X + 300, Y + 250, 0) == 60);
    b.clone = true;
    b.clone_dx = -90;
    b.clone_dy = 10;
    stroke(d, &b, X + 300, Y + 250, X + 301, Y + 250);
    CHECK(abs(at(d, X + 300, Y + 250, 0) - clean[(250 * W + 300) * 4]) < 20 && ie_doc_undo(d));
    b = brush(IE_BRUSH_SMUDGE, 20, 1, 1);
    stroke(d, &b, X + 300, Y + 250, X + 400, Y + 250);
    CHECK(at(d, X + 390, Y + 250, 0) == 60 && ie_doc_undo(d) &&
          at(d, X + 390, Y + 250, 0) == clean[(250 * W + 390) * 4]);
    b.mode = IE_BRUSH_DODGE;
    stroke(d, &b, X + 100, Y + 100, X + 200, Y + 100);
    CHECK(at(d, X + 150, Y + 100, 0) > clean[(100 * W + 150) * 4] + 5 && ie_doc_undo(d));

    /* The same with finer pixels under the view. */
    ie_view_zoom(d, 0.25, 0, 0);
    ie_brush s = brush(IE_BRUSH_SMUDGE, 10, 1, 1), h = brush(IE_BRUSH_HEAL, 10, 1, 1);
    CHECK(ie_view_from(d, start, &k, &x, &y) && k < 0.6); /* the spot, in pixels of the view */
    x += 300 * k;
    y += 250 * k;
    CHECK(at(d, (int)floor(x), (int)floor(y), 0) < 70);
    stroke(d, &s, x, y, x + 30, y);
    CHECK(at(d, (int)floor(x + 28), (int)floor(y), 0) < 70 && ie_doc_undo(d));
    stroke(d, &h, x, y, x + 0.5, y);
    CHECK(at(d, (int)floor(x), (int)floor(y), 0) > 100);
    ie_view_home(d);
    CHECK(at(d, X + 300, Y + 250, 0) > 100 && at(d, X + 304, Y + 254, 0) > 100);
    CHECK(ie_doc_undo(d) && at(d, X + 300, Y + 250, 0) == 60);

    /* And on a mask. */
    CHECK(ie_doc_add_mask(d, 0, IE_MASK_SHOW_ALL));
    ie_brush paint = brush(IE_BRUSH_PAINT, 40, 1, 1);
    paint.rgb[0] = 0;
    stroke(d, &paint, X + 500, Y + 300, X + 501, Y + 300);
    CHECK(at(d, X + 500, Y + 300, 3) == 0 && at(d, X + 540, Y + 300, 3) == 255);
    b = brush(IE_BRUSH_SMUDGE, 20, 1, 1);
    stroke(d, &b, X + 500, Y + 300, X + 550, Y + 300);
    CHECK(at(d, X + 540, Y + 300, 3) == 0 && ie_doc_undo(d) && at(d, X + 540, Y + 300, 3) == 255);
    ie_doc_free(d);
    ie_doc_free(b0);
    free(clean);
    free(dirty);
}

int main(int argc, char **argv) {
    if (argc > 1) g_out = argv[1];
    test_tones();
    test_smudge();
    test_heal();
    test_infinite();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
