/* SPDX-License-Identifier: MIT */
/* Documents with 16 bits per channel. */
#include "ie/ie_bake.h"
#include "ie/ie_canvas.h"
#include "ie/ie_composite.h"
#include "ie/ie_edit.h"
#include "ie/ie_effects.h"
#include "ie/ie_export.h"
#include "ie/ie_io.h"
#include "ie/ie_material.h"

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

static ie_layer_props named(const char *name) {
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "%s", name);
    p.opacity = 1;
    p.visible = true;
    return p;
}

/* Every value once in a while, with some pixels clear, faint or solid. */
static uint16_t *picture(bool alpha) {
    uint16_t *px = malloc(N * 8);
    uint32_t s = 1;
    for (int i = 0; i < N; i++) {
        s = s * 1664525u + 1013904223u;
        const uint16_t a = !alpha || i % 5 == 0 ? 65535
                           : i % 5 == 1         ? 0
                           : i % 5 == 2         ? (uint16_t)(s >> 24)
                                                : (uint16_t)(s >> 16);
        px[i * 4] = (uint16_t)(i * 217);
        px[i * 4 + 1] = (uint16_t)(20000 + i % W * 3);
        px[i * 4 + 2] = (uint16_t)(s >> 9);
        px[i * 4 + 3] = a;
        if (!a) memset(px + i * 4, 0, 8);
    }
    return px;
}

static ie_doc *doc_of(const uint16_t *px) {
    ie_doc *d = ie_doc_new(W, H);
    const ie_layer_props p = named("Background");
    CHECK(d && ie_doc_set_format(d, IE_FMT_RGBA16) && !ie_doc_can_undo(d) && ie_doc_format(d) == IE_FMT_RGBA16);
    CHECK(d && ie_doc_load_entry_px(d, IE_LAYER_RASTER, 0, &p, 0, 0, W, H, IE_FMT_RGBA16, px));
    return d;
}

static uint16_t *flat(ie_doc *d) {
    uint16_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 8);
    CHECK(p && ie_doc_flatten_px(d, IE_FMT_RGBA16, p));
    return p;
}
static bool same(ie_doc *d, const uint16_t *want) {
    uint16_t *p = flat(d);
    const bool ok = memcmp(p, want, (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 8) == 0;
    free(p);
    return ok;
}
/* Largest difference, with colours weighted by their alpha. */
static int apart(const uint16_t *a, const uint16_t *b, size_t n) {
    int worst = 0;
    for (size_t i = 0; i < n * 4; i++) {
        const uint32_t p = a[i | 3], q = b[i | 3];
        const int k = i % 4 == 3 ? abs((int)p - (int)q) : abs((int)(a[i] * p / 65535) - (int)(b[i] * q / 65535));
        if (k > worst) worst = k;
    }
    return worst;
}

/* A slow gradient: 8 bits have a dozen steps for it, 16 bits thousands. */
static void test_gradient(void) {
    ie_gradient g = { IE_GRADIENT_LINEAR, 0, 0, 1024, 0, { 100, 100, 100, 255 }, { 110, 110, 110, 255 }, 1.0f };
    ie_doc *d = ie_doc_new(1024, 256);
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16) && ie_doc_add_layer(d, "A") && ie_doc_gradient(d, &g));
    uint16_t *p = flat(d);
    static bool seen[65536];
    int n = 0, falls = 0;
    for (int x = 0; x < 1024; x++) {
        if (!seen[p[x * 4]]) {
            seen[p[x * 4]] = true;
            n++;
        }
        if (x && p[x * 4] < p[x * 4 - 4]) falls++;
    }
    CHECK(n > 1000 && falls == 0);
    free(p);
    /* On the screen, noise takes the place of the steps: columns average right. */
    int off = 0;
    for (int x = 0; x < 1024; x += 8) {
        double sum = 0;
        for (int y = 0; y < 256; y++)
            for (int k = 0; k < 8; k++) {
                uint8_t c[4];
                CHECK(ie_doc_pick(d, x + k, y, c));
                sum += c[0];
            }
        const double want = 100 + 10 * (x + 4) / 1024.0;
        off += sum / 2048 < want - 0.06 || sum / 2048 > want + 0.06;
    }
    CHECK(off == 0);
    ie_doc_free(d);
}

static void test_switch(void) {
    ie_doc *d = ie_doc_new(W, H);
    uint8_t *px = malloc(N * 4), *q = malloc(N * 4);
    for (int i = 0; i < N * 4; i++) px[i] = (uint8_t)((unsigned)i * 7919u >> 5);
    for (int i = 0; i < N; i++)
        if (!px[i * 4 + 3]) memset(px + i * 4, 0, 4);
    CHECK(ie_doc_format(d) == IE_FMT_RGBA8 && ie_doc_add_image_layer(d, "A", 0, 0, W, H, px));
    CHECK(!ie_doc_set_format(d, IE_FMT_A8) && ie_doc_set_format(d, IE_FMT_RGBA16) &&
          !strcmp(ie_doc_undo_label(d), "16 bits per channel"));
    CHECK(ie_tile_store_format(ie_doc_layer_store(d, 0)) == IE_FMT_RGBA16);
    CHECK(ie_doc_flatten(d, q) && !memcmp(px, q, N * 4));
    CHECK(ie_doc_undo(d) && ie_doc_format(d) == IE_FMT_RGBA8 &&
          ie_tile_store_format(ie_doc_layer_store(d, 0)) == IE_FMT_RGBA8);
    CHECK(ie_doc_flatten(d, q) && !memcmp(px, q, N * 4));
    CHECK(ie_doc_redo(d) && ie_doc_format(d) == IE_FMT_RGBA16);
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA8) && ie_doc_format(d) == IE_FMT_RGBA8 && ie_doc_flatten(d, q) &&
          !memcmp(px, q, N * 4));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d) && ie_doc_undo(d) && !ie_doc_can_undo(d) &&
          ie_doc_format(d) == IE_FMT_RGBA8);
    free(px);
    free(q);
    ie_doc_free(d);
}

static void stroke(ie_doc *d, const ie_brush *b, double x0, double y0, double x1, double y1) {
    CHECK(ie_doc_stroke_begin(d, b, x0, y0, 1));
    ie_doc_stroke_to(d, x1, y1, 1);
    ie_doc_stroke_end(d);
}

/* The same work at both depths gives the same picture, only finer. */
static void work(ie_doc *d) {
    static const uint8_t RED[4] = { 200, 30, 40, 255 };
    const ie_gradient g = { IE_GRADIENT_RADIAL, 150, 130, 260, 150, { 255, 200, 0, 255 }, { 0, 60, 255, 0 }, 0.7f };
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 40;
    b.hardness = 0.3f;
    b.opacity = 0.6f;
    b.rgb[0] = 20;
    b.rgb[1] = 160;
    b.rgb[2] = 90;
    CHECK(ie_doc_add_layer(d, "Base") && ie_doc_fill(d, 10, 10, RED, 10) && ie_doc_add_layer(d, "Top"));
    stroke(d, &b, 30, 30, 250, 200);
    CHECK(ie_doc_select_ellipse(d, 40, 30, 260, 240, IE_SEL_REPLACE) && ie_doc_select_feather(d, 12) &&
          ie_doc_gradient(d, &g));
    b.clone = true;
    b.clone_dx = -60;
    b.clone_dy = 20;
    stroke(d, &b, 200, 60, 240, 140);
    b.clone = false;
    b.erase = true;
    stroke(d, &b, 100, 200, 220, 210);
    CHECK(ie_doc_select_none(d));
    const double turn[6] = { 0.9, -0.4, 60, 0.4, 0.9, -40 };
    CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH));
    CHECK(ie_doc_select_rect(d, 50.5, 50, 200, 160.5, IE_SEL_REPLACE) && ie_doc_layer_from_selected(d, true));
    ie_layer_props p = *ie_doc_layer(d, 2);
    p.opacity = 0.8f;
    p.blend = IE_BLEND_MULTIPLY;
    CHECK(ie_doc_set_props(d, 2, &p, "x") && ie_doc_add_mask(d, 2, IE_MASK_FROM_SELECTION));
}

static void test_work(void) {
    ie_doc *a = ie_doc_new(W, H), *b = ie_doc_new(W, H);
    CHECK(ie_doc_set_format(b, IE_FMT_RGBA16));
    work(a);
    work(b);
    uint16_t *p = flat(a), *q = flat(b);
    CHECK(apart(p, q, N) <= 257 * 4);
    int fine = 0;
    for (int i = 0; i < N * 4; i++) fine += q[i] % 257 != 0;
    CHECK(fine > N / 4);
    /* Merging keeps the picture; so do whole-pixel moves and quarter turns. */
    CHECK(ie_doc_select_none(b) && ie_doc_remove_mask(b, 2, true) && ie_doc_merge_down(b, 1));
    free(p);
    p = flat(b);
    const double quarter[6] = { 0, -1, 200, 1, 0, 40 }, back[6] = { 0, 1, -40, -1, 0, 200 };
    ie_doc_set_active(b, 0);
    CHECK(ie_doc_transform(b, quarter, IE_FILTER_SMOOTH) && !same(b, p) &&
          ie_doc_transform(b, back, IE_FILTER_SMOOTH) && same(b, p));
    while (ie_doc_undo(b)) {}
    CHECK(ie_doc_layer_count(b) == 0 && ie_doc_format(b) == IE_FMT_RGBA16);
    free(p);
    free(q);
    ie_doc_free(a);
    ie_doc_free(b);
}

/* Alpha below one step of 8 bits is still there. */
static void test_faint(void) {
    ie_doc *d = ie_doc_new(W, H);
    const uint16_t one[4] = { 1000, 2000, 60001, 7 };
    int x, y, w, h;
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16) && ie_doc_add_image_layer_px(d, "A", 280, 100, 1, 1, IE_FMT_RGBA16, one));
    uint16_t *p = ie_doc_copy_selected_px(d, false, IE_FMT_RGBA16, &x, &y, &w, &h);
    CHECK(p && w == W && h == H && !memcmp(p + (100 * W + 280) * 4, one, 8));
    free(p);
    const double move[6] = { 1, 0, -30, 0, 1, 5 };
    CHECK(ie_doc_transform(d, move, IE_FILTER_SMOOTH) && ie_doc_select_rect(d, 250, 105, 251, 106, IE_SEL_REPLACE));
    p = ie_doc_copy_selected_px(d, true, IE_FMT_RGBA16, &x, &y, &w, &h);
    CHECK(p && x == 250 && y == 105 && w == 1 && h == 1 && !memcmp(p, one, 8));
    free(p);
    ie_doc_free(d);
}

static ie_doc *reopen(ie_doc *d, ie_file_kind kind, bool want_whole, ie_buf *b) {
    bool whole = !want_whole, simplified = true;
    char err[200] = "";
    b->len = 0;
    CHECK(ie_io_encode(d, kind, b, &whole, err, sizeof err) && whole == want_whole);
    ie_doc *e = ie_io_decode(b->data, b->len, "Name", &simplified, err, sizeof err);
    CHECK(e && !simplified && !err[0]);
    return e;
}

/* Every shorter or altered version must be refused or opened, not crash. */
static void damage(const ie_buf *b) {
    uint8_t *copy = malloc(b->len);
    for (int i = 0; i < 40; i++) {
        memcpy(copy, b->data, b->len);
        size_t n = b->len;
        if (i < 10)
            n = n * (size_t)i / 10;
        else
            for (int k = 0; k < 4; k++)
                copy[(size_t)(i * 7919 + k * 104729) % (i & 1 && b->len > 400 ? 400 : b->len)] = (uint8_t)(i * 37 +
                                                                                                           k * 85);
        ie_doc_free(ie_io_decode(copy, n, NULL, NULL, NULL, 0));
    }
    free(copy);
}

static void test_files(void) {
    static const ie_file_kind DEEP[] = { IE_FILE_PNG, IE_FILE_TIFF, IE_FILE_PSD, IE_FILE_ORA };
    static const ie_file_kind FLAT[] = { IE_FILE_BMP, IE_FILE_JPEG, IE_FILE_TGA, IE_FILE_WEBP, IE_FILE_GIF };
    ie_buf b;
    memset(&b, 0, sizeof b);
    for (int alpha = 0; alpha < 2; alpha++) {
        uint16_t *px = picture(alpha == 1);
        ie_doc *d = doc_of(px), *plain = ie_doc_new(W, H);
        for (int k = 0; k < 4; k++) {
            ie_doc *e = reopen(d, DEEP[k], true, &b);
            CHECK(e && ie_doc_format(e) == IE_FMT_RGBA16 && ie_doc_layer_count(e) == 1 && same(e, px));
            ie_doc_free(e);
            if (alpha) damage(&b);
            /* In a document with 8 bits it gets 8. */
            char err[200];
            if (DEEP[k] != IE_FILE_ORA)
                CHECK(ie_io_import_layer(plain, b.data, b.len, "In", err, sizeof err) &&
                      ie_doc_format(plain) == IE_FMT_RGBA8);
        }
        CHECK(ie_doc_layer_count(plain) == 3);
        for (int k = 0; !alpha && k < 5; k++) {
            ie_doc *e = reopen(d, FLAT[k], false, &b);
            CHECK(e && ie_doc_format(e) == IE_FMT_RGBA8);
            ie_doc_free(e);
        }
        ie_doc_free(plain);
        ie_doc_free(d);
        free(px);
    }
    ie_buf_free(&b);
}

static uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}
static size_t find(const ie_buf *b, const void *what, size_t n, size_t from) {
    for (size_t i = from; i + n <= b->len; i++)
        if (!memcmp(b->data + i, what, n)) return i;
    return b->len;
}

/* Layers, masks and groups; a project without our own note about the depth. */
static void test_layers(void) {
    ie_doc *d = ie_doc_new(W, H);
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16));
    work(d);
    uint16_t *want = flat(d), *soft = picture(true);
    ie_buf b;
    memset(&b, 0, sizeof b);
    ie_doc *e = reopen(d, IE_FILE_ORA, true, &b);
    CHECK(e && ie_doc_layer_count(e) == 3 && ie_doc_has_mask(e, 2) && same(e, want));
    ie_doc_free(e);

    const size_t xml = find(&b, "<?xml", 5, 0), end = find(&b, "</image>\n", 9, xml) + 9,
                 note = find(&b, "iem:depth", 9, xml);
    CHECK(note < end && end <= b.len);
    if (note < end && end <= b.len) {
        uint32_t crc = crc32(b.data + xml, end - xml);
        const uint32_t was = crc;
        memcpy(b.data + note, "iem:other", 9);
        crc = crc32(b.data + xml, end - xml);
        for (size_t at = 0; (at = find(&b, &was, 4, at)) < b.len; at += 4) memcpy(b.data + at, &crc, 4);
        e = ie_io_decode(b.data, b.len, NULL, NULL, NULL, 0);
        CHECK(e && ie_doc_format(e) == IE_FMT_RGBA16 && ie_doc_layer_count(e) == 3 && same(e, want));
        ie_doc_free(e);
    }

    ie_doc_load_entry_px(d, IE_LAYER_RASTER, 0,
                         &(ie_layer_props){ .name = "Off the edge", .opacity = 0.5f, .visible = true }, -90, 200, W, H,
                         IE_FMT_RGBA16, soft);
    free(want);
    want = flat(d);
    e = reopen(d, IE_FILE_PSD, true, &b);
    uint16_t *got = e ? flat(e) : NULL;
    CHECK(got && ie_doc_format(e) == IE_FMT_RGBA16 && ie_doc_layer_count(e) == 4 && ie_doc_has_mask(e, 2));
    /* Its opacities have 8 bits. */
    CHECK(got && apart(got, want, N) <= 257);
    damage(&b);
    free(got);
    free(want);
    free(soft);
    ie_doc_free(e);
    ie_doc_free(d);
    ie_buf_free(&b);
}

static void test_infinite(void) {
    uint16_t *px = picture(true);
    static const uint8_t PAPER[4] = { 255, 255, 255, 255 }, INK[4] = { 10, 200, 30, 255 };
    ie_doc *d = doc_of(px), *s = ie_doc_to_infinite(d);
    ie_doc_free(d);
    CHECK(s && ie_doc_format(s) == IE_FMT_RGBA16);
    ie_view_resize(s, 400, 300);
    ie_view_home(s);
    int x, y, w, h;
    uint16_t *p = ie_doc_copy_selected_px(s, false, IE_FMT_RGBA16, &x, &y, &w, &h);
    CHECK(p && w == W && h == H && !memcmp(p, px, N * 8));
    free(p);
    /* Zoomed in, a stroke with little opacity still changes something. */
    CHECK(ie_doc_add_layer(s, "Thin"));
    ie_view_zoom(s, 4, 200, 150);
    const int X = (int)ie_doc_view(s)->x, Y = (int)ie_doc_view(s)->y;
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 60;
    b.hardness = 1;
    b.opacity = 0.001f;
    b.rgb[1] = 255;
    stroke(s, &b, X + 100, Y + 90, X + 250, Y + 160);
    p = ie_doc_copy_selected_px(s, false, IE_FMT_RGBA16, &x, &y, &w, &h);
    int most = 0;
    for (int i = 0; p && i < w * h; i++)
        if (p[i * 4 + 3] > most) most = p[i * 4 + 3];
    CHECK(most == 66);
    free(p);
    b.opacity = 0.5f;
    stroke(s, &b, X + 100, Y + 90, X + 250, Y + 160);
    b.clone = true;
    b.clone_dx = 5;
    stroke(s, &b, X + 160, Y + 90, X + 180, Y + 160);
    const ie_gradient g = { IE_GRADIENT_LINEAR, X, Y, X + 300, Y + 100, { 255, 200, 0, 255 }, { 0, 60, 255, 0 }, 0.7f };
    CHECK(ie_doc_select_rect(s, X + 20, Y + 20, X + 320, Y + 200, IE_SEL_REPLACE) && ie_doc_gradient(s, &g) &&
          ie_doc_fill(s, X + 30, Y + 30, INK, 5));
    const double turn[6] = { 0.9, -0.4, 10, 0.4, 0.9, -4 };
    CHECK(ie_doc_transform(s, turn, IE_FILTER_SMOOTH) && ie_doc_select_none(s) &&
          ie_doc_transform(s, turn, IE_FILTER_SMOOTH));

    ie_buf f;
    memset(&f, 0, sizeof f);
    ie_doc *t = reopen(s, IE_FILE_IEM, true, &f);
    CHECK(t && ie_doc_format(t) == IE_FMT_RGBA16 && f.data[8] == 3);
    if (t) ie_view_resize(t, 400, 300);
    for (int i = 0; t && i < 2; i++) {
        int r[4];
        ie_doc_set_active(s, i);
        ie_doc_set_active(t, i);
        ie_doc_hold(s, ie_doc_view(s)->node);
        ie_doc_hold(t, ie_doc_view(t)->node);
        p = ie_doc_copy_selected_px(s, i == 1, IE_FMT_RGBA16, &x, &y, &w, &h);
        uint16_t *q = ie_doc_copy_selected_px(t, i == 1, IE_FMT_RGBA16, &r[0], &r[1], &r[2], &r[3]);
        CHECK(p && q && w == r[2] && h == r[3] && !memcmp(p, q, (size_t)w * (size_t)h * 8));
        free(p);
        free(q);
    }
    ie_doc_free(t);
    damage(&f);
    ie_buf_free(&f);

    CHECK(ie_doc_merge_down(s, 1) && ie_doc_layer_count(s) == 1);
    t = ie_doc_view_snapshot(s);
    CHECK(t && ie_doc_format(t) == IE_FMT_RGBA16);
    ie_doc_free(t);
    CHECK(ie_doc_set_format(s, IE_FMT_RGBA8) && ie_doc_undo(s) && ie_doc_format(s) == IE_FMT_RGBA16);
    ie_doc_free(s);

    /* 8 bits stay readable for older versions. */
    s = ie_doc_new_infinite(PAPER);
    memset(&f, 0, sizeof f);
    CHECK(s && ie_doc_add_layer(s, "A"));
    t = reopen(s, IE_FILE_IEM, true, &f);
    CHECK(t && f.data[8] == 1 && ie_doc_format(t) == IE_FMT_RGBA8);
    ie_buf_free(&f);
    ie_doc_free(t);
    ie_doc_free(s);
    free(px);
}

static void test_export(void) {
    ie_doc *d = ie_doc_new(W, H);
    uint16_t *px = picture(false), *q = malloc(N * 8);
    char name[64];
    ie_channel_layer_name(name, sizeof name, IE_CH_HEIGHT, "Hills");
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16) && ie_doc_add_image_layer_px(d, name, 0, 0, W, H, IE_FMT_RGBA16, px) &&
          ie_doc_layer_channel(d, 0) == IE_CH_HEIGHT);
    CHECK(ie_export_pixels_px(d, IE_EXPORT_GODOT, "_height", IE_FMT_RGBA16, q) && !memcmp(px, q, N * 8));
    ie_buf b;
    memset(&b, 0, sizeof b);
    CHECK(ie_write_png_px(IE_FMT_RGBA16, q, W, H, &b));
    ie_doc *e = ie_io_decode(b.data, b.len, NULL, NULL, NULL, 0);
    CHECK(e && same(e, px));
    ie_doc_free(e);
    ie_buf_free(&b);
    free(px);
    free(q);
    ie_doc_free(d);
}

/* A slope of a quarter of an 8-bit step to the pixel: its normals are the same everywhere. */
static void test_normals(void) {
    enum { S = 64 };
    uint16_t *in = malloc(S * S * 8), *out = malloc(S * S * 8);
    for (int i = 0; i < S * S; i++) {
        for (int c = 0; c < 3; c++) in[i * 4 + c] = (uint16_t)(20000 + i % S * 64);
        in[i * 4 + 3] = 65535;
    }
    ie_bake_normal_from_height_px(IE_FMT_RGBA16, in, S, S, 100, false, out);
    const uint16_t *a = out + (S + 1) * 4;
    CHECK(a[0] < 32000 && a[0] > 28000 && a[1] == 32768 && a[3] == 65535);
    for (int y = 1; y < S - 1; y++)
        for (int x = 1; x < S - 1; x++) CHECK(abs(out[(y * S + x) * 4] - a[0]) <= 2);
    free(in);
    free(out);
}

static void test_snapshot(void) {
    uint16_t *px = picture(true);
    ie_doc *d = doc_of(px), *s = ie_doc_snapshot(d);
    CHECK(s && ie_doc_format(s) == IE_FMT_RGBA16 && ie_doc_set_format(d, IE_FMT_RGBA8));
    ie_doc_free(d);
    ie_buf b;
    memset(&b, 0, sizeof b);
    CHECK(s && same(s, px) && ie_io_encode_copy(s, &b, NULL, 0));
    ie_doc *r = ie_io_decode(b.data, b.len, NULL, NULL, NULL, 0);
    CHECK(r && ie_doc_format(r) == IE_FMT_RGBA16 && same(r, px));
    ie_doc_free(r);
    ie_doc_free(s);
    ie_buf_free(&b);
    free(px);
}

/* Blend modes, clipping, filters and the retouching brushes, all on one picture. */
static void together(ie_doc *d, int step) {
    static const uint8_t BLUE[4] = { 40, 90, 220, 255 };
    const bool endless = ie_doc_mode(d) == IE_CANVAS_INFINITE;
    const int X = endless ? (int)ie_doc_view(d)->x + 20 : 0, Y = endless ? (int)ie_doc_view(d)->y + 20 : 0;
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 50;
    b.hardness = 0.5f;
    b.opacity = 0.6f;
    b.rgb[0] = 200;
    b.rgb[1] = 120;
    ie_doc_set_active(d, 0);
    if (step == 0) {
        for (int i = 0; i < 4; i++) stroke(d, &b, X + 30, Y + 20 + i * 50, X + 220, Y + 40 + i * 45);
        ie_doc_set_srgb_blending(d, true);
        CHECK(ie_doc_add_layer(d, "On top"));
        const int top = ie_doc_active(d);
        ie_layer_props p = *ie_doc_layer(d, top);
        p.blend = IE_BLEND_SOFT_LIGHT;
        p.opacity = 0.7f;
        CHECK(ie_doc_select_rect(d, X + 40, Y + 30, X + 200, Y + 170, IE_SEL_REPLACE) &&
              ie_doc_fill(d, X + 60, Y + 60, BLUE, 255) && ie_doc_select_none(d));
        CHECK(ie_doc_preview_props(d, top, &p));
        ie_doc_commit_preview(d, "Soft light");
        CHECK(ie_doc_set_clip(d, top, true) && ie_doc_clip_base(d, top) == top - 1);
    } else if (step == 1) {
        ie_effect e = ie_effect_default(IE_EFFECT_GAUSSIAN);
        CHECK(ie_doc_effect(d, &e));
    } else if (step < 6) {
        static const ie_brush_mode MODE[] = { IE_BRUSH_DODGE, IE_BRUSH_BURN, IE_BRUSH_SMUDGE, IE_BRUSH_HEAL };
        b.mode = MODE[step - 2];
        b.size = 24;
        stroke(d, &b, X + 80, Y + 40 + step * 15, X + 170, Y + 60 + step * 15);
    }
}

static void test_together(void) {
    static const uint8_t PAPER[4] = { 255, 255, 255, 255 };
    for (int endless = 0; endless < 2; endless++) {
        ie_doc *d[2];
        for (int k = 0; k < 2; k++) {
            d[k] = endless ? ie_doc_new_infinite(PAPER) : ie_doc_new(W, H);
            if (endless) ie_view_resize(d[k], 300, 240);
            CHECK(ie_doc_set_format(d[k], k ? IE_FMT_RGBA16 : IE_FMT_RGBA8) && ie_doc_add_layer(d[k], "Base"));
        }
        for (int step = 0; step < 6; step++) {
            uint16_t *p[2];
            for (int k = 0; k < 2; k++) {
                together(d[k], step);
                ie_doc *seen = endless ? ie_doc_view_snapshot(d[k]) : NULL;
                p[k] = flat(endless ? seen : d[k]);
                ie_doc_free(seen);
            }
            const int off = apart(p[0], p[1], endless ? 300 * 240 : N);
            CHECK(off < 257 * 5); /* each step rounds once more at 8 bits */
            if (off >= 257 * 5) fprintf(stderr, "  endless %d, step %d: %d\n", endless, step, off);
            free(p[0]);
            free(p[1]);
        }
        ie_buf f;
        memset(&f, 0, sizeof f);
        ie_doc *t = reopen(d[1], endless ? IE_FILE_IEM : IE_FILE_ORA, true, &f);
        CHECK(t && ie_doc_format(t) == IE_FMT_RGBA16 && ie_doc_srgb_blending(t) && ie_doc_layer(t, 1)->clip &&
              ie_doc_layer(t, 1)->blend == IE_BLEND_SOFT_LIGHT);
        if (!endless) {
            uint16_t *want = flat(d[1]);
            CHECK(t && same(t, want));
            free(want);
            bool whole = true;
            f.len = 0;
            CHECK(ie_io_encode(d[1], IE_FILE_PDF, &f, &whole, NULL, 0) && !whole && f.len > 1000);
        }
        ie_buf_free(&f);
        ie_doc_free(t);
        for (int k = 0; k < 2; k++) {
            while (ie_doc_undo(d[k])) {}
            ie_doc_free(d[k]);
        }
    }
}

int main(void) {
    test_together();
    test_gradient();
    test_switch();
    test_work();
    test_faint();
    test_files();
    test_layers();
    test_infinite();
    test_export();
    test_normals();
    test_snapshot();
    CHECK(ie_tile_live_count() == 0); /* no leaked tiles */
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
