/* SPDX-License-Identifier: MIT */
/* Shape layers: the paths, their pixels at each depth, editing and saving. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"
#include "ie/ie_shape.h"
#include "ie/ie_style.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures, checks;

static double now_ms(void) {
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}
#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(x)) {                                                                                                    \
            failures++;                                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);                                                        \
        }                                                                                                              \
    } while (0)

static ie_shape_style red_fill(void) {
    ie_shape_style s;
    memset(&s, 0, sizeof s);
    s.fill = true;
    const uint8_t red[4] = { 255, 0, 0, 255 }, blue[4] = { 0, 0, 255, 255 };
    memcpy(s.fill_rgba, red, 4);
    memcpy(s.stroke_rgba, blue, 4);
    s.width = 10;
    return s;
}

static ie_doc *new_doc(int w, int h, ie_format fmt) {
    ie_doc *d = ie_doc_new(w, h);
    ie_doc_load_format(d, fmt);
    ie_doc_add_layer(d, "Paper");
    return d;
}

static void pick(ie_doc *d, int x, int y, uint8_t c[4]) {
    memset(c, 0, 4);
    ie_doc_pick(d, x, y, c);
}

static bool add(ie_doc *d, const ie_shape_style *style, const ie_anchor *a, int n) {
    const ie_shape s = { *style, n, a };
    if (!ie_doc_preview_shape(d, -1, &s)) return false;
    ie_doc_commit_preview(d, NULL);
    return true;
}

/* The share of the canvas that is covered, in pixels, from the alpha. */
static double covered_area(ie_doc *d) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    double sum = 0;
    if (px && ie_doc_flatten(d, px))
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) sum += px[i * 4 + 3] / 255.0;
    free(px);
    return sum;
}

static void test_areas(void) {
    ie_anchor a[256];
    ie_shape_style st = red_fill();
    /* A rectangle on half pixels: the edge pixels are half covered. */
    ie_doc *d = new_doc(600, 500, IE_FMT_RGBA8);
    CHECK(add(d, &st, a, ie_path_rect(a, 256, 100.5, 100, 400, 300, 0)));
    CHECK(ie_doc_layer_count(d) == 2 && ie_doc_layer_kind(d, 1) == IE_LAYER_SHAPE);
    uint8_t c[4];
    pick(d, 100, 200, c);
    CHECK(abs(c[3] - 128) <= 1 && c[0] == 255);
    pick(d, 300, 200, c);
    CHECK(c[0] == 255 && c[1] == 0 && c[3] == 255);
    pick(d, 400, 200, c);
    CHECK(c[3] == 0);
    CHECK(fabs(covered_area(d) - 299.5 * 200) < 2);
    ie_doc_free(d);

    d = new_doc(700, 700, IE_FMT_RGBA8);
    CHECK(add(d, &st, a, ie_path_ellipse(a, 256, 50, 50, 650, 650)));
    CHECK(fabs(covered_area(d) - 3.14159265 * 300 * 300) < 3.14159265 * 300 * 300 * 0.002);
    ie_doc_free(d);

    /* An outline 10 wide around a 300 x 200 rectangle covers the length times 10. */
    st.fill = false;
    st.stroke = true;
    for (int join = IE_JOIN_MITRE; join <= IE_JOIN_BEVEL; join++) {
        st.join = join;
        d = new_doc(600, 500, IE_FMT_RGBA8);
        CHECK(add(d, &st, a, ie_path_rect(a, 256, 100, 100, 400, 300, 0)));
        const double want = 1000 * 10 - (join == IE_JOIN_ROUND ? 4 * 25 * (1 - 3.14159265 / 4) : join ? 4 * 12.5 : 0);
        CHECK(fabs(covered_area(d) - want) < 8);
        pick(d, 250, 200, c);
        CHECK(c[3] == 0); /* the middle is open */
        pick(d, 250, 100, c);
        CHECK(c[2] == 255 && c[3] == 255);
        ie_doc_free(d);
    }

    /* Ends of a line, and dashes. */
    for (int cap = IE_CAP_BUTT; cap <= IE_CAP_SQUARE; cap++) {
        st.cap = cap;
        d = new_doc(600, 100, IE_FMT_RGBA8);
        CHECK(add(d, &st, a, ie_path_line(a, 256, 100, 50, 500, 50)));
        const double ends = cap == IE_CAP_BUTT ? 0 : cap == IE_CAP_SQUARE ? 100 : 3.14159265 * 25;
        CHECK(fabs(covered_area(d) - (4000 + ends)) < 5);
        ie_doc_free(d);
    }
    st.cap = IE_CAP_BUTT;
    st.dash = 20;
    st.gap = 20;
    d = new_doc(600, 100, IE_FMT_RGBA8);
    CHECK(add(d, &st, a, ie_path_line(a, 256, 100, 50, 500, 50)));
    CHECK(fabs(covered_area(d) - 2000) < 5);
    ie_doc_free(d);
}

/* Tiles that no edge crosses take a short cut; every pixel must still be right. */
static void test_tiles(void) {
    ie_anchor a[16];
    const ie_shape_style st = red_fill();
    static const double box[4][4] = {
        { 20, 20, 900, 700 }, { 300, 10, 310, 790 }, { -500, 256, 1500, 512 }, { 10, 300, 990, 310 }
    };
    for (int k = 0; k < 4; k++) {
        ie_doc *d = new_doc(1000, 800, IE_FMT_RGBA8);
        CHECK(add(d, &st, a, ie_path_rect(a, 16, box[k][0], box[k][1], box[k][2], box[k][3], 0)));
        uint8_t *px = (uint8_t *)malloc(1000 * 800 * 4);
        CHECK(px && ie_doc_flatten(d, px));
        int wrong = 0;
        for (int y = 0; px && y < 800; y++)
            for (int x = 0; x < 1000; x++) {
                const bool in = x >= box[k][0] && x < box[k][2] && y >= box[k][1] && y < box[k][3];
                wrong += px[(y * 1000 + x) * 4 + 3] != (in ? 255 : 0);
            }
        CHECK(!wrong);
        free(px);
        ie_doc_free(d);
    }
}

static void test_rules_and_star(void) {
    ie_anchor a[256];
    ie_shape_style st = red_fill();
    /* A box inside a box, both the same way round. */
    int n = ie_path_rect(a, 256, 50, 50, 550, 550, 0);
    n += ie_path_rect(a + n, 256 - n, 200, 200, 400, 400, 0);
    uint8_t c[4];
    for (int odd = 0; odd < 2; odd++) {
        st.even_odd = odd;
        ie_doc *d = new_doc(600, 600, IE_FMT_RGBA8);
        CHECK(add(d, &st, a, n));
        pick(d, 300, 300, c);
        CHECK(c[3] == (odd ? 0 : 255));
        pick(d, 100, 300, c);
        CHECK(c[3] == 255);
        ie_doc_free(d);
    }
    CHECK(ie_path_polygon(a, 256, 0, 0, 100, 100, 5, 0.4) == 10);
    CHECK(ie_path_polygon(a, 256, 0, 0, 100, 100, 6, 0) == 6);
    CHECK(ie_path_polygon(a, 3, 0, 0, 100, 100, 6, 0) == 0);
}

static void test_path_edits(void) {
    ie_anchor a[16];
    int n = ie_path_ellipse(a, 16, 0, 0, 200, 200);
    int i;
    double t;
    CHECK(ie_path_nearest(a, n, 100, -3, &i, &t) < 3.01 && i >= 0);
    CHECK(ie_path_next(a, n, 3) == 0);
    CHECK(ie_path_split(a, &n, 1, 0.5) && n == 5);
    CHECK(fabs(hypot(a[2].x - 100, a[2].y - 100) - 100) < 0.1); /* still on the circle */
    ie_path_remove(a, &n, 0);
    CHECK(n == 4 && (a[0].flags & IE_ANCHOR_MOVE) && (a[0].flags & IE_ANCHOR_CLOSED));
    n = ie_path_line(a, 16, 0, 0, 10, 0);
    CHECK(ie_path_next(a, n, 1) == -1);
    CHECK(ie_path_split(a, &n, 0, 0.5) && n == 3 && a[1].x == 5);
}

static void test_depths(void) {
    static const ie_format fmts[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    ie_anchor a[16];
    ie_shape_style st = red_fill();
    st.fill_rgba[1] = 128;
    for (int f = 0; f < 3; f++) {
        ie_doc *d = new_doc(600, 600, fmts[f]);
        CHECK(add(d, &st, a, ie_path_rect(a, 16, 20.25, 20, 580, 580, 0)));
        const ie_tile_store *s = ie_doc_layer_store(d, 1);
        CHECK(ie_tile_store_format(s) == fmts[f] && ie_tile_store_count(s) == 9);
        float p[4], q[4];
        const uint8_t *mid = (const uint8_t *)ie_tile_data(ie_tile_store_get(s, ie_key(0, 1, 1)));
        const uint8_t *left = (const uint8_t *)ie_tile_data(ie_tile_store_get(s, ie_key(0, 0, 1)));
        ie_rgba_convert(IE_FMT_RGBA32F, p, fmts[f], mid, 1);
        ie_rgba_convert(IE_FMT_RGBA32F, q, fmts[f], left + (size_t)20 * ie_format_bpp(fmts[f]), 1);
        CHECK(p[3] == 1.0f && p[0] > 0.99f && p[2] == 0);
        CHECK(fabsf(q[3] - 0.75f) < (f ? 0.0005f : 0.005f));
        ie_doc_free(d);
    }
}

static void test_editing(void) {
    ie_anchor a[16];
    const ie_shape_style st = red_fill();
    ie_doc *d = new_doc(1000, 800, IE_FMT_RGBA8);
    const int64_t before = ie_tile_live_count();
    ie_shape s = { st, ie_path_rect(a, 16, 10, 10, 20, 20, 0), a };
    CHECK(ie_doc_preview_shape(d, -1, &s));
    for (int k = 1; k <= 30; k++) { /* dragging is one step */
        s.n = ie_path_rect(a, 16, 10, 10, 20 + 30 * k, 20 + 20 * k, 0);
        CHECK(ie_doc_preview_shape(d, 1, &s));
    }
    ie_doc_commit_preview(d, NULL);
    CHECK(ie_doc_shape(d, 1) && ie_doc_shape(d, 1)->n == 4 && !strcmp(ie_doc_undo_label(d), "Add shape"));
    CHECK(ie_doc_shape_at(d, 500, 300) == 1 && ie_doc_shape_at(d, 990, 790) == -1);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 1);
    CHECK(ie_doc_redo(d) && ie_doc_layer_kind(d, 1) == IE_LAYER_SHAPE);

    /* Shrinking takes the tiles away again. */
    s.n = ie_path_rect(a, 16, 10, 10, 100, 100, 0);
    CHECK(ie_doc_preview_shape(d, 1, &s));
    ie_doc_commit_preview(d, NULL);
    uint8_t c[4];
    pick(d, 500, 300, c);
    CHECK(c[3] == 0);

    /* Scaling and turning keep it a shape with sharp edges. */
    const double twice[6] = { 2, 0, 0, 0, 2, 0 };
    ie_doc_set_active(d, 1);
    CHECK(ie_doc_transform(d, twice, IE_FILTER_SMOOTH));
    CHECK(ie_doc_shape(d, 1) && ie_doc_shape(d, 1)->anchors[2].x == 200 && ie_doc_shape(d, 1)->style.width == 20);
    pick(d, 199, 199, c);
    CHECK(c[3] == 255);
    CHECK(ie_doc_turn_image(d, IE_TURN_RIGHT));
    CHECK(ie_doc_shape(d, 1) != NULL);
    pick(d, 800 - 100, 100, c);
    CHECK(c[0] == 255 && c[3] == 255);
    CHECK(ie_doc_scale_image(d, 400, 500, IE_FILTER_SMOOTH) && ie_doc_shape(d, 1));
    CHECK(ie_doc_set_canvas(d, -10, 0, 410, 500, false, NULL) && ie_doc_shape(d, 1));
    CHECK(ie_doc_duplicate_layer(d, 1) && ie_doc_shape(d, 2));

    ie_doc *snap = ie_doc_snapshot(d);
    CHECK(snap && ie_doc_shape(snap, 1));
    ie_doc_free(snap);
    ie_doc *far = ie_doc_to_infinite(d);
    CHECK(far && ie_doc_layer_kind(far, 1) == IE_LAYER_RASTER && !ie_doc_shape(far, 1));
    ie_doc_free(far);

    CHECK(ie_doc_rasterize(d, 2) && ie_doc_layer_kind(d, 2) == IE_LAYER_RASTER && !ie_doc_shape(d, 2));
    CHECK(ie_doc_undo(d) && ie_doc_shape(d, 2));
    CHECK(ie_doc_merge_down(d, 2) && ie_doc_layer_kind(d, 1) == IE_LAYER_RASTER);
    ie_doc_free(d);
    CHECK(ie_tile_live_count() <= before);
}

/* Layer effects follow a shape as it changes. */
static void test_effects_on_shapes(void) {
    ie_anchor a[16];
    const ie_shape_style st = red_fill();
    ie_doc *d = new_doc(600, 600, IE_FMT_RGBA8);
    CHECK(add(d, &st, a, ie_path_rect(a, 16, 100, 100, 200, 200, 0)));
    ie_layer_props p = *ie_doc_layer(d, 1);
    ie_style_item *e = &p.style.item[IE_STYLE_STROKE];
    *e = ie_style_default(IE_STYLE_STROKE);
    e->on = true;
    e->size = 8;
    CHECK(ie_doc_set_props(d, 1, &p, NULL));
    uint8_t c[4];
    pick(d, 204, 150, c);
    CHECK(c[3] == 255);
    const ie_shape s = { st, ie_path_rect(a, 16, 100, 100, 400, 200, 0), a };
    CHECK(ie_doc_preview_shape(d, 1, &s));
    ie_doc_commit_preview(d, NULL);
    pick(d, 204, 150, c);
    CHECK(c[0] == 255 && c[1] == 0 && c[3] == 255); /* inside now, the old outline is gone */
    pick(d, 404, 150, c);
    CHECK(c[3] == 255);
    ie_doc_free(d);
}

static void test_files(void) {
    ie_anchor a[64];
    ie_shape_style st = red_fill();
    st.stroke = true;
    st.width = 7.5f;
    st.dash = 12;
    st.cap = IE_CAP_ROUND;
    st.join = IE_JOIN_BEVEL;
    static const ie_format fmts[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    for (int f = 0; f < 3; f++) {
        ie_doc *d = new_doc(300, 300, fmts[f]);
        const int n = ie_path_ellipse(a, 64, 10.125, 20, 250, 260);
        CHECK(add(d, &st, a, n));
        ie_buf buf = { 0 };
        bool complete = false;
        char err[256] = "";
        CHECK(ie_io_encode(d, IE_FILE_ORA, &buf, &complete, err, sizeof err) && complete);
        ie_doc *back = ie_io_decode(buf.data, buf.len, "x.ora", NULL, err, sizeof err);
        CHECK(back != NULL);
        if (back) {
            const ie_shape *s = ie_doc_shape(back, 1);
            CHECK(s && s->n == n && fabs(s->anchors[1].x - a[1].x) < 0.001 &&
                  fabs(s->anchors[1].in_y - a[1].in_y) < 0.001);
            CHECK(s && s->anchors[0].flags == a[0].flags && s->style.width == 7.5f && s->style.dash == 12);
            CHECK(s && s->style.cap == IE_CAP_ROUND && s->style.join == IE_JOIN_BEVEL && s->style.fill);
            CHECK(ie_doc_layer_kind(back, 1) == IE_LAYER_SHAPE);
        }
        ie_doc_free(back);
        ie_buf_free(&buf);
        ie_doc_free(d);
    }
    ie_shape s;
    ie_anchor *got = NULL;
    CHECK(!ie_shape_read("", &s, &got) && !ie_shape_read("2 1 1", &s, &got));
    CHECK(!ie_shape_read("1 1 0 0 0 0 0 0 0 0 0 0 1000 0 0 0 0 2000000", &s, &got));
    CHECK(!ie_shape_read("1 1 0 0 0 0 0 0 0 0 0 0 1000 0 0 0 0 2 0 0", &s, &got));
}

/* How long one step of a drag takes on a large canvas, for the 60 fps budget. */
static void timing(void) {
    static const ie_format fmts[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    for (int f = 0; f < 3; f++) {
        for (int kind = 0; kind < 3; kind++) {
            ie_anchor a[256];
            ie_shape_style st = red_fill();
            st.stroke = true;
            st.width = 12;
            ie_doc *d = new_doc(4000, 3000, fmts[f]);
            ie_shape s = { st, 0, a };
            s.n = ie_path_rect(a, 256, 100, 100, 200, 200, 0);
            ie_doc_preview_shape(d, -1, &s);
            double worst = 0, total = 0;
            const int steps = 40;
            for (int k = 1; k <= steps; k++) {
                const double x = 2000 + k * 45, y = 1500 + k * 33;
                s.n = kind == 0   ? ie_path_rect(a, 256, 100, 100, x, y, 80)
                      : kind == 1 ? ie_path_ellipse(a, 256, 100, 100, x, y)
                                  : ie_path_polygon(a, 256, 100, 100, x, y, 40, 0.5);
                const double t0 = now_ms();
                ie_doc_preview_shape(d, 1, &s);
                /* and the picture on screen, at half size */
                for (int ty = 0; ty < 6; ty++)
                    for (int tx = 0; tx < 8; tx++) {
                        int budget = 1 << 20;
                        ie_doc_view_prepare(d, -1, tx, ty, &budget);
                    }
                const double ms = now_ms() - t0;
                total += ms;
                if (ms > worst) worst = ms;
            }
            printf("%2zu bytes a pixel, %s: mean %.1f ms, worst %.1f ms\n", ie_format_bpp(fmts[f]),
                   kind == 0   ? "rounded rectangle"
                   : kind == 1 ? "ellipse"
                               : "40-point star",
                   total / steps, worst);
            ie_doc_free(d);
        }
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--time")) {
        timing();
        return 0;
    }
    test_areas();
    test_tiles();
    test_rules_and_star();
    test_path_edits();
    test_depths();
    test_editing();
    test_effects_on_shapes();
    test_files();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
