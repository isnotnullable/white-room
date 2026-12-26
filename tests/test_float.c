/* SPDX-License-Identifier: MIT */
/* Documents with 32-bit floating point channels: colours brighter than white. */
#include "ie/ie_bake.h"
#include "ie/ie_canvas.h"
#include "ie/ie_composite.h"
#include "ie/ie_edit.h"
#include "ie/ie_effects.h"
#include "ie/ie_export.h"
#include "ie/ie_io.h"
#include "ie/ie_material.h"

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

enum { W = 301, H = 270, N = W * H }; /* more than one tile, odd sizes */

/* A bright sky: colours up to 8 times white, some a little negative. */
static float *picture(bool alpha) {
    float *px = malloc(N * 16);
    uint32_t s = 1;
    for (int i = 0; i < N; i++) {
        s = s * 1664525u + 1013904223u;
        const float a = !alpha || i % 5 == 0 ? 1.0f : i % 5 == 1 ? 0.0f : (float)(s >> 16) / 65536.0f;
        px[i * 4] = (float)(i % W) / W * 8.0f;
        px[i * 4 + 1] = (float)(s >> 20) / 4096.0f;
        px[i * 4 + 2] = (float)(i / W) / H * 1.2f - 0.1f;
        px[i * 4 + 3] = a;
        if (!(a > 0.0f)) memset(px + i * 4, 0, 16);
    }
    return px;
}

static ie_doc *doc_of(const float *px) {
    ie_doc *d = ie_doc_new(W, H);
    CHECK(d && ie_doc_load_format(d, IE_FMT_RGBA32F) && ie_doc_format(d) == IE_FMT_RGBA32F &&
          ie_doc_add_image_layer_px(d, "Background", 0, 0, W, H, IE_FMT_RGBA32F, px));
    return d;
}

static float *flat(ie_doc *d) {
    float *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 16);
    CHECK(p && ie_doc_flatten_px(d, IE_FMT_RGBA32F, p));
    return p;
}
/* Largest difference, with colours weighted by their alpha. */
static float apart(const float *a, const float *b, size_t n) {
    float worst = 0;
    for (size_t i = 0; i < n * 4; i++) {
        const float p = a[i | 3], q = b[i | 3];
        const float k = i % 4 == 3 ? fabsf(p - q) : fabsf(a[i] * p - b[i] * q);
        if (!(k <= worst)) worst = k;
    }
    return worst;
}
static float at(ie_doc *d, int x, int y, int c) {
    float *p = flat(d);
    const float v = p[((size_t)y * (size_t)ie_doc_width(d) + (size_t)x) * 4 + (size_t)c];
    free(p);
    return v;
}
static double linear(double v) { return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }
static double encoded(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055; }

static ie_doc *one_colour(float r, float g, float b, float a) {
    float *px = malloc(N * 16);
    for (int i = 0; i < N; i++) {
        const float c[4] = { r, g, b, a };
        memcpy(px + i * 4, c, 16);
    }
    ie_doc *d = doc_of(px);
    free(px);
    return d;
}

static void test_convert(void) {
    const float in[12] = { -1, 0, 0.5f, 1, 1, 3, 1e9f, 0.25f, 0.1f, 0.2f, 0.3f, 0 };
    uint16_t deep[12];
    uint8_t plain[12];
    float back[12];
    ie_rgba_convert(IE_FMT_RGBA16, deep, IE_FMT_RGBA32F, in, 3);
    ie_rgba_convert(IE_FMT_RGBA8, plain, IE_FMT_RGBA32F, in, 3);
    CHECK(deep[0] == 0 && deep[2] == 32768 && deep[3] == 65535 && deep[5] == 65535 && deep[6] == 65535);
    CHECK(plain[0] == 0 && plain[2] == 128 && plain[5] == 255 && plain[7] == 64);
    /* Up and down again loses nothing. */
    for (int i = 0; i < 12; i++) deep[i] = (uint16_t)(i * 5957 + 1);
    uint16_t again[12];
    ie_rgba_convert(IE_FMT_RGBA32F, back, IE_FMT_RGBA16, deep, 3);
    ie_rgba_convert(IE_FMT_RGBA16, again, IE_FMT_RGBA32F, back, 3);
    CHECK(!memcmp(deep, again, sizeof deep));
    /* Through working values, for every kind of channel. */
    const float hdr[8] = { 0.5f, 3.0f, -0.2f, 1.0f, 7.5f, 0.001f, 1.0f, 0.5f };
    float f[8];
    for (int ch = 0; ch < IE_CH_COUNT; ch++) {
        ie_channel_load((ie_channel)ch, IE_FMT_RGBA32F, f, hdr, 2);
        ie_channel_store((ie_channel)ch, IE_FMT_RGBA32F, back, f, 2);
        for (int i = 0; i < 8; i++) CHECK(fabsf(back[i] - hdr[i]) <= fabsf(hdr[i]) * 2e-5f + 1e-6f);
    }
    ie_channel_load(IE_CH_COLOUR, IE_FMT_RGBA32F, f, hdr, 1);
    CHECK(fabs(f[1] - linear(3.0)) < 1e-3 && fabs(f[2] + 0.2 / 12.92) < 1e-5);
    /* Nothing that is not a number gets into a document. */
    const float bad[8] = { NAN, INFINITY, -INFINITY, 1, 1, 1, 1, NAN };
    ie_channel_store(IE_CH_COLOUR, IE_FMT_RGBA32F, back, bad, 2);
    for (int i = 0; i < 8; i++) CHECK(isfinite(back[i]) && fabsf(back[i]) <= IE_F32_MOST);
}

static void test_depths(void) {
    float *px = picture(true);
    ie_doc *d = doc_of(px);
    float *p = flat(d);
    CHECK(apart(p, px, N) < 2e-5f);
    free(p);
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16) && ie_doc_undo(d) && ie_doc_format(d) == IE_FMT_RGBA32F);
    p = flat(d);
    CHECK(apart(p, px, N) < 2e-5f);
    free(p);
    CHECK(ie_doc_redo(d) && ie_doc_format(d) == IE_FMT_RGBA16);
    p = flat(d);
    float most = 0;
    for (int i = 0; i < N * 4; i++) most = fmaxf(most, p[i]);
    CHECK(most == 1.0f);
    free(p);
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA32F) && !strcmp(ie_doc_undo_label(d), "32 bits per channel"));
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA8) && ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_undo(d));
    p = flat(d);
    CHECK(apart(p, px, N) < 2e-5f);
    /* 16-bit pixels out of a 32-bit document are not made from the 8-bit view. */
    uint16_t *q = malloc(N * 8), *want = malloc(N * 8);
    ie_rgba_convert(IE_FMT_RGBA16, want, IE_FMT_RGBA32F, px, N);
    CHECK(ie_doc_flatten_px(d, IE_FMT_RGBA16, q));
    int off = 0;
    for (int i = 0; i < N * 4; i++) off += abs(q[i] - want[i]) > 1;
    CHECK(off == 0);
    free(q);
    free(want);
    free(p);
    free(px);
    ie_doc_free(d);
}

static float blended(ie_blend mode, float below, float above, float opacity) {
    ie_doc *d = one_colour(below, below, below, 1);
    float *px = malloc(N * 16);
    for (int i = 0; i < N; i++) {
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = above;
        px[i * 4 + 3] = 1;
    }
    CHECK(ie_doc_add_image_layer_px(d, "Top", 0, 0, W, H, IE_FMT_RGBA32F, px));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.blend = mode;
    p.opacity = opacity;
    CHECK(ie_doc_set_props(d, 1, &p, "x"));
    const float v = at(d, 100, 100, 0);
    free(px);
    ie_doc_free(d);
    return v;
}

static void test_blending(void) {
    const double two = linear(2), three = linear(3), half = linear(0.5);
#define NEAR(got, want) CHECK(fabs((got) - (want)) < 2e-3)
    NEAR(blended(IE_BLEND_NORMAL, 2, 3, 1), 3);
    NEAR(blended(IE_BLEND_NORMAL, 2, 3, 0.5f), encoded((two + three) / 2));
    NEAR(blended(IE_BLEND_ADD, 2, 3, 1), encoded(two + three));
    NEAR(blended(IE_BLEND_MULTIPLY, 2, 0.5f, 1), encoded(two * half));
    NEAR(blended(IE_BLEND_DARKEN, 2, 3, 1), 2);
    NEAR(blended(IE_BLEND_LIGHTEN, 2, 3, 1), 3);
    NEAR(blended(IE_BLEND_DIFFERENCE, 2, 3, 1), encoded(three - two));
    for (int m = 0; m < IE_BLEND_COUNT; m++) {
        const float v = blended((ie_blend)m, 2, 0.5f, 1);
        CHECK(isfinite(v) && v >= 0 && v < 20);
    }
#undef NEAR
}

static void stroke(ie_doc *d, const ie_brush *b, double x0, double y0, double x1, double y1) {
    CHECK(ie_doc_stroke_begin(d, b, x0, y0, 1));
    ie_doc_stroke_to(d, x1, y1, 1);
    ie_doc_stroke_end(d);
}

/* Every tool leaves bright light bright. */
static void test_tools(void) {
    ie_doc *d = one_colour(4, 2, 0.5f, 1);
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 40;
    b.hardness = 1;
    b.opacity = 0.5f;
    stroke(d, &b, 60, 60, 120, 60); /* half black over it */
    CHECK(fabs(at(d, 90, 60, 0) - encoded(linear(4) / 2)) < 0.01);
    b.erase = true;
    stroke(d, &b, 60, 120, 120, 120);
    CHECK(fabsf(at(d, 90, 120, 0) - 4) < 1e-3f && fabsf(at(d, 90, 120, 3) - 0.5f) < 1e-3f);
    b.erase = false;
    b.clone = true;
    b.clone_dx = 0;
    b.clone_dy = 100;
    b.opacity = 1;
    stroke(d, &b, 60, 60, 120, 60);
    CHECK(fabsf(at(d, 90, 60, 0) - 4) < 0.01f);
    b.clone = false;
    static const ie_brush_mode MODE[] = { IE_BRUSH_DODGE, IE_BRUSH_BURN, IE_BRUSH_SMUDGE, IE_BRUSH_HEAL };
    for (int i = 0; i < 4; i++) {
        b.mode = MODE[i];
        b.opacity = 0.5f;
        stroke(d, &b, 180, 60 + i * 50, 240, 60 + i * 50);
        const float v = at(d, 210, 60 + i * 50, 0);
        CHECK(isfinite(v) && v > 2 && v < 6);
    }
    const double grow[6] = { 1.3, 0.2, -20, -0.2, 1.3, 10 };
    CHECK(ie_doc_transform(d, grow, IE_FILTER_SMOOTH));
    float *p = flat(d), most = 0;
    for (int i = 0; i < N * 4; i++) {
        CHECK(isfinite(p[i]));
        most = fmaxf(most, p[i]);
    }
    CHECK(most > 3.9f && most < 6);
    free(p);
    ie_effect e = ie_effect_default(IE_EFFECT_GAUSSIAN);
    CHECK(ie_doc_effect(d, &e) && at(d, 20, 250, 0) > 3);
    while (ie_doc_undo(d)) {}
    ie_doc_free(d);

    /* Filters and adjustments: light above white survives them all. */
    for (int t = 0; t < IE_EFFECT_COUNT; t++) {
        d = one_colour(3, 3, 3, 1);
        e = ie_effect_default((ie_effect_type)t);
        CHECK(ie_doc_effect(d, &e));
        p = flat(d);
        for (int i = 0; i < N * 4; i++)
            if (!isfinite(p[i]) || fabsf(p[i]) > IE_F32_MOST) {
                CHECK(!"a filter gave something that is no colour");
                break;
            }
        free(p);
        ie_doc_free(d);
    }
    for (int t = 0; t < IE_ADJUST_COUNT; t++) {
        d = one_colour(3, 1.5f, 0.5f, 1);
        ie_adjust a = ie_adjust_default((ie_adjust_type)t);
        const bool nothing = t == IE_ADJUST_BRIGHTNESS || t == IE_ADJUST_LEVELS || t == IE_ADJUST_CURVES ||
                             t == IE_ADJUST_HUE || t == IE_ADJUST_BALANCE || t == IE_ADJUST_VIBRANCE ||
                             t == IE_ADJUST_EXPOSURE || t == IE_ADJUST_WHITE || t == IE_ADJUST_MIXER ||
                             t == IE_ADJUST_SELECTIVE; /* until its settings are changed */
        CHECK(ie_doc_add_adjustment(d, "A", &a));
        const float v = at(d, 50, 50, 0);
        CHECK(isfinite(v) && v >= 0 && (!nothing || fabsf(v - 3) < 0.02f));
        ie_doc_free(d);
    }
}

/* Exposure reaches light brighter than white, in both kinds of blending. */
static void test_exposure(void) {
    for (int encoded = 0; encoded < 2; encoded++) {
        ie_doc *d = one_colour(3, 0.5f, 0.25f, 1);
        ie_doc_set_srgb_blending(d, encoded != 0);
        const float before = ie_srgb_to_linear(at(d, 50, 50, 0)), low = ie_srgb_to_linear(at(d, 50, 50, 1));
        ie_adjust a = ie_adjust_default(IE_ADJUST_EXPOSURE);
        a.v[0] = 1;
        CHECK(ie_doc_add_adjustment(d, "Exposure", &a));
        CHECK(fabsf(ie_srgb_to_linear(at(d, 50, 50, 0)) / before - 2) < 0.02f);
        CHECK(fabsf(ie_srgb_to_linear(at(d, 50, 50, 1)) / low - 2) < 0.02f);
        ie_doc_free(d);
    }
}

/* The same work at 16 and 32 bits gives the same picture. */
static void work(ie_doc *d, int step) {
    static const uint8_t RED[4] = { 200, 30, 40, 255 }, BLUE[4] = { 40, 90, 220, 255 };
    const bool endless = ie_doc_mode(d) == IE_CANVAS_INFINITE;
    const int X = endless ? (int)ie_doc_view(d)->x : 0, Y = endless ? (int)ie_doc_view(d)->y : 0;
    const ie_gradient g = { IE_GRADIENT_RADIAL,   X + 150,           Y + 130, X + 260, Y + 150,
                            { 255, 200, 0, 255 }, { 0, 60, 255, 0 }, 0.7f };
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 40;
    b.hardness = 0.3f;
    b.opacity = 0.6f;
    b.rgb[1] = 160;
    if (step == 0) {
        CHECK(ie_doc_select_rect(d, X + 10, Y + 10, X + 290, Y + 230, IE_SEL_REPLACE) &&
              ie_doc_fill(d, X + 20, Y + 20, RED, 10) && ie_doc_select_none(d) && ie_doc_add_layer(d, "Top"));
        stroke(d, &b, X + 30, Y + 30, X + 250, Y + 200);
        CHECK(ie_doc_select_ellipse(d, X + 40, Y + 30, X + 260, Y + 230, IE_SEL_REPLACE) &&
              ie_doc_select_feather(d, 12) && ie_doc_gradient(d, &g) && ie_doc_select_none(d));
    } else if (step == 1) {
        const double turn[6] = { 0.9, -0.4, 60, 0.4, 0.9, -40 };
        CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH));
        ie_doc_set_srgb_blending(d, true);
    } else if (step == 2) {
        CHECK(ie_doc_add_layer(d, "Clipped") &&
              ie_doc_select_rect(d, X + 60, Y + 50, X + 200, Y + 180, IE_SEL_REPLACE) &&
              ie_doc_fill(d, X + 70, Y + 60, BLUE, 255) && ie_doc_select_none(d));
        ie_layer_props p = *ie_doc_layer(d, 2);
        p.blend = IE_BLEND_SOFT_LIGHT;
        p.opacity = 0.7f;
        CHECK(ie_doc_set_props(d, 2, &p, "x") && ie_doc_set_clip(d, 2, true));
    } else if (step == 3) {
        ie_adjust a = ie_adjust_default(IE_ADJUST_BRIGHTNESS);
        a.v[0] = 0.2f;
        CHECK(ie_doc_add_adjustment(d, "Lighter", &a));
    } else {
        static const ie_brush_mode MODE[] = { IE_BRUSH_DODGE, IE_BRUSH_BURN, IE_BRUSH_SMUDGE, IE_BRUSH_HEAL };
        ie_doc_set_active(d, 0);
        b.mode = MODE[step - 4];
        b.size = 24;
        stroke(d, &b, X + 80, Y + 40 + step * 15, X + 170, Y + 60 + step * 15);
    }
}

static void test_work(void) {
    static const uint8_t PAPER[4] = { 255, 255, 255, 255 };
    for (int endless = 0; endless < 2; endless++) {
        ie_doc *d[2];
        for (int k = 0; k < 2; k++) {
            d[k] = endless ? ie_doc_new_infinite(PAPER) : ie_doc_new(W, H);
            if (endless) ie_view_resize(d[k], 300, 240);
            CHECK(ie_doc_set_format(d[k], k ? IE_FMT_RGBA32F : IE_FMT_RGBA16) && ie_doc_add_layer(d[k], "Base"));
        }
        for (int step = 0; step < 8; step++) {
            float *p[2];
            for (int k = 0; k < 2; k++) {
                work(d[k], step);
                ie_doc *seen = endless ? ie_doc_view_snapshot(d[k]) : NULL;
                CHECK(!endless || ie_doc_format(seen) == ie_doc_format(d[k]));
                p[k] = flat(endless ? seen : d[k]);
                ie_doc_free(seen);
            }
            const float off = apart(p[0], p[1], endless ? 300 * 240 : N);
            CHECK(off < 1.5f / 255);
            if (!(off < 1.5f / 255)) fprintf(stderr, "  endless %d, step %d: %f\n", endless, step, (double)off);
            free(p[0]);
            free(p[1]);
        }
        for (int k = 0; k < 2; k++) {
            while (ie_doc_undo(d[k])) {}
            ie_doc_free(d[k]);
        }
    }
}

static void test_infinite(void) {
    float *px = picture(true);
    ie_doc *d = doc_of(px), *s = ie_doc_to_infinite(d);
    ie_doc_free(d);
    CHECK(s && ie_doc_format(s) == IE_FMT_RGBA32F);
    ie_view_resize(s, 400, 300);
    ie_view_home(s);
    int x, y, w, h;
    float *p = ie_doc_copy_selected_px(s, false, IE_FMT_RGBA32F, &x, &y, &w, &h);
    CHECK(p && w == W && h == H && !memcmp(p, px, N * 16));
    free(p);
    const double turn[6] = { 0.9, -0.4, 10, 0.4, 0.9, -4 };
    CHECK(ie_doc_transform(s, turn, IE_FILTER_SMOOTH) && ie_doc_set_format(s, IE_FMT_RGBA16) && ie_doc_undo(s) &&
          ie_doc_undo(s));
    p = ie_doc_copy_selected_px(s, false, IE_FMT_RGBA32F, &x, &y, &w, &h);
    CHECK(p && w == W && h == H && !memcmp(p, px, N * 16));
    free(p);
    ie_doc_free(s);
    free(px);
}

static void test_snapshot(void) {
    float *px = picture(true);
    ie_doc *d = doc_of(px), *s = ie_doc_snapshot(d);
    CHECK(s && ie_doc_format(s) == IE_FMT_RGBA32F && ie_doc_set_format(d, IE_FMT_RGBA8));
    ie_doc_free(d);
    float *p = flat(s);
    CHECK(apart(p, px, N) < 2e-5f);
    free(p);
    free(px);
    ie_doc_free(s);
}

int main(void) {
    test_convert();
    test_depths();
    test_blending();
    test_tools();
    test_exposure();
    test_work();
    test_infinite();
    test_snapshot();
    CHECK(ie_tile_live_count() == 0); /* no leaked tiles */
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
