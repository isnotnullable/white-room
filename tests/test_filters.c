/* SPDX-License-Identifier: MIT */
/* Filters that stay editable: they look like the same filter applied for good,
 * renewing only what changed gives the same picture as making all of it again,
 * and they survive the history and project files. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_effects.h"
#include "ie/ie_io.h"
#include "ie/ie_shape.h"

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

#define W 1400
#define H 1100

/* A white page with a patterned square on a layer of its own. */
static ie_doc *scene(ie_format fmt) {
    ie_doc *d = ie_doc_new(W, H);
    CHECK(d && ie_doc_load_format(d, fmt));
    const uint8_t white[4] = { 255, 255, 255, 255 };
    CHECK(ie_doc_load_solid_layer(d, "Paper", white));
    static uint8_t px[700 * 600 * 4];
    for (int y = 0; y < 600; y++)
        for (int x = 0; x < 700; x++) {
            uint8_t *p = px + ((size_t)y * 700 + (size_t)x) * 4;
            p[0] = (uint8_t)((x / 16 + y / 16) & 1 ? 220 : 30);
            p[1] = (uint8_t)(x / 3);
            p[2] = (uint8_t)(y / 3);
            p[3] = 255;
        }
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "Square");
    p.opacity = 1;
    p.visible = true;
    CHECK(ie_doc_load_layer(d, &p, 150, 130, 700, 600, px));
    ie_doc_set_active(d, 1);
    ie_doc_mark_saved(d);
    return d;
}

static void add(ie_doc *d, ie_effect e) {
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.filters.item[p.filters.count++].effect = e;
    CHECK(ie_doc_set_props(d, 1, &p, "Add filter"));
}

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)W * H * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
static int worst(const uint8_t *a, const uint8_t *b) {
    int most = 0;
    for (size_t i = 0; i < (size_t)W * H * 4; i++)
        if (abs(a[i] - b[i]) > most) most = abs(a[i] - b[i]);
    return most;
}
/* The view as the program shows it, at full size. */
static uint8_t *viewed(ie_doc *d) {
    uint8_t *out = calloc((size_t)W * H, 4);
    for (int ty = 0; ty * 256 < H; ty++)
        for (int tx = 0; tx * 256 < W; tx++) {
            int budget = 1;
            CHECK(ie_doc_view_prepare(d, 0, tx, ty, &budget));
            const uint8_t *t = ie_doc_view_tile(d, 0, tx, ty);
            for (int y = 0; t && y < 256 && ty * 256 + y < H; y++) {
                const int w = W - tx * 256 < 256 ? W - tx * 256 : 256;
                memcpy(out + ((size_t)(ty * 256 + y) * W + (size_t)tx * 256) * 4, t + (size_t)y * 256 * 4,
                       (size_t)w * 4);
            }
        }
    return out;
}

/* The same layers, loaded into a document that has made nothing yet. */
static ie_doc *fresh(ie_doc *d) {
    ie_buf f = { 0 };
    bool whole, simplified;
    char err[200];
    CHECK(ie_io_encode(d, IE_FILE_ORA, &f, &whole, err, sizeof err) && whole);
    ie_doc *back = ie_io_decode(f.data, f.len, "x", &simplified, err, sizeof err);
    CHECK(back && !simplified);
    ie_buf_free(&f);
    return back;
}

static void same_as_fresh(ie_doc *d, int allow) {
    uint8_t *a = viewed(d);
    ie_doc *other = fresh(d);
    uint8_t *b = viewed(other);
    const int w = worst(a, b);
    if (w > allow) fprintf(stderr, "differs by %d\n", w);
    CHECK(w <= allow);
    free(a);
    free(b);
    ie_doc_free(other);
}

static void paint(ie_doc *d, double x0, double y0, double x1, double y1) {
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 40;
    b.hardness = 0.5f;
    b.opacity = 1;
    b.rgb[2] = 255;
    CHECK(ie_doc_stroke_begin(d, &b, x0, y0, 1));
    ie_doc_stroke_to(d, x1, y1, 1);
    free(viewed(d)); /* shown while the pointer is down */
    CHECK(ie_doc_stroke_end(d));
}

static void test_like_applied(ie_format fmt, ie_effect_type type) {
    const ie_effect e = ie_effect_default(type);
    ie_doc *live = scene(fmt), *done = scene(fmt);
    add(live, e);
    CHECK(ie_doc_effect(done, &e));
    uint8_t *a = flat(live), *b = flat(done);
    const int w = worst(a, b);
    /* Spin and zoom blur take their number of samples from the piece at hand. */
    const int allow = type == IE_EFFECT_SPIN || type == IE_EFFECT_ZOOM ? 5 : 1;
    if (w > allow) fprintf(stderr, "filter %d, format %d: differs by %d\n", type, fmt, w);
    CHECK(w <= allow);
    free(a);
    free(b);
    ie_doc_free(live);
    ie_doc_free(done);
}

static void test_edits(ie_format fmt) {
    ie_doc *d = scene(fmt);
    uint8_t *before = flat(d);
    ie_effect blur = ie_effect_default(IE_EFFECT_GAUSSIAN), grain = ie_effect_default(IE_EFFECT_PIXELATE);
    add(d, blur);
    free(viewed(d));
    add(d, grain);
    same_as_fresh(d, 1);
    /* Painting renews what is near the paint. */
    paint(d, 300, 300, 520, 410);
    same_as_fresh(d, 1);
    paint(d, 840, 725, 900, 760); /* over the edge of the layer */
    same_as_fresh(d, 1);
    CHECK(ie_doc_undo(d));
    same_as_fresh(d, 1);
    CHECK(ie_doc_redo(d));
    same_as_fresh(d, 1);

    /* Change a setting, the order, switch one off, take one out. */
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.filters.item[0].effect.v[0] = 12;
    CHECK(ie_doc_set_props(d, 1, &p, "Edit filter"));
    same_as_fresh(d, 1);
    const ie_layer_filter first = p.filters.item[0];
    p.filters.item[0] = p.filters.item[1];
    p.filters.item[1] = first;
    CHECK(ie_doc_set_props(d, 1, &p, "Reorder filters"));
    same_as_fresh(d, 1);
    p.filters.item[0].off = p.filters.item[1].off = 1;
    CHECK(ie_doc_set_props(d, 1, &p, "Hide filters"));
    uint8_t *off = viewed(d);
    p.filters.count = 0;
    CHECK(ie_doc_set_props(d, 1, &p, "Remove filters"));
    uint8_t *gone = viewed(d);
    CHECK(worst(off, gone) == 0);
    free(off);
    free(gone);
    free(before);
    ie_doc_free(d);

    /* Filters that look everywhere are left out while painting on them. */
    d = scene(fmt);
    add(d, ie_effect_default(IE_EFFECT_TWIRL));
    paint(d, 300, 300, 520, 410);
    same_as_fresh(d, 1);

    /* Apply for good: the same picture, and undo brings the filter back. */
    uint8_t *a = flat(d);
    CHECK(ie_doc_apply_filters(d, 1));
    CHECK(ie_doc_layer(d, 1)->filters.count == 0);
    uint8_t *b = flat(d);
    CHECK(worst(a, b) <= 1);
    CHECK(ie_doc_undo(d));
    CHECK(ie_doc_layer(d, 1)->filters.count == 1);
    free(a);
    free(b);

    /* Merging down keeps the look. */
    a = flat(d);
    CHECK(ie_doc_merge_down(d, 1));
    b = flat(d);
    CHECK(worst(a, b) <= 1);
    free(a);
    free(b);
    ie_doc_free(d);
}

/* A shape layer takes filters too, and applying them leaves pixels. */
static void test_shape(void) {
    ie_doc *d = scene(IE_FMT_RGBA8);
    ie_anchor path[16];
    ie_shape s;
    memset(&s, 0, sizeof s);
    s.style.fill = true;
    s.style.fill_rgba[1] = s.style.fill_rgba[3] = 255;
    s.n = ie_path_ellipse(path, 16, 200, 200, 600, 500);
    s.anchors = path;
    CHECK(ie_doc_preview_shape(d, -1, &s));
    ie_doc_commit_preview(d, "Shape");
    const int at = ie_doc_active(d);
    CHECK(ie_doc_can_filter(d, at));
    ie_layer_props p = *ie_doc_layer(d, at);
    p.filters.item[p.filters.count++].effect = ie_effect_default(IE_EFFECT_GAUSSIAN);
    CHECK(ie_doc_set_props(d, at, &p, "Add filter"));
    same_as_fresh(d, 1);
    uint8_t *a = flat(d);
    CHECK(ie_doc_apply_filters(d, at));
    CHECK(ie_doc_layer_kind(d, at) == IE_LAYER_RASTER);
    uint8_t *b = flat(d);
    CHECK(worst(a, b) <= 1);
    free(a);
    free(b);
    ie_doc_free(d);
}

int main(void) {
    test_shape();
    const ie_format formats[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    for (int f = 0; f < 3; f++) {
        for (int t = 0; t < IE_EFFECT_COUNT; t++) test_like_applied(formats[f], (ie_effect_type)t);
        test_edits(formats[f]);
    }
    fprintf(stderr, "%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
