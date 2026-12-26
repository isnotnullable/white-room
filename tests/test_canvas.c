/* SPDX-License-Identifier: MIT */
/* Wrap-around and infinite canvases. */
#include "ie/ie_canvas.h"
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

static const uint8_t WHITE[4] = { 255, 255, 255, 255 }, CLEAR[4] = { 0, 0, 0, 0 };
static const uint8_t RED[4] = { 255, 0, 0, 255 }, BLUE[4] = { 0, 0, 255, 255 };

static bool px_is(ie_doc *d, int x, int y, const uint8_t want[4], int tol) {
    uint8_t p[4];
    if (!ie_doc_pick(d, x, y, p)) return false;
    for (int c = 0; c < 4; c++)
        if (abs(p[c] - want[c]) > tol) return false;
    return true;
}
static ie_brush hard(float size, const uint8_t rgb[4]) {
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = size;
    b.hardness = 1;
    b.opacity = 1;
    memcpy(b.rgb, rgb, 3);
    return b;
}
static void dot(ie_doc *d, float size, const uint8_t rgb[4], double x, double y) {
    const ie_brush b = hard(size, rgb);
    CHECK(ie_doc_stroke_begin(d, &b, x, y, 1));
    ie_doc_stroke_end(d);
}
static ie_doc *doc_white(int w, int h) {
    ie_doc *d = ie_doc_new(w, h);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", WHITE));
    return d;
}

/* ---- wrap ---- */

static void test_wrap(void) {
    ie_doc *d = doc_white(300, 200);
    CHECK(ie_doc_mode(d) == IE_CANVAS_BOUNDED);
    CHECK(ie_doc_set_wrap(d, true) && ie_doc_mode(d) == IE_CANVAS_WRAP);
    CHECK(ie_doc_undo(d) && ie_doc_mode(d) == IE_CANVAS_BOUNDED);
    CHECK(ie_doc_redo(d) && ie_doc_mode(d) == IE_CANVAS_WRAP);
    /* A dab on the corner shows up at all four corners. */
    dot(d, 20, RED, 0, 0);
    CHECK(px_is(d, 3, 3, RED, 0) && px_is(d, 296, 3, RED, 0) && px_is(d, 3, 196, RED, 0) && px_is(d, 296, 196, RED, 0));
    CHECK(px_is(d, 150, 100, WHITE, 0) && px_is(d, -4, -4, RED, 0) && px_is(d, 303, 203, RED, 0));
    /* The same stroke anywhere else in the grid gives the same picture. */
    uint8_t *a = malloc(300 * 200 * 4), *b = malloc(300 * 200 * 4);
    const ie_brush br = hard(9, BLUE);
    for (int i = 0; i < 2; i++) {
        const double ox = i ? 300.0 * 7 : 0, oy = i ? -200.0 * 5 : 0;
        CHECK(ie_doc_stroke_begin(d, &br, 280 + ox, 20 + oy, 1));
        ie_doc_stroke_to(d, 350 + ox, 90 + oy, 1);
        ie_doc_stroke_to(d, 620 + ox, 390 + oy, 1);
        ie_doc_stroke_end(d);
        CHECK(ie_doc_flatten(d, i ? b : a));
        CHECK(ie_doc_undo(d));
    }
    CHECK(memcmp(a, b, 300 * 200 * 4) == 0);
    free(a);
    free(b);
    CHECK(px_is(d, 50, 90, WHITE, 0));
    /* A brush larger than the canvas covers all of it. */
    dot(d, 800, BLUE, 1000, 1000);
    CHECK(px_is(d, 0, 0, BLUE, 0) && px_is(d, 299, 199, BLUE, 0) && px_is(d, 150, 60, BLUE, 0));
    CHECK(ie_doc_undo(d));
    /* Fill crosses the seam: a wall leaves only one region, not two. */
    const ie_brush wall = hard(6, RED);
    CHECK(ie_doc_stroke_begin(d, &wall, 150, 0, 1));
    ie_doc_stroke_to(d, 150, 200, 1);
    ie_doc_stroke_end(d);
    CHECK(ie_doc_fill(d, 100, 100, BLUE, 10));
    CHECK(px_is(d, 100, 100, BLUE, 0) && px_is(d, 200, 100, BLUE, 0) && px_is(d, 150, 100, RED, 0));

    char err[200];
    ie_buf o;
    memset(&o, 0, sizeof o);
    bool simplified = true;
    CHECK(ie_io_encode(d, IE_FILE_ORA, &o, NULL, err, sizeof err));
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && ie_doc_mode(e) == IE_CANVAS_WRAP && !simplified && !ie_doc_modified(e));
    if (e) CHECK(!ie_doc_can_undo(e) && px_is(e, 200, 100, BLUE, 0));
    ie_doc_free(e);
    ie_buf_free(&o);
    ie_doc_free(d);
    d = doc_white(1, 1); /* the smallest texture */
    CHECK(ie_doc_set_wrap(d, true));
    dot(d, 50, RED, 4e8, NAN);
    CHECK(px_is(d, 0, 0, RED, 0));
    ie_doc_free(d);
}

/* ---- infinite ---- */

static ie_doc *inf(void) {
    ie_doc *d = ie_doc_new_infinite(CLEAR);
    CHECK(d && ie_doc_load_solid_layer(d, "Layer 1", CLEAR));
    ie_view_resize(d, 800, 600);
    ie_view_home(d);
    return d;
}
static void zoom_levels(ie_doc *d, int n) {
    for (int i = 0; i < abs(n); i++) ie_view_zoom(d, n > 0 ? 2.0 : 0.5, 400, 300);
}
/* The pixel in the middle of the view. */
static void middle(const ie_doc *d, int *x, int *y) {
    const ie_view *v = ie_doc_view(d);
    *x = (int)floor(v->x + 400 / v->zoom);
    *y = (int)floor(v->y + 300 / v->zoom);
}
static bool mid_is(ie_doc *d, const uint8_t want[4], int tol) {
    int x, y;
    middle(d, &x, &y);
    return px_is(d, x, y, want, tol);
}

static uint32_t g_rng = 7;
static int rnd(int n) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return (int)(g_rng >> 8) % n;
}

static void test_neighbours(void) {
    ie_doc *d = inf();
    const int32_t a = ie_doc_view(d)->node;
    CHECK(ie_node_step(d, a, 0, 0) == a);
    const int32_t b = ie_node_step(d, a, 1000, -777);
    CHECK(b >= 0 && b != a && ie_node_step(d, b, -1000, 777) == a);
    CHECK(ie_node_step(d, ie_node_step(d, a, 600, -700), 400, -77) == b);
    /* Children of neighbours are neighbours. */
    const int32_t r = ie_node_step(d, a, 1, 0);
    int q = 9;
    CHECK(ie_node_find_parent(d, r, &q) >= 0 && q < 4);
    ie_view_zoom(d, 2.0, 0, 0);
    const int32_t c = ie_doc_view(d)->node, c2 = ie_node_step(d, c, 2, 0);
    int q2;
    CHECK(ie_node_find_parent(d, c2, &q2) == ie_node_step(d, ie_node_find_parent(d, c, &q), 1, 0) && q == q2);
    ie_doc_free(d);
}

/* Paint, go 1500 doublings in, paint again, come back: everything is where it was. */
static void test_deep_zoom(void) {
    ie_doc *d = inf();
    int x, y;
    middle(d, &x, &y);
    dot(d, 100, RED, x + 0.5, y + 0.5);
    CHECK(mid_is(d, RED, 0) && px_is(d, x + 60, y, CLEAR, 0));
    zoom_levels(d, 1500);
    CHECK(ie_doc_view_level(d) == 1500 && ie_doc_view(d)->zoom == 1.0);
    CHECK(mid_is(d, RED, 0));
    middle(d, &x, &y);
    dot(d, 40, BLUE, x + 0.5, y + 0.5);
    CHECK(px_is(d, x, y, BLUE, 0) && px_is(d, x + 18, y, BLUE, 0) && px_is(d, x + 22, y, RED, 0));
    CHECK(px_is(d, x + 300, y - 280, RED, 0)); /* other tiles still show the coarse paint */
    /* A sub-pixel pan is as exact here as at the start. */
    const ie_view v0 = *ie_doc_view(d);
    for (int i = 0; i < 1000; i++) ie_view_pan(d, 0.25, -300.5);
    ie_view_pan(d, -250, 300500);
    CHECK(ie_doc_view(d)->node == v0.node && ie_doc_view(d)->x == v0.x && ie_doc_view(d)->y == v0.y);
    zoom_levels(d, -3);
    CHECK(mid_is(d, BLUE, 0)); /* 40 px wide there, 5 px here */
    middle(d, &x, &y);
    CHECK(px_is(d, x + 5, y, RED, 0));
    zoom_levels(d, -1497);
    CHECK(ie_doc_view_level(d) == 0 && mid_is(d, RED, 0));
    middle(d, &x, &y);
    CHECK(px_is(d, x + 48, y, RED, 0) && px_is(d, x + 52, y, CLEAR, 0));
    /* And out: the dot shrinks to a pixel, then to nothing. */
    zoom_levels(d, -5);
    CHECK(!mid_is(d, CLEAR, 10));
    zoom_levels(d, -500);
    CHECK(mid_is(d, CLEAR, 0));
    /* Paint over all of it from far above: the deep detail is covered too. */
    ie_view_home(d);
    zoom_levels(d, 1500);
    CHECK(mid_is(d, BLUE, 0));
    zoom_levels(d, -1504);
    middle(d, &x, &y);
    const uint8_t green[4] = { 0, 200, 0, 255 };
    dot(d, 60, green, x, y);
    ie_view_home(d);
    CHECK(mid_is(d, green, 0));
    zoom_levels(d, 1500);
    CHECK(mid_is(d, green, 0));
    CHECK(ie_doc_undo(d) && mid_is(d, BLUE, 0));
    CHECK(ie_doc_undo(d) && mid_is(d, RED, 0));
    CHECK(ie_doc_undo(d) && mid_is(d, CLEAR, 0) && !ie_doc_modified(d));
    CHECK(!ie_view_fit(d));
    CHECK(ie_doc_redo(d) && ie_doc_redo(d) && mid_is(d, BLUE, 0));
    ie_doc_free(d);
}

/* Coarser tiles must match a fresh average of the finer ones after any mix of
 * edits, and undo must return every tile. */
static void test_levels_agree(void) {
    ie_doc *d = inf();
    static uint8_t p[IE_TILE_PIXELS * 4], k[4][IE_TILE_PIXELS * 4];
    for (int i = 0; i < 40; i++) {
        const int l = rnd(7) - 3;
        ie_view_home(d);
        zoom_levels(d, l);
        ie_brush b = hard((float)(5 + rnd(150)), i & 1 ? RED : BLUE);
        b.erase = i % 5 == 4;
        int x, y;
        middle(d, &x, &y);
        CHECK(ie_doc_stroke_begin(d, &b, x + rnd(300) - 150, y + rnd(300) - 150, 1));
        ie_doc_stroke_to(d, x + rnd(500) - 250, y + rnd(500) - 250, 1);
        ie_doc_stroke_end(d);
    }
    ie_view_home(d);
    int worst = 0, painted = 0;
    for (int step = 0; step < 6; step++) {
        const int32_t par = ie_node_step(d, ie_doc_view(d)->node, 1, 1);
        if (!ie_node_render(d, par, p)) memset(p, 0, sizeof p);
        for (int q = 0; q < 4; q++) {
            int32_t c = ie_node_find_child(d, par, q);
            if (c < 0) { /* never needed: shows the parent enlarged */
                for (int y = 0; y < 256; y++)
                    for (int x = 0; x < 256; x++)
                        memcpy(k[q] + (y * 256 + x) * 4,
                               p + ((y / 2 + (q >> 1) * 128) * 256 + x / 2 + (q & 1) * 128) * 4, 4);
            } else if (!ie_node_render(d, c, k[q]))
                memset(k[q], 0, sizeof k[q]);
        }
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++) {
                const uint8_t *c = k[(x >> 7) + 2 * (y >> 7)] + (((y & 127) * 2) * 256 + (x & 127) * 2) * 4;
                const int a = (c[3] + c[7] + c[1027] + c[1031] + 2) / 4;
                const int e = abs(a - p[(y * 256 + x) * 4 + 3]);
                if (e > worst) worst = e;
                painted += a > 0;
            }
        zoom_levels(d, -1);
    }
    CHECK(painted > 1000);
    if (worst > 24) fprintf(stderr, "worst difference between levels: %d\n", worst);
    CHECK(worst <= 24); /* soft rims blended at two resolutions */
    while (ie_doc_undo(d)) {}
    CHECK(ie_tile_store_count(ie_doc_layer_store(d, 0)) == 0);
    CHECK(!ie_view_fit(d));
    ie_doc_free(d);
}

static void test_infinite_layers(void) {
    ie_doc *d = inf();
    int x, y;
    middle(d, &x, &y);
    dot(d, 200, RED, x, y);
    CHECK(ie_doc_add_layer(d, "Detail"));
    zoom_levels(d, 6);
    middle(d, &x, &y);
    const uint8_t grey[4] = { 128, 128, 128, 255 };
    dot(d, 100, grey, x, y);
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.blend = IE_BLEND_MULTIPLY;
    p.opacity = 0.5f;
    const uint32_t v = ie_node_version(d, ie_doc_view(d)->node);
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && ie_node_version(d, ie_doc_view(d)->node) != v);
    uint8_t want[4], got[4], out[4];
    CHECK(ie_doc_pick(d, x, y, want) && want[0] < 250 && want[1] == 0);
    CHECK(ie_doc_pick(d, x + 80, y, out) && out[0] == 255);
    CHECK(ie_doc_merge_down(d, 1) && ie_doc_layer_count(d) == 1);
    CHECK(ie_doc_pick(d, x, y, got) && !memcmp(got, want, 4) && px_is(d, x + 80, y, RED, 0));
    zoom_levels(d, -3);
    CHECK(mid_is(d, want, 1));
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 2 && mid_is(d, want, 1));
    /* A cancelled stroke leaves nothing. */
    const ie_brush b = hard(50, BLUE);
    middle(d, &x, &y);
    const size_t tiles = ie_tile_store_count(ie_doc_layer_store(d, 1));
    CHECK(ie_doc_stroke_begin(d, &b, x, y, 1));
    ie_view_pan(d, 100, 100); /* ignored meanwhile */
    ie_doc_stroke_to(d, 1e300, NAN, 1);
    ie_doc_stroke_cancel(d);
    CHECK(mid_is(d, want, 1) && ie_tile_store_count(ie_doc_layer_store(d, 1)) == tiles);
    /* Erasing coarse paint at a fine level makes a hole. */
    ie_doc_set_active(d, 0);
    ie_view_home(d);
    ie_view_pan(d, 0, 60);
    zoom_levels(d, 4);
    ie_brush er = hard(30, RED);
    er.erase = true;
    middle(d, &x, &y);
    CHECK(px_is(d, x, y, RED, 0) && ie_doc_stroke_begin(d, &er, x, y, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, x, y, CLEAR, 0) && px_is(d, x + 20, y, RED, 0) && px_is(d, x + 600, y, RED, 0));
    ie_doc_free(d);
}

static void test_infinite_fill(void) {
    ie_doc *d = inf();
    int x, y;
    middle(d, &x, &y);
    const ie_brush b = hard(8, RED);
    CHECK(ie_doc_stroke_begin(d, &b, x - 100, y - 100, 1));
    ie_doc_stroke_to(d, x + 100, y - 100, 1);
    ie_doc_stroke_to(d, x + 100, y - 100.5, 1);
    ie_doc_stroke_to(d, x + 100, y + 100, 1);
    ie_doc_stroke_to(d, x + 100.5, y + 100, 1);
    ie_doc_stroke_to(d, x - 100, y + 100, 1);
    ie_doc_stroke_to(d, x - 100, y + 100.5, 1);
    ie_doc_stroke_to(d, x - 100, y - 100, 1);
    ie_doc_stroke_end(d);
    CHECK(ie_doc_fill(d, x, y, BLUE, 10));
    CHECK(px_is(d, x + 50, y - 50, BLUE, 0) && px_is(d, x + 150, y, CLEAR, 0));
    CHECK(ie_doc_fill(d, x + 300, y, BLUE, 10)); /* open to the outside: stops at the view */
    CHECK(px_is(d, x + 399, y, BLUE, 0) && px_is(d, x + 401, y, CLEAR, 0));
    CHECK(ie_doc_undo(d) && px_is(d, x + 300, y, CLEAR, 0) && px_is(d, x, y, BLUE, 0));
    ie_doc_free(d);
}

static void test_fit_and_convert(void) {
    ie_doc *d = inf();
    ie_view_pan(d, 5e6, -3e6);
    zoom_levels(d, 40);
    int x, y;
    middle(d, &x, &y);
    dot(d, 200, RED, x, y);
    ie_view_home(d);
    CHECK(mid_is(d, CLEAR, 0));
    CHECK(ie_view_fit(d));
    CHECK(mid_is(d, RED, 0));
    CHECK(ie_doc_view_level(d) >= 40 && ie_doc_view_level(d) <= 43);
    const ie_view *v = ie_doc_view(d);
    const double shown = 560 / v->zoom / 2; /* 600 high less the margin */
    middle(d, &x, &y);
    CHECK(px_is(d, x, y + (int)(shown * 0.97), RED, 0) && px_is(d, x, y + (int)(shown * 1.04), CLEAR, 0));
    ie_view_actual_size(d);
    CHECK(ie_doc_view_level(d) == 0 && ie_doc_view(d)->zoom == 1.0);
    ie_doc_free(d);

    ie_doc *s = doc_white(700, 300);
    CHECK(ie_doc_add_layer(s, "Top"));
    dot(s, 50, BLUE, 350, 150);
    d = ie_doc_to_infinite(s);
    CHECK(d && ie_doc_layer_count(d) == 2 && ie_doc_active(d) == 1);
    ie_doc_free(s);
    ie_view_resize(d, 800, 600);
    ie_view_home(d);
    middle(d, &x, &y); /* the image's corner */
    CHECK(px_is(d, x, y, WHITE, 0) && px_is(d, x + 699, y + 299, WHITE, 0) && px_is(d, x + 700, y + 299, CLEAR, 0) &&
          px_is(d, x - 1, y, CLEAR, 0));
    CHECK(px_is(d, x + 350, y + 150, BLUE, 0) && ie_view_fit(d) && mid_is(d, BLUE, 0));
    ie_doc *flat = ie_doc_view_snapshot(d);
    CHECK(flat && ie_doc_mode(flat) == IE_CANVAS_BOUNDED &&
          ie_doc_width(flat) == (int)ceil(800 / ie_doc_view(d)->zoom));
    if (flat)
        CHECK(px_is(flat, ie_doc_width(flat) / 2, ie_doc_height(flat) / 2, BLUE, 0) && px_is(flat, 0, 0, CLEAR, 0));
    ie_doc_free(flat);
    ie_doc_free(d);
}

static void test_infinite_file(void) {
    char err[200] = "";
    ie_doc *d = ie_doc_new_infinite(WHITE);
    CHECK(d && ie_doc_load_solid_layer(d, "Layer 1", CLEAR));
    ie_view_resize(d, 800, 600);
    ie_view_home(d);
    CHECK(mid_is(d, WHITE, 0)); /* the paper */
    int x, y;
    middle(d, &x, &y);
    dot(d, 90, RED, x, y);
    CHECK(ie_doc_add_layer(d, "Deep \xC3\xA9"));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.opacity = 0.75f;
    p.blend = IE_BLEND_SCREEN;
    CHECK(ie_doc_set_props(d, 1, &p, NULL));
    zoom_levels(d, 200);
    middle(d, &x, &y);
    dot(d, 90, BLUE, x, y);
    ie_view_zoom(d, 0.8, 10, 20);
    uint8_t want[4], got[4];
    middle(d, &x, &y);
    CHECK(ie_doc_pick(d, x, y, want));
    ie_buf o;
    memset(&o, 0, sizeof o);
    bool whole = false, simplified = true;
    CHECK(!ie_io_encode(d, IE_FILE_PNG, &o, NULL, err, sizeof err) && err[0]);
    CHECK(ie_io_encode(d, IE_FILE_IEM, &o, &whole, err, sizeof err) && whole);
    CHECK(ie_io_kind_from_path("a/B.IEM") == IE_FILE_IEM);
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified);
    if (e) {
        CHECK(ie_doc_mode(e) == IE_CANVAS_INFINITE && ie_doc_layer_count(e) == 2 && !ie_doc_modified(e));
        CHECK(ie_doc_layer(e, 1)->opacity == 0.75f && ie_doc_layer(e, 1)->blend == IE_BLEND_SCREEN);
        CHECK(!strcmp(ie_doc_layer(e, 1)->name, "Deep \xC3\xA9") && !memcmp(ie_doc_paper(e), WHITE, 4));
        CHECK(ie_doc_view_level(e) == ie_doc_view_level(d) && ie_doc_view(e)->zoom == ie_doc_view(d)->zoom);
        ie_view_resize(e, 800, 600);
        middle(e, &x, &y);
        CHECK(ie_doc_pick(e, x, y, got) && !memcmp(got, want, 4));
        ie_view_home(e);
        CHECK(ie_doc_view_level(e) == 0 && mid_is(e, RED, 60));
        middle(e, &x, &y);
        dot(e, 20, BLUE, x + 200, y); /* and it can still be edited */
        CHECK(ie_doc_undo(e));
        ie_doc_free(e);
    }
    /* Damage: with a wrong checksum, and past it with a corrected one. */
    uint8_t *copy = malloc(o.len);
    uint32_t rng = 99;
    for (int i = 0; copy && i < 300; i++) {
        memcpy(copy, o.data, o.len);
        for (int k = 0; k < 3; k++) {
            rng = rng * 1664525u + 1013904223u;
            const size_t at = 16 + (rng >> 8) % (i % 3 ? 1200 : o.len - 16);
            copy[at] = (uint8_t)(i & 1 ? 255 : rng >> 3);
        }
        const size_t n = i % 7 ? o.len : 16 + (rng >> 8) % (o.len - 16);
        if (i % 10) {
            uint32_t c = 0xFFFFFFFFu;
            for (size_t j = 16; j < n; j++) {
                c ^= copy[j];
                for (int b = 0; b < 8; b++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
            }
            c = ~c;
            for (int j = 0; j < 4; j++) copy[12 + j] = (uint8_t)(c >> (8 * j));
        }
        e = ie_io_decode(copy, n, NULL, NULL, err, sizeof err);
        if (i % 10 == 0) CHECK(e == NULL);
        if (e) {
            ie_view_resize(e, 100, 100);
            (void)ie_view_fit(e);
            ie_view_home(e);
        }
        ie_doc_free(e);
    }
    free(copy);
    ie_buf_free(&o);
    /* Import lands in the middle of the view, at the current depth. */
    ie_doc *img = doc_white(301, 100);
    CHECK(ie_io_encode(img, IE_FILE_PNG, &o, NULL, err, sizeof err));
    CHECK(ie_io_import_layer(d, o.data, o.len, "pic", err, sizeof err) && ie_doc_layer_count(d) == 3);
    CHECK(mid_is(d, WHITE, 0));
    zoom_levels(d, -2);
    CHECK(mid_is(d, WHITE, 0) && ie_doc_undo(d) && ie_doc_layer_count(d) == 2);
    ie_buf_free(&o);
    CHECK(!ie_io_encode(img, IE_FILE_IEM, &o, NULL, err, sizeof err));
    ie_buf_free(&o);
    ie_doc_free(img);
    ie_doc_free(d);
}

int main(void) {
    test_wrap();
    test_neighbours();
    test_deep_zoom();
    test_levels_agree();
    test_infinite_layers();
    test_infinite_fill();
    test_fit_and_convert();
    test_infinite_file();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
