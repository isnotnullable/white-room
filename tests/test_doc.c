/* SPDX-License-Identifier: MIT */
/* Documents, painting, history and file round trips. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_doc.h"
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
static const uint8_t RED[4] = { 255, 0, 0, 255 };

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
static bool same(ie_doc *d, const uint8_t *want) {
    uint8_t *p = flat(d);
    bool eq = memcmp(p, want, (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4) == 0;
    free(p);
    return eq;
}
static bool px_is(ie_doc *d, int x, int y, const uint8_t want[4], int tol) {
    uint8_t p[4];
    if (!ie_doc_pick(d, x, y, p)) return false;
    for (int c = 0; c < 4; c++)
        if (abs(p[c] - want[c]) > tol) return false;
    return true;
}
static ie_doc *doc_white(int w, int h) {
    ie_doc *d = ie_doc_new(w, h);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", WHITE));
    return d;
}
static ie_brush hard(float size) {
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = size;
    b.hardness = 1;
    b.opacity = 1;
    b.rgb[0] = 255;
    return b;
}

static void test_tables(void) {
    const float *lin = ie_srgb8_to_linear_table();
    const uint8_t *enc = ie_linear_to_srgb8_table();
    bool ok = true;
    for (int i = 0; i < 256; i++) ok = ok && enc[(int)(lin[i] * 65535.0f + 0.5f)] == i;
    CHECK(ok);
    CHECK(ie_doc_new(0, 5) == NULL);
    CHECK(ie_doc_new(16385, 5) == NULL);
    CHECK(ie_doc_new(16384, 16384) == NULL);
}

static void test_stroke(void) {
    ie_doc *d = doc_white(700, 500);
    uint8_t *before = flat(d);
    CHECK(!ie_doc_modified(d));
    ie_brush b = hard(20);
    CHECK(ie_doc_stroke_begin(d, &b, 50, 250, 1));
    CHECK(!ie_doc_undo(d)); /* blocked mid-stroke */
    ie_doc_stroke_to(d, 300, 250, 1);
    ie_doc_stroke_to(d, 650, 250, 1);
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 50, 250, RED, 0) && px_is(d, 256, 250, RED, 0) && px_is(d, 649, 250, RED, 0));
    CHECK(px_is(d, 300, 262, WHITE, 0) && px_is(d, 300, 238, WHITE, 0));
    CHECK(ie_doc_modified(d));
    uint8_t *after = flat(d);
    CHECK(ie_doc_undo(d) && same(d, before) && !ie_doc_modified(d));
    CHECK(ie_doc_redo(d) && same(d, after));
    /* Cancel restores everything, including the redo branch. */
    CHECK(ie_doc_undo(d));
    CHECK(ie_doc_stroke_begin(d, &b, 10, 10, 1));
    ie_doc_stroke_to(d, 600, 400, 1);
    ie_doc_stroke_cancel(d);
    CHECK(same(d, before) && ie_doc_can_redo(d));
    /* Opacity is a limit for the stroke, however often it crosses itself. */
    b.opacity = 0.5f;
    CHECK(ie_doc_stroke_begin(d, &b, 100, 100, 1));
    for (int i = 0; i < 10; i++) ie_doc_stroke_to(d, i & 1 ? 100 : 200, 100, 1);
    ie_doc_stroke_end(d);
    const uint8_t half[4] = { 255, 188, 188, 255 }; /* linear-light mix of red and white */
    CHECK(px_is(d, 150, 100, half, 1));
    /* Eraser. */
    b.opacity = 1;
    b.erase = true;
    CHECK(ie_doc_stroke_begin(d, &b, 400, 100, 1));
    ie_doc_stroke_end(d);
    CHECK(px_is(d, 400, 100, CLEAR, 0));
    /* Wild coordinates must neither crash nor hang. */
    b.erase = false;
    CHECK(ie_doc_stroke_begin(d, &b, -1e12, NAN, 1));
    ie_doc_stroke_to(d, 1e300, -1e300, NAN);
    ie_doc_stroke_to(d, 5, 5, 2);
    ie_doc_stroke_end(d);
    /* Pressure. */
    ie_doc *e = doc_white(200, 200);
    b = hard(100);
    b.pressure_size = true;
    CHECK(ie_doc_stroke_begin(e, &b, 100, 100, 0.2f));
    ie_doc_stroke_end(e);
    CHECK(px_is(e, 100, 100, RED, 0) && px_is(e, 100, 115, WHITE, 0));
    ie_doc_free(e);
    free(before);
    free(after);
    ie_doc_free(d);
}

static void test_layers(void) {
    ie_doc *d = doc_white(300, 300);
    uint8_t *start = flat(d);
    CHECK(!ie_doc_delete_layer(d, 0));
    CHECK(ie_doc_add_layer(d, "Paint") && ie_doc_active(d) == 1);
    ie_brush b = hard(40);
    b.rgb[0] = 0;
    b.rgb[1] = 128;
    CHECK(ie_doc_stroke_begin(d, &b, 150, 150, 1));
    ie_doc_stroke_end(d);
    const uint8_t green[4] = { 0, 128, 0, 255 };
    CHECK(px_is(d, 150, 150, green, 0));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.blend = IE_BLEND_MULTIPLY;
    CHECK(ie_doc_set_props(d, 1, &p, NULL));
    p.visible = false;
    CHECK(ie_doc_set_props(d, 1, &p, NULL) && px_is(d, 150, 150, WHITE, 0));
    CHECK(ie_doc_undo(d) && px_is(d, 150, 150, green, 0));
    /* A slider drag is one step. */
    for (int i = 9; i >= 5; i--) {
        p = *ie_doc_layer(d, 1);
        p.opacity = (float)i / 10;
        CHECK(ie_doc_preview_props(d, 1, &p));
    }
    ie_doc_commit_preview(d, "Opacity");
    CHECK(fabsf(ie_doc_layer(d, 1)->opacity - 0.5f) < 1e-6f);
    /* Merge must not change the picture. */
    uint8_t *look = flat(d);
    CHECK(ie_doc_merge_down(d, 1) && ie_doc_layer_count(d) == 1);
    CHECK(same(d, look));
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 2 && same(d, look));
    CHECK(ie_doc_undo(d) && ie_doc_layer(d, 1)->opacity == 1.0f);
    /* Reorder, duplicate, delete, then all the way back and forward. */
    CHECK(ie_doc_duplicate_layer(d, 1) && ie_doc_layer_count(d) == 3);
    CHECK(ie_doc_move_layer(d, 0, 2) && px_is(d, 150, 150, WHITE, 0));
    CHECK(ie_doc_delete_layer(d, 2) && ie_doc_layer_count(d) == 2);
    CHECK(px_is(d, 5, 5, CLEAR, 0));
    uint8_t *last = flat(d);
    int n = 0;
    while (ie_doc_undo(d)) n++;
    CHECK(same(d, start) && !ie_doc_modified(d));
    for (int i = 0; i < n; i++) CHECK(ie_doc_redo(d));
    CHECK(same(d, last) && !ie_doc_can_redo(d));
    /* Names are cut on a character boundary. */
    p = *ie_doc_layer(d, 0);
    for (int i = 0; i + 2 < IE_LAYER_NAME_MAX; i += 2) memcpy(p.name + i, "\xC3\xA9", 2);
    p.name[126] = '\xC3';
    p.name[127] = 0;
    CHECK(ie_doc_set_props(d, 0, &p, NULL) && strlen(ie_doc_layer(d, 0)->name) == 126);
    free(start);
    free(look);
    free(last);
    ie_doc_free(d);
}

static void test_budget(void) {
    ie_doc *d = doc_white(1024, 1024);
    ie_doc_set_undo_budget(d, 4 * 256 * 256 * 4);
    ie_brush b = hard(10);
    for (int i = 0; i < 12; i++) {
        CHECK(ie_doc_stroke_begin(d, &b, 100, 20 + i * 10, 1));
        ie_doc_stroke_end(d);
    }
    int n = 0;
    while (ie_doc_undo(d)) n++;
    CHECK(n == 4);
    CHECK(ie_doc_modified(d)); /* the saved state is out of reach */
    ie_doc_free(d);
}

static void test_fill(void) {
    ie_doc *d = doc_white(600, 300);
    ie_brush b = hard(6);
    CHECK(ie_doc_stroke_begin(d, &b, 300, -10, 1)); /* wall down the middle */
    ie_doc_stroke_to(d, 300, 310, 1);
    ie_doc_stroke_end(d);
    const uint8_t blue[4] = { 0, 0, 255, 255 };
    CHECK(ie_doc_fill(d, 10, 10, blue, 10));
    CHECK(px_is(d, 0, 0, blue, 0) && px_is(d, 280, 299, blue, 0));
    CHECK(px_is(d, 310, 10, WHITE, 0) && px_is(d, 599, 299, WHITE, 0) && px_is(d, 300, 150, RED, 0));
    CHECK(ie_doc_undo(d) && px_is(d, 0, 0, WHITE, 0));
    ie_doc_free(d);
}

static void test_mips(void) {
    ie_doc *d = doc_white(3000, 1000);
    int budget = 3;
    const int top = ie_doc_min_level(d);
    CHECK(top == -4);
    CHECK(!ie_doc_view_prepare(d, top, 0, 0, &budget) && budget == 0);
    budget = 1000;
    CHECK(ie_doc_view_prepare(d, top, 0, 0, &budget));
    const uint32_t v = ie_doc_view_version(d, top, 0, 0);
    ie_brush b = hard(64);
    CHECK(ie_doc_stroke_begin(d, &b, 1600, 800, 1));
    ie_doc_stroke_end(d);
    CHECK(ie_doc_view_version(d, top, 0, 0) != v);
    budget = 1000;
    CHECK(ie_doc_view_prepare(d, top, 0, 0, &budget) && budget >= 995); /* only what changed */
    const uint8_t *t = ie_doc_view_tile(d, top, 0, 0);
    CHECK(t && t[(50 * 256 + 100) * 4 + 1] == 0 && t[(10 * 256 + 10) * 4 + 1] == 255);
    ie_doc_free(d);
}

static void test_files(void) {
    char err[256] = "";
    ie_doc *d = doc_white(500, 400);
    CHECK(ie_doc_add_layer(d, "Ink <&\"'> \xC3\xA9"));
    ie_brush b = hard(30);
    b.hardness = 0.2f;
    CHECK(ie_doc_stroke_begin(d, &b, 300, 300, 1));
    ie_doc_stroke_to(d, 420, 350, 1);
    ie_doc_stroke_end(d);
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.opacity = 0.75f;
    p.blend = IE_BLEND_OVERLAY;
    CHECK(ie_doc_set_props(d, 1, &p, NULL));
    CHECK(ie_doc_add_layer(d, "Empty"));
    p = *ie_doc_layer(d, 2);
    p.visible = false;
    CHECK(ie_doc_set_props(d, 2, &p, NULL));
    uint8_t *look = flat(d);

    ie_buf ora;
    memset(&ora, 0, sizeof ora);
    CHECK(ie_io_encode(d, IE_FILE_ORA, &ora, NULL, err, sizeof err));
    ie_doc *e = ie_io_decode(ora.data, ora.len, NULL, NULL, err, sizeof err);
    CHECK(e != NULL);
    if (e) {
        CHECK(ie_doc_layer_count(e) == 3 && !ie_doc_modified(e) && same(e, look));
        CHECK(!strcmp(ie_doc_layer(e, 1)->name, "Ink <&\"'> \xC3\xA9"));
        CHECK(ie_doc_layer(e, 1)->opacity == 0.75f && ie_doc_layer(e, 1)->blend == IE_BLEND_OVERLAY);
        CHECK(!ie_doc_layer(e, 2)->visible);
        ie_doc_free(e);
    }
    /* PNG is lossless; the others come back at the right size. */
    const ie_file_kind kinds[] = { IE_FILE_PNG, IE_FILE_JPEG, IE_FILE_BMP, IE_FILE_TGA };
    for (int i = 0; i < 4; i++) {
        ie_buf o;
        memset(&o, 0, sizeof o);
        CHECK(ie_io_encode(d, kinds[i], &o, NULL, err, sizeof err));
        e = ie_io_decode(o.data, o.len, "x", NULL, err, sizeof err);
        CHECK(e && ie_doc_width(e) == 500 && ie_doc_height(e) == 400);
        if (e && kinds[i] != IE_FILE_JPEG) CHECK(same(e, look));
        ie_doc_free(e);
        if (kinds[i] == IE_FILE_JPEG && o.len > 2) {
            /* Add an EXIF block that says "rotate 90 degrees clockwise". */
            static const uint8_t exif[] = {
                0xFF, 0xE1, 0, 34,   'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8,
                0,    1,    1, 0x12, 0,   3,   0,   0,   0, 1, 0,   6,   0, 0,  0, 0, 0, 0
            };
            ie_buf r;
            memset(&r, 0, sizeof r);
            ie_buf_append(&r, o.data, 2);
            ie_buf_append(&r, exif, sizeof exif);
            ie_buf_append(&r, o.data + 2, o.len - 2);
            e = ie_io_decode(r.data, r.len, "x", NULL, err, sizeof err);
            CHECK(e && ie_doc_width(e) == 400 && ie_doc_height(e) == 500);
            /* source (300,300) lands at (400-1-300, 300) */
            uint8_t a[4], c[4];
            if (e && ie_doc_pick(e, 99, 300, a)) {
                memcpy(c, look + (300 * 500 + 300) * 4, 4);
                CHECK(abs(a[1] - c[1]) < 12);
            }
            ie_doc_free(e);
            ie_buf_free(&r);
        }
        ie_buf_free(&o);
    }
    CHECK(ie_io_import_layer(d, ora.data, ora.len, "x", err, sizeof err) == false);
    CHECK(ie_io_decode((const uint8_t *)"hello", 5, NULL, NULL, err, sizeof err) == NULL && err[0]);
    CHECK(ie_io_decode((const uint8_t *)"", 0, NULL, NULL, err, sizeof err) == NULL);
    CHECK(ie_io_kind_from_path("C:\\a.b\\photo.JPeG") == IE_FILE_JPEG);
    CHECK(ie_io_kind_from_path("a.png/file") == IE_FILE_UNKNOWN);

    /* Damaged projects must fail cleanly. Sanitizer builds make this useful. */
    uint32_t rng = 12345;
    uint8_t *copy = malloc(ora.len);
    for (int i = 0; copy && i < 400; i++) {
        memcpy(copy, ora.data, ora.len);
        size_t n = ora.len;
        for (int k = 0; k < 4; k++) {
            rng = rng * 1664525u + 1013904223u;
            /* Aim at the headers near the end half of the time. */
            size_t at = (rng >> 8) % ((i & 1) ? 600 : ora.len);
            copy[(i & 1) ? ora.len - 1 - at : at] = (uint8_t)(rng >> 3);
        }
        if (i % 5 == 0) n = (rng >> 8) % ora.len;
        ie_doc_free(ie_io_decode(copy, n, NULL, NULL, err, sizeof err));
    }
    free(copy);
    ie_buf_free(&ora);
    free(look);
    ie_doc_free(d);
}

/* ---- regressions from the first code review ---- */

static void test_merge_looks_same(void) {
    ie_doc *d = doc_white(200, 200);
    CHECK(ie_doc_add_layer(d, "lower"));
    ie_brush b = hard(60);
    b.rgb[1] = 200;
    CHECK(ie_doc_stroke_begin(d, &b, 80, 100, 1));
    ie_doc_stroke_end(d);
    CHECK(ie_doc_add_layer(d, "upper"));
    b.rgb[0] = 90;
    b.rgb[2] = 90;
    CHECK(ie_doc_stroke_begin(d, &b, 120, 100, 1));
    ie_doc_stroke_end(d);
    ie_layer_props p = *ie_doc_layer(d, 2);
    p.blend = IE_BLEND_MULTIPLY;
    CHECK(ie_doc_set_props(d, 2, &p, NULL));
    uint8_t *look = flat(d);
    /* The upper layer also multiplies the background beside the lower one. */
    CHECK(!ie_doc_merge_down(d, 2) && ie_doc_layer_count(d) == 3 && same(d, look));
    CHECK(ie_doc_merge_down(d, 1) && ie_doc_merge_down(d, 1));
    /* 8-bit rounding of soft edges may move a value by one per merge. */
    uint8_t *now = flat(d);
    int worst = 0;
    for (size_t i = 0; i < 200 * 200 * 4; i++)
        if (abs(now[i] - look[i]) > worst) worst = abs(now[i] - look[i]);
    CHECK(worst <= 2);
    free(now);
    free(look);
    ie_doc_free(d);
}

static void test_mip_edges(void) {
    ie_doc *d = doc_white(301, 263);
    for (int l = 0; l >= ie_doc_min_level(d); l--) {
        const int w = (301 + (1 << -l) - 1) >> -l, h = (263 + (1 << -l) - 1) >> -l;
        const int tx = (w - 1) / 256, ty = (h - 1) / 256;
        int budget = 100;
        CHECK(ie_doc_view_prepare(d, l, tx, ty, &budget));
        const uint8_t *t = ie_doc_view_tile(d, l, tx, ty);
        CHECK(t && t[(((h - 1) % 256) * 256 + (w - 1) % 256) * 4 + 3] == 255);
    }
    ie_doc_free(d);
}

static void test_what_files_keep(void) {
    char err[256];
    bool whole = false, simplified = true;
    ie_doc *d = doc_white(64, 64);
    ie_buf o;
    memset(&o, 0, sizeof o);
    CHECK(ie_io_encode(d, IE_FILE_JPEG, &o, &whole, err, sizeof err) && whole);
    ie_brush b = hard(8);
    b.erase = true;
    CHECK(ie_doc_stroke_begin(d, &b, 9, 9, 1));
    ie_doc_stroke_end(d);
    o.len = 0;
    CHECK(ie_io_encode(d, IE_FILE_JPEG, &o, &whole, err, sizeof err) && !whole);
    o.len = 0;
    CHECK(ie_io_encode(d, IE_FILE_PNG, &o, &whole, err, sizeof err) && whole);
    ie_doc *e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified);
    ie_doc_free(e);
    CHECK(ie_doc_add_layer(d, "x"));
    o.len = 0;
    CHECK(ie_io_encode(d, IE_FILE_PNG, &o, &whole, err, sizeof err) && !whole);
    o.len = 0;
    CHECK(ie_io_encode(d, IE_FILE_ORA, &o, &whole, err, sizeof err) && whole);
    e = ie_io_decode(o.data, o.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified);
    ie_doc_free(e);
    ie_buf_free(&o);
    ie_doc_free(d);
    /* 54 bytes that claim to be a gigabyte. */
    static const uint8_t bmp[54] = { 'B', 'M', 54, 0, 0,    0, 0, 0, 0,    0, 54, 0, 0, 0,  40,
                                     0,   0,   0,  0, 0x40, 0, 0, 0, 0x20, 0, 0,  1, 0, 24, 0 };
    CHECK(ie_io_decode(bmp, sizeof bmp, NULL, NULL, err, sizeof err) == NULL);
}

/* Groups and the other kinds of canvas. */
static void test_generated_places(void) {
    uint8_t px[4 * 4 * 4], paper[4] = { 255, 255, 255, 255 };
    memset(px, 255, sizeof px);
    const ie_generated g = { "One", "{}", false, 1, 1, 4, 4, px };
    ie_doc *d = ie_doc_new(8, 8);
    CHECK(d && ie_doc_load_solid_layer(d, "Base", paper) && ie_doc_group_layer(d, 0, "Group"));
    ie_doc_set_active(d, 0);
    CHECK(ie_doc_add_generated(d, &g, 1, false, "Test") && ie_doc_active(d) == 1 && ie_doc_layer_depth(d, 1) == 1);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 2);
    ie_doc_set_active(d, 0);
    CHECK(ie_doc_add_generated(d, &g, 1, true, "Test"));
    CHECK(ie_doc_active(d) == 2 && ie_doc_layer_depth(d, 2) == 0 && ie_doc_layer(d, 2)->visible &&
          !ie_doc_layer(d, 1)->visible);
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 2 && ie_doc_layer(d, 1)->visible);
    ie_doc_set_local_only(d, true);
    ie_doc *e = ie_doc_to_infinite(d);
    CHECK(e && ie_doc_local_only(e) && !ie_doc_add_generated(e, &g, 1, false, "Test"));
    ie_doc_free(e);
    ie_doc_free(d);
}

static void test_generated(void) {
    ie_doc *d = doc_white(300, 300);
    uint8_t px[4 * 4 * 4];
    for (int i = 0; i < 16; i++) memcpy(px + i * 4, RED, 4);
    const char *recipe = "{\"prompt\":\"a <b> & 'c' \\\"d\\\"\"}";
    const ie_generated g[2] = { { "One", recipe, false, 10, 10, 4, 4, px }, { "Two", NULL, true, 298, 298, 4, 4, px } };
    CHECK(ie_doc_add_generated(d, g, 2, true, "Test"));
    CHECK(ie_doc_layer_count(d) == 3 && ie_doc_active(d) == 2 && !ie_doc_layer(d, 0)->visible &&
          ie_doc_layer(d, 1)->visible && !ie_doc_layer(d, 2)->visible);
    CHECK(px_is(d, 11, 11, RED, 0) && px_is(d, 100, 100, CLEAR, 0));
    ie_doc_mark_saved(d);
    ie_doc_set_local_only(d, true);
    CHECK(ie_doc_modified(d));
    ie_buf b;
    memset(&b, 0, sizeof b);
    bool whole = false, simplified = true;
    CHECK(ie_io_encode(d, IE_FILE_ORA, &b, &whole, NULL, 0) && whole);
    ie_doc *e = ie_io_decode(b.data, b.len, NULL, &simplified, NULL, 0);
    CHECK(e && !simplified && ie_doc_local_only(e) && !ie_doc_modified(e));
    CHECK(e && ie_doc_layer_recipe(e, 1) && strcmp(ie_doc_layer_recipe(e, 1), recipe) == 0 &&
          !ie_doc_layer_recipe(e, 0));
    ie_doc_free(e);
    ie_buf_free(&b);
    CHECK(ie_doc_duplicate_layer(d, 1) && strcmp(ie_doc_layer_recipe(d, 2), recipe) == 0);
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_layer_count(d) == 1 && px_is(d, 100, 100, WHITE, 0) &&
          !ie_doc_can_undo(d));
    ie_doc_free(d);
}

/* A snapshot keeps its content while the document changes, and a recovery copy
 * of it holds everything. */
static void test_snapshot(void) {
    ie_doc *d = doc_white(700, 500);
    ie_brush b = hard(30);
    ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    CHECK(ie_doc_add_layer(d, "Paint") && ie_doc_stroke_begin(d, &b, 100, 100, 1));
    CHECK(ie_doc_snapshot(d) == NULL);
    ie_doc_stroke_end(d);
    CHECK(ie_doc_add_mask(d, 1, IE_MASK_SHOW_ALL) && ie_doc_add_adjustment(d, "Invert", &inv));
    CHECK(ie_doc_set_attachment(d, "note", "hello", 5, "Note"));
    ie_doc_set_dpi(d, 300);
    const ie_doc_state state = ie_doc_state_now(d);
    uint8_t *want = flat(d);
    ie_doc *s = ie_doc_snapshot(d);
    CHECK(s && !ie_doc_modified(s) && same(s, want) && ie_doc_layer_count(s) == 3);

    ie_doc_set_active(d, 1);
    ie_doc_edit_mask(d, false);
    CHECK(ie_doc_state_is(d, &state));
    b.rgb[1] = 255;
    CHECK(ie_doc_stroke_begin(d, &b, 105, 105, 1)); /* into a shared tile */
    ie_doc_stroke_end(d);
    CHECK(!ie_doc_state_is(d, &state) && !same(d, want) && same(s, want));
    ie_doc_mark_saved_as(d, &state);
    CHECK(ie_doc_modified(d) && ie_doc_undo(d) && !ie_doc_modified(d));
    /* What is only a preview is left out, and stays open. */
    ie_layer_props p = *ie_doc_layer(d, 2);
    p.visible = false;
    CHECK(ie_doc_preview_props(d, 2, &p) && ie_doc_state_is(d, &state) && !same(d, want));
    ie_doc *q = ie_doc_snapshot(d);
    CHECK(q && same(q, want) && ie_doc_modified(d));
    ie_doc_free(q);
    ie_doc_free(d); /* the snapshot outlives it */

    ie_buf copy = { 0 }, whole = { 0 };
    char err[200] = "";
    CHECK(ie_io_encode_copy(s, &copy, err, sizeof err) && ie_io_encode(s, IE_FILE_ORA, &whole, NULL, err, sizeof err));
    CHECK(copy.len < whole.len);
    ie_doc *r = ie_io_decode(copy.data, copy.len, "x", NULL, err, sizeof err);
    size_t n = 0;
    CHECK(r && same(r, want) && ie_doc_layer_count(r) == 3 && ie_doc_has_mask(r, 1) && ie_doc_dpi(r) == 300);
    CHECK(r && ie_doc_attachment(r, "note", &n) && n == 5);
    ie_doc_free(r);
    ie_buf_free(&copy);
    ie_buf_free(&whole);
    ie_doc_free(s);
    free(want);

    /* Infinite: the tree is copied too. */
    d = ie_doc_new_infinite(WHITE);
    CHECK(d && ie_doc_load_solid_layer(d, "Layer 1", CLEAR));
    ie_view_resize(d, 800, 600);
    b = hard(40);
    CHECK(ie_doc_stroke_begin(d, &b, 400, 300, 1));
    ie_doc_stroke_end(d);
    s = ie_doc_snapshot(d);
    ie_view_zoom(d, 64, 400, 300); /* new nodes, only in the original */
    b.rgb[0] = 0;
    CHECK(ie_doc_stroke_begin(d, &b, 400, 300, 1));
    ie_doc_stroke_end(d);
    ie_doc_free(d);
    CHECK(s && ie_io_encode_copy(s, &copy, err, sizeof err));
    ie_doc_free(s);
    r = ie_io_decode(copy.data, copy.len, "x", NULL, err, sizeof err);
    CHECK(r && ie_doc_mode(r) == IE_CANVAS_INFINITE);
    if (r) {
        ie_view_resize(r, 800, 600);
        CHECK(px_is(r, 400, 300, RED, 0));
    }
    ie_doc_free(r);
    ie_buf_free(&copy);
}

/* Every tile of every level, one after another. Colour that nobody sees is
 * left out. */
static uint8_t *all_views(ie_doc *d, size_t *len) {
    uint8_t *out = NULL;
    *len = 0;
    for (int l = 0; l >= ie_doc_min_level(d); l--) {
        const int w = (ie_doc_width(d) + (1 << -l) - 1) >> -l, h = (ie_doc_height(d) + (1 << -l) - 1) >> -l;
        for (int ty = 0; ty * IE_TILE_SIZE < h; ty++)
            for (int tx = 0; tx * IE_TILE_SIZE < w; tx++) {
                int budget = 1000;
                CHECK(ie_doc_view_prepare(d, l, tx, ty, &budget));
                const uint8_t *p = ie_doc_view_tile(d, l, tx, ty);
                out = (uint8_t *)realloc(out, *len + IE_TILE_PIXELS * 4);
                uint8_t *o = out + *len;
                memset(o, 0, IE_TILE_PIXELS * 4);
                for (int i = 0; p && i < IE_TILE_PIXELS; i++)
                    if (p[i * 4 + 3]) memcpy(o + i * 4, p + i * 4, 4);
                *len += IE_TILE_PIXELS * 4;
            }
    }
    return out;
}

/* A view that was kept up to date piece by piece must be the same as one made
 * from nothing. Showing another channel and back throws all of it away. */
static bool same_views(ie_doc *d) {
    size_t n, m;
    uint8_t *kept = all_views(d, &n);
    ie_doc_set_view_channel(d, IE_CH_TEXTURE1);
    ie_doc_set_view_channel(d, IE_CH_COLOUR);
    uint8_t *fresh = all_views(d, &m);
    const bool same = n == m && memcmp(kept, fresh, n) == 0;
    free(kept);
    free(fresh);
    return same;
}

static void test_partial_views(void) {
    static const ie_format DEPTH[] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    const int w = 700, h = 530;
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    for (int i = 0; i < w * h; i++) {
        px[i * 4] = (uint8_t)i;
        px[i * 4 + 1] = (uint8_t)(i / w);
        px[i * 4 + 2] = (uint8_t)(i % 251);
        px[i * 4 + 3] = (uint8_t)((i % w) * 3 + i / w); /* some of it is clear but has colour */
    }
    for (int f = 0; f < 3; f++) {
        ie_doc *d = ie_doc_new(w, h);
        CHECK(ie_doc_load_format(d, DEPTH[f]));
        CHECK(ie_doc_add_image_layer(d, "below", 0, 0, w, h, px));
        CHECK(ie_doc_add_image_layer(d, "above", 100, 70, 300, 200, px)); /* one tile has two layers, others one */
        for (int i = 0; i < 4; i++) {
            ie_brush b = hard(i & 1 ? 25 : 120);
            b.hardness = 0.2f;
            b.opacity = 0.6f;
            b.erase = i == 2;
            ie_doc_set_active(d, i & 1 ? 0 : 1);
            CHECK(same_views(d));
            CHECK(ie_doc_stroke_begin(d, &b, 20, 40 + 90 * i, 1));
            for (int k = 1; k <= 20; k++) {
                ie_doc_stroke_add(d, 20 + k * 33.0, 40 + 90 * i + (k % 5) * 11.0, 1);
                if (k % 3) continue; /* several places between two pictures */
                ie_doc_stroke_flush(d);
                CHECK(same_views(d));
            }
            CHECK(ie_doc_stroke_end(d));
            CHECK(same_views(d));
        }
        CHECK(ie_doc_undo(d));
        CHECK(same_views(d));
        ie_doc_free(d);
    }
    free(px);
}

/* The quick curves for 32 bits agree with the exact ones. */
static void test_quick_curves(void) {
    float in[64 * 4], out[64 * 4];
    float worst = 0.0f;
    for (int k = 0; k < 4000; k++) {
        for (int i = 0; i < 64; i++) {
            const float v = (float)(k * 64 + i) / 32000.0f - 0.5f; /* -0.5 to 7.5 */
            in[i * 4] = v;
            in[i * 4 + 1] = v / 1000.0f;
            in[i * 4 + 2] = v * 500.0f;
            in[i * 4 + 3] = 1.0f;
        }
        for (int way = 0; way < 2; way++) {
            (way ? ie_linear_to_rgba32f : ie_rgba32f_to_linear)(out, in, 64);
            for (int i = 0; i < 64 * 4; i++) {
                if (i % 4 == 3) continue;
                float e = way ? ie_linear_to_srgb(in[i]) : ie_srgb_to_linear(in[i]);
                if (e > IE_F32_MOST && way) e = IE_F32_MOST;
                const float off = fabsf(out[i] - e) / (fabsf(e) > 1.0f ? fabsf(e) : 1.0f);
                if (off > worst) worst = off;
            }
        }
    }
    CHECK(worst < 2e-6f);
}

int main(void) {
    test_partial_views();
    test_quick_curves();
    test_generated();
    test_generated_places();
    test_tables();
    test_stroke();
    test_layers();
    test_budget();
    test_fill();
    test_mips();
    test_files();
    test_merge_looks_same();
    test_mip_edges();
    test_what_files_keep();
    test_snapshot();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
