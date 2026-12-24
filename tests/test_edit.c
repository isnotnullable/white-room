/* SPDX-License-Identifier: MIT */
/* Groups, masks, adjustments, selections, geometry, gradients and text. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failed++; \
    fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)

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
    for (size_t i = 0; i < (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4; i++) if (abs(p[i] - want[i]) > w) w = abs(p[i] - want[i]);
    free(p);
    return w;
}
static bool px_is(ie_doc *d, int x, int y, const uint8_t want[4], int tol) {
    uint8_t p[4];
    if (!ie_doc_pick(d, x, y, p)) return false;
    for (int c = 0; c < 4; c++) if (abs(p[c] - want[c]) > tol) {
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
    for (int y = 0; y < ie_doc_height(d); y++) for (int x = 0; x < ie_doc_width(d); x++) a += sel_at(d, x, y) / 255.0;
    return a;
}
static void set(ie_doc *d, int i, float opacity, ie_blend blend, bool pass) {
    ie_layer_props p = *ie_doc_layer(d, i);
    p.opacity = opacity; p.blend = blend; p.pass_through = pass;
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
    CHECK(ie_doc_move_layer_step(d, 2, true) && ie_doc_layer_depth(d, 3) == 0 && !strcmp(ie_doc_layer(d, 3)->name, "red"));
    CHECK(!ie_doc_move_layer_step(d, 3, true));
    CHECK(ie_doc_move_layer_step(d, 3, false) && ie_doc_layer_depth(d, 2) == 1 && !strcmp(ie_doc_layer(d, 2)->name, "red"));
    /* Whole groups: duplicate, move, merge, ungroup, delete. */
    ie_doc_set_active(d, 3);
    CHECK(ie_doc_duplicate_layer(d, 3) && ie_doc_layer_count(d) == 7 && ie_doc_active(d) == 6 && ie_doc_layer_first(d, 6) == 4);
    CHECK(ie_doc_move_layer_step(d, 6, false) && ie_doc_layer_first(d, 5) == 3 && ie_doc_layer_depth(d, 5) == 1);   /* into the other */
    CHECK(ie_doc_layer_first(d, 6) == 1 && ie_doc_active(d) == 5);
    uint8_t *look = flat(d);
    CHECK(ie_doc_ungroup(d, 5) && ie_doc_layer_count(d) == 6 && worst(d, look) == 0);
    set(d, 2, 1, IE_BLEND_NORMAL, false); set(d, 4, 1, IE_BLEND_NORMAL, false);
    free(look); look = flat(d);
    CHECK(ie_doc_merge_group(d, 5) && ie_doc_layer_count(d) == 2 && worst(d, look) <= 1);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 6 && ie_doc_delete_layer(d, 5) && ie_doc_layer_count(d) == 1 && worst(d, start) == 0);
    CHECK(ie_doc_undo(d) && ie_doc_flatten_layers(d) && ie_doc_is_flat(d) && worst(d, look) <= 1);
    CHECK(!ie_doc_delete_layer(d, 0));
    /* New layers go inside a selected group; empty groups are harmless. */
    CHECK(ie_doc_add_group(d, "E") && ie_doc_active(d) == 1 && worst(d, look) <= 1);
    CHECK(ie_doc_add_layer(d, "in") && ie_doc_active(d) == 1 && ie_doc_layer_depth(d, 1) == 1 && ie_doc_layer_kind(d, 2) == IE_LAYER_GROUP);
    round_trip(d, start, 300, 280);
    free(look); free(start);
    ie_doc_free(d);
}

static void test_masks(void) {
    ie_doc *d = solid(400, 300, WHITE);
    uint8_t *start = flat(d);
    box(d, "red", 0, 0, 400, 300, RED);
    CHECK(ie_doc_target(d) == IE_TARGET_PIXELS);
    CHECK(ie_doc_select_rect(d, 100, 100, 300, 200, IE_SEL_REPLACE));
    CHECK(ie_doc_add_mask(d, 1, IE_MASK_FROM_SELECTION) && ie_doc_target(d) == IE_TARGET_MASK);
    CHECK(px_is(d, 150, 150, RED, 0) && px_is(d, 50, 50, WHITE, 0) && px_is(d, 299, 199, RED, 0) && px_is(d, 300, 200, WHITE, 0));
    CHECK(ie_doc_select_none(d));
    /* Paint on the mask: white shows, black and the eraser hide. */
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 20; b.hardness = 1; b.opacity = 1;
    memset(b.rgb, 255, 3);
    CHECK(ie_doc_stroke_begin(d, &b, 50, 50, 1)); ie_doc_stroke_end(d);
    CHECK(px_is(d, 50, 50, RED, 0));
    memset(b.rgb, 0, 3);
    CHECK(ie_doc_stroke_begin(d, &b, 150, 150, 1)); ie_doc_stroke_end(d);
    CHECK(px_is(d, 150, 150, WHITE, 0));
    b.erase = true;
    CHECK(ie_doc_stroke_begin(d, &b, 200, 150, 1)); ie_doc_stroke_end(d);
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
    free(look); free(start);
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
    a = ie_adjust_default(IE_ADJUST_HUE); a.v[0] = 120;
    CHECK(ie_doc_add_adjustment(d, "Hue", &a));      /* red turns towards green; still masked by the selection */
    const uint8_t turned[4] = { 50, 200, 100, 255 };
    CHECK(px_is(d, 100, 50, turned, 1));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.adjust = ie_adjust_default(IE_ADJUST_HUE); p.adjust.v[1] = -1;
    CHECK(ie_doc_preview_props(d, 1, &p));
    ie_doc_commit_preview(d, "Edit adjustment");
    const uint8_t grey[4] = { 125, 125, 125, 255 };
    CHECK(px_is(d, 100, 50, grey, 1));
    p.adjust = ie_adjust_default(IE_ADJUST_CURVES);
    p.adjust.npts = 3; p.adjust.px[1] = 0.5f; p.adjust.py[1] = 0.8f; p.adjust.px[2] = p.adjust.py[2] = 1;
    CHECK(ie_doc_set_props(d, 1, &p, NULL));
    uint8_t q[4];
    CHECK(ie_doc_pick(d, 100, 50, q) && q[0] > 200 && q[1] > 100 && q[2] > 50);
    p.adjust = ie_adjust_default(IE_ADJUST_THRESHOLD);
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && ie_doc_pick(d, 100, 50, q) && (q[0] == 0 || q[0] == 255));
    p.adjust.v[0] = NAN; p.adjust.type = 99;
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && ie_doc_layer(d, 1)->adjust.type == 0);
    round_trip(d, start, 300, 100);
    free(look); free(start);
    ie_doc_free(d);
}

static void test_selection(void) {
    ie_doc *d = solid(600, 500, WHITE);
    CHECK(ie_doc_select_rect(d, 10, 20, 110, 70, IE_SEL_REPLACE) && fabs(sel_area(d) - 5000) < 0.01);
    CHECK(!ie_doc_modified(d) && ie_doc_can_undo(d));      /* selecting is no change to save */
    CHECK(ie_doc_select_rect(d, 60, 20, 160, 70, IE_SEL_ADD) && fabs(sel_area(d) - 7500) < 0.01);
    CHECK(ie_doc_select_rect(d, 0, 0, 60, 500, IE_SEL_SUBTRACT) && fabs(sel_area(d) - 5000) < 0.01);
    CHECK(ie_doc_select_rect(d, 0, 0, 110, 500, IE_SEL_INTERSECT) && fabs(sel_area(d) - 2500) < 0.01);
    int b[4];
    CHECK(ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && b[0] == 60 && b[1] == 20 && b[2] == 110 && b[3] == 70);
    CHECK(ie_doc_select_invert(d) && fabs(sel_area(d) - (300000 - 2500)) < 0.01);
    CHECK(ie_doc_select_rect(d, 60, 20, 110, 70, IE_SEL_INTERSECT) && !ie_doc_has_selection(d));    /* nothing left */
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
    CHECK(sel_at(d, 181, 250) == 255 && sel_at(d, 178, 250) == 0 && sel_at(d, 182, 182) == 0 && sel_at(d, 189, 189) == 255);
    CHECK(ie_doc_select_grow(d, -20) && ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && abs(b[0] - 200) <= 1 && abs(b[2] - 300) <= 1);
    CHECK(ie_doc_select_all(d) && ie_doc_select_grow(d, -5) && fabs(sel_area(d) - 300000) < 0.01);     /* no border from the canvas edge */
    CHECK(ie_doc_select_rect(d, 200, 200, 300, 300, IE_SEL_REPLACE) && ie_doc_select_feather(d, 10));
    CHECK(abs(sel_at(d, 200, 250) - 134) < 15 && sel_at(d, 250, 250) == 255 && sel_at(d, 180, 250) == 0 && fabs(sel_area(d) - 10000) < 150);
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
    br.size = 100; br.hardness = 1; br.opacity = 1; br.rgb[2] = 255;
    CHECK(ie_doc_stroke_begin(d, &br, 315, 65, 1)); ie_doc_stroke_end(d);
    CHECK(px_is(d, 315, 65, BLUE, 0) && px_is(d, 325, 65, RED, 0) && px_is(d, 350, 65, WHITE, 0));
    CHECK(ie_doc_fill(d, 325, 65, GREEN, 255) && px_is(d, 325, 65, RED, 0));
    int x, y, w, h;
    uint8_t *cp = ie_doc_copy_selected(d, false, &x, &y, &w, &h);
    CHECK(cp && x == 310 && y == 60 && w == 10 && h == 10 && !memcmp(cp, GREEN, 4));
    free(cp);
    CHECK(ie_doc_layer_from_selected(d, true) && ie_doc_layer_count(d) == 3 && px_is(d, 315, 65, GREEN, 0));
    CHECK(ie_doc_delete_layer(d, 2) && px_is(d, 315, 65, WHITE, 0) && px_is(d, 325, 65, RED, 0));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_clear_selected(d) && px_is(d, 315, 65, WHITE, 0) && px_is(d, 325, 65, RED, 0));
    ie_doc_free(d);
}

static void test_gradient_clone(void) {
    ie_doc *d = solid(500, 300, WHITE);
    ie_gradient g;
    memset(&g, 0, sizeof g);
    g.x1 = 500; g.opacity = 1;
    memcpy(g.from, BLACK, 4); memcpy(g.to, WHITE, 4);
    CHECK(ie_doc_gradient(d, &g));
    const uint8_t mid[4] = { 128, 128, 128, 255 };
    CHECK(px_is(d, 0, 10, BLACK, 1) && px_is(d, 250, 290, mid, 1) && px_is(d, 499, 10, WHITE, 1));
    g.shape = IE_GRADIENT_RADIAL; g.x0 = 250; g.y0 = 150; g.x1 = 350; g.y1 = 150;
    memcpy(g.from, RED, 4); memcpy(g.to, CLEAR, 4);
    CHECK(ie_doc_gradient(d, &g) && px_is(d, 250, 150, RED, 8) && px_is(d, 0, 10, BLACK, 1));
    g.x1 = g.x0; g.y1 = g.y0;
    CHECK(!ie_doc_gradient(d, &g));
    ie_doc_free(d);

    d = solid(600, 300, WHITE);
    box(d, "s", 20, 20, 30, 30, RED);
    CHECK(ie_doc_merge_down(d, 1));
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 40; b.hardness = 1; b.opacity = 1; b.clone = true; b.clone_dx = -400; b.clone_dy = -100;
    CHECK(ie_doc_stroke_begin(d, &b, 435, 135, 1)); ie_doc_stroke_end(d);
    CHECK(px_is(d, 435, 135, RED, 0) && px_is(d, 450, 135, WHITE, 0) && px_is(d, 419, 135, WHITE, 0) && px_is(d, 420, 135, RED, 0));
    /* The source is the picture before the stroke, even where the stroke has been. */
    b.clone_dx = -10; b.clone_dy = 0; b.size = 10;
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
    CHECK(ie_doc_transform(d, away, IE_FILTER_SMOOTH) && px_is(d, 0, 110, RED, 0) && px_is(d, 19, 136, RED, 0) && px_is(d, 20, 136, WHITE, 0));
    CHECK(!ie_doc_is_flat(d));
    CHECK(ie_doc_transform(d, back, IE_FILTER_SMOOTH) && worst(d, look) == 0);
    /* Quarter turn about (125, 115), exactly. */
    const double turn[6] = { 0, -1, 240, 1, 0, -10 };
    CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH) && px_is(d, 110, 90, RED, 0) && px_is(d, 139, 139, RED, 0) && px_is(d, 140, 139, WHITE, 0) && px_is(d, 109, 100, WHITE, 0));
    CHECK(ie_doc_undo(d));
    /* Whole-number scaling keeps the edges crisp. */
    const double twice[6] = { 2, 0, 0, 0, 2, 0 }, third[6] = { 1 / 3.0, 0, 0, 0, 1 / 3.0, 0 };
    CHECK(ie_doc_transform(d, twice, IE_FILTER_SMOOTH) && px_is(d, 200, 200, RED, 0) && px_is(d, 299, 259, RED, 0) && px_is(d, 300, 259, WHITE, 0) && px_is(d, 199, 230, WHITE, 0));
    CHECK(ie_doc_undo(d) && ie_doc_transform(d, third, IE_FILTER_SMOOTH) && px_is(d, 40, 38, RED, 0) && px_is(d, 60, 38, WHITE, 0));
    CHECK(ie_doc_undo(d));
    /* 45 degrees: full inside, area kept. */
    const double s = sqrt(0.5), rot[6] = { s, -s, 125 - s * 125 + s * 115, s, s, 115 - s * 125 - s * 115 };
    CHECK(ie_doc_transform(d, rot, IE_FILTER_SMOOTH) && px_is(d, 125, 115, RED, 0));
    CHECK(ie_doc_select_layer(d, 1, IE_SEL_REPLACE) && fabs(sel_area(d) - 1500) < 8);
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));
    const double tiny[6] = { 0.2 * s, -0.2 * s, 300, 0.2 * s, 0.2 * s, 300 };
    CHECK(ie_doc_transform(d, tiny, IE_FILTER_SMOOTH) && ie_doc_select_layer(d, 1, IE_SEL_REPLACE) && fabs(sel_area(d) - 60) < 3);
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));
    const double flatm[6] = { 0, 0, 0, 0, 0, 0 }, nan[6] = { NAN, 0, 0, 0, 1, 0 }, far[6] = { 1, 0, 1e8, 0, 1, 0 };
    CHECK(!ie_doc_transform(d, flatm, IE_FILTER_SMOOTH) && !ie_doc_transform(d, nan, IE_FILTER_SMOOTH) && !ie_doc_transform(d, far, IE_FILTER_SMOOTH));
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
    CHECK(ie_doc_transform(d, right, IE_FILTER_SMOOTH) && px_is(d, 305, 110, RED, 0) && px_is(d, 105, 110, WHITE, 0) && px_is(d, 115, 110, RED, 0));
    CHECK(ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && b[0] == 300 && b[2] == 310);
    CHECK(ie_doc_select_none(d));
    /* A group moves with everything in it. */
    CHECK(ie_doc_group_layer(d, 1, "G") && ie_doc_transform(d, right, IE_FILTER_SMOOTH) && px_is(d, 505, 110, RED, 0));
    round_trip(d, start, 600, 500);
    free(look); free(start);
    ie_doc_free(d);
}

static void test_canvas(void) {
    ie_doc *d = solid(700, 400, WHITE);
    uint8_t *start = flat(d);
    box(d, "r", 300, 200, 50, 40, RED);
    CHECK(ie_doc_select_rect(d, 300, 200, 320, 240, IE_SEL_REPLACE));
    CHECK(ie_doc_set_canvas(d, 290, 190, 100, 80, true, "Crop") && ie_doc_width(d) == 100 && ie_doc_height(d) == 80);
    CHECK(px_is(d, 10, 10, RED, 0) && px_is(d, 59, 49, RED, 0) && px_is(d, 60, 49, WHITE, 0) && sel_at(d, 10, 10) == 255 && sel_at(d, 30, 10) == 0);
    int budget = 100;
    CHECK(ie_doc_min_level(d) == 0 && ie_doc_view_prepare(d, 0, 0, 0, &budget));
    CHECK(ie_doc_set_canvas(d, -20, -10, 140, 100, false, NULL) && px_is(d, 0, 0, CLEAR, 0) && px_is(d, 30, 20, RED, 0));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_width(d) == 700 && ie_doc_min_level(d) == -2 && px_is(d, 300, 200, RED, 0));
    /* Without cutting, the rest is still there when the canvas grows again. */
    uint8_t *look = flat(d);
    CHECK(ie_doc_set_canvas(d, 290, 190, 100, 80, false, NULL) && !ie_doc_is_flat(d));
    CHECK(ie_doc_set_canvas(d, -290, -190, 700, 400, false, NULL) && worst(d, look) == 0);
    /* Turns come back to the start. */
    CHECK(ie_doc_turn_image(d, IE_TURN_RIGHT) && ie_doc_width(d) == 400 && px_is(d, 399 - 200, 300, RED, 0) && px_is(d, 399 - 239, 349, RED, 0));
    CHECK(ie_doc_turn_image(d, IE_TURN_LEFT) && worst(d, look) == 0);
    CHECK(ie_doc_turn_image(d, IE_FLIP_X) && px_is(d, 699 - 300, 200, RED, 0) && ie_doc_turn_image(d, IE_FLIP_Y));
    CHECK(ie_doc_turn_image(d, IE_TURN_HALF) && worst(d, look) == 0);
    /* Resizing keeps solid edges solid, and flat colour flat. */
    CHECK(ie_doc_scale_image(d, 350, 200, IE_FILTER_SMOOTH) && px_is(d, 0, 0, WHITE, 0) && px_is(d, 349, 199, WHITE, 0) && px_is(d, 160, 110, RED, 0));
    CHECK(ie_doc_scale_image(d, 1050, 610, IE_FILTER_SMOOTH) && px_is(d, 1049, 609, WHITE, 0) && px_is(d, 480, 335, RED, 0));
    CHECK(ie_doc_scale_image(d, 105, 61, IE_FILTER_NEAREST) && px_is(d, 104, 60, WHITE, 0) && px_is(d, 48, 33, RED, 0));
    CHECK(!ie_doc_scale_image(d, 0, 5, IE_FILTER_SMOOTH) && !ie_doc_set_canvas(d, 0, 0, 20000, 5, true, NULL));
    round_trip(d, start, 700, 400);
    free(look); free(start);
    ie_doc_free(d);
}

static uint8_t *read_font(size_t *n) {
    static const char *const FONTS[] = { "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "C:/Windows/Fonts/arial.ttf",
                                         "/System/Library/Fonts/Supplemental/Arial.ttf" };
    for (int i = 0; i < 3; i++) {
        FILE *f = fopen(FONTS[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        const long len = ftell(f);
        rewind(f);
        uint8_t *p = len > 0 ? malloc((size_t)len) : NULL;
        const bool ok = p && fread(p, 1, (size_t)len, f) == (size_t)len;
        fclose(f);
        if (ok) { *n = (size_t)len; return p; }
        free(p);
    }
    return NULL;
}

static void test_text(void) {
    size_t n = 0;
    uint8_t *font = read_font(&n);
    if (!font) { printf("no known font on this machine: text not tested\n"); return; }
    ie_doc *d = solid(600, 300, WHITE);
    uint8_t *start = flat(d);
    ie_text t;
    memset(&t, 0, sizeof t);
    strcpy(t.text, "H"); strcpy(t.font, "Test Sans");
    t.x = 50; t.y = 150; t.size = 100; t.line = 1; t.rgb[0] = 255;
    CHECK(ie_font_ok(font, n, 0) && !ie_font_ok((const uint8_t *)"nonsense nonsense", 17, 0));
    CHECK(ie_doc_preview_text(d, -1, &t, font, n, 0) && ie_doc_layer_count(d) == 2);
    strcpy(t.text, "HH\nH \xFF\xE2\x82");              /* typing on, with damaged UTF-8 at the end */
    CHECK(ie_doc_preview_text(d, ie_doc_active(d), &t, font, n, 0));
    ie_doc_commit_preview(d, NULL);
    CHECK(!strcmp(ie_doc_undo_label(d), "Add text") && !strcmp(ie_doc_layer(d, 1)->name, "HH"));
    CHECK(px_is(d, 64, 120, RED, 0) && px_is(d, 64, 230, RED, 0) && px_is(d, 80, 140, WHITE, 0));
    CHECK(ie_doc_target(d) == IE_TARGET_NONE);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 1 && !ie_doc_can_undo(d) && ie_doc_active(d) == 0);
    CHECK(ie_doc_redo(d) && ie_doc_text(d, 1) && !strcmp(ie_doc_text(d, 1)->font, "Test Sans"));
    const double m[6] = { 0.5, 0, 10, 0, 0.5, 20 };
    CHECK(ie_doc_transform(d, m, IE_FILTER_SMOOTH) && ie_doc_text(d, 1) && ie_doc_text(d, 1)->size == 50 && ie_doc_text(d, 1)->x == 35);
    t = *ie_doc_text(d, 1);
    t.rgb[0] = 0;
    CHECK(ie_doc_preview_text(d, 1, &t, font, n, 0) && !strcmp(ie_doc_undo_label(d), "Edit text"));
    ie_doc_commit_preview(d, NULL);
    CHECK(ie_doc_rasterize(d, 1) && !ie_doc_text(d, 1) && ie_doc_target(d) == IE_TARGET_PIXELS && ie_doc_undo(d));
    t.size = NAN;
    CHECK(!ie_doc_preview_text(d, 1, &t, font, n, 0));
    round_trip(d, start, 600, 300);
    free(start); free(font);
    ie_doc_free(d);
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
    a.npts = 3; a.px[1] = 0.25f; a.py[1] = 0.5f; a.px[2] = a.py[2] = 1;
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
            CHECK(ie_doc_layer_kind(d, i) == ie_doc_layer_kind(e, i) && ie_doc_layer_depth(d, i) == ie_doc_layer_depth(e, i));
            CHECK(ie_doc_has_mask(d, i) == ie_doc_has_mask(e, i) && !strcmp(p->name, q->name) && p->blend == q->blend);
            CHECK(p->pass_through == q->pass_through && fabsf(p->opacity - q->opacity) < 1e-5f && !memcmp(&p->adjust, &q->adjust, sizeof p->adjust));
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
    if (kind == SEL_ELLIPSE) CHECK(ie_doc_select_ellipse(d, x, y, x + 120, y + 80, IE_SEL_REPLACE));
    else if (kind == SEL_LASSO) CHECK(ie_doc_select_polygon(d, tri, 3, IE_SEL_REPLACE));
    else CHECK(ie_doc_select_rect(d, x, y, x + 120, y + 80, IE_SEL_REPLACE));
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
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
                off += sel_at(a, x, y) != sel_at(b, (int)ie_floormod(x + dx, W), (int)ie_floormod(y + dy, H));
            CHECK(off == 0);
        }
    }
    CHECK(ie_doc_select_rect(b, -50, 10, 1000, 20, IE_SEL_REPLACE) && fabs(sel_area(b) - W * 10) < 1e-6);

    /* Paint, fill and gradient stay inside a selection that crosses the seam. */
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 60; br.hardness = 1; br.opacity = 1; br.rgb[0] = 255;
    CHECK(ie_doc_select_rect(b, 280, 100, 320, 140, IE_SEL_REPLACE));
    CHECK(ie_doc_stroke_begin(b, &br, 300, 120, 1));
    ie_doc_stroke_end(b);
    CHECK(px_is(b, 285, 120, RED, 0) && px_is(b, 15, 120, RED, 0) && px_is(b, 275, 120, WHITE, 0) && px_is(b, 25, 120, WHITE, 0));
    CHECK(ie_doc_fill(b, -5, 120, BLUE, 0) && px_is(b, 285, 120, BLUE, 0) && px_is(b, 15, 120, BLUE, 0) && px_is(b, 25, 120, WHITE, 0));

    /* The wand goes on across the seam, and clone reads across it. */
    CHECK(ie_doc_select_none(b) && ie_doc_select_similar(b, 295 - W, 120, 0, true, false, IE_SEL_REPLACE));
    CHECK(fabs(sel_area(b) - 40 * 40) < 1e-6 && sel_at(b, 5, 120) == 255);
    CHECK(ie_doc_select_none(b));
    br.clone = true; br.size = 20; br.clone_dx = 150; br.clone_dy = 0;
    CHECK(ie_doc_stroke_begin(b, &br, 150, 120, 1));
    ie_doc_stroke_end(b);
    CHECK(px_is(b, 145, 120, BLUE, 0) && px_is(b, 155, 120, BLUE, 0) && px_is(b, 150, 135, WHITE, 0));

    /* Masks paint across it too, and the project keeps both. */
    CHECK(ie_doc_add_mask(b, 0, IE_MASK_SHOW_ALL) && ie_doc_target(b) == IE_TARGET_MASK);
    br.clone = false; br.erase = true;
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

static bool all_refused(ie_doc *d) {
    const double m[6] = { 1, 0, 5, 0, 1, 5 };
    const ie_adjust adj = ie_adjust_default(IE_ADJUST_INVERT);
    const ie_gradient g = { IE_GRADIENT_LINEAR, 0, 0, 10, 10, { 0, 0, 0, 255 }, { 0, 0, 0, 255 }, 1 };
    ie_brush br;
    memset(&br, 0, sizeof br);
    br.size = 10; br.opacity = 1; br.clone = true;
    int x, y, w, h;
    uint8_t *copy = ie_doc_copy_selected(d, true, &x, &y, &w, &h);
    free(copy);
    return !copy && !ie_doc_select_all(d) && !ie_doc_select_none(d) && !ie_doc_select_invert(d) && !ie_doc_select_rect(d, 0, 0, 9, 9, IE_SEL_REPLACE) &&
           !ie_doc_select_ellipse(d, 0, 0, 9, 9, IE_SEL_ADD) && !ie_doc_select_similar(d, 0, 0, 0, true, true, IE_SEL_REPLACE) &&
           !ie_doc_select_layer(d, 0, IE_SEL_REPLACE) && !ie_doc_select_grow(d, 3) && !ie_doc_select_feather(d, 3) &&
           !ie_doc_clear_selected(d) && !ie_doc_layer_from_selected(d, false) && !ie_doc_gradient(d, &g) &&
           !ie_doc_transform(d, m, IE_FILTER_SMOOTH) && !ie_doc_lift_begin(d) && !ie_doc_set_canvas(d, 0, 0, 9, 9, true, "x") &&
           !ie_doc_scale_image(d, 9, 9, IE_FILTER_SMOOTH) && !ie_doc_turn_image(d, IE_TURN_LEFT) && !ie_doc_add_group(d, "g") &&
           !ie_doc_group_layer(d, 0, "g") && !ie_doc_ungroup(d, 0) && !ie_doc_merge_group(d, 0) && !ie_doc_flatten_layers(d) &&
           !ie_doc_add_adjustment(d, "a", &adj) && !ie_doc_add_mask(d, 0, IE_MASK_SHOW_ALL) && !ie_doc_rasterize(d, 0) &&
           !ie_doc_stroke_begin(d, &br, 0, 0, 1);
}

static void test_infinite_editing(void) {
    ie_doc *d = solid(400, 300, WHITE);
    box(d, "Box", 50, 50, 100, 100, RED);
    ie_doc *e = ie_doc_to_infinite(d);
    CHECK(e && ie_doc_layer_count(e) == 2 && all_refused(e) && !ie_doc_can_undo(e));
    if (e) {                                         /* plain layers still work */
        ie_view_resize(e, 800, 600);
        ie_view_home(e);
        const ie_view v = *ie_doc_view(e);
        const int x = (int)(v.x + 400), y = (int)(v.y + 300);        /* the image's corner */
        box(e, "Pasted", x + 500, y + 10, 50, 50, GREEN);
        CHECK(px_is(e, x + 520, y + 30, GREEN, 0) && px_is(e, x + 60, y + 60, RED, 0));
        CHECK(ie_doc_move_layer_step(e, 2, false) && ie_doc_move_layer_step(e, 1, true) && ie_doc_merge_down(e, 2));
        CHECK(ie_doc_layer_count(e) == 2 && px_is(e, x + 520, y + 30, GREEN, 0) && px_is(e, x + 60, y + 60, RED, 0));
        CHECK(ie_doc_duplicate_layer(e, 1) && ie_doc_delete_layer(e, 2));
        while (ie_doc_can_undo(e)) CHECK(ie_doc_undo(e));
        CHECK(px_is(e, x + 520, y + 30, CLEAR, 0) && px_is(e, x + 60, y + 60, RED, 0));
    }
    ie_doc_free(e);

    /* Groups, masks and adjustments become one layer that looks the same. */
    const ie_adjust adj = ie_adjust_default(IE_ADJUST_INVERT);
    CHECK(ie_doc_group_layer(d, 1, "Group") && ie_doc_select_rect(d, 0, 0, 100, 300, IE_SEL_REPLACE));
    CHECK(ie_doc_add_mask(d, 2, IE_MASK_FROM_SELECTION) && ie_doc_select_none(d));
    ie_doc_set_active(d, 2);
    CHECK(ie_doc_add_adjustment(d, "Invert", &adj) && !ie_doc_layers_plain(d));
    uint8_t *want = flat(d);
    e = ie_doc_to_infinite(d);
    CHECK(e && ie_doc_layer_count(e) == 1 && ie_doc_layers_plain(e));
    if (e) {
        ie_view_resize(e, 800, 600);
        ie_view_home(e);
        const ie_view v = *ie_doc_view(e);
        const int x = (int)(v.x + 400), y = (int)(v.y + 300);
        for (int py = 5; py < 300; py += 40) for (int px = 5; px < 400; px += 40)
            CHECK(px_is(e, x + px, y + py, want + (py * 400 + px) * 4, 0));
        CHECK(px_is(e, x - 1, y, CLEAR, 0));
    }
    free(want);
    ie_doc_free(e);
    ie_doc_free(d);
}

int main(void) {
    test_groups();
    test_masks();
    test_adjust();
    test_selection();
    test_gradient_clone();
    test_transform();
    test_canvas();
    test_text();
    test_project_file();
    test_wrap_editing();
    test_infinite_editing();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
