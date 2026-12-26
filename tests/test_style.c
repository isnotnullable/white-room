/* SPDX-License-Identifier: MIT */
/* Layer effects: what each one covers, that they stay editable through files and
 * the history, and that renewing only what changed gives the same picture as
 * making all of it again. */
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

#define W 600
#define H 520

/* A white page with a red square from (200, 180) to (360, 340) on a layer. */
static ie_doc *scene(ie_format fmt) {
    ie_doc *d = ie_doc_new(W, H);
    CHECK(d && ie_doc_load_format(d, fmt));
    const uint8_t white[4] = { 255, 255, 255, 255 };
    CHECK(ie_doc_load_solid_layer(d, "Paper", white));
    static uint8_t px[160 * 160 * 4];
    for (size_t i = 0; i < 160 * 160; i++) {
        px[i * 4] = 200;
        px[i * 4 + 1] = px[i * 4 + 2] = 0;
        px[i * 4 + 3] = 255;
    }
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "Square");
    p.opacity = 1;
    p.visible = true;
    CHECK(ie_doc_load_layer(d, &p, 200, 180, 160, 160, px));
    ie_doc_set_active(d, 1);
    ie_doc_mark_saved(d);
    return d;
}

static void set(ie_doc *d, ie_style_kind k, ie_style_item t) {
    ie_layer_props p = *ie_doc_layer(d, 1);
    t.on = 1;
    p.style.item[k] = t;
    CHECK(ie_doc_set_props(d, 1, &p, "Layer effects"));
}

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)W * H * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
static const uint8_t *at(const uint8_t *p, int x, int y) { return p + ((size_t)y * W + (size_t)x) * 4; }
static bool is(const uint8_t *p, int r, int g, int b) {
    return abs(p[0] - r) <= 3 && abs(p[1] - g) <= 3 && abs(p[2] - b) <= 3;
}
static int worst(const uint8_t *a, const uint8_t *b) {
    int most = 0;
    for (size_t i = 0; i < (size_t)W * H * 4; i++)
        if (abs(a[i] - b[i]) > most) most = abs(a[i] - b[i]);
    return most;
}

static ie_style_item plain(ie_style_kind k, int r, int g, int b) {
    ie_style_item t = ie_style_default(k);
    t.blend = IE_BLEND_NORMAL;
    t.opacity = 1;
    t.rgb[0] = (uint8_t)r;
    t.rgb[1] = (uint8_t)g;
    t.rgb[2] = (uint8_t)b;
    return t;
}

static void test_each(ie_format fmt) {
    /* Drop shadow, light from the upper left: it shows below and to the right. */
    ie_doc *d = scene(fmt);
    ie_style_item t = plain(IE_STYLE_DROP_SHADOW, 0, 0, 0);
    t.angle = 135;
    t.distance = 30;
    t.size = 0;
    set(d, IE_STYLE_DROP_SHADOW, t);
    uint8_t *p = flat(d);
    CHECK(is(at(p, 370, 350), 0, 0, 0));
    CHECK(is(at(p, 190, 170), 255, 255, 255));
    CHECK(is(at(p, 280, 260), 200, 0, 0));
    free(p);
    /* Undo takes the effect off again, redo puts it back. */
    CHECK(ie_doc_undo(d));
    p = flat(d);
    CHECK(is(at(p, 370, 350), 255, 255, 255));
    free(p);
    CHECK(ie_doc_redo(d));
    p = flat(d);
    CHECK(is(at(p, 370, 350), 0, 0, 0));
    free(p);
    ie_doc_free(d);

    /* Stroke: outside, inside and centred, 10 px. */
    for (int where = 0; where < 3; where++) {
        d = scene(fmt);
        t = plain(IE_STYLE_STROKE, 0, 0, 255);
        t.size = 10;
        t.where = where;
        set(d, IE_STYLE_STROKE, t);
        p = flat(d);
        const int out = where == IE_STROKE_OUTSIDE ? 10 : where == IE_STROKE_CENTRE ? 5 : 0, in = 10 - out;
        for (int k = 0; k < 16; k++) {
            const uint8_t *o = at(p, 199 - k, 260), *i = at(p, 200 + k, 260);
            CHECK(k < out ? is(o, 0, 0, 255) : is(o, 255, 255, 255));
            CHECK(k < in ? is(i, 0, 0, 255) : is(i, 200, 0, 0));
        }
        /* Round corners outside: 10 px straight out, not diagonally. */
        if (where == IE_STROKE_OUTSIDE) CHECK(is(at(p, 191, 171), 255, 255, 255) && is(at(p, 194, 174), 0, 0, 255));
        free(p);
        ie_doc_free(d);
    }

    /* Glows and the inner shadow fade, and the inner ones stay inside. */
    d = scene(fmt);
    t = plain(IE_STYLE_OUTER_GLOW, 0, 255, 0);
    t.size = 24;
    set(d, IE_STYLE_OUTER_GLOW, t);
    p = flat(d);
    CHECK(at(p, 198, 260)[0] < at(p, 188, 260)[0] && at(p, 188, 260)[0] < 255);
    CHECK(is(at(p, 170, 260), 255, 255, 255));
    CHECK(is(at(p, 280, 260), 200, 0, 0));
    free(p);
    ie_doc_free(d);
    for (int k = IE_STYLE_INNER_SHADOW; k <= IE_STYLE_INNER_GLOW; k++) {
        d = scene(fmt);
        t = plain((ie_style_kind)k, 0, 255, 0);
        t.size = 24;
        t.angle = 135;
        t.distance = 6;
        set(d, (ie_style_kind)k, t);
        p = flat(d);
        CHECK(at(p, 201, 260)[1] > 100);
        CHECK(is(at(p, 280, 260), 200, 0, 0));
        CHECK(is(at(p, 198, 260), 255, 255, 255));
        free(p);
        ie_doc_free(d);
    }

    /* Overlay. */
    d = scene(fmt);
    set(d, IE_STYLE_OVERLAY, plain(IE_STYLE_OVERLAY, 10, 120, 30));
    p = flat(d);
    CHECK(is(at(p, 280, 260), 10, 120, 30) && is(at(p, 190, 260), 255, 255, 255));
    free(p);
    ie_doc_free(d);

    /* Bevel: lit from the upper left, so those edges are lighter and the others darker. */
    for (int where = 0; where < 3; where++) {
        d = scene(fmt);
        t = ie_style_default(IE_STYLE_BEVEL);
        t.size = 12;
        t.angle = 135;
        t.where = where;
        set(d, IE_STYLE_BEVEL, t);
        p = flat(d);
        CHECK(is(at(p, 280, 260), 200, 0, 0));
        if (where != IE_BEVEL_OUTER) {
            CHECK(at(p, 280, 183)[1] > 30);  /* top: toward the light */
            CHECK(at(p, 280, 336)[0] < 180); /* bottom: away from it */
        }
        if (where != IE_BEVEL_INNER) CHECK(at(p, 280, 342)[1] < 230);
        if (where == IE_BEVEL_INNER) CHECK(is(at(p, 280, 342), 255, 255, 255));
        free(p);
        ie_doc_free(d);
    }
}

/* The view after many small renewals against everything made from scratch. */
static uint8_t *view(ie_doc *d) {
    uint8_t *p = calloc((size_t)W * H, 4);
    for (int ty = 0; p && ty * IE_TILE_SIZE < H; ty++)
        for (int tx = 0; tx * IE_TILE_SIZE < W; tx++) {
            int budget = 100;
            CHECK(ie_doc_view_prepare(d, 0, tx, ty, &budget));
            const uint8_t *t = ie_doc_view_tile(d, 0, tx, ty);
            for (int y = 0; t && y < IE_TILE_SIZE && ty * IE_TILE_SIZE + y < H; y++) {
                const int n = W - tx * IE_TILE_SIZE < IE_TILE_SIZE ? W - tx * IE_TILE_SIZE : IE_TILE_SIZE;
                memcpy(p + ((size_t)(ty * IE_TILE_SIZE + y) * W + (size_t)tx * IE_TILE_SIZE) * 4,
                       t + (size_t)y * IE_TILE_SIZE * 4, (size_t)n * 4);
            }
        }
    return p;
}

static void all_effects(ie_doc *d) {
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        if (k == IE_STYLE_OVERLAY) continue;
        ie_style_item t = ie_style_default((ie_style_kind)k);
        if (k == IE_STYLE_DROP_SHADOW) t.distance = 40;
        if (k == IE_STYLE_BEVEL) t.where = IE_BEVEL_EMBOSS;
        set(d, (ie_style_kind)k, t);
    }
}

/* A copy has no cached view, so this makes all of it again. */
static uint8_t *fresh(ie_doc *d) {
    ie_doc *c = ie_doc_snapshot(d);
    CHECK(c);
    uint8_t *p = flat(c);
    ie_doc_free(c);
    return p;
}

static void test_renew(ie_format fmt) {
    ie_doc *d = scene(fmt);
    all_effects(d);
    uint8_t *before = view(d);
    ie_brush b;
    memset(&b, 0, sizeof b);
    b.size = 30;
    b.hardness = 0.5f;
    b.opacity = 1;
    b.rgb[2] = 255;
    /* A stroke that runs close along the edges of tiles. */
    CHECK(ie_doc_stroke_begin(d, &b, 40, 250, 1));
    for (int x = 60; x <= 540; x += 37) {
        ie_doc_stroke_to(d, x, 250 + (x % 3) * 4, 1);
        uint8_t *v = view(d);
        free(v);
    }
    CHECK(ie_doc_stroke_end(d));
    uint8_t *part = view(d), *whole = fresh(d);
    CHECK(worst(before, part) > 100);
    CHECK(worst(part, whole) <= 2);
    free(part);
    free(whole);
    /* Undo and the eraser renew what is around them too. */
    CHECK(ie_doc_undo(d));
    part = view(d);
    CHECK(worst(part, before) <= 2);
    free(part);
    b.erase = true;
    CHECK(ie_doc_stroke_begin(d, &b, 280, 150, 1));
    ie_doc_stroke_to(d, 280, 380, 1);
    CHECK(ie_doc_stroke_end(d));
    part = view(d);
    whole = fresh(d);
    CHECK(worst(part, whole) <= 2);
    free(part);
    free(whole);
    /* A stroke on a layer without effects, over one with them. */
    b.erase = false;
    ie_doc_set_active(d, 0);
    CHECK(ie_doc_stroke_begin(d, &b, 180, 100, 1));
    ie_doc_stroke_to(d, 400, 420, 1);
    CHECK(ie_doc_stroke_end(d));
    part = view(d);
    whole = fresh(d);
    CHECK(worst(part, whole) <= 2);
    free(part);
    free(whole);
    /* Painting on the mask changes the shape that the effects follow. */
    ie_doc_set_active(d, 1);
    CHECK(ie_doc_add_mask(d, 1, (ie_mask_init)0));
    ie_doc_edit_mask(d, true);
    free(view(d));
    memset(b.rgb, 0, 3);
    CHECK(ie_doc_stroke_begin(d, &b, 200, 200, 1));
    ie_doc_stroke_to(d, 360, 240, 1);
    CHECK(ie_doc_stroke_end(d));
    part = view(d);
    whole = fresh(d);
    CHECK(worst(part, whole) <= 2);
    free(part);
    free(whole);
    free(before);
    ie_doc_free(d);
}

/* On a canvas whose edges join up, effects join up too. */
static void test_wrap(void) {
    ie_doc *d = scene(IE_FMT_RGBA8);
    CHECK(ie_doc_set_wrap(d, true));
    ie_style_item t = plain(IE_STYLE_DROP_SHADOW, 0, 0, 0);
    t.angle = 135;
    t.distance = 300;
    t.size = 0;
    set(d, IE_STYLE_DROP_SHADOW, t);
    uint8_t *p = flat(d);
    /* The square falls 212 right and down: its lower part comes back at the top. */
    CHECK(is(at(p, 480, 480), 0, 0, 0));
    CHECK(is(at(p, 480, 20), 0, 0, 0));
    free(p);
    ie_doc_free(d);
}

static void test_keep(ie_format fmt) {
    /* A project file keeps every setting, also of effects that are off. */
    ie_doc *d = scene(fmt);
    all_effects(d);
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.style.item[IE_STYLE_INNER_GLOW].on = 0;
    p.style.item[IE_STYLE_STROKE].angle = -12.5f;
    CHECK(ie_doc_set_props(d, 1, &p, "Layer effects"));
    ie_buf f;
    memset(&f, 0, sizeof f);
    char err[200];
    bool whole = false, simplified = false;
    CHECK(ie_io_encode(d, IE_FILE_ORA, &f, &whole, err, sizeof err) && whole);
    ie_doc *back = ie_io_decode(f.data, f.len, "x", &simplified, err, sizeof err);
    CHECK(back && !simplified);
    if (back) {
        const ie_layer_props *q = ie_doc_layer(back, 1);
        CHECK(!memcmp(&q->style, &ie_doc_layer(d, 1)->style, sizeof q->style));
        uint8_t *a = flat(d), *b = flat(back);
        CHECK(worst(a, b) <= 2);
        free(a);
        free(b);
        ie_doc_free(back);
    }
    ie_buf_free(&f);
    /* PSD files keep them too, settings of effects that are off included. */
    CHECK(ie_io_encode(d, IE_FILE_PSD, &f, &whole, err, sizeof err) && whole && !err[0]);
    back = ie_io_decode(f.data, f.len, "x", &simplified, err, sizeof err);
    CHECK(back && !simplified && ie_doc_layer_count(back) == ie_doc_layer_count(d));
    if (back) {
        const ie_style *q = &ie_doc_layer(back, 1)->style, *s = &ie_doc_layer(d, 1)->style;
        for (int k = 0; k < IE_STYLE_COUNT; k++) {
            CHECK(q->item[k].on == s->item[k].on && q->item[k].blend == s->item[k].blend &&
                  !memcmp(q->item[k].rgb, s->item[k].rgb, 3));
            CHECK(fabsf(q->item[k].size - s->item[k].size) < 1e-3f &&
                  fabsf(q->item[k].opacity - s->item[k].opacity) < 1e-4f);
        }
        uint8_t *a = flat(d), *b = flat(back);
        CHECK(worst(a, b) <= 2);
        free(a);
        free(b);
        ie_doc_free(back);
    }
    ie_buf_free(&f);

    /* A snapshot, as autosave takes it, looks the same. */
    ie_doc *snap = ie_doc_snapshot(d);
    CHECK(snap);
    uint8_t *a = flat(d), *b = flat(snap);
    CHECK(worst(a, b) == 0);
    free(b);
    ie_doc_free(snap);

    /* Merging down bakes effects into pixels without changing the picture. */
    CHECK(!ie_doc_is_flat(d));
    CHECK(ie_doc_can_merge_down(d, 1) && ie_doc_merge_down(d, 1));
    CHECK(!ie_style_any(&ie_doc_layer(d, 0)->style));
    b = flat(d);
    CHECK(worst(a, b) <= 2);
    free(a);
    free(b);
    ie_doc_free(d);

    /* The same for flattening, with a shadow in tiles the layer has none in. */
    d = scene(fmt);
    ie_style_item t = plain(IE_STYLE_DROP_SHADOW, 0, 0, 0);
    t.distance = 200;
    t.angle = 135;
    set(d, IE_STYLE_DROP_SHADOW, t);
    a = flat(d);
    CHECK(is(at(a, 450, 430), 0, 0, 0));
    CHECK(ie_doc_flatten_layers(d));
    b = flat(d);
    CHECK(worst(a, b) <= 2);
    free(a);
    free(b);
    ie_doc_free(d);

    /* Effects follow the mask, and scale with the picture. */
    d = scene(fmt);
    set(d, IE_STYLE_STROKE, plain(IE_STYLE_STROKE, 0, 0, 255));
    CHECK(ie_doc_scale_image(d, W * 2, H * 2, IE_FILTER_SMOOTH));
    CHECK(ie_doc_layer(d, 1)->style.item[IE_STYLE_STROKE].size == 8);
    ie_doc_free(d);
}

int main(void) {
    const ie_format formats[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
    for (int i = 0; i < 3; i++) {
        test_each(formats[i]);
        test_renew(formats[i]);
        test_keep(formats[i]);
    }
    test_wrap();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
