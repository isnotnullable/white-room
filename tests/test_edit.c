/* SPDX-License-Identifier: MIT */
/* Groups, masks, adjustments, selections, geometry, gradients and text. */
#include "ie/ie_histogram.h"
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_font.h"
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

static const uint8_t WHITE[4] = { 255, 255, 255, 255 }, BLACK[4] = { 0, 0, 0, 255 }, CLEAR[4] = { 0, 0, 0, 0 };
static const uint8_t RED[4] = { 255, 0, 0, 255 }, GREEN[4] = { 0, 255, 0, 255 }, BLUE[4] = { 0, 0, 255, 255 };

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
static int worst(ie_doc *d, const uint8_t *want) {
    uint8_t *p = flat(d);
    int w = 0;
    for (size_t i = 0; i < (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4; i++)
        if (abs(p[i] - want[i]) > w) w = abs(p[i] - want[i]);
    free(p);
    return w;
}
static bool px_is(ie_doc *d, int x, int y, const uint8_t want[4], int tol) {
    uint8_t p[4];
    if (!ie_doc_pick(d, x, y, p)) return false;
    for (int c = 0; c < 4; c++)
        if (abs(p[c] - want[c]) > tol) {
            fprintf(stderr, "  (%d, %d) is %d %d %d %d\n", x, y, p[0], p[1], p[2], p[3]);
            return false;
        }
    return true;
}
static ie_doc *solid(int w, int h, const uint8_t c[4]) {
    ie_doc *d = ie_doc_new(w, h);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", c));
    return d;
}
/* A layer with one filled rectangle. */
static void box(ie_doc *d, const char *name, int x, int y, int w, int h, const uint8_t c[4]) {
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    for (int i = 0; p && i < w * h; i++) memcpy(p + i * 4, c, 4);
    CHECK(p && ie_doc_add_image_layer(d, name, x, y, w, h, p));
    free(p);
}
static int sel_at(const ie_doc *d, int x, int y) {
    const ie_tile_store *s = ie_doc_selection(d);
    const ie_tile *t = s ? ie_tile_store_get(s, ie_key(0, x / 256, y / 256)) : NULL;
    return t ? ((const uint8_t *)ie_tile_data(t))[y % 256 * 256 + x % 256] : 0;
}
static double sel_area(const ie_doc *d) {
    double a = 0;
    for (int y = 0; y < ie_doc_height(d); y++)
        for (int x = 0; x < ie_doc_width(d); x++) a += sel_at(d, x, y) / 255.0;
    return a;
}
static void set(ie_doc *d, int i, float opacity, ie_blend blend, bool pass) {
    ie_layer_props p = *ie_doc_layer(d, i);
    p.opacity = opacity;
    p.blend = blend;
    p.pass_through = pass;
    CHECK(ie_doc_set_props(d, i, &p, NULL));
}

/* Undo everything, compare, redo everything, compare. */
static void round_trip(ie_doc *d, const uint8_t *start, int w, int h) {
    const int nw = ie_doc_width(d), nh = ie_doc_height(d);
    uint8_t *now = flat(d);
    int n = 0;
    while (ie_doc_undo(d)) n++;
    CHECK(ie_doc_width(d) == w && ie_doc_height(d) == h && !ie_doc_modified(d));
    if (ie_doc_width(d) == w && ie_doc_height(d) == h) CHECK(worst(d, start) == 0);
    while (n--) CHECK(ie_doc_redo(d));
    CHECK(ie_doc_width(d) == nw && ie_doc_height(d) == nh);
    if (ie_doc_width(d) == nw && ie_doc_height(d) == nh) CHECK(worst(d, now) == 0);
    free(now);
}

static void test_groups(void) {
    ie_doc *d = solid(300, 280, WHITE);
    uint8_t *start = flat(d);
    box(d, "red", 0, 0, 100, 100, RED);
    box(d, "blue", 50, 0, 100, 100, BLUE);
    CHECK(ie_doc_group_layer(d, 2, "G") && ie_doc_layer_count(d) == 4);
    CHECK(ie_doc_layer_kind(d, 3) == IE_LAYER_GROUP && ie_doc_layer_depth(d, 2) == 1 && ie_doc_active(d) == 3);
    /* Red goes up into the group from below. */
    CHECK(ie_doc_move_layer_step(d, 1, true) && ie_doc_layer_depth(d, 1) == 1 && ie_doc_layer_first(d, 3) == 1);
    CHECK(ie_doc_active(d) == 3);
    /* Isolated at half opacity: the overlap shows blue only, not red through it. */
    set(d, 3, 0.5f, IE_BLEND_NORMAL, false);
    const uint8_t half_blue[4] = { 188, 188, 255, 255 }, half_red[4] = { 255, 188, 188, 255 };
    CHECK(px_is(d, 75, 50, half_blue, 1) && px_is(d, 25, 50, half_red, 1) && px_is(d, 200, 200, WHITE, 0));
    set(d, 3, 0.5f, IE_BLEND_NORMAL, true);
    CHECK(px_is(d, 75, 50, half_blue, 1) && px_is(d, 25, 50, half_red, 1));
    /* A multiply child sees the background only in a pass-through group. */
    set(d, 3, 1, IE_BLEND_NORMAL, true);
    set(d, 1, 1, IE_BLEND_MULTIPLY, false);
    const uint8_t cyan[4] = { 0, 255, 255, 255 };
    ie_doc *e = solid(64, 64, cyan);
    box(e, "red", 0, 0, 64, 64, RED);
    CHECK(ie_doc_group_layer(e, 1, "G"));
    set(e, 1, 1, IE_BLEND_MULTIPLY, false);
    CHECK(px_is(e, 5, 5, BLACK, 0));
    set(e, 2, 1, IE_BLEND_NORMAL, false);
    CHECK(px_is(e, 5, 5, RED, 0));
    ie_doc_free(e);
    /* Walk the red layer out of the bottom and back over the top. */
    CHECK(ie_doc_move_layer_step(d, 1, false) && ie_doc_layer_depth(d, 1) == 0);
    CHECK(ie_doc_move_layer_step(d, 1, true) && ie_doc_move_layer_step(d, 1, true) && ie_doc_layer_depth(d, 2) == 1);
    CHECK(!strcmp(ie_doc_layer(d, 2)->name, "red"));
    CHECK(ie_doc_move_layer_step(d, 2, true) && ie_doc_layer_depth(d, 3) == 0 &&
          !strcmp(ie_doc_layer(d, 3)->name, "red"));
    CHECK(!ie_doc_move_layer_step(d, 3, true));
    CHECK(ie_doc_move_layer_step(d, 3, false) && ie_doc_layer_depth(d, 2) == 1 &&
          !strcmp(ie_doc_layer(d, 2)->name, "red"));
    /* Whole groups: duplicate, move, merge, ungroup, delete. */
    ie_doc_set_active(d, 3);
    CHECK(ie_doc_duplicate_layer(d, 3) && ie_doc_layer_count(d) == 7 && ie_doc_active(d) == 6 &&
          ie_doc_layer_first(d, 6) == 4);
    CHECK(ie_doc_move_layer_step(d, 6, false) && ie_doc_layer_first(d, 5) == 3 &&
          ie_doc_layer_depth(d, 5) == 1); /* into the other */
    CHECK(ie_doc_layer_first(d, 6) == 1 && ie_doc_active(d) == 5);
    uint8_t *look = flat(d);
    CHECK(ie_doc_ungroup(d, 5) && ie_doc_layer_count(d) == 6 && worst(d, look) == 0);
    set(d, 2, 1, IE_BLEND_NORMAL, false);
    set(d, 4, 1, IE_BLEND_NORMAL, false);
    free(look);
    look = flat(d);
    CHECK(ie_doc_merge_group(d, 5) && ie_doc_layer_count(d) == 2 && worst(d, look) <= 1);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 6 && ie_doc_delete_layer(d, 5) && ie_doc_layer_count(d) == 1 &&
          worst(d, start) == 0);
    CHECK(ie_doc_undo(d) && ie_doc_flatten_layers(d) && ie_doc_is_flat(d) && worst(d, look) <= 1);
    CHECK(!ie_doc_delete_layer(d, 0));
    /* New layers go inside a selected group; empty groups are harmless. */
    CHECK(ie_doc_add_group(d, "E") && ie_doc_active(d) == 1 && worst(d, look) <= 1);
    CHECK(ie_doc_add_layer(d, "in") && ie_doc_active(d) == 1 && ie_doc_layer_depth(d, 1) == 1 &&
          ie_doc_layer_kind(d, 2) == IE_LAYER_GROUP);
    round_trip(d, start, 300, 280);
    free(look);
    free(start);
    ie_doc_free(d);
}

static void test_masks(void) {
    ie_doc *d = solid(400, 300, WHITE);
    uint8_t *start = flat(d);
    box(d, "red", 0, 0, 400, 300, RED);
    CHECK(ie_doc_target(d) == IE_TARGET_PIXELS);
    CHECK(ie_doc_select_rect(d, 100, 100, 300, 200, IE_SEL_REPLACE));
    CHECK(ie_doc_add_mask(d, 1, IE_MASK_FROM_SELECTION) && ie_doc_target(d) == IE_TARGET_MASK);
    CHECK(px_is(d, 150, 150, RED, 0) && px_is(d, 50, 50, WHITE, 0) && px_is(d, 299, 199, RED, 0) &&
          px_is(d, 300, 200, WHITE, 0));
    CHECK(ie_doc_select_none(d));
    /* Paint on the mask: white shows, black and the eraser hide. */
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 20;
    b.hardness = 1;
    b.opacity = 1;
    memset(b.rgb, 255, 3);
    CHECK(ie_doc_stroke_begin(d, &b, 50, 50, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 50, 50, RED, 0));
    memset(b.rgb, 0, 3);
    CHECK(ie_doc_stroke_begin(d, &b, 150, 150, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 150, 150, WHITE, 0));
    b.erase = true;
    CHECK(ie_doc_stroke_begin(d, &b, 200, 150, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 200, 150, WHITE, 0));
    CHECK(ie_doc_fill(d, 10, 10, WHITE, 5) && px_is(d, 10, 10, RED, 0) && px_is(d, 150, 150, WHITE, 0));
    CHECK(ie_doc_undo(d));
    uint8_t *look = flat(d);
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.mask_off = true;
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && px_is(d, 10, 10, RED, 0) && ie_doc_undo(d));
    CHECK(ie_doc_invert_mask(d, 1) && px_is(d, 10, 10, RED, 0) && ie_doc_undo(d));
    /* Applying, and merging, keep the look. */
    CHECK(ie_doc_remove_mask(d, 1, true) && worst(d, look) == 0 && !ie_doc_has_mask(d, 1) && ie_doc_undo(d));
    CHECK(ie_doc_merge_down(d, 1) && worst(d, look) <= 1 && ie_doc_undo(d));
    CHECK(ie_doc_remove_mask(d, 1, false) && px_is(d, 10, 10, RED, 0));
    CHECK(ie_doc_add_mask(d, 1, IE_MASK_HIDE_ALL) && worst(d, start) == 0);
    round_trip(d, start, 400, 300);
    free(look);
    free(start);
    ie_doc_free(d);
}

static void test_adjust(void) {
    const uint8_t c[4] = { 200, 100, 50, 255 };
    ie_doc *d = solid(300, 100, c);
    uint8_t *start = flat(d);
    /* Every default leaves the picture alone, except those with a visible job. */
    for (int t = 0; t < IE_ADJUST_COUNT; t++) {
        ie_adjust a = ie_adjust_default((ie_adjust_type)t), k = ie_adjust_clean(&a);
        CHECK(!memcmp(&a, &k, sizeof a));
        CHECK(ie_doc_add_adjustment(d, "A", &a) && ie_doc_target(d) == IE_TARGET_NONE);
        if (t <= IE_ADJUST_HUE) CHECK(worst(d, start) <= 1);
        CHECK(ie_doc_undo(d));
    }
    ie_adjust a = ie_adjust_default(IE_ADJUST_INVERT);
    const uint8_t inv[4] = { 55, 155, 205, 255 };
    CHECK(ie_doc_select_rect(d, 0, 0, 150, 100, IE_SEL_REPLACE));
    CHECK(ie_doc_add_adjustment(d, "Invert", &a) && ie_doc_has_mask(d, 1));
    CHECK(px_is(d, 100, 50, inv, 1) && px_is(d, 200, 50, c, 0) && ie_doc_target(d) == IE_TARGET_MASK);
    uint8_t *look = flat(d);
    CHECK(ie_doc_merge_down(d, 1) && worst(d, look) <= 1 && ie_doc_undo(d) && ie_doc_undo(d));
    a = ie_adjust_default(IE_ADJUST_HUE);
    a.v[0] = 120;
    CHECK(ie_doc_add_adjustment(d, "Hue", &a)); /* red turns towards green; still masked by the selection */
    const uint8_t turned[4] = { 50, 200, 100, 255 };
    CHECK(px_is(d, 100, 50, turned, 1));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.adjust = ie_adjust_default(IE_ADJUST_HUE);
    p.adjust.v[1] = -1;
    CHECK(ie_doc_preview_props(d, 1, &p));
    ie_doc_commit_preview(d, "Edit adjustment");
    const uint8_t grey[4] = { 125, 125, 125, 255 };
    CHECK(px_is(d, 100, 50, grey, 1));
    p.adjust = ie_adjust_default(IE_ADJUST_CURVES);
    p.adjust.npts = 3;
    p.adjust.px[1] = 0.5f;
    p.adjust.py[1] = 0.8f;
    p.adjust.px[2] = p.adjust.py[2] = 1;
    CHECK(ie_doc_set_props(d, 1, &p, NULL));
    uint8_t q[4];
    CHECK(ie_doc_pick(d, 100, 50, q) && q[0] > 200 && q[1] > 100 && q[2] > 50);
    p.adjust = ie_adjust_default(IE_ADJUST_THRESHOLD);
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && ie_doc_pick(d, 100, 50, q) && (q[0] == 0 || q[0] == 255));
    p.adjust.v[0] = NAN;
    p.adjust.type = 99;
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && ie_doc_layer(d, 1)->adjust.type == 0);
    round_trip(d, start, 300, 100);
    free(look);
    free(start);
    ie_doc_free(d);
}

/* One colour (sRGB bytes) through one adjustment. */
static void through(const ie_adjust *a, int r, int g, int b, int out[3]) {
    ie_adjust_prog *p = ie_adjust_prepare(a);
    float px[4] = { ie_srgb_to_linear((float)r / 255), ie_srgb_to_linear((float)g / 255),
                    ie_srgb_to_linear((float)b / 255), 1 };
    CHECK(p != NULL);
    if (!p) return;
    ie_adjust_span(p, px, 1, NULL, 1, IE_BLEND_NORMAL);
    for (int c = 0; c < 3; c++) out[c] = (int)(ie_linear_to_srgb(px[c]) * 255 + 0.5f);
    ie_adjust_free(p);
}
static bool gives(const ie_adjust *a, int r, int g, int b, int er, int eg, int eb) {
    int o[3] = { -9, -9, -9 };
    through(a, r, g, b, o);
    const bool ok = abs(o[0] - er) <= 1 && abs(o[1] - eg) <= 1 && abs(o[2] - eb) <= 1;
    if (!ok) fprintf(stderr, "type %d: %d %d %d gave %d %d %d\n", a->type, r, g, b, o[0], o[1], o[2]);
    return ok;
}

static void test_colour_adjustments(void) {
    int o[3];
    /* These leave every colour alone until a setting is changed. */
    static const ie_adjust_type STILL[] = { IE_ADJUST_BALANCE, IE_ADJUST_VIBRANCE, IE_ADJUST_EXPOSURE,
                                            IE_ADJUST_WHITE,   IE_ADJUST_MIXER,    IE_ADJUST_SELECTIVE };
    for (size_t i = 0; i < sizeof STILL / sizeof STILL[0]; i++) {
        const ie_adjust a = ie_adjust_default(STILL[i]);
        CHECK(gives(&a, 200, 100, 50, 200, 100, 50) && gives(&a, 3, 2, 1, 3, 2, 1));
    }
    ie_adjust a = ie_adjust_default(IE_ADJUST_BALANCE);
    a.v[3] = 0.5f; /* midtones towards red, as bright as before */
    through(&a, 128, 128, 128, o);
    CHECK(o[0] > 150 && o[1] < 128 && o[2] < 128 && abs((o[0] * 54 + o[1] * 183 + o[2] * 19) / 256 - 128) <= 1);
    CHECK(gives(&a, 0, 0, 0, 0, 0, 0) && gives(&a, 255, 255, 255, 255, 255, 255));

    a = ie_adjust_default(IE_ADJUST_VIBRANCE);
    a.v[1] = -1;
    CHECK(gives(&a, 200, 100, 50, 118, 118, 118));
    a.v[1] = 0;
    a.v[0] = 1; /* dull colours gain more than strong ones */
    int dull[3];
    through(&a, 140, 120, 120, dull);
    through(&a, 230, 30, 30, o);
    CHECK(dull[0] - dull[1] > 30 && (o[0] - o[1]) * 20 < 200 * (dull[0] - dull[1]));

    a = ie_adjust_default(IE_ADJUST_EXPOSURE);
    a.v[0] = 1; /* twice the light: 0.5 linear is sRGB 188 */
    CHECK(gives(&a, 137, 137, 137, 188, 188, 188) && gives(&a, 255, 255, 255, 255, 255, 255));

    a = ie_adjust_default(IE_ADJUST_WHITE);
    a.v[0] = 0.5f;
    through(&a, 128, 128, 128, o);
    CHECK(o[0] > 128 && o[2] < 128);

    a = ie_adjust_default(IE_ADJUST_MONO);
    CHECK(gives(&a, 255, 0, 0, 54, 54, 54) && gives(&a, 0, 0, 255, 18, 18, 18) && gives(&a, 90, 90, 90, 90, 90, 90));
    a.v[0] = 1;
    CHECK(gives(&a, 200, 0, 0, 200, 200, 200));
    a.v[7] = 1;
    through(&a, 90, 90, 90, o);
    CHECK(o[0] > o[1] && o[1] > o[2]); /* tinted like sepia */

    a = ie_adjust_default(IE_ADJUST_FILTER);
    through(&a, 128, 128, 128, o);
    CHECK(o[0] > o[1] && o[1] > o[2]);
    a.v[3] = 0;
    CHECK(gives(&a, 128, 100, 90, 128, 100, 90));

    a = ie_adjust_default(IE_ADJUST_MIXER);
    a.v[0] = 0;
    a.v[2] = 1; /* red out from blue */
    CHECK(gives(&a, 200, 100, 50, 50, 100, 50));
    a.v[12] = 1;
    CHECK(gives(&a, 200, 100, 50, 50, 50, 50));

    a = ie_adjust_default(IE_ADJUST_SELECTIVE);
    a.v[0] = 1; /* cyan in the reds */
    a.v[36] = 1;
    CHECK(gives(&a, 255, 0, 0, 0, 0, 0) && gives(&a, 0, 255, 0, 0, 255, 0) && gives(&a, 128, 128, 128, 128, 128, 128));
    a = ie_adjust_default(IE_ADJUST_SELECTIVE);
    a.v[7 * 4 + 3] = 0.5f; /* black in the neutrals */
    a.v[36] = 1;
    CHECK(gives(&a, 128, 128, 128, 1, 1, 1) && gives(&a, 255, 255, 255, 255, 255, 255));

    a = ie_adjust_default(IE_ADJUST_GRADIENT);
    CHECK(gives(&a, 255, 0, 0, 54, 54, 54));
    a.v[24] = 1;
    CHECK(gives(&a, 0, 0, 0, 255, 255, 255));
    a.v[24] = 0;
    a.npts = 3;
    a.px[1] = 1; /* out of order: black to blue at 1, red at 0.5 */
    a.px[2] = 0.5f;
    for (int i = 3; i < 9; i++) a.v[i] = 0;
    a.v[5] = 1;
    a.v[6] = 1;
    const ie_adjust sorted = ie_adjust_clean(&a);
    CHECK(sorted.px[1] == 0.5f && sorted.v[3] == 1 && sorted.v[8] == 1 && gives(&a, 255, 255, 255, 0, 0, 255));
}

/* Every type with its settings changed, so that files have something to lose. */
static ie_adjust busy(ie_adjust_type t) {
    ie_adjust a = ie_adjust_default(t);
    for (int i = 0; i < IE_ADJUST_VALUES; i++) a.v[i] += (float)(i % 5) * 0.11f;
    if (t == IE_ADJUST_GRADIENT) {
        a.npts = 3;
        a.px[1] = 0.25f;
        a.px[2] = 1;
    }
    return ie_adjust_clean(&a);
}

static void test_adjustment_files(void) {
    static const ie_file_kind TYPES[] = { IE_FILE_IEM, IE_FILE_ORA, IE_FILE_PSD };
    const uint8_t c[4] = { 200, 100, 50, 255 };
    for (size_t f = 0; f < sizeof TYPES / sizeof TYPES[0]; f++) {
        ie_doc *d = solid(64, 64, c);
        for (int t = IE_ADJUST_BALANCE; t < IE_ADJUST_COUNT; t++) {
            const ie_adjust a = busy((ie_adjust_type)t);
            CHECK(ie_doc_add_adjustment(d, "A", &a));
        }
        if (TYPES[f] == IE_FILE_IEM) { /* the project file of infinite canvases */
            ie_doc *wide = ie_doc_to_infinite(d);
            CHECK(wide != NULL);
            if (wide) {
                ie_doc_free(d);
                d = wide;
            }
        }
        ie_buf b;
        memset(&b, 0, sizeof b);
        bool whole = true, simplified = true;
        char err[200] = "";
        CHECK(ie_io_encode(d, TYPES[f], &b, &whole, NULL, 0) && whole == (TYPES[f] != IE_FILE_PSD));
        ie_doc *e = ie_io_decode(b.data, b.len, NULL, &simplified, err, sizeof err);
        CHECK(e && ie_doc_layer_count(e) == ie_doc_layer_count(d));
        for (int i = 1; e && i < ie_doc_layer_count(e) && i < ie_doc_layer_count(d); i++) {
            const ie_adjust *x = &ie_doc_layer(d, i)->adjust, *y = &ie_doc_layer(e, i)->adjust;
            bool same = x->type == y->type && x->npts == y->npts;
            for (int k = 0; k < IE_ADJUST_VALUES; k++) same = same && fabsf(x->v[k] - y->v[k]) < 1e-4f;
            for (int k = 0; k < IE_CURVE_MAX; k++) same = same && fabsf(x->px[k] - y->px[k]) < 1e-4f;
            CHECK(same);
        }
        ie_doc_free(e);
        ie_buf_free(&b);
        ie_doc_free(d);
    }
}

static void test_histogram(void) {
    const uint8_t c[4] = { 200, 100, 50, 255 };
    ie_doc *d = solid(2000, 1500, c);
    ie_histogram *h = (ie_histogram *)calloc(1, sizeof *h);
    int steps = 0;
    while (!ie_histogram_step(h, d, 4) && steps < 1000) steps++;
    CHECK(steps > 0 && steps < 1000 && h->serial == 1);
    CHECK(h->r[200] > 100000 && h->g[100] == h->r[200] && h->b[50] == h->r[200] && h->r[199] == 0);
    CHECK(ie_histogram_step(h, d, 4) && h->serial == 1); /* nothing to do */
    const ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    CHECK(ie_doc_add_adjustment(d, "Invert", &inv));
    for (steps = 0; !ie_histogram_step(h, d, 64) && steps < 1000; steps++) {}
    CHECK(h->serial == 2 && h->r[55] > 100000 && h->r[200] == 0);
    free(h);
    ie_doc_free(d);
}

static void test_selection(void) {
    ie_doc *d = solid(600, 500, WHITE);
    CHECK(ie_doc_select_rect(d, 10, 20, 110, 70, IE_SEL_REPLACE) && fabs(sel_area(d) - 5000) < 0.01);
    CHECK(!ie_doc_modified(d) && ie_doc_can_undo(d)); /* selecting is no change to save */
    CHECK(ie_doc_select_rect(d, 60, 20, 160, 70, IE_SEL_ADD) && fabs(sel_area(d) - 7500) < 0.01);
    CHECK(ie_doc_select_rect(d, 0, 0, 60, 500, IE_SEL_SUBTRACT) && fabs(sel_area(d) - 5000) < 0.01);
    CHECK(ie_doc_select_rect(d, 0, 0, 110, 500, IE_SEL_INTERSECT) && fabs(sel_area(d) - 2500) < 0.01);
    int b[4];
    CHECK(ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && b[0] == 60 && b[1] == 20 && b[2] == 110 &&
          b[3] == 70);
    CHECK(ie_doc_select_invert(d) && fabs(sel_area(d) - (300000 - 2500)) < 0.01);
    CHECK(ie_doc_select_rect(d, 60, 20, 110, 70, IE_SEL_INTERSECT) && !ie_doc_has_selection(d)); /* nothing left */
    CHECK(ie_doc_undo(d) && ie_doc_has_selection(d));
    CHECK(ie_doc_select_ellipse(d, 100, 100, 500, 300, IE_SEL_REPLACE));
    CHECK(fabs(sel_area(d) - 3.14159265 * 200 * 100) < 60 && sel_at(d, 300, 200) == 255 && sel_at(d, 101, 101) == 0);
    const double tri[6] = { 10, 10, 210, 10, 10, 210 };
    CHECK(ie_doc_select_polygon(d, tri, 3, IE_SEL_REPLACE) && fabs(sel_area(d) - 20000) < 20);
    const double wild[8] = { -1e6, -1e6, 1e6, -1e6, 1e6, 1e6, -1e6, 1e6 }, bad[6] = { 0, 0, NAN, 5, 1, 1 };
    CHECK(ie_doc_select_polygon(d, wild, 4, IE_SEL_REPLACE) && fabs(sel_area(d) - 300000) < 0.01);
    CHECK(!ie_doc_select_polygon(d, bad, 3, IE_SEL_REPLACE));
    /* Grow and shrink by true distance. */
    CHECK(ie_doc_select_rect(d, 200, 200, 300, 300, IE_SEL_REPLACE) && ie_doc_select_grow(d, 20));
    CHECK(sel_at(d, 181, 250) == 255 && sel_at(d, 178, 250) == 0 && sel_at(d, 182, 182) == 0 &&
          sel_at(d, 189, 189) == 255);
    CHECK(ie_doc_select_grow(d, -20) && ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) &&
          abs(b[0] - 200) <= 1 && abs(b[2] - 300) <= 1);
    CHECK(ie_doc_select_all(d) && ie_doc_select_grow(d, -5) &&
          fabs(sel_area(d) - 300000) < 0.01); /* no border from the canvas edge */
    CHECK(ie_doc_select_rect(d, 200, 200, 300, 300, IE_SEL_REPLACE) && ie_doc_select_feather(d, 10));
    CHECK(abs(sel_at(d, 200, 250) - 134) < 15 && sel_at(d, 250, 250) == 255 && sel_at(d, 180, 250) == 0 &&
          fabs(sel_area(d) - 10000) < 150);
    CHECK(sel_at(d, 195, 250) > sel_at(d, 190, 250) && sel_at(d, 195, 250) < sel_at(d, 199, 250));
    /* By colour. */
    box(d, "a", 50, 50, 40, 40, RED);
    CHECK(ie_doc_merge_down(d, 1));
    box(d, "b", 300, 50, 40, 40, RED);
    CHECK(ie_doc_select_similar(d, 310, 60, 10, true, false, IE_SEL_REPLACE) && fabs(sel_area(d) - 1600) < 0.01);
    CHECK(ie_doc_select_similar(d, 60, 60, 10, false, true, IE_SEL_REPLACE) && fabs(sel_area(d) - 3200) < 0.01);
    CHECK(ie_doc_select_layer(d, 1, IE_SEL_REPLACE) && fabs(sel_area(d) - 1600) < 0.01);
    /* Edits stay inside. */
    CHECK(ie_doc_select_rect(d, 310, 60, 320, 70, IE_SEL_REPLACE));
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 100;
    br.hardness = 1;
    br.opacity = 1;
    br.rgb[2] = 255;
    CHECK(ie_doc_stroke_begin(d, &br, 315, 65, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 315, 65, BLUE, 0) && px_is(d, 325, 65, RED, 0) && px_is(d, 350, 65, WHITE, 0));
    CHECK(ie_doc_fill(d, 325, 65, GREEN, 255) && px_is(d, 325, 65, RED, 0));
    int x, y, w, h;
    uint8_t *cp = ie_doc_copy_selected(d, false, &x, &y, &w, &h);
    CHECK(cp && x == 310 && y == 60 && w == 10 && h == 10 && !memcmp(cp, GREEN, 4));
    free(cp);
    CHECK(ie_doc_layer_from_selected(d, true) && ie_doc_layer_count(d) == 3 && px_is(d, 315, 65, GREEN, 0));
    CHECK(ie_doc_delete_layer(d, 2) && px_is(d, 315, 65, WHITE, 0) && px_is(d, 325, 65, RED, 0));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_clear_selected(d) && px_is(d, 315, 65, WHITE, 0) &&
          px_is(d, 325, 65, RED, 0));
    ie_doc_free(d);
}

static void test_gradient_clone(void) {
    ie_doc *d = solid(500, 300, WHITE);
    ie_gradient g;
    memset(&g, 0, sizeof g);
    g.x1 = 500;
    g.opacity = 1;
    memcpy(g.from, BLACK, 4);
    memcpy(g.to, WHITE, 4);
    CHECK(ie_doc_gradient(d, &g));
    const uint8_t mid[4] = { 128, 128, 128, 255 };
    CHECK(px_is(d, 0, 10, BLACK, 1) && px_is(d, 250, 290, mid, 1) && px_is(d, 499, 10, WHITE, 1));
    g.shape = IE_GRADIENT_RADIAL;
    g.x0 = 250;
    g.y0 = 150;
    g.x1 = 350;
    g.y1 = 150;
    memcpy(g.from, RED, 4);
    memcpy(g.to, CLEAR, 4);
    CHECK(ie_doc_gradient(d, &g) && px_is(d, 250, 150, RED, 8) && px_is(d, 0, 10, BLACK, 1));
    g.x1 = g.x0;
    g.y1 = g.y0;
    CHECK(!ie_doc_gradient(d, &g));
    ie_doc_free(d);

    d = solid(600, 300, WHITE);
    box(d, "s", 20, 20, 30, 30, RED);
    CHECK(ie_doc_merge_down(d, 1));
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 40;
    b.hardness = 1;
    b.opacity = 1;
    b.clone = true;
    b.clone_dx = -400;
    b.clone_dy = -100;
    CHECK(ie_doc_stroke_begin(d, &b, 435, 135, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 435, 135, RED, 0) && px_is(d, 450, 135, WHITE, 0) && px_is(d, 419, 135, WHITE, 0) &&
          px_is(d, 420, 135, RED, 0));
    /* The source is the picture before the stroke, even where the stroke has been. */
    b.clone_dx = -10;
    b.clone_dy = 0;
    b.size = 10;
    CHECK(ie_doc_stroke_begin(d, &b, 55, 35, 1));
    ie_doc_stroke_to(d, 90, 35, 1);
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 58, 35, RED, 0) && px_is(d, 62, 35, WHITE, 0) && px_is(d, 80, 35, WHITE, 0));
    ie_doc_free(d);
}

static void test_transform(void) {
    ie_doc *d = solid(600, 500, WHITE);
    uint8_t *start = flat(d);
    box(d, "r", 100, 100, 50, 30, RED);
    /* Off the canvas and back without loss. */
    const double away[6] = { 1, 0, -130, 0, 1, 7 }, back[6] = { 1, 0, 130, 0, 1, -7 };
    uint8_t *look = flat(d);
    CHECK(ie_doc_transform(d, away, IE_FILTER_SMOOTH) && px_is(d, 0, 110, RED, 0) && px_is(d, 19, 136, RED, 0) &&
          px_is(d, 20, 136, WHITE, 0));
    CHECK(!ie_doc_is_flat(d));
    CHECK(ie_doc_transform(d, back, IE_FILTER_SMOOTH) && worst(d, look) == 0);
    /* Quarter turn about (125, 115), exactly. */
    const double turn[6] = { 0, -1, 240, 1, 0, -10 };
    CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH) && px_is(d, 110, 90, RED, 0) && px_is(d, 139, 139, RED, 0) &&
          px_is(d, 140, 139, WHITE, 0) && px_is(d, 109, 100, WHITE, 0));
    CHECK(ie_doc_undo(d));
    /* Whole-number scaling keeps the edges crisp. */
    const double twice[6] = { 2, 0, 0, 0, 2, 0 }, third[6] = { 1 / 3.0, 0, 0, 0, 1 / 3.0, 0 };
    CHECK(ie_doc_transform(d, twice, IE_FILTER_SMOOTH) && px_is(d, 200, 200, RED, 0) && px_is(d, 299, 259, RED, 0) &&
          px_is(d, 300, 259, WHITE, 0) && px_is(d, 199, 230, WHITE, 0));
    CHECK(ie_doc_undo(d) && ie_doc_transform(d, third, IE_FILTER_SMOOTH) && px_is(d, 40, 38, RED, 0) &&
          px_is(d, 60, 38, WHITE, 0));
    CHECK(ie_doc_undo(d));
    /* 45 degrees: full inside, area kept. */
    const double s = sqrt(0.5), rot[6] = { s, -s, 125 - s * 125 + s * 115, s, s, 115 - s * 125 - s * 115 };
    CHECK(ie_doc_transform(d, rot, IE_FILTER_SMOOTH) && px_is(d, 125, 115, RED, 0));
    CHECK(ie_doc_select_layer(d, 1, IE_SEL_REPLACE) && fabs(sel_area(d) - 1500) < 8);
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));
    const double tiny[6] = { 0.2 * s, -0.2 * s, 300, 0.2 * s, 0.2 * s, 300 };
    CHECK(ie_doc_transform(d, tiny, IE_FILTER_SMOOTH) && ie_doc_select_layer(d, 1, IE_SEL_REPLACE) &&
          fabs(sel_area(d) - 60) < 3);
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));
    const double flatm[6] = { 0, 0, 0, 0, 0, 0 }, nan[6] = { NAN, 0, 0, 0, 1, 0 }, far[6] = { 1, 0, 1e8, 0, 1, 0 };
    CHECK(!ie_doc_transform(d, flatm, IE_FILTER_SMOOTH) && !ie_doc_transform(d, nan, IE_FILTER_SMOOTH) &&
          !ie_doc_transform(d, far, IE_FILTER_SMOOTH));
    /* Only the selected pixels, and the selection goes with them. */
    CHECK(ie_doc_select_rect(d, 100, 100, 110, 130, IE_SEL_REPLACE));
    CHECK(ie_doc_lift_begin(d) && px_is(d, 105, 110, WHITE, 0) && px_is(d, 115, 110, RED, 0) && !ie_doc_undo(d));
    int w, h, k, b[4];
    uint8_t *img = ie_doc_lift_image(d, 16, &w, &h, &k);
    CHECK(img && w == 5 && h == 15 && k == 2 && !memcmp(img, RED, 4));
    free(img);
    ie_doc_lift_end(d);
    CHECK(px_is(d, 105, 110, RED, 0));
    const double right[6] = { 1, 0, 200, 0, 1, 0 };
    CHECK(ie_doc_transform(d, right, IE_FILTER_SMOOTH) && px_is(d, 305, 110, RED, 0) && px_is(d, 105, 110, WHITE, 0) &&
          px_is(d, 115, 110, RED, 0));
    CHECK(ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && b[0] == 300 && b[2] == 310);
    CHECK(ie_doc_select_none(d));
    /* A group moves with everything in it. */
    CHECK(ie_doc_group_layer(d, 1, "G") && ie_doc_transform(d, right, IE_FILTER_SMOOTH) && px_is(d, 505, 110, RED, 0));
    round_trip(d, start, 600, 500);
    free(look);
    free(start);
    ie_doc_free(d);
}

static void test_canvas(void) {
    ie_doc *d = solid(700, 400, WHITE);
    uint8_t *start = flat(d);
    box(d, "r", 300, 200, 50, 40, RED);
    CHECK(ie_doc_select_rect(d, 300, 200, 320, 240, IE_SEL_REPLACE));
    CHECK(ie_doc_set_canvas(d, 290, 190, 100, 80, true, "Crop") && ie_doc_width(d) == 100 && ie_doc_height(d) == 80);
    CHECK(px_is(d, 10, 10, RED, 0) && px_is(d, 59, 49, RED, 0) && px_is(d, 60, 49, WHITE, 0) &&
          sel_at(d, 10, 10) == 255 && sel_at(d, 30, 10) == 0);
    int budget = 100;
    CHECK(ie_doc_min_level(d) == 0 && ie_doc_view_prepare(d, 0, 0, 0, &budget));
    CHECK(ie_doc_set_canvas(d, -20, -10, 140, 100, false, NULL) && px_is(d, 0, 0, CLEAR, 0) &&
          px_is(d, 30, 20, RED, 0));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_width(d) == 700 && ie_doc_min_level(d) == -2 &&
          px_is(d, 300, 200, RED, 0));
    /* Without cutting, the rest is still there when the canvas grows again. */
    uint8_t *look = flat(d);
    CHECK(ie_doc_set_canvas(d, 290, 190, 100, 80, false, NULL) && !ie_doc_is_flat(d));
    CHECK(ie_doc_set_canvas(d, -290, -190, 700, 400, false, NULL) && worst(d, look) == 0);
    /* Turns come back to the start. */
    CHECK(ie_doc_turn_image(d, IE_TURN_RIGHT) && ie_doc_width(d) == 400 && px_is(d, 399 - 200, 300, RED, 0) &&
          px_is(d, 399 - 239, 349, RED, 0));
    CHECK(ie_doc_turn_image(d, IE_TURN_LEFT) && worst(d, look) == 0);
    CHECK(ie_doc_turn_image(d, IE_FLIP_X) && px_is(d, 699 - 300, 200, RED, 0) && ie_doc_turn_image(d, IE_FLIP_Y));
    CHECK(ie_doc_turn_image(d, IE_TURN_HALF) && worst(d, look) == 0);
    /* Resizing keeps solid edges solid, and flat colour flat. */
    CHECK(ie_doc_scale_image(d, 350, 200, IE_FILTER_SMOOTH) && px_is(d, 0, 0, WHITE, 0) &&
          px_is(d, 349, 199, WHITE, 0) && px_is(d, 160, 110, RED, 0));
    CHECK(ie_doc_scale_image(d, 1050, 610, IE_FILTER_SMOOTH) && px_is(d, 1049, 609, WHITE, 0) &&
          px_is(d, 480, 335, RED, 0));
    CHECK(ie_doc_scale_image(d, 105, 61, IE_FILTER_NEAREST) && px_is(d, 104, 60, WHITE, 0) && px_is(d, 48, 33, RED, 0));
    CHECK(!ie_doc_scale_image(d, 0, 5, IE_FILTER_SMOOTH) && !ie_doc_set_canvas(d, 0, 0, 20000, 5, true, NULL));
    round_trip(d, start, 700, 400);
    free(look);
    free(start);
    ie_doc_free(d);
}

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

static void test_text(void) {
    size_t n = 0;
    uint8_t *font = read_font(&n);
    if (!font) {
        printf("no known font on this machine: text not tested\n");
        return;
    }
    ie_doc *d = solid(600, 300, WHITE);
    uint8_t *start = flat(d);
    ie_text t;
    memset(&t, 0, sizeof t);
    strcpy(t.text, "H");
    strcpy(t.font, "Test Sans");
    t.x = 50;
    t.y = 150;
    t.size = 100;
    t.line = 1;
    t.rgb[0] = 255;
    CHECK(ie_font_ok(font, n, 0) && !ie_font_ok((const uint8_t *)"nonsense nonsense", 17, 0));
    CHECK(ie_doc_preview_text(d, -1, &t, font, n, 0) && ie_doc_layer_count(d) == 2);
    strcpy(t.text, "HH\nH \xFF\xE2\x82"); /* typing on, with damaged UTF-8 at the end */
    CHECK(ie_doc_preview_text(d, ie_doc_active(d), &t, font, n, 0));
    ie_doc_commit_preview(d, NULL);
    CHECK(!strcmp(ie_doc_undo_label(d), "Add text") && !strcmp(ie_doc_layer(d, 1)->name, "HH"));
    CHECK(px_is(d, 64, 120, RED, 0) && px_is(d, 64, 230, RED, 0) && px_is(d, 80, 140, WHITE, 0));
    CHECK(ie_doc_target(d) == IE_TARGET_NONE);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 1 && !ie_doc_can_undo(d) && ie_doc_active(d) == 0);
    CHECK(ie_doc_redo(d) && ie_doc_text(d, 1) && !strcmp(ie_doc_text(d, 1)->font, "Test Sans"));
    const double m[6] = { 0.5, 0, 10, 0, 0.5, 20 };
    CHECK(ie_doc_transform(d, m, IE_FILTER_SMOOTH) && ie_doc_text(d, 1) && ie_doc_text(d, 1)->size == 50 &&
          ie_doc_text(d, 1)->x == 35);
    t = *ie_doc_text(d, 1);
    t.rgb[0] = 0;
    CHECK(ie_doc_preview_text(d, 1, &t, font, n, 0) && !strcmp(ie_doc_undo_label(d), "Edit text"));
    ie_doc_commit_preview(d, NULL);
    CHECK(ie_doc_rasterize(d, 1) && !ie_doc_text(d, 1) && ie_doc_target(d) == IE_TARGET_PIXELS && ie_doc_undo(d));
    t.size = NAN;
    CHECK(!ie_doc_preview_text(d, 1, &t, font, n, 0));
    round_trip(d, start, 600, 300);
    free(start);
    free(font);
    ie_doc_free(d);
}

static int ink(const uint8_t *p, int w, int h) {
    int n = 0;
    for (int i = 0; i < w * h; i++) n += p[i] > 127;
    return n;
}

static void test_font_looks(void) {
    size_t n = 0;
    uint8_t *font = read_font(&n);
    if (!font) return;
    ie_font *f = ie_font_open(font, n, 0);
    CHECK(f && !ie_font_open(font, n / 2, 0) && !ie_font_open(font, 20, 0) &&
          !ie_font_open((const uint8_t *)"ttcf12345678", 12, 5));
    static uint32_t c[70000];
    const size_t all = ie_font_chars(f, c, 70000);
    CHECK(all > 500 && all < 70000 && ie_font_chars(f, NULL, 0) == all);
    CHECK(c[0] == 'A' && c[25] == 'Z' && c[26] == 'a' && c[52] == '0' && c[62] == '!' && c[94] == 0xA1);
    size_t twice = 0;
    for (size_t i = 95; i < all; i++) twice += c[i] <= c[i - 1];
    CHECK(twice == 0);
    CHECK(ie_font_can_write(f, "Test Sans 1") && !ie_font_can_write(f, "\xF3\xB0\x80\x80"));
    static uint8_t a[300 * 60], b[300 * 60]; /* with a border that must stay empty */
    const float end = ie_font_line(f, 24, "HH", 5, a + 300 * 10, 300, 40, 300);
    CHECK(end > 30 && end < 60 && ink(a, 300, 60) > 100 && ink(a, 300, 10) == 0 && ink(a + 300 * 50, 300, 10) == 0);
    ie_font_line(f, 400, "Hg", 0, b + 300 * 10, 300, 40, 300); /* too tall: made to fit */
    CHECK(ink(b, 300, 60) > 100 && ink(b, 300, 10) == 0 && ink(b + 300 * 50, 300, 10) == 0);
    memset(a, 0, sizeof a);
    ie_font_cell(f, 200, 'W', a + 300 * 10 + 10, 40, 40, 300);
    int out = 0;
    for (int y = 0; y < 60; y++)
        for (int x = 0; x < 300; x++) out += a[y * 300 + x] && (x < 10 || x >= 50 || y < 10 || y >= 50);
    CHECK(out == 0 && ink(a, 300, 60) > 100);
    ie_font_close(f);
    free(font);
}

static void test_project_file(void) {
    char err[256] = "";
    ie_doc *d = solid(400, 300, WHITE);
    box(d, "wide", -100, 250, 200, 200, GREEN);
    box(d, "red", 100, 100, 100, 100, RED);
    CHECK(ie_doc_group_layer(d, 2, "Inner & <co>") && ie_doc_group_layer(d, 3, "Outer"));
    set(d, 3, 0.7f, IE_BLEND_MULTIPLY, false);
    CHECK(ie_doc_select_ellipse(d, 80, 80, 220, 220, IE_SEL_REPLACE) && ie_doc_add_mask(d, 4, IE_MASK_FROM_SELECTION));
    ie_adjust a = ie_adjust_default(IE_ADJUST_CURVES);
    a.npts = 3;
    a.px[1] = 0.25f;
    a.py[1] = 0.5f;
    a.px[2] = a.py[2] = 1;
    CHECK(ie_doc_select_none(d) && ie_doc_add_adjustment(d, "Curves", &a));
    CHECK(ie_doc_add_mask(d, ie_doc_active(d), IE_MASK_SHOW_ALL) && ie_doc_add_group(d, "Empty"));
    uint8_t *look = flat(d);
    ie_buf o;
    memset(&o, 0, sizeof o);
    bool whole = false, simplified = true;
    CHECK(ie_io_encode(d, IE_FILE_ORA, &o, &whole, err, sizeof err) && whole);
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified);
    if (e) {
        CHECK(ie_doc_layer_count(e) == ie_doc_layer_count(d) && worst(e, look) == 0 && !ie_doc_modified(e));
        for (int i = 0; i < ie_doc_layer_count(d) && i < ie_doc_layer_count(e); i++) {
            const ie_layer_props *p = ie_doc_layer(d, i), *q = ie_doc_layer(e, i);
            CHECK(ie_doc_layer_kind(d, i) == ie_doc_layer_kind(e, i) &&
                  ie_doc_layer_depth(d, i) == ie_doc_layer_depth(e, i));
            CHECK(ie_doc_has_mask(d, i) == ie_doc_has_mask(e, i) && !strcmp(p->name, q->name) && p->blend == q->blend);
            CHECK(p->pass_through == q->pass_through && fabsf(p->opacity - q->opacity) < 1e-5f &&
                  !memcmp(&p->adjust, &q->adjust, sizeof p->adjust));
        }
        /* The part off the canvas was saved too. */
        ie_doc_set_active(e, 1);
        const double m[6] = { 1, 0, 100, 0, 1, -200 };
        CHECK(ie_doc_transform(e, m, IE_FILTER_SMOOTH) && px_is(e, 0, 50, GREEN, 0) && px_is(e, 60, 240, GREEN, 0));
        ie_doc_free(e);
    }
    CHECK(ie_io_encode(d, IE_FILE_PNG, &o, &whole, err, sizeof err) && !whole);
    ie_buf_free(&o);
    free(look);
    ie_doc_free(d);
}

/* ---- other canvas modes ---- */

enum { SEL_RECT, SEL_ELLIPSE, SEL_LASSO, SEL_FEATHER, SEL_GROW, SEL_SHRINK, SEL_KINDS };

static void select_kind(ie_doc *d, int kind, double x, double y) {
    const double tri[6] = { x, y, x + 140, y + 30, x + 40, y + 90 };
    if (kind == SEL_ELLIPSE)
        CHECK(ie_doc_select_ellipse(d, x, y, x + 120, y + 80, IE_SEL_REPLACE));
    else if (kind == SEL_LASSO)
        CHECK(ie_doc_select_polygon(d, tri, 3, IE_SEL_REPLACE));
    else
        CHECK(ie_doc_select_rect(d, x, y, x + 120, y + 80, IE_SEL_REPLACE));
    if (kind == SEL_FEATHER) CHECK(ie_doc_select_feather(d, 20));
    if (kind == SEL_GROW) CHECK(ie_doc_select_grow(d, 15));
    if (kind == SEL_SHRINK) CHECK(ie_doc_select_grow(d, -15));
}

/* On a wrapped canvas a selection must look the same wherever it is made. */
static void test_wrap_editing(void) {
    enum { W = 300, H = 260 };
    static const int AT[4][2] = { { 230, 90 }, { 90, 210 }, { 250, 230 }, { -350, 1000 } };
    ie_doc *a = solid(W, H, WHITE), *b = solid(W, H, WHITE);
    CHECK(ie_doc_set_wrap(a, true) && ie_doc_set_wrap(b, true));
    for (int kind = 0; kind < SEL_KINDS; kind++) {
        select_kind(a, kind, 90, 90);
        CHECK(sel_area(a) > 1000);
        for (int i = 0; i < 4; i++) {
            select_kind(b, kind, AT[i][0], AT[i][1]);
            const int dx = AT[i][0] - 90, dy = AT[i][1] - 90;
            int off = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                    off += sel_at(a, x, y) != sel_at(b, (int)ie_floormod(x + dx, W), (int)ie_floormod(y + dy, H));
            CHECK(off == 0);
        }
    }
    CHECK(ie_doc_select_rect(b, -50, 10, 1000, 20, IE_SEL_REPLACE) && fabs(sel_area(b) - W * 10) < 1e-6);

    /* Paint, fill and gradient stay inside a selection that crosses the seam. */
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 60;
    br.hardness = 1;
    br.opacity = 1;
    br.rgb[0] = 255;
    CHECK(ie_doc_select_rect(b, 280, 100, 320, 140, IE_SEL_REPLACE));
    CHECK(ie_doc_stroke_begin(b, &br, 300, 120, 1));
    ie_doc_stroke_end(b);
    CHECK(px_is(b, 285, 120, RED, 0) && px_is(b, 15, 120, RED, 0) && px_is(b, 275, 120, WHITE, 0) &&
          px_is(b, 25, 120, WHITE, 0));
    CHECK(ie_doc_fill(b, -5, 120, BLUE, 0) && px_is(b, 285, 120, BLUE, 0) && px_is(b, 15, 120, BLUE, 0) &&
          px_is(b, 25, 120, WHITE, 0));

    /* The wand goes on across the seam, and clone reads across it. */
    CHECK(ie_doc_select_none(b) && ie_doc_select_similar(b, 295 - W, 120, 0, true, false, IE_SEL_REPLACE));
    CHECK(fabs(sel_area(b) - 40 * 40) < 1e-6 && sel_at(b, 5, 120) == 255);
    CHECK(ie_doc_select_none(b));
    br.clone = true;
    br.size = 20;
    br.clone_dx = 150;
    br.clone_dy = 0;
    CHECK(ie_doc_stroke_begin(b, &br, 150, 120, 1));
    ie_doc_stroke_end(b);
    CHECK(px_is(b, 145, 120, BLUE, 0) && px_is(b, 155, 120, BLUE, 0) && px_is(b, 150, 135, WHITE, 0));

    /* Masks paint across it too, and the project keeps both. */
    CHECK(ie_doc_add_mask(b, 0, IE_MASK_SHOW_ALL) && ie_doc_target(b) == IE_TARGET_MASK);
    br.clone = false;
    br.erase = true;
    CHECK(ie_doc_stroke_begin(b, &br, W, 30, 1));
    ie_doc_stroke_end(b);
    CHECK(px_is(b, 295, 30, CLEAR, 0) && px_is(b, 4, 30, CLEAR, 0) && px_is(b, 20, 30, WHITE, 0));
    char err[200] = "";
    ie_buf o;
    memset(&o, 0, sizeof o);
    bool whole = false, simplified = true;
    CHECK(ie_io_encode(b, IE_FILE_ORA, &o, &whole, err, sizeof err) && whole);
    ie_doc *c = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(c && !simplified && ie_doc_mode(c) == IE_CANVAS_WRAP && ie_doc_has_mask(c, 0) && px_is(c, 4, 30, CLEAR, 0));
    ie_doc_free(c);
    ie_buf_free(&o);
    ie_doc_free(a);
    ie_doc_free(b);
}

/* What has no meaning without a canvas size. */
static bool size_refused(ie_doc *d) {
    return !ie_doc_set_canvas(d, 0, 0, 9, 9, true, "x") && !ie_doc_scale_image(d, 9, 9, IE_FILTER_SMOOTH) &&
           !ie_doc_turn_image(d, IE_TURN_LEFT);
}

static void test_infinite_editing(void) {
    ie_doc *d = solid(400, 300, WHITE);
    box(d, "Box", 50, 50, 100, 100, RED);
    ie_doc *e = ie_doc_to_infinite(d);
    CHECK(e && ie_doc_layer_count(e) == 2 && size_refused(e) && !ie_doc_can_undo(e));
    if (e) { /* plain layers still work */
        ie_view_resize(e, 800, 600);
        ie_view_home(e);
        const ie_view v = *ie_doc_view(e);
        const int x = (int)(v.x + 400), y = (int)(v.y + 300); /* the image's corner */
        box(e, "Pasted", x + 500, y + 10, 50, 50, GREEN);
        CHECK(px_is(e, x + 520, y + 30, GREEN, 0) && px_is(e, x + 60, y + 60, RED, 0));
        CHECK(ie_doc_move_layer_step(e, 2, false) && ie_doc_move_layer_step(e, 1, true) && ie_doc_merge_down(e, 2));
        CHECK(ie_doc_layer_count(e) == 2 && px_is(e, x + 520, y + 30, GREEN, 0) && px_is(e, x + 60, y + 60, RED, 0));
        CHECK(ie_doc_duplicate_layer(e, 1) && ie_doc_delete_layer(e, 2));
        while (ie_doc_can_undo(e)) CHECK(ie_doc_undo(e));
        CHECK(px_is(e, x + 520, y + 30, CLEAR, 0) && px_is(e, x + 60, y + 60, RED, 0));
    }
    ie_doc_free(e);

    /* Groups, masks and adjustments come along and look the same. */
    const ie_adjust adj = ie_adjust_default(IE_ADJUST_INVERT);
    CHECK(ie_doc_group_layer(d, 1, "Group") && ie_doc_select_rect(d, 0, 0, 100, 300, IE_SEL_REPLACE));
    CHECK(ie_doc_add_mask(d, 2, IE_MASK_FROM_SELECTION) && ie_doc_select_none(d));
    ie_doc_set_active(d, 2);
    CHECK(ie_doc_add_adjustment(d, "Invert", &adj));
    uint8_t *want = flat(d);
    e = ie_doc_to_infinite(d);
    CHECK(e && ie_doc_layer_count(e) == ie_doc_layer_count(d));
    if (e) {
        ie_view_resize(e, 800, 600);
        ie_view_home(e);
        const ie_view v = *ie_doc_view(e);
        const int x = (int)(v.x + 400), y = (int)(v.y + 300);
        for (int py = 5; py < 300; py += 40)
            for (int px = 5; px < 400; px += 40) CHECK(px_is(e, x + px, y + py, want + (py * 400 + px) * 4, 0));
        CHECK(px_is(e, x - 1, y, CLEAR, 0));
    }
    free(want);
    ie_doc_free(e);
    ie_doc_free(d);
}

/* ---- the infinite canvas ---- */

static ie_doc *endless(void) {
    ie_doc *d = ie_doc_new_infinite(CLEAR);
    CHECK(d && ie_doc_load_solid_layer(d, "Layer 1", CLEAR));
    ie_view_resize(d, 800, 600);
    ie_view_home(d);
    return d;
}
static void zoom_levels(ie_doc *d, int n) {
    for (int i = 0; i < abs(n); i++) ie_view_zoom(d, n > 0 ? 2.0 : 0.5, 400, 300);
}
static void middle(const ie_doc *d, int *x, int *y) {
    const ie_view *v = ie_doc_view(d);
    *x = (int)floor(v->x + 400 / v->zoom);
    *y = (int)floor(v->y + 300 / v->zoom);
}
static int esel(ie_doc *d, int x, int y) {
    uint8_t v = 0;
    return ie_doc_read_selection(d, x, y, 1, 1, &v) ? v : 0;
}
static bool dab(ie_doc *d, const ie_brush *br, int x, int y) {
    if (!ie_doc_stroke_begin(d, br, (float)x, (float)y, 1)) return false;
    ie_doc_stroke_end(d);
    return true;
}
/* What is in view, for comparing. */
#define VIEW_BYTES (5 * 4 * 256 * 256 * 4)
static uint8_t *view_px(ie_doc *d) {
    enum { TW = 5, TH = 4 }; /* tiles, enough for the view at zoom 1 */
    uint8_t *p = malloc(VIEW_BYTES);
    const ie_view v = *ie_doc_view(d);
    const int tx = (int)floor(v.x / 256), ty = (int)floor(v.y / 256);
    for (int i = 0; p && i < TW * TH; i++) {
        const int32_t n = ie_node_step(d, v.node, tx + i % TW, ty + i / TW);
        CHECK(n >= 0);
        if (!ie_node_render(d, n, p + (size_t)i * 256 * 256 * 4))
            memset(p + (size_t)i * 256 * 256 * 4, 0, 256 * 256 * 4);
    }
    return p;
}
static bool view_same(ie_doc *d, const uint8_t *want) {
    uint8_t *p = view_px(d);
    const bool same = memcmp(p, want, VIEW_BYTES) == 0;
    free(p);
    return same;
}

static void test_endless_selection(void) {
    ie_doc *d = endless();
    int x, y, x0, y0, x1, y1;
    middle(d, &x, &y);
    box(d, "Box", x - 200, y - 200, 400, 400, RED);
    CHECK(ie_doc_select_rect(d, x - 100, y - 50, x + 300, y + 50, IE_SEL_REPLACE));
    CHECK(ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1) && x0 == x - 100 && y0 == y - 50 && x1 == x + 300 &&
          y1 == y + 50);
    CHECK(esel(d, x, y) == 255 && esel(d, x - 101, y) == 0 && esel(d, x + 299, y + 49) == 255);
    /* Add a much finer hole, seven levels in. */
    zoom_levels(d, 7);
    middle(d, &x, &y);
    CHECK(esel(d, x, y) == 255);
    CHECK(ie_doc_select_ellipse(d, x - 40, y - 40, x + 40, y + 40, IE_SEL_SUBTRACT));
    CHECK(esel(d, x, y) == 0 && esel(d, x + 38, y) == 0 && esel(d, x + 44, y) == 255 && esel(d, x + 300, y) == 255);
    uint8_t *before = view_px(d);
    CHECK(ie_doc_clear_selected(d) && px_is(d, x, y, RED, 0) && px_is(d, x + 60, y, CLEAR, 0));
    zoom_levels(d, -7);
    middle(d, &x, &y);
    CHECK(px_is(d, x - 90, y, CLEAR, 0) && px_is(d, x - 110, y, RED, 0) && px_is(d, x + 50, y + 60, RED, 0));
    CHECK(ie_doc_undo(d) && px_is(d, x - 90, y, RED, 0) && esel(d, x - 90, y) == 255);
    zoom_levels(d, 7);
    CHECK(view_same(d, before));
    free(before);
    middle(d, &x, &y);
    CHECK(ie_doc_undo(d) && esel(d, x, y) == 255 && ie_doc_redo(d) && esel(d, x, y) == 0);
    /* The rest of the endless canvas, and all of it. */
    CHECK(ie_doc_select_invert(d) && esel(d, x, y) == 255 && esel(d, x + 60, y) == 0);
    zoom_levels(d, -20);
    middle(d, &x, &y);
    CHECK(esel(d, x + 390, y) == 255 && !ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1));
    CHECK(ie_doc_select_invert(d) && esel(d, x + 390, y) == 0 && ie_doc_select_all(d) && esel(d, x, y) == 255 &&
          esel(d, x + 390, y) == 255);
    CHECK(ie_doc_select_none(d) && !ie_doc_has_selection(d));
    zoom_levels(d, 20);
    middle(d, &x, &y);
    CHECK(ie_doc_select_rect(d, x - 20, y - 20, x + 20, y + 20, IE_SEL_REPLACE));
    CHECK(ie_doc_select_grow(d, 10) && ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1) && x0 == x - 30 && x1 == x + 30);
    CHECK(ie_doc_select_grow(d, -5) && ie_doc_selection_bounds(d, &x0, &y0, &x1, &y1) && x0 == x - 26 && y1 == y + 26);
    CHECK(esel(d, x - 26, y) == 128 && esel(d, x - 25, y) == 255); /* half a pixel is soft */
    CHECK(ie_doc_select_feather(d, 6) && esel(d, x, y) > 240 && esel(d, x + 25, y) > 90 && esel(d, x + 25, y) < 165);
    CHECK(ie_doc_select_rect(d, x - 5, y - 5, x + 5, y + 5, IE_SEL_INTERSECT) && esel(d, x + 6, y) == 0 &&
          esel(d, x, y) > 240);
    ie_doc_free(d);

    /* Similar colours, a layer's pixels, copy, cut. */
    d = endless();
    zoom_levels(d, 3);
    middle(d, &x, &y);
    box(d, "Left", x - 200, y - 50, 100, 100, RED);
    box(d, "Right", x + 100, y - 50, 100, 100, RED);
    CHECK(ie_doc_select_similar(d, x - 150, y, 10, true, true, IE_SEL_REPLACE) && esel(d, x - 150, y) == 255 &&
          esel(d, x + 150, y) == 0 && esel(d, x, y) == 0);
    CHECK(ie_doc_select_similar(d, x - 150, y, 10, false, true, IE_SEL_REPLACE) && esel(d, x + 150, y) == 255 &&
          esel(d, x, y) == 0);
    CHECK(ie_doc_select_layer(d, 1, IE_SEL_SUBTRACT) && esel(d, x - 150, y) == 0 && esel(d, x + 150, y) == 255);
    CHECK(ie_doc_select_rect(d, x + 150, y, x + 900, y + 900, IE_SEL_REPLACE));
    int w, h;
    uint8_t *copy = ie_doc_copy_selected(d, false, &x0, &y0, &w, &h);
    CHECK(copy && x0 == x + 150 && y0 == y && w == 50 && h == 50 && !memcmp(copy, RED, 4) &&
          !memcmp(copy + (50 * 50 - 1) * 4, RED, 4));
    free(copy);
    CHECK(ie_doc_layer_from_selected(d, true) && ie_doc_layer_count(d) == 4);
    ie_layer_props p = *ie_doc_layer(d, 3);
    p.visible = false;
    CHECK(ie_doc_set_props(d, 3, &p, NULL) && px_is(d, x + 160, y + 10, CLEAR, 0) && px_is(d, x + 140, y + 10, RED, 0));
    ie_doc_free(d);
}

static void test_endless_paint(void) {
    ie_doc *d = endless();
    int x, y;
    middle(d, &x, &y);
    box(d, "Box", x - 100, y - 100, 100, 200, RED);
    box(d, "Paint", x + 200, y, 1, 1, GREEN);
    /* A stroke stays inside the selection, here half of the box's right side. */
    CHECK(ie_doc_select_rect(d, x, y - 300, x + 300, y, IE_SEL_REPLACE));
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 60;
    br.hardness = 1;
    br.opacity = 1;
    br.rgb[2] = 255;
    CHECK(dab(d, &br, x, y));
    CHECK(px_is(d, x + 10, y - 10, BLUE, 1) && px_is(d, x - 10, y - 10, RED, 1) && px_is(d, x + 10, y + 10, CLEAR, 1));
    CHECK(ie_doc_select_none(d));
    /* Clone the box to the right, from the layer below. */
    ie_doc_set_active(d, 1);
    br.clone = true;
    br.clone_dx = -150;
    br.clone_dy = 0;
    CHECK(dab(d, &br, x + 100, y + 50) && px_is(d, x + 100, y + 50, RED, 1) && px_is(d, x + 160, y + 50, CLEAR, 1));
    CHECK(ie_doc_undo(d) && px_is(d, x + 100, y + 50, CLEAR, 0));
    /* A gradient over a selection and over the view. */
    CHECK(ie_doc_select_rect(d, x - 50, y + 150, x + 50, y + 250, IE_SEL_REPLACE));
    const ie_gradient g = { IE_GRADIENT_LINEAR, x - 50, 0, x + 50, 0, { 255, 0, 0, 255 }, { 0, 0, 255, 255 }, 1 };
    CHECK(ie_doc_gradient(d, &g) && px_is(d, x - 50, y + 200, RED, 6) && px_is(d, x + 49, y + 200, BLUE, 6) &&
          px_is(d, x + 51, y + 200, CLEAR, 0));
    CHECK(ie_doc_select_none(d) && ie_doc_gradient(d, &g) && px_is(d, x + 300, y + 200, BLUE, 0) &&
          px_is(d, x - 300, y - 200, RED, 0));
    zoom_levels(d, -3);
    middle(d, &x, &y);
    CHECK(px_is(d, x + 100, y, CLEAR, 0)); /* only what was in view */
    ie_doc_free(d);
}

static void test_endless_layers(void) {
    ie_doc *d = endless();
    int x, y;
    middle(d, &x, &y);
    box(d, "Red", x - 100, y - 100, 200, 200, RED);
    box(d, "Blue", x, y - 100, 200, 200, BLUE);
    CHECK(ie_doc_group_layer(d, 2, "G") && ie_doc_move_layer_step(d, 1, true) && ie_doc_layer_depth(d, 1) == 1);
    set(d, 3, 0.5f, IE_BLEND_NORMAL, false);
    const uint8_t hb[4] = { 0, 0, 255, 128 }, hr[4] = { 255, 0, 0, 128 };
    CHECK(px_is(d, x + 50, y, hb, 1) && px_is(d, x - 50, y, hr, 1));
    /* A mask made far zoomed in, on the group. */
    zoom_levels(d, 6);
    middle(d, &x, &y);
    CHECK(ie_doc_select_rect(d, x + 20, y - 200, x + 100, y + 200, IE_SEL_REPLACE) &&
          ie_doc_add_mask(d, 3, IE_MASK_FROM_SELECTION));
    CHECK(px_is(d, x + 50, y, hb, 1) && px_is(d, x + 110, y, CLEAR, 0) && px_is(d, x + 10, y, CLEAR, 0));
    CHECK(ie_doc_invert_mask(d, 3) && px_is(d, x + 50, y, CLEAR, 0) && px_is(d, x + 110, y, hb, 1));
    zoom_levels(d, -6);
    middle(d, &x, &y);
    CHECK(px_is(d, x + 150, y, hb, 1) && px_is(d, x - 50, y, hr, 1) && ie_doc_select_none(d));
    /* Paint on it. */
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 40;
    br.hardness = 1;
    br.opacity = 1;
    CHECK(dab(d, &br, x - 50, y) && px_is(d, x - 50, y, CLEAR, 1) && px_is(d, x - 50, y + 40, hr, 1));
    const ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    CHECK(ie_doc_add_adjustment(d, "Invert", &inv) && ie_doc_active(d) == 3); /* goes into the group */
    const uint8_t cy[4] = { 0, 255, 255, 128 };
    CHECK(px_is(d, x - 50, y + 40, cy, 1));
    CHECK(ie_doc_add_mask(d, 3, IE_MASK_HIDE_ALL) && px_is(d, x - 50, y + 40, hr, 1));
    zoom_levels(d, -12);
    ie_view_home(d);
    CHECK(px_is(d, x - 50, y + 40, hr, 1) && ie_doc_undo(d) && px_is(d, x - 50, y + 40, cy, 1));

    /* Save all of it and open it again. */
    char err[200] = "";
    ie_buf o;
    memset(&o, 0, sizeof o);
    bool whole = false, simplified = true;
    CHECK(ie_doc_add_mask(d, 3, IE_MASK_HIDE_ALL) && ie_doc_undo(d));
    uint8_t *want = view_px(d);
    CHECK(ie_io_encode(d, IE_FILE_IEM, &o, &whole, err, sizeof err) && whole && o.len > 16 && o.data[8] == 2);
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified && ie_doc_layer_count(e) == 5 && ie_doc_layer_kind(e, 4) == IE_LAYER_GROUP &&
          ie_doc_has_mask(e, 4) && ie_doc_layer_depth(e, 2) == 1 && ie_doc_layer_kind(e, 3) == IE_LAYER_ADJUST);
    if (e) {
        ie_view_resize(e, 800, 600);
        CHECK(view_same(e, want));
        zoom_levels(e, 6);
        zoom_levels(d, 6);
        uint8_t *deep = view_px(d);
        CHECK(view_same(e, deep));
        free(deep);
        zoom_levels(d, -6);
    }
    ie_doc_free(e);
    /* Damage past a corrected checksum never crashes. */
    uint8_t *copy = malloc(o.len);
    uint32_t rng = 5;
    for (int i = 0; copy && i < 200; i++) {
        memcpy(copy, o.data, o.len);
        for (int k = 0; k < 4; k++) {
            rng = rng * 1664525u + 1013904223u;
            copy[16 + (rng >> 8) % (o.len - 16)] = (uint8_t)(rng >> 3 & (i & 1 ? 255 : 7));
        }
        uint32_t c = 0xFFFFFFFFu;
        for (size_t j = 16; j < o.len; j++) {
            c ^= copy[j];
            for (int b = 0; b < 8; b++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
        }
        c = ~c;
        for (int j = 0; j < 4; j++) copy[12 + j] = (uint8_t)(c >> (8 * j));
        e = ie_io_decode(copy, o.len, NULL, NULL, err, sizeof err);
        if (e) {
            ie_view_resize(e, 100, 100);
            (void)ie_view_fit(e);
            uint8_t p[4];
            (void)ie_doc_pick(e, 0, 0, p);
        }
        ie_doc_free(e);
    }
    free(copy);
    ie_buf_free(&o);

    CHECK(ie_doc_merge_group(d, 4) && ie_doc_layer_count(d) == 2 && view_same(d, want));
    CHECK(ie_doc_undo(d) && view_same(d, want) && ie_doc_flatten_layers(d) && ie_doc_layer_count(d) == 1 &&
          view_same(d, want));
    while (ie_doc_can_undo(d)) CHECK(ie_doc_undo(d));
    while (ie_doc_can_redo(d)) CHECK(ie_doc_redo(d));
    CHECK(view_same(d, want));
    free(want);
    ie_doc_free(d);
}

static void test_endless_transform(void) {
    ie_doc *d = endless();
    int x, y, x0, y0, x1, y1;
    middle(d, &x, &y);
    box(d, "Box", x - 101, y - 57, 200, 100, RED);
    box(d, "Up", 0, 0, 1, 1, CLEAR);
    CHECK(ie_doc_delete_layer(d, 2));
    ie_doc_set_active(d, 1);
    /* A dot with far more detail on it. */
    zoom_levels(d, 4);
    middle(d, &x, &y);
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 9;
    br.hardness = 1;
    br.opacity = 1;
    br.rgb[1] = 255;
    CHECK(dab(d, &br, x, y) && px_is(d, x, y, GREEN, 0));
    zoom_levels(d, -4);
    middle(d, &x, &y);
    uint8_t *want = view_px(d);
    /* A whole pixel move there and back is exact, the fine dot too. */
    const double go[6] = { 1, 0, 37, 0, 1, -11 }, back[6] = { 1, 0, -37, 0, 1, 11 };
    CHECK(ie_doc_transform(d, go, IE_FILTER_SMOOTH) && px_is(d, x + 135, y - 60, RED, 0) &&
          px_is(d, x + 136, y - 60, CLEAR, 0));
    CHECK(px_is(d, x - 64, y - 68, RED, 0) && px_is(d, x - 65, y - 68, CLEAR, 0) && px_is(d, x, y - 69, CLEAR, 0));
    CHECK(ie_doc_transform(d, back, IE_FILTER_SMOOTH) && view_same(d, want));
    zoom_levels(d, 4);
    middle(d, &x, &y);
    CHECK(px_is(d, x, y, GREEN, 0) && px_is(d, x + 3, y, GREEN, 0) && px_is(d, x + 6, y, RED, 0));
    /* Moved while zoomed in, by one fine pixel. */
    const double one[6] = { 1, 0, 1, 0, 1, 0 };
    uint8_t edge[4];
    CHECK(ie_doc_pick(d, x + 4, y, edge) && ie_doc_transform(d, one, IE_FILTER_SMOOTH));
    CHECK(px_is(d, x + 4, y, GREEN, 0) && px_is(d, x + 5, y, edge, 0) && px_is(d, x + 7, y, RED, 0) && ie_doc_undo(d));
    zoom_levels(d, -4);
    /* Turn, flip, double, half. */
    middle(d, &x, &y);
    const double turn[6] = { 0, -1, x + y, 1, 0, y - x }, twice[6] = { 2, 0, -x, 0, 2, -y },
                 half[6] = { 0.5, 0, x * 0.5, 0, 0.5, y * 0.5 };
    CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH) && px_is(d, x + 56, y - 101, RED, 0) &&
          px_is(d, x + 57, y, CLEAR, 0) && px_is(d, x - 43, y + 98, RED, 0) && px_is(d, x - 44, y, CLEAR, 0));
    CHECK(ie_doc_undo(d) && ie_doc_transform(d, twice, IE_FILTER_SMOOTH) && px_is(d, x - 202, y - 114, RED, 0) &&
          px_is(d, x - 203, y, CLEAR, 0));
    CHECK(ie_doc_transform(d, half, IE_FILTER_SMOOTH) && view_same(d, want));
    while (ie_doc_can_undo(d) && !view_same(d, want)) CHECK(ie_doc_undo(d));
    /* A tilt keeps the area and stays smooth. */
    const double a = 0.3, c = cos(a), s = sin(a), tilt[6] = { c, -s, x - c * x + s * y, s, c, y - s * x - c * y };
    CHECK(ie_doc_transform(d, tilt, IE_FILTER_SMOOTH) && px_is(d, x + 40, y + 5, RED, 1) &&
          px_is(d, x + 95, y - 45, CLEAR, 0));
    CHECK(ie_doc_undo(d));
    /* Only the selection moves, and it moves along. */
    CHECK(ie_doc_select_rect(d, x - 300, y - 300, x - 50, y + 300, IE_SEL_REPLACE) &&
          ie_doc_transform(d, go, IE_FILTER_SMOOTH));
    CHECK(px_is(d, x - 80, y, CLEAR, 0) && px_is(d, x - 60, y - 11, RED, 0) && px_is(d, x - 101, y, CLEAR, 0) &&
          px_is(d, x + 98, y, RED, 0));
    CHECK(esel(d, x - 14, y) == 255 && esel(d, x - 13, y) == 0);
    CHECK(ie_doc_undo(d) && view_same(d, want) && ie_doc_select_none(d));

    /* A long drag: hold the frame, move the view, then drop. */
    const int32_t node = ie_doc_view(d)->node;
    CHECK(ie_doc_lift_begin(d) && ie_doc_lift_bounds(d, &x0, &y0, &x1, &y1) && x0 == x - 101 && x1 == x + 99 &&
          y0 == y - 57 && y1 == y + 43);
    int w, h, k;
    uint8_t *img = ie_doc_lift_image(d, 1024, &w, &h, &k);
    CHECK(img && k == 1 && w == 200 && h == 100 && !memcmp(img, RED, 4));
    free(img);
    ie_doc_lift_end(d);
    ie_doc_hold(d, node);
    zoom_levels(d, -5);
    ie_view_pan(d, 3000, 100);
    CHECK(ie_doc_frame(d) == node && ie_doc_transform(d, go, IE_FILTER_SMOOTH));
    ie_doc_hold(d, -1);
    CHECK(ie_doc_frame(d) == ie_doc_view(d)->node);
    double f, fx, fy;
    CHECK(ie_view_from(d, node, &f, &fx, &fy) && f == 1.0 / 32);
    CHECK(px_is(d, (int)floor((x + 100) * f + fx), (int)floor((y - 20) * f + fy), RED, 1));
    ie_view_home(d);
    CHECK(px_is(d, x + 135, y - 60, RED, 0) && ie_doc_undo(d) && view_same(d, want));
    free(want);

    ie_doc_free(d);
}

/* Text knows where it is, whatever the view does. */
static void test_endless_text(void) {
    size_t n = 0;
    uint8_t *font = read_font(&n);
    if (!font) return;
    ie_doc *d = endless();
    int x, y;
    zoom_levels(d, 5);
    middle(d, &x, &y);
    ie_text t;
    memset(&t, 0, sizeof t);
    strcpy(t.text, "H");
    strcpy(t.font, "Test Sans");
    t.x = x;
    t.y = y;
    t.size = 100;
    t.line = 1;
    t.rgb[0] = 255;
    CHECK(ie_doc_preview_text(d, -1, &t, font, n, 0));
    strcpy(t.text, "HH");
    CHECK(ie_doc_preview_text(d, 1, &t, font, n, 0));
    ie_doc_commit_preview(d, NULL);
    CHECK(px_is(d, x + 14, y - 30, RED, 0) && ie_doc_text_at(d, x + 14, y - 30, 1) == 1 &&
          ie_doc_text_at(d, x + 14, y + 40, 1) == -1);
    const int32_t node = ie_doc_text_node(d, 1);
    CHECK(node == ie_doc_view(d)->node && ie_doc_text_node(d, 0) == -1);
    ie_buf o;
    memset(&o, 0, sizeof o);
    char err[200];
    CHECK(ie_io_encode(d, IE_FILE_IEM, &o, NULL, err, sizeof err));
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, NULL, err, sizeof err);
    CHECK(e && ie_doc_text(e, 1) && !strcmp(ie_doc_text(e, 1)->text, "HH") && ie_doc_text(e, 1)->x == x &&
          ie_doc_text_node(e, 1) == ie_doc_view(e)->node);
    ie_doc_free(e);
    ie_buf_free(&o);
    /* Edit it from three levels out: the same place, the same detail. */
    zoom_levels(d, -3);
    ie_doc_hold(d, node);
    t.rgb[0] = 0;
    t.rgb[2] = 255;
    CHECK(ie_doc_preview_text(d, 1, &t, font, n, 0));
    ie_doc_commit_preview(d, NULL);
    ie_doc_hold(d, -1);
    /* Twice the size, seen from there. */
    int mx, my;
    middle(d, &mx, &my);
    const double twice[6] = { 2, 0, -mx, 0, 2, -my };
    CHECK(ie_doc_transform(d, twice, IE_FILTER_SMOOTH) && ie_doc_text(d, 1) &&
          fabs(ie_doc_text(d, 1)->size - (ie_doc_text_node(d, 1) == node ? 200 : 25)) < 0.01);
    zoom_levels(d, 3);
    middle(d, &x, &y);
    CHECK(px_is(d, x + 28, y - 60, BLUE, 40) && ie_doc_undo(d) && px_is(d, x + 14, y - 30, BLUE, 0) && ie_doc_undo(d) &&
          px_is(d, x + 14, y - 30, RED, 0));
    free(font);
    ie_doc_free(d);
}

/* Coverage made elsewhere, as click to select makes it. */
static void test_select_mask(void) {
    ie_doc *d = ie_doc_new(4, 1);
    const uint8_t cover[4] = { 0, 255, 128, 0 }, more[4] = { 255, 0, 0, 0 };
    uint8_t got[4];
    CHECK(d && !ie_doc_selection_flat(d, got));
    CHECK(ie_doc_select_mask(d, cover, IE_SEL_REPLACE) && ie_doc_selection_flat(d, got) && !memcmp(got, cover, 4));
    CHECK(ie_doc_select_mask(d, more, IE_SEL_ADD) && ie_doc_selection_flat(d, got) && got[0] == 255 && got[1] == 255);
    CHECK(ie_doc_undo(d) && ie_doc_selection_flat(d, got) && !memcmp(got, cover, 4));
    ie_doc_free(d);
}

/* Control points that leave the box as it is. */
static void flat_patch(ie_warp *w) {
    w->curved = true;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            w->p[j * 4 + i][0] = w->box[0] + (w->box[2] - w->box[0]) * i / 3.0;
            w->p[j * 4 + i][1] = w->box[1] + (w->box[3] - w->box[1]) * j / 3.0;
        }
}

static ie_warp quad_of(double x0, double y0, double x1, double y1, const double c[8]) {
    ie_warp w = { { x0, y0, x1, y1 }, false, { { 0 } } };
    for (int i = 0; i < 4; i++) {
        w.p[i][0] = c[i * 2];
        w.p[i][1] = c[i * 2 + 1];
    }
    return w;
}

static void test_warp(void) {
    /* 200 x 200 layer of red with a blue left half, on white. */
    ie_doc *d = solid(600, 500, WHITE);
    box(d, "Box", 100, 100, 200, 200, RED);
    uint8_t *half = malloc(100 * 200 * 4);
    for (int i = 0; i < 100 * 200; i++) memcpy(half + i * 4, BLUE, 4);
    CHECK(ie_doc_select_rect(d, 100, 100, 200, 300, IE_SEL_REPLACE) && ie_doc_select_none(d));
    CHECK(ie_doc_add_image_layer(d, "Half", 100, 100, 100, 200, half) && ie_doc_merge_down(d, 2));
    free(half);
    CHECK(ie_doc_layer_count(d) == 2);
    uint8_t *start = flat(d);

    /* Perspective: a narrow top. */
    const double trap[8] = { 150, 100, 250, 100, 300, 300, 100, 300 };
    ie_warp w = quad_of(100, 100, 300, 300, trap);
    CHECK(ie_warp_valid(&w));
    double x, y;
    ie_warp_point(&w, 0.5, 0.5, &x, &y); /* where the diagonals cross */
    CHECK(fabs(x - 200) < 1e-9 && fabs(y - (100 + 200 / 3.0)) < 1e-9);
    CHECK(ie_doc_warp(d, &w, IE_FILTER_SMOOTH));
    CHECK(px_is(d, 120, 110, WHITE, 0) && px_is(d, 280, 110, WHITE, 0) && px_is(d, 170, 110, BLUE, 0) &&
          px_is(d, 230, 110, RED, 0) && px_is(d, 110, 295, BLUE, 0) && px_is(d, 290, 295, RED, 0));
    /* Two triangles make it: no seam along the diagonals. */
    for (int i = 0; i < 180; i++) {
        const int sx = 200 + (i % 2 ? 20 : -20), sy = 110 + i;
        CHECK(px_is(d, sx, sy, i % 2 ? RED : BLUE, 0));
    }
    /* The halfway line of the old picture is now a third of the way down. */
    CHECK(ie_doc_undo(d) && worst(d, start) == 0);

    /* A patch that changes nothing gives the same picture. */
    ie_warp same = { { 100, 100, 300, 300 }, false, { { 0 } } };
    flat_patch(&same);
    CHECK(ie_doc_warp(d, &same, IE_FILTER_SMOOTH) && worst(d, start) <= 1);
    CHECK(ie_doc_undo(d));
    CHECK(ie_doc_warp(d, &same, IE_FILTER_NEAREST) && worst(d, start) == 0);
    CHECK(ie_doc_undo(d));

    /* Bulge the top edge upwards. */
    ie_warp bend = same;
    bend.p[1][1] -= 60;
    bend.p[2][1] -= 60;
    CHECK(ie_doc_warp(d, &bend, IE_FILTER_SMOOTH) && px_is(d, 180, 62, BLUE, 0) && px_is(d, 220, 62, RED, 0) &&
          px_is(d, 110, 70, WHITE, 0) && px_is(d, 150, 298, BLUE, 0));
    CHECK(ie_doc_undo(d) && worst(d, start) == 0);

    /* A parallelogram is the affine transform. */
    const double lean[8] = { 140, 100, 340, 100, 300, 300, 100, 300 };
    ie_warp skew = quad_of(100, 100, 300, 300, lean);
    CHECK(ie_doc_warp(d, &skew, IE_FILTER_SMOOTH));
    uint8_t *a = flat(d);
    const double m[6] = { 1, -0.2, 60, 0, 1, 0 };
    CHECK(ie_doc_undo(d) && ie_doc_transform(d, m, IE_FILTER_SMOOTH) && worst(d, a) == 0 && ie_doc_undo(d));
    free(a);

    /* Shapes that cannot be. */
    const double bow[8] = { 100, 100, 300, 100, 100, 300, 300, 300 },
                 dent[8] = { 100, 100, 300, 100, 160, 160, 100, 300 };
    ie_warp bad = quad_of(100, 100, 300, 300, bow);
    CHECK(!ie_warp_valid(&bad) && !ie_doc_warp(d, &bad, IE_FILTER_SMOOTH));
    bad = quad_of(100, 100, 300, 300, dent);
    CHECK(!ie_warp_valid(&bad) && !ie_doc_warp(d, &bad, IE_FILTER_SMOOTH));
    bad = w;
    bad.p[2][0] = 1e8;
    CHECK(!ie_doc_warp(d, &bad, IE_FILTER_SMOOTH) && worst(d, start) == 0);

    /* Only the selected pixels, and the selection follows. */
    CHECK(ie_doc_select_rect(d, 100, 100, 200, 300, IE_SEL_REPLACE));
    const double away[8] = { 370, 100, 430, 100, 460, 300, 340, 300 };
    ie_warp part = quad_of(100, 100, 200, 300, away);
    int b[4];
    CHECK(ie_doc_warp(d, &part, IE_FILTER_SMOOTH) && px_is(d, 150, 200, WHITE, 0) && px_is(d, 250, 200, RED, 0) &&
          px_is(d, 400, 200, BLUE, 0));
    CHECK(ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && b[0] == 340 && b[1] == 100 && b[2] == 460 &&
          b[3] == 300);
    CHECK(ie_doc_undo(d) && ie_doc_select_none(d) && worst(d, start) == 0);

    /* Shrinking a long way keeps the average: thin stripes turn to an even grey. */
    ie_doc *s = solid(600, 600, WHITE);
    uint8_t *stripes = malloc(512 * 512 * 4);
    for (int i = 0; i < 512 * 512; i++) memcpy(stripes + i * 4, (i % 512) & 1 ? WHITE : BLACK, 4);
    CHECK(ie_doc_add_image_layer(s, "Stripes", 0, 0, 512, 512, stripes));
    free(stripes);
    const double far[8] = { 30, 0, 90, 0, 100, 80, 20, 80 };
    ie_warp small = quad_of(0, 0, 512, 512, far);
    CHECK(ie_doc_warp(s, &small, IE_FILTER_SMOOTH));
    const uint8_t grey[4] = { 188, 188, 188, 255 }; /* half the light */
    for (int i = 0; i < 30; i++) CHECK(px_is(s, 45 + i, 40, grey, 6));
    ie_doc_free(s);

    /* 16 and 32 bits per channel keep their depth. */
    const ie_format deep[2] = { IE_FMT_RGBA16, IE_FMT_RGBA32F };
    for (int k = 0; k < 2; k++) {
        CHECK(ie_doc_set_format(d, deep[k]) && ie_doc_warp(d, &w, IE_FILTER_SMOOTH) && ie_doc_format(d) == deep[k]);
        CHECK(px_is(d, 170, 110, BLUE, 1) && px_is(d, 290, 295, RED, 1) && px_is(d, 120, 110, WHITE, 1));
        CHECK(ie_doc_warp(d, &bend, IE_FILTER_SMOOTH));
        CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_undo(d));
    }

    /* A fold lies with its later columns on top. */
    ie_warp fold = same;
    for (int j = 0; j < 4; j++) {
        fold.p[j * 4 + 1][0] = 400;
        fold.p[j * 4 + 2][0] = 360;
        fold.p[j * 4 + 3][0] = 200;
    }
    CHECK(ie_doc_warp(d, &fold, IE_FILTER_SMOOTH) && px_is(d, 250, 200, RED, 0) && px_is(d, 110, 200, BLUE, 0));
    CHECK(ie_doc_undo(d) && worst(d, start) == 0);

    /* An infinite canvas takes a slant but no perspective yet. */
    ie_doc *e = ie_doc_new_infinite(WHITE);
    CHECK(e != NULL);
    box(e, "Box", 100, 100, 200, 200, RED);
    CHECK(!ie_doc_warp(e, &w, IE_FILTER_SMOOTH) && !ie_doc_warp(e, &bend, IE_FILTER_SMOOTH));
    CHECK(ie_doc_warp(e, &skew, IE_FILTER_SMOOTH) && px_is(e, 320, 110, RED, 0) && px_is(e, 120, 110, WHITE, 0));
    ie_doc_free(e);

    /* A mask bends with its layer. */
    CHECK(ie_doc_select_rect(d, 100, 100, 300, 200, IE_SEL_REPLACE) && ie_doc_add_mask(d, 1, IE_MASK_FROM_SELECTION) &&
          ie_doc_select_none(d));
    CHECK(px_is(d, 250, 250, WHITE, 0));
    CHECK(ie_doc_warp(d, &w, IE_FILTER_SMOOTH) && px_is(d, 230, 130, RED, 0) && px_is(d, 230, 200, WHITE, 0));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));
    free(start);
    ie_doc_free(d);
}

int main(void) {
    test_select_mask();
    test_groups();
    test_masks();
    test_adjust();
    test_colour_adjustments();
    test_adjustment_files();
    test_histogram();
    test_selection();
    test_gradient_clone();
    test_transform();
    test_warp();
    test_canvas();
    test_text();
    test_font_looks();
    test_project_file();
    test_wrap_editing();
    test_infinite_editing();
    test_endless_selection();
    test_endless_paint();
    test_endless_layers();
    test_endless_transform();
    test_endless_text();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
