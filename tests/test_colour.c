/* SPDX-License-Identifier: MIT */
/* Colour profiles, and documents that have one. */
#include "ie/ie_canvas.h"
#include "ie/ie_colour.h"
#include "ie/ie_composite.h"
#include "ie/ie_edit.h"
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

enum { W = 300, H = 260, N = W * H };

static bool near8(const uint8_t *a, const uint8_t *b, int off) {
    for (int i = 0; i < 4; i++)
        if (abs(a[i] - b[i]) > off) {
            fprintf(stderr, "  %d %d %d %d, wanted %d %d %d %d\n", a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
            return false;
        }
    return true;
}

static void test_profiles(void) {
    for (int i = 0; i < IE_PROFILE_ID_COUNT; i++) {
        ie_profile *p = ie_profile_builtin((ie_profile_id)i), *again = ie_profile_builtin((ie_profile_id)i);
        size_t n = 0;
        const void *b = ie_profile_bytes(p, &n);
        ie_profile *q = ie_profile_from_bytes(b, n);
        CHECK(p && b && n > 128 && q && ie_profile_same(p, again) && ie_profile_same(p, q));
        CHECK(ie_profile_is_srgb(p) == (i == IE_PROFILE_SRGB) && ie_profile_name(p)[0] &&
              strcmp(ie_profile_name(p), "Unnamed profile"));
        if (b && n > 400) { /* damaged ones are refused or work */
            uint8_t *c = malloc(n);
            for (size_t k = 0; k < 300; k += 3) {
                memcpy(c, b, n);
                c[k] ^= 0x5A;
                ie_profile_unref(ie_profile_from_bytes(c, n));
                ie_profile_unref(ie_profile_from_bytes(c, k * 4 < n ? k * 4 : n));
            }
            free(c);
        }
        ie_profile_unref(p);
        ie_profile_unref(q);
        ie_profile_unref(again);
    }
    CHECK(!ie_profile_from_bytes("no", 2) && ie_profile_is_srgb(NULL) && !strcmp(ie_profile_name(NULL), "sRGB"));
    ie_profile *lin = ie_profile_with_curve(NULL, true), *back = ie_profile_with_curve(lin, false);
    CHECK(lin && back && !ie_profile_is_srgb(lin) && ie_profile_is_srgb(back) &&
          strstr(ie_profile_name(lin), "linear") && !strstr(ie_profile_name(back), "linear"));
    /* Light in proportion, without limits. */
    ie_convert *c = ie_convert_new(lin, IE_FMT_RGBA32F, NULL, IE_FMT_RGBA32F, IE_INTENT_RELATIVE, false);
    const float in[8] = { 4, 0.5f, 0, 0.25f, -0.01f, 1, 3, 1 };
    float out[8], want[8];
    ie_convert_row(c, out, in, 2);
    memcpy(want, in, sizeof in);
    for (int i = 0; i < 8; i++)
        if (i % 4 != 3) {
            const double v = in[i];
            want[i] = (float)(v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - 0.055);
        }
    for (int i = 0; i < 8; i++) CHECK(fabsf(out[i] - want[i]) < 1e-3f + fabsf(want[i]) * 1e-3f);
    ie_convert_free(c);
    ie_profile_unref(lin);
    ie_profile_unref(back);
}

/* Known colours: the red of Display P3 is outside sRGB, and pure sRGB red is
 * 234, 51, 35 there. */
static void test_known(void) {
    ie_profile *p3 = ie_profile_builtin(IE_PROFILE_DISPLAY_P3), *adobe = ie_profile_builtin(IE_PROFILE_ADOBE_RGB),
               *cmyk = ie_profile_builtin(IE_PROFILE_CMYK_EUROPE), *lab = ie_profile_builtin(IE_PROFILE_LAB_D50);
    const uint8_t red[12] = { 255, 0, 0, 200, 255, 255, 255, 255, 128, 128, 128, 9 };
    uint8_t o[12];
    ie_convert *c = ie_convert_new(NULL, IE_FMT_RGBA8, p3, IE_FMT_RGBA8, IE_INTENT_RELATIVE, false);
    ie_convert_row(c, o, red, 3);
    const uint8_t want[12] = { 234, 51, 35, 200, 255, 255, 255, 255, 128, 128, 128, 9 };
    for (int i = 0; i < 3; i++) CHECK(near8(o + i * 4, want + i * 4, 1));
    ie_convert_free(c);
    c = ie_convert_new(NULL, IE_FMT_RGBA8, adobe, IE_FMT_RGBA8, IE_INTENT_RELATIVE, false);
    ie_convert_row(c, o, red, 1);
    const uint8_t want2[4] = { 219, 0, 0, 200 };
    CHECK(near8(o, want2, 1));
    ie_convert_free(c);
    c = ie_convert_new(NULL, IE_FMT_RGBA8, lab, IE_FMT_RGBA8, IE_INTENT_RELATIVE, false);
    uint8_t l[4] = { 0 };
    ie_convert_row(c, l, red, 1); /* L 54.3, a 80.8, b 69.9 */
    const uint8_t want3[4] = { 138, 209, 198, 0 };
    CHECK(near8(l, want3, 1));
    ie_convert_free(c);
    /* To ink and back: colours that can be printed stay. */
    c = ie_convert_new(NULL, IE_FMT_RGBA8, cmyk, IE_FMT_RGBA8, IE_INTENT_RELATIVE, true);
    ie_convert *b = ie_convert_new(cmyk, IE_FMT_RGBA8, NULL, IE_FMT_RGBA8, IE_INTENT_RELATIVE, true);
    const uint8_t some[16] = { 255, 255, 255, 255, 200, 150, 120, 255, 90, 110, 100, 255, 0, 0, 0, 255 };
    uint8_t ink[16], again[16];
    memset(again, 0, sizeof again);
    ie_convert_row(c, ink, some, 4);
    ie_convert_row(b, again, ink, 4);
    CHECK(ink[0] < 6 && ink[1] < 6 && ink[2] < 6 && ink[3] < 6); /* white is bare paper */
    CHECK(ink[15] > 200);                                        /* black has black ink */
    for (int i = 0; i < 4; i++) CHECK(near8(again + i * 4, some + i * 4, 9));
    ie_convert_free(c);
    ie_convert_free(b);
    ie_profile_unref(p3);
    ie_profile_unref(adobe);
    ie_profile_unref(cmyk);
    ie_profile_unref(lab);
}

static uint8_t *picture(void) {
    uint8_t *px = malloc(N * 4);
    for (int i = 0; i < N; i++) {
        px[i * 4] = (uint8_t)(i % W * 255 / W);
        px[i * 4 + 1] = (uint8_t)(i / W * 255 / H);
        px[i * 4 + 2] = (uint8_t)(i * 7);
        px[i * 4 + 3] = i % 11 ? 255 : (uint8_t)(i / 11);
        if (!px[i * 4 + 3]) memset(px + i * 4, 0, 4);
    }
    return px;
}

static double off_by(const uint8_t *a, const uint8_t *b, size_t n) {
    double sum = 0;
    for (size_t i = 0; i < n * 4; i++) sum += abs(a[i] - b[i]);
    return sum / (double)(n * 4);
}

static void test_document(ie_format fmt) {
    uint8_t *px = picture(), *q = malloc(N * 4);
    ie_profile *p3 = ie_profile_builtin(IE_PROFILE_DISPLAY_P3), *cmyk = ie_profile_builtin(IE_PROFILE_CMYK_US);
    ie_doc *d = ie_doc_new(W, H);
    CHECK(ie_doc_set_format(d, fmt) && !ie_doc_profile(d) && ie_doc_add_image_layer(d, "A", 0, 0, W, H, px));
    CHECK(!ie_doc_assign_profile(d, cmyk) && !ie_doc_convert_profile(d, cmyk, IE_INTENT_RELATIVE, true));
    /* Converting changes the numbers, not the look. */
    CHECK(ie_doc_convert_profile(d, p3, IE_INTENT_RELATIVE, true) && ie_profile_same(ie_doc_profile(d), p3));
    CHECK(ie_doc_flatten(d, q) && off_by(px, q, N) < 0.8);
    CHECK(ie_doc_flatten_px(d, IE_FMT_RGBA8, q) && off_by(px, q, N) > 2);
    uint8_t c[4], *own = malloc(N * 4);
    memcpy(own, q, N * 4);
    CHECK(ie_doc_pick(d, 120, 130, c) && near8(c, px + (130 * W + 120) * 4, 2));
    int budget = 1;
    CHECK(ie_doc_view_prepare(d, 0, 0, 0, &budget) &&
          near8(ie_doc_view_tile(d, 0, 0, 0) + (130 * IE_TILE_SIZE + 120) * 4, px + (130 * W + 120) * 4, 2));
    /* Assigning does the opposite. */
    CHECK(ie_doc_assign_profile(d, NULL) && ie_doc_flatten_px(d, IE_FMT_RGBA8, q) && off_by(own, q, N) < 0.3);
    CHECK(ie_doc_undo(d) && ie_profile_same(ie_doc_profile(d), p3) && ie_doc_undo(d) && !ie_doc_profile(d) &&
          ie_doc_flatten(d, q) && !memcmp(q, px, N * 4));
    CHECK(ie_doc_redo(d) && ie_profile_same(ie_doc_profile(d), p3));

    /* What is painted with an sRGB colour looks like it. */
    const uint8_t ink[4] = { 250, 40, 60, 255 }, clear[4] = { 0, 0, 0, 0 };
    (void)clear;
    CHECK(ie_doc_add_layer(d, "B") && ie_doc_select_rect(d, 10, 10, 60, 60, IE_SEL_REPLACE) &&
          ie_doc_fill(d, 20, 20, ink, 255) && ie_doc_select_none(d));
    CHECK(ie_doc_pick(d, 20, 20, c) && near8(c, ink, 2));
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 30;
    b.hardness = b.opacity = 1;
    memcpy(b.rgb, ink, 3);
    CHECK(ie_doc_stroke_begin(d, &b, 100, 40, 1));
    ie_doc_stroke_end(d);
    CHECK(ie_doc_pick(d, 100, 40, c) && near8(c, ink, 2));
    const ie_gradient g = { IE_GRADIENT_LINEAR, 0, 0, 10, 0, { 250, 40, 60, 255 }, { 250, 40, 60, 255 }, 1 };
    CHECK(ie_doc_select_rect(d, 150, 10, 200, 60, IE_SEL_REPLACE) && ie_doc_gradient(d, &g));
    CHECK(ie_doc_pick(d, 170, 20, c) && near8(c, ink, 3));
    int x, y, w, h;
    uint8_t *s = ie_doc_copy_selected(d, true, &x, &y, &w, &h);
    CHECK(s && near8(s + (20 * 50 + 20) * 4, ink, 3));
    free(s);
    CHECK(ie_material_flatten(d, IE_CH_COLOUR, q) && near8(q + (20 * W + 170) * 4, ink, 3));
    const ie_generated made = { "Made", NULL, false, 0, 0, W, H, px };
    CHECK(ie_doc_add_generated(d, &made, 1, true, "Made") && ie_doc_flatten(d, q) && off_by(q, px, N) < 0.8);

    /* The same on an infinite canvas. */
    ie_doc *e = ie_doc_to_infinite(d);
    CHECK(e && ie_profile_same(ie_doc_profile(e), p3));
    ie_view_resize(e, 320, 280);
    ie_view_home(e);
    const int X = (int)ie_doc_view(e)->x, Y = (int)ie_doc_view(e)->y;
    CHECK(ie_doc_select_rect(e, X + 5, Y + 5, X + 50, Y + 50, IE_SEL_REPLACE) &&
          ie_doc_fill(e, X + 9, Y + 9, ink, 255) && ie_doc_pick(e, X + 9, Y + 9, c) && near8(c, ink, 2));
    ie_doc *v = ie_doc_view_snapshot(e);
    CHECK(v && ie_profile_same(ie_doc_profile(v), p3) && ie_doc_pick(v, 9, 9, c) && near8(c, ink, 2));
    ie_doc_free(v);
    ie_doc_free(e);
    v = ie_doc_snapshot(d);
    CHECK(v && ie_profile_same(ie_doc_profile(v), p3));
    ie_doc_free(d);
    ie_doc_free(v);
    ie_profile_unref(p3);
    ie_profile_unref(cmyk);
    free(px);
    free(q);
    free(own);
}

static void seen(ie_doc *d, int x, int y, uint8_t c[4]) {
    int budget = 1;
    CHECK(ie_doc_view_prepare(d, 0, 0, 0, &budget));
    memcpy(c, ie_doc_view_tile(d, 0, 0, 0) + (y * IE_TILE_SIZE + x) * 4, 4);
}

static void test_look(void) {
    ie_profile *cmyk = ie_profile_builtin(IE_PROFILE_CMYK_EUROPE), *p3 = ie_profile_builtin(IE_PROFILE_DISPLAY_P3);
    ie_doc *d = ie_doc_new(W, H);
    const uint8_t blue[4] = { 0, 0, 255, 255 }, tan[4] = { 200, 150, 120, 255 };
    CHECK(ie_doc_load_format(d, IE_FMT_RGBA32F) && ie_doc_load_solid_layer(d, "A", tan) &&
          ie_doc_select_rect(d, 0, 0, 100, 100, IE_SEL_REPLACE) && ie_doc_fill(d, 5, 5, blue, 255) &&
          ie_doc_select_none(d));
    const uint32_t before = ie_doc_view_version(d, 0, 0, 0);
    ie_look l;
    memset(&l, 0, sizeof l);
    l.proof = cmyk;
    l.intent = IE_INTENT_RELATIVE;
    l.black_point = true;
    ie_doc_set_look(d, &l);
    CHECK(ie_doc_view_version(d, 0, 0, 0) != before);
    uint8_t c[4];
    seen(d, 50, 50, c);
    CHECK(c[2] < 200 && c[1] > 20); /* no ink is that blue */
    seen(d, 150, 150, c);
    CHECK(near8(c, tan, 6));
    CHECK(ie_doc_pick(d, 50, 50, c) && near8(c, blue, 0)); /* the document has not changed */
    l.gamut_warning = true;
    ie_doc_set_look(d, &l);
    seen(d, 50, 50, c);
    const uint8_t grey[4] = { 128, 128, 128, 255 };
    CHECK(near8(c, grey, 1));
    seen(d, 150, 150, c);
    CHECK(near8(c, tan, 6));
    /* Exposure: one stop is twice the light. */
    memset(&l, 0, sizeof l);
    l.exposure = -1;
    ie_doc_set_look(d, &l);
    seen(d, 150, 150, c);
    CHECK(abs(c[0] - 147) <= 2);
    l.exposure = 0;
    l.monitor = p3;
    ie_doc_set_look(d, &l);
    seen(d, 150, 150, c);
    CHECK(c[0] < 196 && c[0] > 180);
    uint8_t *q = malloc(N * 4);
    CHECK(ie_doc_flatten(d, q) && near8(q + (150 * W + 150) * 4, tan, 0) && !ie_doc_modified(d) == false);
    free(q);
    ie_doc_set_look(d, NULL);
    seen(d, 150, 150, c);
    CHECK(near8(c, tan, 0));
    ie_doc_free(d);
    ie_profile_unref(cmyk);
    ie_profile_unref(p3);
}

int main(void) {
    test_profiles();
    test_known();
    test_document(IE_FMT_RGBA8);
    test_document(IE_FMT_RGBA16);
    test_document(IE_FMT_RGBA32F);
    test_look();
    CHECK(ie_tile_live_count() == 0); /* no leaked tiles */
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
