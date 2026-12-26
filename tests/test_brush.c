/* SPDX-License-Identifier: MIT */
/* Brush tips, grain textures, dab dynamics and stroke smoothing. */
#include "ie/ie_brush.h"
#include "ie/ie_canvas.h"
#include "ie/ie_doc.h"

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

static const uint8_t WHITE[4] = { 255, 255, 255, 255 }, clear[4] = { 0, 0, 0, 0 };

static ie_doc *white(int w, int h, ie_format fmt) {
    ie_doc *d = ie_doc_new(w, h);
    CHECK(d && ie_doc_load_format(d, fmt) && ie_doc_load_solid_layer(d, "Background", WHITE));
    return d;
}

static ie_brush black(float size) {
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = size;
    b.hardness = 1;
    b.opacity = 1;
    return b;
}

/* How dark: 0 = untouched white. */
static int ink(ie_doc *d, int x, int y) {
    uint8_t p[4] = { 255, 255, 255, 255 };
    CHECK(ie_doc_pick(d, x, y, p));
    return 255 - p[0];
}

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}

/* The extent of what was painted. */
static void bounds(ie_doc *d, int *x0, int *y0, int *x1, int *y1) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    uint8_t *p = flat(d);
    *x0 = w;
    *y0 = h;
    *x1 = *y1 = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (p[((size_t)y * w + x) * 4] < 200) {
                if (x < *x0) *x0 = x;
                if (y < *y0) *y0 = y;
                if (x + 1 > *x1) *x1 = x + 1;
                if (y + 1 > *y1) *y1 = y + 1;
            }
    free(p);
}

static void click(ie_doc *d, const ie_brush *b, double x, double y) {
    CHECK(ie_doc_stroke_begin(d, b, x, y, 1));
    CHECK(ie_doc_stroke_end(d));
}

static void line(ie_doc *d, const ie_brush *b, double x0, double y0, double x1, double y1) {
    CHECK(ie_doc_stroke_begin(d, b, x0, y0, 1));
    for (int i = 1; i <= 20; i++) ie_doc_stroke_to(d, x0 + (x1 - x0) * i / 20, y0 + (y1 - y0) * i / 20, 1);
    CHECK(ie_doc_stroke_end(d));
}

static void test_builtins(void) {
    for (int i = 0; i < ie_tip_builtin_count() + ie_texture_builtin_count(); i++) {
        const bool tip = i < ie_tip_builtin_count();
        ie_tip *t = tip ? ie_tip_builtin(i) : ie_texture_builtin(i - ie_tip_builtin_count());
        CHECK(t && ie_tip_width(t) == 256 && ie_tip_height(t) == 256);
        long long sum = 0;
        for (int k = 0; t && k < 256 * 256; k++) sum += ie_tip_amounts(t)[k];
        CHECK(sum > 256 * 256 * 10LL); /* there is something in it */
        if (t && tip && !strcmp(ie_tip_builtin_name(i), "Star")) {
            const uint8_t *p = ie_tip_amounts(t);
            CHECK(p[128 * 256 + 128] == 255 && p[20 * 256 + 128] == 255 && !p[0] && !p[240 * 256 + 128]);
        }
        ie_tip_unref(t);
    }
    CHECK(!ie_tip_builtin(-1) && !ie_tip_builtin(ie_tip_builtin_count()));
    CHECK(!ie_tip_new(0, 4, WHITE));
}

static void test_from_picture(void) {
    const uint8_t opaque[8] = { 0, 0, 0, 255, 255, 255, 255, 255 };
    const uint8_t cut[8] = { 0, 0, 0, 100, 255, 255, 255, 0 };
    ie_tip *a = ie_tip_from_rgba(2, 1, opaque, 0), *b = ie_tip_from_rgba(2, 1, opaque, 1),
           *c = ie_tip_from_rgba(2, 1, cut, 0);
    CHECK(a && ie_tip_amounts(a)[0] == 255 && ie_tip_amounts(a)[1] == 0);
    CHECK(b && ie_tip_amounts(b)[0] == 0 && ie_tip_amounts(b)[1] == 255);
    CHECK(c && ie_tip_amounts(c)[0] == 100 && ie_tip_amounts(c)[1] == 0);
    ie_tip_unref(a);
    ie_tip_unref(b);
    ie_tip_unref(c);
    uint8_t *big = calloc(3000, 1500);
    ie_tip *t = ie_tip_new(3000, 1500, big);
    CHECK(t && ie_tip_width(t) == IE_TIP_MAX && ie_tip_height(t) == IE_TIP_MAX / 2);
    ie_tip_unref(t);
    free(big);
}

static void test_shapes(ie_format fmt) {
    int x0, y0, x1, y1;
    ie_brush b = black(64);
    ie_tip *square = ie_tip_builtin(0);

    b.tip = square;
    ie_doc *d = white(200, 200, fmt);
    click(d, &b, 100, 100);
    CHECK(ink(d, 100, 100) == 255 && ink(d, 70, 70) == 255 && ink(d, 129, 129) == 255); /* corners too */
    CHECK(ink(d, 64, 100) == 0);
    CHECK(ie_doc_undo(d));
    CHECK(ink(d, 100, 100) == 0);

    b.angle = 45; /* a diamond */
    click(d, &b, 100, 100);
    CHECK(ink(d, 70, 70) == 0 && ink(d, 100, 58) == 255 && ink(d, 141, 100) == 255);
    ie_doc_free(d);

    b = black(80);
    b.roundness = 0.25f;
    d = white(200, 200, fmt);
    click(d, &b, 100, 100);
    bounds(d, &x0, &y0, &x1, &y1);
    CHECK(abs((x1 - x0) - 80) <= 2 && abs((y1 - y0) - 20) <= 2);
    CHECK(ie_doc_undo(d));
    b.angle = 90;
    click(d, &b, 100, 100);
    bounds(d, &x0, &y0, &x1, &y1);
    CHECK(abs((x1 - x0) - 20) <= 2 && abs((y1 - y0) - 80) <= 2);
    CHECK(ie_doc_undo(d));
    /* Following the stroke: going down turns the flat oval upright. */
    b.angle = 0;
    b.follow = true;
    line(d, &b, 100, 60, 100, 140);
    bounds(d, &x0, &y0, &x1, &y1);
    CHECK(abs((x1 - x0) - 20) <= 2);
    CHECK(ie_doc_undo(d));
    click(d, &b, 100, 100); /* no direction, still a dab */
    CHECK(ink(d, 100, 100) == 255);
    ie_doc_free(d);

    /* A large tipped dab is made in several threads and many tiles. */
    b = black(1500);
    b.tip = square;
    d = white(1600, 1600, fmt);
    click(d, &b, 800, 800);
    CHECK(ink(d, 60, 60) == 255 && ink(d, 1540, 1540) == 255 && ink(d, 800, 800) == 255 && ink(d, 20, 800) == 0);
    ie_doc_free(d);

    /* The stroke keeps the tip it began with. */
    uint8_t all[16];
    memset(all, 255, sizeof all);
    ie_tip *own = ie_tip_new(4, 4, all);
    b = black(20);
    b.tip = own;
    d = white(100, 100, fmt);
    CHECK(ie_doc_stroke_begin(d, &b, 20, 50, 1));
    ie_tip_unref(own);
    ie_doc_stroke_to(d, 80, 50, 1);
    CHECK(ie_doc_stroke_end(d));
    CHECK(ink(d, 50, 50) == 255);
    ie_doc_free(d);
    ie_tip_unref(square);
}

static void test_texture(ie_format fmt) {
    uint8_t half[2] = { 255, 0 }; /* columns: paint, none */
    ie_tip *stripes = ie_tip_new(2, 1, half);
    ie_brush b = black(60);
    b.texture = stripes;
    b.texture_depth = 1;
    ie_doc *d = white(200, 200, fmt);
    click(d, &b, 100, 100);
    CHECK(ink(d, 100, 100) == 255 && ink(d, 101, 100) == 0 && ink(d, 102, 100) == 255);
    /* The grain stays on the canvas: a second dab a pixel on changes nothing
     * in the gaps. */
    CHECK(ie_doc_undo(d));
    line(d, &b, 60, 100, 140, 100);
    CHECK(ink(d, 100, 100) == 255 && ink(d, 101, 100) == 0);
    CHECK(ie_doc_undo(d));
    b.texture_depth = 0.5f;
    click(d, &b, 100, 100);
    CHECK(ink(d, 101, 100) > 30 && ink(d, 101, 100) < ink(d, 100, 100));
    ie_doc_free(d);
    ie_tip_unref(stripes);
}

static void test_dynamics(ie_format fmt) {
    int x0, y0, x1, y1;
    ie_brush b = black(10);
    b.spacing = 3; /* dabs 30 apart */
    ie_doc *d = white(300, 100, fmt);
    line(d, &b, 20, 50, 260, 50);
    CHECK(ink(d, 20, 50) > 200 && ink(d, 35, 50) == 0 && ink(d, 50, 50) > 200);
    CHECK(ie_doc_undo(d));

    b.spacing = 0;
    b.scatter = 2;
    line(d, &b, 20, 50, 260, 50);
    bounds(d, &x0, &y0, &x1, &y1);
    CHECK(y1 - y0 > 24);
    uint8_t *first = flat(d);
    CHECK(ie_doc_undo(d));
    line(d, &b, 20, 50, 260, 50); /* the same stroke again comes out the same */
    uint8_t *second = flat(d);
    CHECK(!memcmp(first, second, 300 * 100 * 4));
    free(first);
    free(second);
    CHECK(ie_doc_undo(d));

    b = black(20);
    b.spacing = 1.5f;
    b.size_jitter = 0.9f;
    b.opacity_jitter = 0.9f;
    line(d, &b, 20, 50, 260, 50);
    int low = 255, high = 0;
    for (int x = 20; x <= 260; x += 30) {
        const int v = ink(d, x, 50);
        if (v < low) low = v;
        if (v > high) high = v;
    }
    CHECK(high - low > 40);
    ie_doc_free(d);
}

static void test_smoothing(ie_format fmt) {
    ie_brush b = black(4);
    b.smoothing = 30;
    ie_doc *d = white(200, 100, fmt);
    CHECK(ie_doc_stroke_begin(d, &b, 20, 50, 1));
    /* A tremble smaller than the string does not move the paint. */
    for (int i = 0; i < 50; i++) ie_doc_stroke_to(d, 20 + (i & 1 ? 8 : -8), 50 + (i % 3 - 1) * 8, 1);
    CHECK(ink(d, 28, 42) == 0 && ink(d, 12, 58) == 0);
    ie_doc_stroke_to(d, 100, 50, 1);
    ie_doc_stroke_to(d, 160, 50, 1);
    CHECK(ink(d, 90, 50) > 200 && ink(d, 155, 50) == 0); /* trails behind */
    CHECK(ie_doc_stroke_end(d));
    CHECK(ink(d, 155, 50) > 200 && ink(d, 159, 50) > 200); /* and catches up */
    ie_doc_free(d);
}

static void test_other_canvases(void) {
    ie_tip *star = ie_tip_builtin(ie_tip_builtin_count() - 1), *grain = ie_texture_builtin(0);
    ie_brush b = black(80);
    b.tip = star;
    b.texture = grain;
    b.texture_depth = 0.4f;
    b.scatter = 0.3f;
    ie_doc *d = white(300, 200, IE_FMT_RGBA8);
    CHECK(ie_doc_set_wrap(d, true));
    line(d, &b, 280, 100, 330, 100);
    CHECK(ink(d, 10, 100) > 0); /* came round */
    ie_doc_free(d);

    d = ie_doc_new_infinite(WHITE);
    CHECK(d && ie_doc_load_solid_layer(d, "Layer 1", clear));
    ie_view_resize(d, 800, 600);
    ie_view_home(d);
    b.smoothing = 10;
    CHECK(ie_doc_stroke_begin(d, &b, 100, 100, 1));
    ie_doc_stroke_to(d, 300, 150, 1);
    CHECK(ie_doc_stroke_end(d));
    b.smoothing = 0;
    CHECK(ie_doc_undo(d));
    ie_doc_free(d);

    /* Smudge and heal stay round whatever the brush says. */
    d = white(200, 200, IE_FMT_RGBA8);
    b.mode = IE_BRUSH_SMUDGE;
    line(d, &b, 50, 100, 150, 100);
    b.mode = IE_BRUSH_HEAL;
    line(d, &b, 50, 100, 150, 100);
    ie_doc_free(d);
    ie_tip_unref(star);
    ie_tip_unref(grain);
}

int main(void) {
    test_builtins();
    test_from_picture();
    static const ie_format FMT[] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    for (int i = 0; i < 3; i++) {
        test_shapes(FMT[i]);
        test_texture(FMT[i]);
        test_dynamics(FMT[i]);
        test_smoothing(FMT[i]);
    }
    test_other_canvases();
    fprintf(stderr, "%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
