/* SPDX-License-Identifier: MIT */
/* Filters: the arithmetic against slow, obvious versions, and what they do to
 * layers, masks, selections, the history and the three kinds of canvas. */
#include "../src/core/effects.h"
#include "ie/ie_canvas.h"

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

static uint32_t rnd(uint32_t *s) {
    *s = *s * 1664525u + 1013904223u;
    return *s >> 8;
}

static ie_effect with(ie_effect_type t, float a, float b, float c) {
    ie_effect e = ie_effect_default(t);
    e.v[0] = a;
    e.v[1] = b;
    e.v[2] = c;
    return e;
}
static const char *name(int t) { return ie_effect_about((ie_effect_type)t)->name; }

/* A picture with smooth parts, hard edges and noise; partly see-through if asked. */
static uint8_t *scene(int w, int h, bool holes) {
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    uint32_t s = 7;
    for (int y = 0; p && y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *o = p + (y * w + x) * 4;
            const bool in = (x - w / 3) * (x - w / 3) + (y - h / 2) * (y - h / 2) < h * h / 9;
            o[0] = (uint8_t)(in ? 230 : x * 200 / w);
            o[1] = (uint8_t)(in ? 60 : y * 200 / h);
            o[2] = (uint8_t)((x / 16 + y / 16) % 2 ? 40 : 180);
            for (int c = 0; c < 3; c++) o[c] = (uint8_t)(o[c] + rnd(&s) % 16);
            o[3] = holes && x > w / 2 && y < h / 2 ? (uint8_t)(x % 64 < 32 ? 0 : 128) : 255;
        }
    return p;
}

static ie_doc *doc_of(int w, int h, const uint8_t *px) {
    ie_doc *d = ie_doc_new(w, h);
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    p.opacity = 1;
    p.visible = true;
    CHECK(d && ie_doc_load_layer(d, &p, 0, 0, w, h, px));
    return d;
}
static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
static int worst(const uint8_t *a, const uint8_t *b, size_t n) {
    int w = 0;
    for (size_t i = 0; i < n; i++)
        if (abs(a[i] - b[i]) > w) w = abs(a[i] - b[i]);
    return w;
}

/* ---- the arithmetic ---- */

static fx_source source_of(int w, int h, const uint8_t *px, ie_format fmt, bool wrap) {
    fx_source s;
    memset(&s, 0, sizeof s);
    s.x1 = w;
    s.y1 = h;
    s.wrap = wrap;
    s.fmt = fmt;
    s.nx = (w + 255) / 256;
    s.ny = (h + 255) / 256;
    s.tiles = calloc((size_t)(s.nx * s.ny), sizeof *s.tiles);
    for (int i = 0; i < s.nx * s.ny; i++) {
        s.tiles[i] = ie_tile_new(fmt);
        uint8_t *t = (uint8_t *)(uintptr_t)ie_tile_data(s.tiles[i]);
        const int ox = i % s.nx * 256, oy = i / s.nx * 256;
        for (int y = 0; y < 256 && oy + y < h; y++)
            ie_rgba_convert(fmt, t + (size_t)y * 256 * ie_format_bpp(fmt), IE_FMT_RGBA8, px + ((oy + y) * w + ox) * 4,
                            (size_t)(w - ox < 256 ? w - ox : 256));
    }
    return s;
}
static void source_free(fx_source *s) {
    for (int i = 0; i < s->nx * s->ny; i++) ie_tile_unref(s->tiles[i]);
    free(s->tiles);
}

static double apart(const float *a, const float *b, size_t n) {
    double w = 0;
    for (size_t i = 0; i < n; i++) {
        const double d = fabs((double)a[i] - (double)b[i]);
        if (!(d <= w)) w = d;
    }
    return w;
}

static void test_against_slow(void) {
    enum { W = 300, H = 270, N = 40 };
    uint8_t *px = scene(W, H, true);
    fx_source s = source_of(W, H, px, IE_FMT_RGBA8, false);
    float *all = malloc(W * H * 4 * sizeof *all), got[N * N * 4], want[N * N * 4];
    for (int y = 0; y < H; y++) fx_row(&s, false, 0, y, W, all + y * W * 4);
    const double area[4] = { 0, 0, W, H };
    const int X[3] = { 0, 130, W - N }, Y[3] = { 0, 110, H - N };
    static const float SIGMA[4] = { 0.4f, 2.5f, 11, 40 };
    for (int k = 0; k < 7; k++)
        for (int at = 0; at < 3; at++) {
            /* 0..3 Gaussian, 4 box, 5 lens, 6 motion */
            ie_effect e = k < 4    ? with(IE_EFFECT_GAUSSIAN, SIGMA[k], 0, 0)
                          : k == 4 ? with(IE_EFFECT_BOX, 7, 0, 0)
                          : k == 5 ? with(IE_EFFECT_LENS, 9, 0, 0)
                                   : with(IE_EFFECT_MOTION, 41, 90, 0);
            fx_plan p;
            fx_plan_make(&p, &s, &e, area);
            CHECK(fx_render(&p, X[at], Y[at], N, N, got));
            const int r = k < 4 ? (int)ceilf(SIGMA[k] * 4) : k == 4 ? 7 : k == 5 ? 10 : 20;
            for (int y = 0; y < N; y++)
                for (int x = 0; x < N; x++) {
                    double sum[4] = { 0, 0, 0, 0 }, n = 0;
                    for (int j = -r; j <= r; j++)
                        for (int i = -r; i <= r; i++) {
                            double m = 1;
                            if (k < 4) m = exp(-(i * i + j * j) / (2.0 * SIGMA[k] * SIGMA[k]));
                            if (k == 5) {
                                m = 0;
                                for (int q = 0; q < 64; q++)
                                    m += hypot(i + (q % 8 + 0.5) / 8 - 0.5, j + (q / 8 + 0.5) / 8 - 0.5) < 9;
                            }
                            if (k == 6 && i) continue;
                            if (m <= 0) continue;
                            int sx = X[at] + x + i, sy = Y[at] + y + j;
                            sx = sx < 0 ? 0 : sx >= W ? W - 1 : sx;
                            sy = sy < 0 ? 0 : sy >= H ? H - 1 : sy;
                            for (int c = 0; c < 4; c++) sum[c] += m * (double)all[(sy * W + sx) * 4 + c];
                            n += m;
                        }
                    for (int c = 0; c < 4; c++) want[(y * N + x) * 4 + c] = (float)(sum[c] / n);
                }
            const double off = apart(got, want, N * N * 4);
            const double most = k == 5 ? 0.004 : 0.002; /* the disc's rim is rounded a little differently */
            if (off > most) fprintf(stderr, "  %s, case %d, place %d: off by %.5f\n", name(e.type), k, at, off);
            CHECK(off <= most);
        }
    free(all);
    source_free(&s);
    free(px);
}

/* A rectangle gives the same pixels whether made at once or in parts, and with
 * 16 bits per channel the same as with 8. */
static void test_parts(void) {
    enum { W = 700, H = 600, N = 240 };
    uint8_t *px = scene(W, H, true);
    float *one = malloc(N * N * 4 * sizeof *one), *parts = malloc(N * N * 4 * sizeof *parts),
          *few = malloc(N * N * 4 * sizeof *few);
    for (int wrap = 0; wrap < 2; wrap++) {
        fx_source s = source_of(W, H, px, IE_FMT_RGBA8, wrap == 1), s16 = source_of(W, H, px, IE_FMT_RGBA16, wrap == 1);
        const double area[4] = { 0, 0, W, H };
        for (int t = 0; t < IE_EFFECT_COUNT; t++)
            for (int strong = 0; strong < 2; strong++) {
                ie_effect e = ie_effect_default((ie_effect_type)t);
                if (strong) e.v[0] = ie_effect_about((ie_effect_type)t)->param[0].max / 3;
                fx_plan p, p16;
                fx_plan_make(&p, &s, &e, area);
                fx_plan_make(&p16, &s16, &e, area);
                CHECK(fx_render(&p, 220, 150, N, N, one) && fx_render(&p16, 220, 150, N, N, parts));
                CHECK(apart(one, parts, N * N * 4) < 1e-4);
                const int cut = 101;
                for (int q = 0; q < 4; q++) {
                    const int x = q & 1 ? cut : 0, y = q & 2 ? cut : 0, w = q & 1 ? N - cut : cut,
                              h = q & 2 ? N - cut : cut;
                    CHECK(fx_render(&p, 220 + x, 150 + y, w, h, few));
                    for (int r = 0; r < h; r++)
                        memcpy(parts + ((y + r) * N + x) * 4, few + r * w * 4, (size_t)w * 4 * sizeof *few);
                }
                const double off = apart(one, parts, N * N * 4);
                /* Polar pictures have steps that depend on the rectangle. */
                const double most = t == IE_EFFECT_SPIN || t == IE_EFFECT_ZOOM ? 0.03 : 1e-4;
                if (off > most)
                    fprintf(stderr, "  %s (%d, wrap %d): parts are off by %.5f\n", name(t), strong, wrap, off);
                CHECK(off <= most);
            }
        source_free(&s);
        source_free(&s16);
    }
    free(one);
    free(parts);
    free(few);
    free(px);
}

/* On a seamless texture, filtering the shifted picture is the same as shifting
 * the filtered one. */
static void test_seamless(void) {
    enum { W = 320, H = 280, DX = 100, DY = 77 };
    uint8_t *px = scene(W, H, false), *moved = malloc(W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) memcpy(moved + ((y + DY) % H * W + (x + DX) % W) * 4, px + (y * W + x) * 4, 4);
    static const int KIND[] = { IE_EFFECT_GAUSSIAN,  IE_EFFECT_BOX,          IE_EFFECT_MOTION,
                                IE_EFFECT_LENS,      IE_EFFECT_SURFACE,      IE_EFFECT_SHARPEN,
                                IE_EFFECT_HIGH_PASS, IE_EFFECT_REDUCE_NOISE, IE_EFFECT_MEDIAN };
    for (size_t k = 0; k < sizeof KIND / sizeof *KIND; k++)
        for (int wide = 0; wide < 2; wide++) {
            ie_effect e = ie_effect_default((ie_effect_type)KIND[k]);
            if (wide) {
                if (KIND[k] != IE_EFFECT_GAUSSIAN && KIND[k] != IE_EFFECT_LENS) continue;
                e.v[0] = 60;
            }
            ie_doc *a = doc_of(W, H, px), *b = doc_of(W, H, moved);
            CHECK(ie_doc_set_wrap(a, true) && ie_doc_set_wrap(b, true));
            CHECK(ie_doc_effect(a, &e) && ie_doc_effect(b, &e));
            uint8_t *p = flat(a), *q = flat(b);
            int off = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    const int o = worst(p + (y * W + x) * 4, q + ((y + DY) % H * W + (x + DX) % W) * 4, 4);
                    if (o > off) off = o;
                }
            if (off > 1) fprintf(stderr, "  %s: shifted differs by %d\n", name(KIND[k]), off);
            CHECK(off <= 1);
            free(p);
            free(q);
            ie_doc_free(a);
            ie_doc_free(b);
        }
    /* These fit themselves to the texture, so opposite edges still meet. */
    static const int FIT[] = { IE_EFFECT_WAVES, IE_EFFECT_TWIRL, IE_EFFECT_BULGE, IE_EFFECT_RIPPLE };
    for (int i = 0; i < W * H; i++) {
        const int x = i % W, y = i / W;
        moved[i * 4] = moved[i * 4 + 1] = moved[i * 4 + 2] = (uint8_t)(128 + 60 * sin(x * 6.2831853 / W * 2) +
                                                                       50 * cos(y * 6.2831853 / H * 3));
        moved[i * 4 + 3] = 255;
    }
    for (size_t k = 0; k < sizeof FIT / sizeof *FIT; k++) {
        ie_doc *a = doc_of(W, H, moved);
        ie_effect e = ie_effect_default((ie_effect_type)FIT[k]);
        if (FIT[k] != IE_EFFECT_WAVES) {
            e.v[FIT[k] == IE_EFFECT_RIPPLE ? 3 : 2] = 3;
            e.v[FIT[k] == IE_EFFECT_RIPPLE ? 4 : 3] = 95;
        }
        CHECK(ie_doc_set_wrap(a, true) && ie_doc_effect(a, &e));
        uint8_t *p = flat(a);
        int seam = 0, inner = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const int o = abs(p[(y * W + x) * 4] - p[(y * W + (x + 1) % W) * 4]);
                if (x == W - 1) {
                    if (o > seam) seam = o;
                } else if (o > inner)
                    inner = o;
            }
        for (int x = 0; x < W; x++) {
            const int o = abs(p[x * 4] - p[((H - 1) * W + x) * 4]);
            if (o > seam) seam = o;
        }
        CHECK(seam <= inner + 4);
        free(p);
        ie_doc_free(a);
    }
    free(px);
    free(moved);
}

/* Nothing to blur, smooth or bend in one colour, right up to the edges. */
static void test_flat_stays(void) {
    enum { W = 300, H = 270 };
    uint8_t *px = malloc(W * H * 4);
    static const uint8_t C[4] = { 200, 90, 33, 255 };
    for (int i = 0; i < W * H; i++) memcpy(px + i * 4, C, 4);
    for (int t = 0; t < IE_EFFECT_COUNT; t++)
        for (int m = 0; m < 3; m++) {
            if (t == IE_EFFECT_ADD_NOISE || t == IE_EFFECT_HIGH_PASS) continue;
            const ie_effect_info *in = ie_effect_about((ie_effect_type)t);
            ie_effect e = ie_effect_default((ie_effect_type)t);
            if (m)
                for (int i = 0; i < IE_EFFECT_PARAMS; i++)
                    if (in->param[i].kind != IE_PARAM_CENTRE) e.v[i] = m == 1 ? in->param[i].min : in->param[i].max;
            if (t == IE_EFFECT_LENS) e.v[1] = 0; /* highlights are meant to get brighter */
            ie_doc *d = doc_of(W, H, px);
            CHECK(ie_doc_effect(d, &e));
            uint8_t *p = flat(d);
            const int off = worst(p, px, W * H * 4);
            if (off > 1) fprintf(stderr, "  %s, settings %d: off by %d\n", name(t), m, off);
            CHECK(off <= 1);
            free(p);
            ie_doc_free(d);
        }
    free(px);
}

static void test_noise_filters(void) {
    enum { W = 256, H = 256 };
    uint8_t *px = malloc(W * H * 4);
    for (int i = 0; i < W * H; i++) {
        memset(px + i * 4, i % W < W / 2 ? 80 : 180, 3);
        px[i * 4 + 3] = 255;
    }
    ie_doc *d = doc_of(W, H, px);
    ie_effect e = with(IE_EFFECT_ADD_NOISE, 8, 0, 0);
    CHECK(ie_doc_effect(d, &e));
    uint8_t *p = flat(d);
    double mean = 0, var = 0, var2 = 0;
    for (int i = 0; i < W * H; i++)
        if (i % W < 100) {
            const double v = p[i * 4] - 80.0;
            mean += v;
            var += v * v;
        }
    mean /= 100 * H;
    var = sqrt(var / (100 * H));
    CHECK(fabs(mean) < 0.3 && fabs(var - 0.04 * 255) < 0.5);
    CHECK(memcmp(p, px, 4) && p[0] != p[1]);
    /* Reducing it leaves less than a third, and the edge stays where it was. */
    e = with(IE_EFFECT_REDUCE_NOISE, 60, 60, 0);
    CHECK(ie_doc_effect(d, &e));
    free(p);
    p = flat(d);
    for (int i = 0; i < W * H; i++)
        if (i % W < 100) {
            const double v = p[i * 4] - 80.0;
            var2 += v * v;
        }
    CHECK(sqrt(var2 / (100 * H)) < var / 3);
    int soft = 0;
    for (int y = 0; y < H; y++)
        soft += abs(p[(y * W + 127) * 4 + 1] - 80) > 25 || abs(p[(y * W + 128) * 4 + 1] - 180) > 25;
    CHECK(soft < H / 20);
    free(p);
    ie_doc_free(d);
    /* A speck goes, exact values stay. */
    memset(px + (100 * W + 50) * 4, 255, 4);
    d = doc_of(W, H, px);
    e = with(IE_EFFECT_MEDIAN, 2, 0, 0);
    CHECK(ie_doc_effect(d, &e));
    p = flat(d);
    memset(px + (100 * W + 50) * 4, 80, 3);
    CHECK(memcmp(p, px, W * H * 4) == 0);
    free(p);
    ie_doc_free(d);
    free(px);
}

static void test_values(void) {
    ie_effect e = ie_effect_default(IE_EFFECT_TWIRL);
    e.v[0] = NAN;
    e.v[1] = 1e9f;
    e.v[5] = 3;
    e = ie_effect_clean(&e);
    CHECK(e.v[0] == 120 && e.v[1] == 200 && e.v[5] == 0);
    e.type = 99;
    CHECK(ie_effect_clean(&e).type == 0 && !ie_effect_about((ie_effect_type)99) &&
          !ie_effect_about((ie_effect_type)-1));
    for (int t = 0; t < IE_EFFECT_COUNT; t++) {
        const ie_effect d = ie_effect_default((ie_effect_type)t), c = ie_effect_clean(&d);
        CHECK(!memcmp(&d, &c, sizeof d) && ie_effect_about((ie_effect_type)t)->name &&
              ie_effect_about((ie_effect_type)t)->about);
    }
}

/* ---- on documents ---- */

static void test_selection_and_history(void) {
    enum { W = 600, H = 400 };
    uint8_t *px = scene(W, H, true);
    ie_doc *d = doc_of(W, H, px);
    uint8_t *before = flat(d);
    const ie_effect blur = with(IE_EFFECT_GAUSSIAN, 6, 0, 0);
    CHECK(ie_doc_select_rect(d, 100, 50, 300, 350, IE_SEL_REPLACE));
    CHECK(ie_doc_effect(d, &blur) && !strcmp(ie_doc_undo_label(d), "Gaussian blur"));
    uint8_t *after = flat(d);
    int out = 0, in = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const bool diff = memcmp(before + (y * W + x) * 4, after + (y * W + x) * 4, 4) != 0;
            if (x >= 100 && x < 300 && y >= 50 && y < 350)
                in += diff;
            else
                out += diff;
        }
    CHECK(out == 0 && in > 200 * 300 / 2);
    CHECK(ie_doc_undo(d));
    uint8_t *back = flat(d);
    CHECK(memcmp(back, before, W * H * 4) == 0);
    free(back);
    CHECK(ie_doc_redo(d));
    back = flat(d);
    CHECK(memcmp(back, after, W * H * 4) == 0);
    free(back);
    while (ie_doc_undo(d)) {}
    CHECK(!ie_doc_modified(d));
    free(before);
    free(after);
    /* A filter that changes nothing leaves no step behind. */
    ie_doc_free(d);
    free(px);
    px = scene(W, H, false);
    d = doc_of(W, H, px);
    const ie_effect none = with(IE_EFFECT_REDUCE_NOISE, 0, 0, 0);
    CHECK(ie_doc_effect(d, &none) && !ie_doc_can_undo(d));
    ie_doc_free(d);
    free(px);
}

static void test_targets(void) {
    enum { W = 300, H = 300 };
    uint8_t *px = scene(W, H, false), p[4];
    ie_doc *d = doc_of(W, H, px);
    const ie_effect blur = with(IE_EFFECT_GAUSSIAN, 5, 0, 0);
    CHECK(ie_doc_select_rect(d, 0, 0, 150, H, IE_SEL_REPLACE));
    CHECK(ie_doc_add_mask(d, 0, IE_MASK_FROM_SELECTION) && ie_doc_target(d) == IE_TARGET_MASK);
    CHECK(ie_doc_select_none(d));
    CHECK(ie_doc_pick(d, 149, 100, p) && p[3] == 255);
    const ie_tile *own = ie_tile_store_get(ie_doc_layer_store(d, 0), ie_key(0, 0, 0));
    CHECK(ie_doc_effect(d, &blur));
    CHECK(ie_tile_store_get(ie_doc_layer_store(d, 0), ie_key(0, 0, 0)) == own);
    CHECK(ie_doc_pick(d, 149, 100, p) && p[3] > 100 && p[3] < 160);
    CHECK(ie_doc_pick(d, 158, 100, p) && p[3] > 0 && p[3] < 60);
    CHECK(ie_doc_undo(d) && ie_doc_pick(d, 158, 100, p) && p[3] == 0);
    /* Nothing to filter in a group. */
    CHECK(ie_doc_add_group(d, "G") && !ie_doc_effect(d, &blur) && !ie_fx_begin(d));
    ie_doc_free(d);
    /* A blur grows into empty tiles, and empty layers stay empty. */
    d = ie_doc_new(1200, 800);
    CHECK(ie_doc_add_layer(d, "a") && ie_doc_effect(d, &blur) && ie_tile_store_count(ie_doc_layer_store(d, 0)) == 0);
    for (int i = 0; i < W * H; i++) px[i * 4 + 3] = 255;
    CHECK(ie_doc_add_image_layer(d, "b", 256, 256, 256, 256, px));
    CHECK(ie_tile_store_count(ie_doc_layer_store(d, 1)) == 1 && ie_doc_effect(d, &blur));
    CHECK(ie_tile_store_count(ie_doc_layer_store(d, 1)) == 9);
    CHECK(ie_doc_pick(d, 254, 300, p) && p[3] > 60 && p[3] < 128);
    CHECK(ie_doc_undo(d) && ie_tile_store_count(ie_doc_layer_store(d, 1)) == 1);
    ie_doc_free(d);
    free(px);
}

static void test_preview(void) {
    enum { W = 1500, H = 900 };
    uint8_t *px = scene(W, H, false);
    ie_doc *d = doc_of(W, H, px);
    uint8_t *before = flat(d), *now;
    const ie_effect a = with(IE_EFFECT_GAUSSIAN, 3, 0, 0), b = with(IE_EFFECT_PIXELATE, 20, 0, 0);
    ie_fx *s = ie_fx_begin(d);
    CHECK(s && ie_fx_start(s, &a, 1400, 100) && ie_fx_pieces(s) > 2);
    CHECK(ie_fx_piece(s, 0) && ie_fx_show(s, 0) && !ie_fx_show(s, 0) && !ie_fx_show(s, 1));
    now = flat(d);
    CHECK(memcmp(now + (100 * W + 1400) * 4, before + (100 * W + 1400) * 4, 400) != 0); /* nearest first */
    CHECK(memcmp(now, before, 400) == 0);
    free(now);
    /* Other settings instead, all of them, then compare and apply. */
    CHECK(ie_fx_start(s, &b, 0, 0));
    for (int i = 0; i < ie_fx_pieces(s); i++) CHECK(ie_fx_piece(s, i) && ie_fx_show(s, i));
    uint8_t *shown = flat(d);
    ie_fx_compare(s, true);
    now = flat(d);
    CHECK(memcmp(now, before, W * H * 4) == 0);
    free(now);
    CHECK(ie_fx_apply(s));
    now = flat(d);
    CHECK(memcmp(now, shown, W * H * 4) == 0 && !strcmp(ie_doc_undo_label(d), "Pixelate"));
    free(now);
    free(shown);
    CHECK(ie_doc_undo(d) && !ie_doc_can_undo(d));
    now = flat(d);
    CHECK(memcmp(now, before, W * H * 4) == 0);
    free(now);
    /* Not finished: nothing is applied. */
    s = ie_fx_begin(d);
    CHECK(s && ie_fx_start(s, &a, 0, 0) && ie_fx_piece(s, 0) && ie_fx_show(s, 0) && !ie_fx_apply(s));
    now = flat(d);
    CHECK(memcmp(now, before, W * H * 4) == 0 && !ie_doc_can_undo(d) && !ie_doc_modified(d));
    free(now);
    /* Another edit ends the preview, and the session notices. */
    s = ie_fx_begin(d);
    CHECK(s && ie_fx_start(s, &a, 0, 0) && ie_fx_piece(s, 0) && ie_fx_show(s, 0));
    CHECK(ie_doc_add_layer(d, "x") && !ie_fx_live(s) && !ie_fx_show(s, 0) && !ie_fx_start(s, &a, 0, 0));
    CHECK(ie_fx_piece(s, 1)); /* late work does no harm */
    ie_fx_cancel(s);
    now = flat(d);
    CHECK(memcmp(now, before, W * H * 4) == 0);
    free(now);
    CHECK(ie_doc_undo(d) && !ie_doc_can_undo(d));
    /* So does closing the document. */
    s = ie_fx_begin(d);
    CHECK(s && ie_fx_start(s, &a, 0, 0) && ie_fx_piece(s, 0) && ie_fx_show(s, 0));
    ie_doc_free(d);
    CHECK(!ie_fx_live(s));
    ie_fx_cancel(s);
    free(before);
    free(px);
}

/* A layer that reaches past the canvas is filtered there as well. */
static void test_past_the_canvas(void) {
    uint8_t *px = scene(400, 400, false), p[4];
    for (int i = 0; i < 400 * 400; i++) memset(px + i * 4, i % 400 < 200 ? 0 : 255, 3);
    ie_doc *d = ie_doc_new(300, 300);
    CHECK(ie_doc_add_image_layer(d, "a", -190, 0, 400, 400, px)); /* the edge at x = 10 */
    const ie_effect e = with(IE_EFFECT_BOX, 20, 0, 0);
    const double m[6] = { 1, 0, 100, 0, 1, 0 };
    CHECK(ie_doc_effect(d, &e) && ie_doc_transform(d, m, IE_FILTER_SMOOTH));
    CHECK(ie_doc_pick(d, 95, 50, p) && p[0] > 60 && p[0] < 200); /* was at x = -5 */
    ie_doc_free(d);
    free(px);
}

static void test_infinite(void) {
    enum { W = 400, H = 300 };
    static const uint8_t PAPER[4] = { 255, 255, 255, 0 };
    uint8_t *px = scene(W, H, false);
    ie_doc *b = doc_of(W, H, px), *d = ie_doc_to_infinite(b);
    CHECK(d != NULL);
    ie_view_resize(d, W, H);
    ie_view_actual_size(d);
    ie_view_home(d);
    ie_view_pan(d, -W / 2, -H / 2); /* the picture's corner in the view's corner */
    CHECK(ie_doc_view(d)->x == 0 && ie_doc_view(d)->y == 0);
    const ie_effect e = with(IE_EFFECT_GAUSSIAN, 4, 0, 0);
    CHECK(ie_doc_select_rect(b, 40, 40, 200, 200, IE_SEL_REPLACE) && ie_doc_effect(b, &e));
    const ie_view *v = ie_doc_view(d);
    int32_t home = v->node;
    CHECK(ie_doc_select_rect(d, 40, 40, 200, 200, IE_SEL_REPLACE));
    const size_t tiles = ie_tile_store_count(ie_doc_layer_store(d, 0));
    CHECK(ie_doc_effect(d, &e) && !strcmp(ie_doc_undo_label(d), "Gaussian blur"));
    uint8_t *want = flat(b), *t = malloc(256 * 256 * 4);
    CHECK(ie_doc_frame(d) == home && ie_node_render(d, ie_node_step(d, home, 0, 0), t));
    int off = 0;
    for (int y = 0; y < 256; y++) {
        const int o = worst(t + y * 256 * 4, want + y * W * 4, 256 * 4);
        if (o > off) off = o;
    }
    CHECK(off <= 1);
    CHECK(ie_doc_undo(d) && ie_node_render(d, home, t));
    for (int y = off = 0; y < 256; y++) {
        const int o = worst(t + y * 256 * 4, px + y * W * 4, 256 * 4);
        if (o > off) off = o;
    }
    CHECK(off == 0 && ie_tile_store_count(ie_doc_layer_store(d, 0)) == tiles);
    /* Fine detail beside the filtered part survives, and is seen by none of it. */
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 6;
    br.hardness = 1;
    br.opacity = 1;
    br.rgb[1] = 255;
    CHECK(ie_doc_select_none(d));
    ie_view_zoom(d, 8, 0, 0);
    CHECK(ie_doc_stroke_begin(d, &br, 100, 100, 1));
    ie_doc_stroke_end(d);
    const int32_t deep = ie_doc_view(d)->node;
    uint8_t *fine = malloc(256 * 256 * 4);
    CHECK(ie_node_render(d, deep, fine) && fine[(100 * 256 + 100) * 4 + 1] == 255 &&
          fine[(100 * 256 + 110) * 4 + 1] != 255);
    ie_view_zoom(d, 0.125, 0, 0);
    CHECK(ie_doc_view(d)->node == home && ie_doc_select_rect(d, 40, 40, 200, 200, IE_SEL_REPLACE) &&
          ie_doc_effect(d, &e));
    CHECK(ie_node_render(d, deep, t) && memcmp(t, fine, 256 * 256 * 4) == 0);
    while (ie_doc_undo(d)) {}
    free(fine);
    /* All that is in view, on an empty layer, on a mask, and cancelled. */
    CHECK(ie_doc_select_none(d));
    for (int k = 0; k < IE_EFFECT_COUNT; k++) {
        const ie_effect q = ie_effect_default((ie_effect_type)k);
        CHECK(ie_doc_effect(d, &q) && ie_doc_undo(d));
    }
    ie_fx *s = ie_fx_begin(d);
    CHECK(s && ie_fx_start(s, &e, 0, 0));
    for (int i = 0; s && i < ie_fx_pieces(s); i++) CHECK(ie_fx_piece(s, i) && ie_fx_show(s, i));
    ie_fx_compare(s, true);
    CHECK(ie_node_render(d, home, t) && memcmp(t, px, 256 * 4) == 0);
    ie_fx_compare(s, false);
    CHECK(ie_node_render(d, home, t) && memcmp(t, px, 256 * 4) != 0);
    ie_fx_cancel(s);
    CHECK(ie_node_render(d, home, t) && memcmp(t, px, 256 * 4) == 0);
    CHECK(ie_doc_select_rect(d, 0, 0, 100, 300, IE_SEL_REPLACE) && ie_doc_add_mask(d, 0, IE_MASK_FROM_SELECTION) &&
          ie_doc_select_none(d));
    CHECK(ie_doc_effect(d, &e) && ie_node_render(d, home, t));
    CHECK(t[(50 * 256 + 99) * 4 + 3] > 100 && t[(50 * 256 + 99) * 4 + 3] < 160 && t[(50 * 256 + 20) * 4 + 3] == 255 &&
          t[(50 * 256 + 150) * 4 + 3] == 0);
    CHECK(ie_doc_undo(d) && ie_node_render(d, home, t) && t[(50 * 256 + 99) * 4 + 3] == 255);
    ie_doc_free(d);
    d = ie_doc_new_infinite(PAPER);
    ie_view_resize(d, W, H);
    CHECK(ie_doc_add_layer(d, "a") && ie_doc_effect(d, &e));
    ie_doc_free(d);
    ie_doc_free(b);
    free(px);
    free(want);
    free(t);
}

int main(void) {
    test_values();
    test_against_slow();
    test_parts();
    test_seamless();
    test_flat_stays();
    test_noise_filters();
    test_selection_and_history();
    test_targets();
    test_preview();
    test_past_the_canvas();
    test_infinite();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
