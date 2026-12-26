/* SPDX-License-Identifier: MIT */
/* Guides, snapping and several picked layers. */
#include "ie/ie_io.h"
#include "ie/ie_layout.h"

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

static const uint8_t WHITE[4] = { 255, 255, 255, 255 }, RED[4] = { 255, 0, 0, 255 }, GREEN[4] = { 0, 255, 0, 255 },
                     BLUE[4] = { 0, 0, 255, 255 };

/* A layer with one filled rectangle. */
static void box(ie_doc *d, const char *name, int x, int y, int w, int h, const uint8_t c[4]) {
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    for (int i = 0; p && i < w * h; i++) memcpy(p + i * 4, c, 4);
    CHECK(p && ie_doc_add_image_layer(d, name, x, y, w, h, p));
    free(p);
}
/* White, then red, green and blue 10 x 10 boxes at x = 0, 100 and 200. */
static ie_doc *picture(void) {
    ie_doc *d = ie_doc_new(400, 300);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", WHITE));
    box(d, "red", 0, 0, 10, 10, RED);
    box(d, "green", 100, 0, 10, 10, GREEN);
    box(d, "blue", 200, 0, 10, 10, BLUE);
    return d;
}
static bool px_is(ie_doc *d, int x, int y, const uint8_t want[4]) {
    uint8_t p[4];
    if (!ie_doc_pick(d, x, y, p)) return false;
    for (int c = 0; c < 4; c++)
        if (abs(p[c] - want[c]) > 1) {
            fprintf(stderr, "  (%d, %d) is %d %d %d %d\n", x, y, p[0], p[1], p[2], p[3]);
            return false;
        }
    return true;
}
static bool named(const ie_doc *d, int i, const char *name) {
    const ie_layer_props *p = ie_doc_layer(d, i);
    return p && !strcmp(p->name, name);
}
static bool move(ie_doc *d, double dx, double dy) {
    const double m[6] = { 1, 0, dx, 0, 1, dy };
    return ie_doc_transform(d, m, IE_FILTER_SMOOTH);
}

static void guides(void) {
    ie_doc *d = picture();
    ie_guide g[8];
    CHECK(ie_doc_guides(d, g, 8) == 0);
    const ie_guide two[2] = { { true, 100 }, { false, 30.5 } };
    CHECK(ie_doc_set_guides(d, two, 2, "Add guide"));
    CHECK(ie_doc_guides(d, g, 8) == 2 && g[0].vertical && g[0].at == 100 && !g[1].vertical && g[1].at == 30.5);
    CHECK(!strcmp(ie_doc_undo_label(d), "Add guide"));
    CHECK(ie_doc_undo(d) && ie_doc_guides(d, g, 8) == 0);
    CHECK(ie_doc_redo(d) && ie_doc_guides(d, g, 8) == 2);

    /* They follow the picture: crop, scale, flip and quarter turn. */
    CHECK(ie_doc_set_canvas(d, 50, 10, 200, 200, false, "Crop"));
    CHECK(ie_doc_guides(d, g, 8) == 2 && g[0].at == 50 && g[1].at == 20.5);
    CHECK(ie_doc_scale_image(d, 400, 400, IE_FILTER_SMOOTH));
    CHECK(ie_doc_guides(d, g, 8) == 2 && g[0].at == 100 && g[1].at == 41);
    CHECK(ie_doc_turn_image(d, IE_FLIP_X));
    CHECK(ie_doc_guides(d, g, 8) == 2 && g[0].vertical && g[0].at == 300);
    CHECK(ie_doc_turn_image(d, IE_TURN_RIGHT));
    CHECK(ie_doc_guides(d, g, 8) == 2 && !g[0].vertical && g[0].at == 300 && g[1].vertical && g[1].at == 359);
    CHECK(ie_doc_undo(d) && ie_doc_guides(d, g, 8) == 2 && g[0].vertical && g[0].at == 300);
    /* A crop that leaves one outside drops it, and undo brings it back. */
    CHECK(ie_doc_set_canvas(d, 0, 0, 200, 200, false, "Crop"));
    CHECK(ie_doc_guides(d, g, 8) == 1 && !g[0].vertical);
    CHECK(ie_doc_undo(d) && ie_doc_guides(d, g, 8) == 2);
    CHECK(ie_doc_set_guides(d, NULL, 0, "Clear guides") && ie_doc_guides(d, g, 8) == 0);
    ie_doc_free(d);
}

static void guide_files(void) {
    static const ie_file_kind KIND[] = { IE_FILE_ORA, IE_FILE_PSD };
    static const char *const NAME[] = { "a.ora", "a.psd" };
    for (int k = 0; k < 2; k++) {
        ie_doc *d = picture();
        const ie_guide two[2] = { { true, 12.5 }, { false, 200 } };
        CHECK(ie_doc_set_guides(d, two, 2, "Add guide"));
        ie_buf b = { 0 };
        char err[256] = "";
        CHECK(ie_io_encode(d, KIND[k], &b, NULL, err, sizeof err));
        bool simplified = false;
        ie_doc *back = ie_io_decode(b.data, b.len, NAME[k], &simplified, err, sizeof err);
        ie_guide g[8];
        CHECK(back && ie_doc_guides(back, g, 8) == 2 && g[0].vertical && g[0].at == 12.5 && g[1].at == 200);
        CHECK(!simplified);
        ie_doc_free(back);
        ie_buf_free(&b);
        ie_doc_free(d);
    }
    /* Guides alone do not stop a picture from being a flat one. */
    ie_doc *d = ie_doc_new(64, 64);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", WHITE) && ie_doc_is_flat(d));
    const ie_guide one = { true, 10 };
    CHECK(ie_doc_set_guides(d, &one, 1, "Add guide") && ie_doc_is_flat(d));
    ie_doc_free(d);
}

static void snapping(void) {
    static ie_snap s;
    ie_snap_clear(&s);
    ie_snap_line(&s, true, 100);
    ie_snap_box(&s, 0, 0, 400, 300);
    double shift, line = -1;
    const double edges[3] = { 90, 97, 104 };
    CHECK(ie_snap_find(&s, true, edges, 3, 8, &shift, &line) && shift == 3 && line == 100);
    CHECK(!ie_snap_find(&s, true, edges, 3, 2, &shift, &line) && shift == 0);
    const double mid[1] = { 148 };
    CHECK(ie_snap_find(&s, false, mid, 1, 5, &shift, &line) && shift == 2 && line == 150);
    s.grid = 64;
    const double near_grid[1] = { 130 };
    CHECK(ie_snap_find(&s, true, near_grid, 1, 5, &shift, &line) && shift == -2 && line == 128);
    const double both[1] = { 96 }; /* 4 from the guide, 32 from the grid */
    CHECK(ie_snap_find(&s, true, both, 1, 40, &shift, &line) && line == 100);
    const double on_grid[1] = { 95 }; /* 1 from the grid, 5 from the guide */
    s.grid = 16;
    CHECK(ie_snap_find(&s, true, on_grid, 1, 8, &shift, &line) && line == 100);
}

static void picking(void) {
    ie_doc *d = picture();
    CHECK(ie_doc_picked_count(d) == 1 && ie_doc_layer_picked(d, 3));
    ie_doc_pick_layer(d, 1, true);
    CHECK(ie_doc_active(d) == 1 && ie_doc_picked_count(d) == 2);
    ie_doc_pick_layer(d, 1, false);
    CHECK(ie_doc_active(d) == 3 && ie_doc_picked_count(d) == 1);
    ie_doc_pick_layer(d, 3, false); /* the last one stays */
    CHECK(ie_doc_picked_count(d) == 1);
    ie_doc_pick_range(d, 1);
    CHECK(ie_doc_picked_count(d) == 3 && ie_doc_active(d) == 1);
    ie_doc_set_active(d, 2);
    CHECK(ie_doc_picked_count(d) == 1);
    CHECK(ie_doc_layer_at(d, 105, 5) == 2 && ie_doc_layer_at(d, 50, 50) == 0 && ie_doc_layer_at(d, -1, 0) == -1);
    int x0, y0, x1, y1;
    CHECK(ie_doc_layer_bounds(d, 2, &x0, &y0, &x1, &y1) && x0 == 100 && y0 == 0 && x1 == 110 && y1 == 10);
    ie_doc_free(d);
}

static void moving(void) {
    ie_doc *d = picture();
    ie_doc_set_active(d, 1);
    ie_doc_pick_layer(d, 3, true); /* red and blue, not green between them */
    int x0, y0, x1, y1, w, h, k;
    CHECK(ie_doc_lift_begin(d));
    CHECK(ie_doc_lift_bounds(d, &x0, &y0, &x1, &y1) && x0 == 0 && x1 == 210 && y1 == 10);
    CHECK(px_is(d, 5, 5, WHITE) && px_is(d, 105, 5, GREEN) && px_is(d, 205, 5, WHITE));
    uint8_t *img = ie_doc_lift_image(d, 512, &w, &h, &k);
    CHECK(img && w == 210 && h == 10 && k == 1);
    if (img) {
        const uint8_t *a = img + (5 * 210 + 5) * 4, *b = img + (5 * 210 + 105) * 4, *c = img + (5 * 210 + 205) * 4;
        CHECK(a[0] == 255 && a[3] == 255 && b[3] == 0 && c[2] == 255 && c[3] == 255);
    }
    free(img);
    ie_doc_lift_end(d);
    CHECK(px_is(d, 5, 5, RED) && ie_doc_layer_count(d) == 4 && ie_doc_active(d) == 3);

    CHECK(move(d, 0, 50));
    CHECK(px_is(d, 5, 55, RED) && px_is(d, 205, 55, BLUE) && px_is(d, 105, 5, GREEN) && px_is(d, 5, 5, WHITE));
    CHECK(ie_doc_picked_count(d) == 2);
    CHECK(ie_doc_undo(d) && px_is(d, 5, 5, RED) && px_is(d, 205, 5, BLUE));

    /* A selection stays where it is when several layers move. */
    CHECK(ie_doc_select_rect(d, 0, 0, 5, 5, IE_SEL_REPLACE));
    ie_doc_set_active(d, 1);
    ie_doc_pick_layer(d, 2, true);
    CHECK(move(d, 0, 100) && px_is(d, 8, 108, RED) && px_is(d, 108, 108, GREEN));
    ie_doc_free(d);
}

static void together(void) {
    ie_doc *d = picture();
    ie_doc_set_active(d, 1);
    ie_doc_pick_layer(d, 3, true);
    CHECK(ie_doc_show_picked(d, false) && px_is(d, 5, 5, WHITE) && px_is(d, 205, 5, WHITE) && px_is(d, 105, 5, GREEN));
    CHECK(ie_doc_undo(d) && px_is(d, 5, 5, RED));

    ie_doc_set_active(d, 1);
    ie_doc_pick_layer(d, 3, true);
    CHECK(ie_doc_delete_picked(d) && ie_doc_layer_count(d) == 2 && named(d, 1, "green"));
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 4);

    ie_doc_set_active(d, 1);
    ie_doc_pick_layer(d, 3, true);
    CHECK(ie_doc_duplicate_picked(d) && ie_doc_layer_count(d) == 6);
    CHECK(named(d, 2, "red copy") && named(d, 5, "blue copy") && ie_doc_active(d) == 5);
    CHECK(ie_doc_picked_count(d) == 2 && ie_doc_layer_picked(d, 2) && ie_doc_layer_picked(d, 5));
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 4);

    ie_doc_set_active(d, 1);
    ie_doc_pick_layer(d, 3, true);
    CHECK(ie_doc_group_picked(d, "Group") && ie_doc_layer_count(d) == 5);
    CHECK(named(d, 1, "green") && named(d, 2, "red") && named(d, 3, "blue") && named(d, 4, "Group"));
    CHECK(ie_doc_layer_kind(d, 4) == IE_LAYER_GROUP && ie_doc_active(d) == 4 && ie_doc_layer_first(d, 4) == 2);
    CHECK(ie_doc_layer_depth(d, 1) == 0 && ie_doc_layer_depth(d, 2) == 1 && ie_doc_picked_count(d) == 1);
    CHECK(px_is(d, 5, 5, RED) && px_is(d, 105, 5, GREEN) && px_is(d, 205, 5, BLUE));
    /* A group and a layer outside it move together; what is inside comes along. */
    ie_doc_pick_layer(d, 1, true);
    ie_doc_pick_layer(d, 2, true);
    CHECK(ie_doc_layer_moves(d, 3) && move(d, 0, 20));
    CHECK(px_is(d, 5, 25, RED) && px_is(d, 105, 25, GREEN) && px_is(d, 205, 25, BLUE) && px_is(d, 5, 5, WHITE));
    int w, h, k;
    CHECK(ie_doc_lift_begin(d));
    uint8_t *img = ie_doc_lift_image(d, 512, &w, &h, &k);
    CHECK(img && w == 210 && h == 10 && img[(5 * 210 + 105) * 4 + 1] == 255 && img[(5 * 210 + 5) * 4] == 255);
    free(img);
    ie_doc_lift_end(d);
    ie_doc_free(d);
}

int main(void) {
    guides();
    guide_files();
    snapping();
    picking();
    moving();
    together();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
