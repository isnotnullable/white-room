/* SPDX-License-Identifier: MIT */
/* Blend modes, sRGB blending and clipping layers. */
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
#define NEAR(a, b, eps) (fabs((double)(a) - (double)(b)) <= (eps))

static const uint8_t WHITE[4] = { 255, 255, 255, 255 }, BLACK[4] = { 0, 0, 0, 255 }, CLEAR[4] = { 0, 0, 0, 0 };
static const uint8_t RED[4] = { 255, 0, 0, 255 }, GREEN[4] = { 0, 255, 0, 255 }, BLUE[4] = { 0, 0, 255, 255 };
static const uint8_t GREY[4] = { 128, 128, 128, 255 };

enum { W = 300, H = 270 }; /* more than one tile */

/* ---- the formulas ---- */

static void mix(ie_blend mode, bool encoded, const float b[3], const float s[3], float out[3]) {
    float d[4] = { b[0], b[1], b[2], 1 };
    const float t[4] = { s[0], s[1], s[2], 1 };
    ie_composite_row(d, t, 1, mode, 1.0f, encoded, 0);
    CHECK(d[3] == 1.0f);
    memcpy(out, d, 3 * sizeof(float));
}

static void test_formulas(void) {
    /* Worked out by hand: below 0.6, 0.2, 0.9 and on top 0.3, 0.7, 0.5. */
    static const float B[3] = { 0.6f, 0.2f, 0.9f }, S[3] = { 0.3f, 0.7f, 0.5f };
    static const struct {
        ie_blend mode;
        float want[3];
    } T[] = { { IE_BLEND_NORMAL, { 0.3f, 0.7f, 0.5f } },
              { IE_BLEND_MULTIPLY, { 0.18f, 0.14f, 0.45f } },
              { IE_BLEND_SCREEN, { 0.72f, 0.76f, 0.95f } },
              { IE_BLEND_OVERLAY, { 0.44f, 0.28f, 0.9f } },
              { IE_BLEND_DARKEN, { 0.3f, 0.2f, 0.5f } },
              { IE_BLEND_LIGHTEN, { 0.6f, 0.7f, 0.9f } },
              { IE_BLEND_COLOUR_DODGE, { 0.857143f, 0.666667f, 1 } },
              { IE_BLEND_COLOUR_BURN, { 0, 0, 0.8f } },
              { IE_BLEND_HARD_LIGHT, { 0.36f, 0.52f, 0.9f } },
              { IE_BLEND_SOFT_LIGHT, { 0.504f, 0.2992f, 0.9f } },
              { IE_BLEND_DIFFERENCE, { 0.3f, 0.5f, 0.4f } },
              { IE_BLEND_EXCLUSION, { 0.54f, 0.62f, 0.5f } },
              { IE_BLEND_LINEAR_BURN, { 0, 0, 0.4f } },
              { IE_BLEND_ADD, { 0.9f, 0.9f, 1 } },
              { IE_BLEND_VIVID_LIGHT, { 0.333333f, 0.333333f, 0.9f } },
              { IE_BLEND_LINEAR_LIGHT, { 0.2f, 0.6f, 0.9f } },
              { IE_BLEND_PIN_LIGHT, { 0.6f, 0.4f, 0.9f } },
              { IE_BLEND_HARD_MIX, { 0, 0, 1 } },
              { IE_BLEND_SUBTRACT, { 0.3f, 0, 0.4f } },
              { IE_BLEND_DIVIDE, { 1, 0.285714f, 1 } },
              { IE_BLEND_DARKER_COLOUR, { 0.6f, 0.2f, 0.9f } }, /* 0.397 against 0.558 */
              { IE_BLEND_LIGHTER_COLOUR, { 0.3f, 0.7f, 0.5f } },
              { IE_BLEND_COLOUR, { 0.139f, 0.539f, 0.339f } },
              { IE_BLEND_LUMINOSITY, { 0.736382f, 0.384891f, 1 } }, /* cut back towards its grey */
              { IE_BLEND_EXPOSURE, { 0.344609f, 0.321937f, 0.9f } },
              { IE_BLEND_SOFT_LIGHTEN, { 0.624025f, 0.705413f, 0.948768f } } };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
        float o[3];
        mix(T[i].mode, true, B, S, o);
        for (int c = 0; c < 3; c++)
            if (!NEAR(o[c], T[i].want[c], 2e-5)) {
                CHECK(!"formula");
                fprintf(stderr, "  mode %d channel %d: %.6f, not %.6f\n", (int)T[i].mode, c, (double)o[c],
                        (double)T[i].want[c]);
            }
    }
}

static float lum(const float c[3]) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

static void test_properties(void) {
    static const float V[] = { 0, 0.001f, 0.21404f, 0.5f, 0.75f, 0.999f, 1 };
    enum { N = 7 };
    const float grey[3] = { 0.5f, 0.5f, 0.5f }, white[3] = { 1, 1, 1 }, black[3] = { 0, 0, 0 };
    for (int e = 0; e < 2; e++)
        for (int i = 0; i < N * N * N; i++) {
            const float b[3] = { V[i % N], V[i / N % N], V[i / N / N] };
            float o[3];
            /* Tops that leave everything as it is. */
            static const ie_blend BY_WHITE[] = { IE_BLEND_MULTIPLY,    IE_BLEND_DARKEN, IE_BLEND_COLOUR_BURN,
                                                 IE_BLEND_LINEAR_BURN, IE_BLEND_DIVIDE, IE_BLEND_SOFT_DARKEN,
                                                 IE_BLEND_SHADE };
            static const ie_blend BY_BLACK[] = { IE_BLEND_SCREEN,    IE_BLEND_LIGHTEN,     IE_BLEND_COLOUR_DODGE,
                                                 IE_BLEND_ADD,       IE_BLEND_SUBTRACT,    IE_BLEND_DIFFERENCE,
                                                 IE_BLEND_EXCLUSION, IE_BLEND_SOFT_LIGHTEN };
            static const ie_blend BY_GREY[] = { IE_BLEND_OVERLAY,     IE_BLEND_HARD_LIGHT,   IE_BLEND_SOFT_LIGHT,
                                                IE_BLEND_VIVID_LIGHT, IE_BLEND_LINEAR_LIGHT, IE_BLEND_PIN_LIGHT,
                                                IE_BLEND_EXPOSURE,    IE_BLEND_CONTRAST };
            for (size_t k = 0; k < sizeof BY_WHITE / sizeof BY_WHITE[0]; k++) {
                mix(BY_WHITE[k], e, b, white, o);
                for (int c = 0; c < 3; c++) CHECK(NEAR(o[c], b[c], 2e-3));
            }
            for (size_t k = 0; k < sizeof BY_BLACK / sizeof BY_BLACK[0]; k++) {
                mix(BY_BLACK[k], e, b, black, o);
                for (int c = 0; c < 3; c++) CHECK(NEAR(o[c], b[c], 1e-5));
            }
            for (size_t k = 1; k < sizeof BY_GREY / sizeof BY_GREY[0]; k++) {
                mix(BY_GREY[k], e, b, grey, o);
                for (int c = 0; c < 3; c++) CHECK(NEAR(o[c], b[c], 1e-5));
            }
            /* A colour on itself keeps its look in the modes that split colours up. */
            static const ie_blend SPLIT[] = { IE_BLEND_HUE,        IE_BLEND_SATURATION, IE_BLEND_COLOUR,
                                              IE_BLEND_LUMINOSITY, IE_BLEND_TINT,       IE_BLEND_TONE };
            for (size_t k = 0; k < sizeof SPLIT / sizeof SPLIT[0]; k++) {
                mix(SPLIT[k], e, b, b, o);
                for (int c = 0; c < 3; c++) CHECK(NEAR(o[c], b[c], 3e-3));
            }
            for (int j = 0; j < N * N * N; j += 5) {
                const float s[3] = { V[j % N], V[j / N % N], V[j / N / N] };
                for (int m = 0; m < IE_BLEND_COUNT; m++) {
                    mix((ie_blend)m, e, b, s, o);
                    bool ok = true;
                    for (int c = 0; c < 3; c++) ok = ok && o[c] >= 0.0f && o[c] <= 1.0f; /* also catches NaN */
                    if (!ok) fprintf(stderr, "  mode %d: %f %f %f\n", m, (double)o[0], (double)o[1], (double)o[2]);
                    CHECK(ok);
                }
                mix(IE_BLEND_COLOUR, e, b, s, o);
                CHECK(NEAR(lum(o), lum(b), 1e-5));
                mix(IE_BLEND_TINT, e, b, black, o); /* a grey top takes the colour away */
                CHECK(NEAR(o[0], o[1], 3e-3) && NEAR(o[1], o[2], 3e-3));
            }
        }
}

static void test_dissolve(void) {
    enum { N = 256 };
    static float d[N * 4], s[N * 4];
    int on = 0, again = 0;
    for (int y = 0; y < N; y++) {
        for (int i = 0; i < N; i++) {
            d[i * 4] = d[i * 4 + 1] = d[i * 4 + 2] = 0;
            d[i * 4 + 3] = 1;
            for (int c = 0; c < 4; c++) s[i * 4 + c] = 0.5f;
        }
        ie_composite_row(d, s, N, IE_BLEND_DISSOLVE, 0.5f, false, y); /* half of half: a quarter */
        for (int i = 0; i < N; i++) {
            CHECK(d[i * 4] == 0.0f || d[i * 4] == 1.0f);
            on += d[i * 4] == 1.0f;
            again += d[i * 4] == 1.0f && i && d[i * 4 - 4] == 1.0f;
        }
    }
    CHECK(abs(on - N * N / 4) < 800 && abs(again - N * N / 16) < 600); /* even, and neighbours do not go together */
}

/* ---- documents ---- */

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
/* Largest difference, as it would show on black. */
static int worst(ie_doc *d, const uint8_t *want) {
    uint8_t *p = flat(d);
    int w = 0;
    for (size_t i = 0; i < W * H; i++)
        for (size_t c = 0; c < 4; c++) {
            const uint8_t *a = p + i * 4, *b = want + i * 4;
            const int v = c == 3 ? abs(a[3] - b[3]) : abs(a[c] * a[3] - b[c] * b[3]) / 255;
            if (v > w) w = v;
        }
    free(p);
    return w;
}
static bool px_is(ie_doc *d, int x, int y, const uint8_t want[4], int tol) {
    uint8_t p[4];
    if (!ie_doc_pick(d, x, y, p)) return false;
    if (want[3] == 0 && p[3] == 0) return true;
    for (int c = 0; c < 4; c++)
        if (abs(p[c] - want[c]) > tol) {
            fprintf(stderr, "  (%d, %d) is %d %d %d %d\n", x, y, p[0], p[1], p[2], p[3]);
            return false;
        }
    return true;
}
static ie_doc *solid(const uint8_t c[4]) {
    ie_doc *d = ie_doc_new(W, H);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", c));
    return d;
}
static void box(ie_doc *d, const char *name, int x, int y, int w, int h, const uint8_t c[4]) {
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    for (int i = 0; p && i < w * h; i++) memcpy(p + i * 4, c, 4);
    CHECK(p && ie_doc_add_image_layer(d, name, x, y, w, h, p));
    free(p);
}
static void set(ie_doc *d, int i, float opacity, ie_blend blend) {
    ie_layer_props p = *ie_doc_layer(d, i);
    p.opacity = opacity;
    p.blend = blend;
    CHECK(ie_doc_set_props(d, i, &p, NULL));
}
static void show(ie_doc *d, int i, bool on) {
    ie_layer_props p = *ie_doc_layer(d, i);
    p.visible = on;
    CHECK(ie_doc_set_props(d, i, &p, NULL));
}
static const char *name(const ie_doc *d, int i) { return ie_doc_layer(d, i)->name; }

static void test_srgb(void) {
    static const uint8_t half[4] = { 255, 255, 255, 128 }, mid[4] = { 188, 188, 188, 255 },
                         below[4] = { 90, 160, 220, 255 };
    ie_doc *d = solid(BLACK);
    box(d, "half", 0, 0, W, H, half);
    CHECK(px_is(d, 5, 5, mid, 1)); /* half of the light */
    ie_doc_mark_saved(d);
    ie_doc_set_srgb_blending(d, true);
    CHECK(ie_doc_modified(d) && px_is(d, 5, 5, GREY, 0)); /* half of the number */
    ie_doc_free(d);
    d = solid(below);
    ie_doc_set_srgb_blending(d, true);
    box(d, "grey", 0, 0, W, H, GREY);
    static const ie_blend M[] = { IE_BLEND_OVERLAY,      IE_BLEND_HARD_LIGHT, IE_BLEND_SOFT_LIGHT, IE_BLEND_VIVID_LIGHT,
                                  IE_BLEND_LINEAR_LIGHT, IE_BLEND_EXPOSURE,   IE_BLEND_CONTRAST };
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++)
        if (M[i] != IE_BLEND_OVERLAY) {
            set(d, 1, 1, M[i]);
            CHECK(px_is(d, 5, 5, below, 2));
        }
    /* An adjustment gives the same in both; only its blending differs. */
    const ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    static const uint8_t inverse[4] = { 165, 95, 35, 255 };
    show(d, 1, false);
    CHECK(ie_doc_add_adjustment(d, "Invert", &inv) && px_is(d, 5, 5, inverse, 1));
    set(d, 2, 0.5f, IE_BLEND_NORMAL);
    CHECK(px_is(d, 5, 5, GREY, 1));
    ie_doc_free(d);
}

static void test_clip(void) {
    ie_doc *d = solid(WHITE);
    uint8_t *start = flat(d);
    box(d, "base", 50, 50, 100, 100, RED);
    box(d, "a", 0, 0, 100, W < H ? W : H, BLUE);
    CHECK(!ie_doc_can_clip(d, 0) && ie_doc_can_clip(d, 2) && ie_doc_clip_base(d, 2) == -1);
    CHECK(px_is(d, 10, 10, BLUE, 0));
    CHECK(ie_doc_set_clip(d, 2, true) && ie_doc_clip_base(d, 2) == 1);
    CHECK(px_is(d, 10, 10, WHITE, 0) && px_is(d, 60, 60, BLUE, 0) && px_is(d, 120, 60, RED, 0));
    /* The base's opacity counts for both, and what is below does not show through more. */
    ie_doc_set_srgb_blending(d, true);
    set(d, 1, 0.5f, IE_BLEND_NORMAL);
    static const uint8_t half_blue[4] = { 128, 128, 255, 255 }, half_red[4] = { 255, 128, 128, 255 };
    CHECK(px_is(d, 60, 60, half_blue, 1) && px_is(d, 120, 60, half_red, 1));
    /* The clipped layer's blend mode sees the base only; the base's sees the rest. */
    set(d, 1, 1, IE_BLEND_NORMAL);
    set(d, 2, 1, IE_BLEND_ADD);
    static const uint8_t magenta[4] = { 255, 0, 255, 255 };
    CHECK(px_is(d, 60, 60, magenta, 0));
    set(d, 1, 1, IE_BLEND_DIFFERENCE);
    CHECK(px_is(d, 60, 60, GREEN, 0) && px_is(d, 10, 10, WHITE, 0));
    set(d, 1, 1, IE_BLEND_NORMAL);
    set(d, 2, 1, IE_BLEND_NORMAL);
    /* Hiding the base hides both. */
    show(d, 1, false);
    CHECK(worst(d, start) == 0);
    show(d, 1, true);

    /* A clipped adjustment changes the base only. */
    const ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    ie_doc_set_active(d, 2);
    static const uint8_t cyan[4] = { 0, 255, 255, 255 }, yellow[4] = { 255, 255, 0, 255 };
    CHECK(ie_doc_add_adjustment(d, "Invert", &inv) && px_is(d, 10, 10, BLACK, 0));
    CHECK(ie_doc_set_clip(d, 3, true) && ie_doc_clip_base(d, 3) == 1);
    CHECK(px_is(d, 10, 10, WHITE, 0) && px_is(d, 60, 60, yellow, 0) && px_is(d, 120, 60, cyan, 0));

    /* New layers go above everything clipped, not in between. */
    ie_doc_set_active(d, 1);
    box(d, "new", 0, 0, 5, 5, BLACK);
    CHECK(ie_doc_active(d) == 4 && !strcmp(name(d, 4), "new") && ie_doc_undo(d));
    ie_doc_set_active(d, 1);
    CHECK(ie_doc_duplicate_layer(d, 1) && ie_doc_active(d) == 4 && ie_doc_clip_base(d, 3) == 1 && ie_doc_undo(d));
    ie_doc_set_active(d, 2);
    CHECK(ie_doc_duplicate_layer(d, 2) && ie_doc_active(d) == 3 && ie_doc_clip_base(d, 3) == 1 && ie_doc_undo(d));

    /* Merging keeps the look. The merged layer stays a base. */
    uint8_t *look = flat(d);
    CHECK(!ie_doc_can_merge_down(d, 1)); /* the clipped ones would show on the background */
    CHECK(ie_doc_merge_down(d, 2) && ie_doc_clip_base(d, 2) == 1 && worst(d, look) <= 1 && ie_doc_undo(d) &&
          worst(d, look) == 0);

    /* Releasing one releases those above it. */
    CHECK(ie_doc_set_clip(d, 2, false) && ie_doc_clip_base(d, 2) == -1 && ie_doc_clip_base(d, 3) == -1 &&
          px_is(d, 10, 10, yellow, 0));
    CHECK(ie_doc_undo(d) && worst(d, look) == 0);
    /* So does deleting the base. */
    CHECK(ie_doc_delete_layer(d, 1) && !ie_doc_layer(d, 1)->clip && !ie_doc_layer(d, 2)->clip &&
          px_is(d, 10, 10, yellow, 0));
    CHECK(ie_doc_undo(d) && worst(d, look) == 0);

    /* Grouping the base takes the rest along; a clipped group works too. */
    CHECK(ie_doc_group_layer(d, 1, "G") && ie_doc_layer_count(d) == 5 && ie_doc_layer_first(d, 4) == 1 &&
          worst(d, look) == 0 && ie_doc_undo(d));
    CHECK(ie_doc_group_layer(d, 2, "G") && ie_doc_clip_base(d, 3) == 1 && ie_doc_clip_base(d, 4) == 1 &&
          worst(d, look) == 0);
    CHECK(ie_doc_ungroup(d, 3) && ie_doc_clip_base(d, 2) == 1 && worst(d, look) == 0);
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));

    /* The base moves with all of them. */
    ie_doc_set_active(d, 1);
    box(d, "over", 200, 200, 20, 20, GREEN);
    CHECK(ie_doc_move_layer_step(d, 1, true) && !strcmp(name(d, 1), "over") && !strcmp(name(d, 2), "base") &&
          ie_doc_clip_base(d, 4) == 2);
    CHECK(ie_doc_active(d) == 1 && ie_doc_move_layer_step(d, 1, true) &&
          ie_doc_active(d) == 4); /* past all of them at once */
    CHECK(ie_doc_move_layer_step(d, 4, false) && ie_doc_active(d) == 1 && !strcmp(name(d, 1), "over"));
    CHECK(ie_doc_move_layer_step(d, 2, false) && !strcmp(name(d, 1), "base") && ie_doc_clip_base(d, 3) == 1);
    /* A clipped layer moves among the others, then is released at either end. */
    CHECK(ie_doc_move_layer_step(d, 2, true) && !strcmp(name(d, 3), "a") && ie_doc_clip_base(d, 3) == 1 &&
          ie_doc_clip_base(d, 2) == 1);
    CHECK(ie_doc_move_layer_step(d, 3, true) && !strcmp(name(d, 3), "a") && ie_doc_clip_base(d, 3) == -1 &&
          ie_doc_undo(d));
    CHECK(ie_doc_move_layer_step(d, 2, false) && !strcmp(name(d, 1), "Invert") && ie_doc_clip_base(d, 1) == -1 &&
          ie_doc_clip_base(d, 3) == 2);
    free(look);
    free(start);
    ie_doc_free(d);
}

static void test_clip_merge(void) {
    static const uint8_t soft[4] = { 40, 200, 90, 120 }, base[4] = { 220, 60, 30, 200 };
    for (int e = 0; e < 2; e++) {
        ie_doc *d = solid(GREY);
        ie_doc_set_srgb_blending(d, e);
        box(d, "base", 50, 50, 220, 100, base);
        box(d, "a", 0, 0, 100, 200, soft);
        box(d, "b", 60, 20, 200, 60, soft);
        set(d, 1, 0.7f, IE_BLEND_MULTIPLY);
        set(d, 2, 0.9f, IE_BLEND_SCREEN);
        CHECK(ie_doc_set_clip(d, 2, true) && ie_doc_set_clip(d, 3, true));
        uint8_t *look = flat(d);
        CHECK(!ie_doc_can_merge_down(d, 3)); /* `a` is not plain */
        for (int i = 0; i < 2; i++) CHECK(ie_doc_merge_down(d, 2) && worst(d, look) <= 2);
        CHECK(ie_doc_layer_count(d) == 2 && ie_doc_layer(d, 1)->blend == IE_BLEND_MULTIPLY);
        free(look);
        ie_doc_free(d);
    }
}

/* Texture channels are apart from each other. */
static void test_clip_channels(void) {
    ie_doc *d = solid(WHITE);
    box(d, "[roughness] r", 0, 0, 50, 50, GREY);
    CHECK(!ie_doc_can_clip(d, 1));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.clip = true;
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && ie_doc_clip_base(d, 1) == -1);
    ie_doc_set_view_channel(d, IE_CH_ROUGHNESS);
    CHECK(px_is(d, 10, 10, GREY, 0));
    ie_doc_free(d);
}

/* ---- files ---- */

/* `exact`: the file can say everything the document holds. */
static ie_doc *again(ie_doc *d, ie_file_kind kind, bool exact) {
    ie_buf b;
    memset(&b, 0, sizeof b);
    char err[200] = "";
    bool simplified = true, whole = false;
    CHECK(ie_io_encode(d, kind, &b, &whole, err, sizeof err) && whole == exact);
    ie_doc *e = ie_io_decode(b.data, b.len, NULL, &simplified, err, sizeof err);
    CHECK(e && simplified == !exact && !err[0] == exact);
    ie_buf_free(&b);
    return e;
}

/* Soft and hard edges in many colours, all blend modes, clipping to layers and groups. */
static ie_doc *rich(int first_mode, int modes) {
    ie_doc *d = solid(GREY);
    uint8_t *p = malloc(W * H * 4);
    for (int i = 0; p && i < modes; i++) {
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                uint8_t *o = p + (y * W + x) * 4;
                o[0] = (uint8_t)(x * (i + 3));
                o[1] = (uint8_t)(y * (i + 2) + 40);
                o[2] = (uint8_t)((x + y) / 2 + i * 50);
                o[3] = (uint8_t)((x / 40 + i) % 3 == 0 ? 0 : (x / 40 + i) % 3 == 1 ? 255 : y);
            }
        ie_layer_props q;
        memset(&q, 0, sizeof q);
        snprintf(q.name, sizeof q.name, "Mode %d", first_mode + i);
        q.visible = true;
        q.opacity = i % 4 == 3 ? 0.6f : 1.0f;
        q.blend = (ie_blend)(first_mode + i);
        q.clip = i % 3 != 0;
        CHECK(ie_doc_load_layer(d, &q, 0, 0, W, H, p));
    }
    free(p);
    return d;
}

static void test_files(void) {
    for (int e = 0; e < 2; e++)
        for (int m = 0; m < IE_BLEND_COUNT; m += 7) {
            const int n = m + 7 < IE_BLEND_COUNT ? 7 : IE_BLEND_COUNT - m;
            ie_doc *d = rich(m, n);
            ie_doc_set_srgb_blending(d, e);
            ie_doc_set_active(d, ie_doc_layer_count(d) - 1);
            if (n > 4) CHECK(ie_doc_group_layer(d, 4, "Group")); /* a base with one clipped on it, m + 3 */
            uint8_t *look = flat(d);
            ie_doc *files[3] = { again(d, IE_FILE_ORA, true), NULL, NULL };
            /* A PSD has no names for our own modes and gets a picture of the original look instead. */
            const bool whole = m + n <= IE_BLEND_SOFT_DARKEN;
            files[1] = again(d, IE_FILE_PSD, whole);
            ie_doc *far = ie_doc_to_infinite(d);
            ie_view_resize(far, W, H);
            ie_view_home(far);
            files[2] = again(far, IE_FILE_IEM, true);
            for (int k = 0; k < 3; k++) {
                ie_doc *f = files[k];
                if (!f) continue;
                if (k != 1 || whole)
                    CHECK(ie_doc_srgb_blending(f) == (bool)e && ie_doc_layer_count(f) == ie_doc_layer_count(d));
                for (int i = 0; i < ie_doc_layer_count(d) && i < ie_doc_layer_count(f); i++) {
                    CHECK(ie_doc_layer(f, i)->clip == ie_doc_layer(d, i)->clip);
                    if (k != 1 || ie_doc_layer(d, i)->blend < IE_BLEND_SOFT_DARKEN)
                        CHECK(ie_doc_layer(f, i)->blend == ie_doc_layer(d, i)->blend);
                }
                if (k < 2 && (k == 0 || whole)) CHECK(worst(f, look) <= 1);
            }
            /* The same picture on an infinite canvas. */
            uint8_t tile[256 * 256 * 4];
            CHECK(ie_node_render(far, ie_node_step(far, ie_doc_view(far)->node, 1, 1),
                                 tile)); /* the start is in the middle of the view */
            for (size_t y = 0; y < 256; y++) CHECK(!memcmp(tile + y * 256 * 4, look + y * W * 4, 200 * 4));
            for (int i = 0; i < 2; i++) ie_doc_free(files[i]);
            ie_doc_free(files[2]);
            ie_doc_free(far);
            ie_doc_free(d);
            free(look);
        }
}

/* ---- random edits ---- */

static uint32_t g_rand = 12345;
static int rnd(int n) {
    g_rand = g_rand * 1664525u + 1013904223u;
    return (int)((g_rand >> 8) % (uint32_t)n);
}

static void test_random(void) {
    const ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    int merged = 0, clipped = 0;
    for (int round = 0; round < 12; round++) {
        ie_doc *d = solid(round % 3 ? GREY : CLEAR);
        ie_doc_set_srgb_blending(d, round & 1);
        for (int step = 0; step < 60; step++) {
            const int n = ie_doc_layer_count(d), i = rnd(n);
            uint8_t *before = flat(d);
            bool same = false, done = false;
            uint8_t c[4] = { (uint8_t)rnd(256), (uint8_t)rnd(256), (uint8_t)rnd(256),
                             (uint8_t)(rnd(2) ? 255 : rnd(256)) };
            ie_doc_set_active(d, i);
            switch (n > 9 ? 9 : rnd(12)) {
            case 0:
            case 1:
                box(d, "box", rnd(200), rnd(200), 20 + rnd(200), 20 + rnd(200), c);
                done = true;
                break;
            case 2:
            case 3:
                done = ie_doc_can_clip(d, i) && !ie_doc_layer(d, i)->clip && ie_doc_set_clip(d, i, true);
                clipped += done;
                break;
            case 4: done = ie_doc_move_layer_step(d, i, true); break;
            case 5: done = ie_doc_move_layer_step(d, i, false); break;
            case 6: done = ie_doc_group_layer(d, i, "group"); break;
            case 7: done = ie_doc_ungroup(d, i); break;
            case 8: done = ie_doc_duplicate_layer(d, i); break;
            case 9: done = ie_doc_delete_layer(d, i); break;
            case 10: done = ie_doc_add_adjustment(d, "invert", &inv); break;
            default:
                /* Only modes in which 8-bit rounding stays small. */
                if (ie_doc_layer_kind(d, i) != IE_LAYER_ADJUST && rnd(2)) {
                    ie_layer_props p = *ie_doc_layer(d, i);
                    p.opacity = p.opacity < 1 ? 1 : 0.5f;
                    if (rnd(2)) p.blend = p.blend ? IE_BLEND_NORMAL : IE_BLEND_MULTIPLY;
                    done = ie_doc_set_props(d, i, &p, NULL);
                } else if (ie_doc_merge_down(d, i)) {
                    same = done = true;
                    merged++;
                }
                break;
            }
            if (same && worst(d, before) > 4) {
                fprintf(stderr, "  round %d step %d: %d\n", round, step, worst(d, before));
                CHECK(!"merging changed the picture");
            }
            /* The parts of the view that were kept must equal a fresh one. */
            uint8_t *now = flat(d);
            ie_doc_set_srgb_blending(d, !(round & 1));
            ie_doc_set_srgb_blending(d, round & 1);
            CHECK(worst(d, now) == 0);
            if (done) CHECK(ie_doc_undo(d) && worst(d, before) == 0 && ie_doc_redo(d) && worst(d, now) == 0);
            if (step % 20 == 19) {
                ie_doc *e = again(d, IE_FILE_ORA, true);
                CHECK(e && worst(e, now) <= 1);
                ie_doc_free(e);
            }
            free(now);
            free(before);
        }
        ie_doc_free(d);
    }
    CHECK(merged > 3 && clipped > 20);
}

int main(void) {
    test_formulas();
    test_properties();
    test_dissolve();
    test_srgb();
    test_clip();
    test_clip_merge();
    test_clip_channels();
    test_files();
    test_random();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
