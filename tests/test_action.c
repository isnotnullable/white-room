/* SPDX-License-Identifier: MIT */
/* Recorded actions: record on one picture, play on another. */
#include "ie/ie_action.h"
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_effects.h"
#include "ie/ie_layout.h"
#include "ie/ie_shape.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            failures++;                                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                        \
        }                                                                                                              \
    } while (0)

/* A picture with a gradient and a darker square, different for every seed. */
static ie_doc *picture(int w, int h, int seed) {
    ie_doc *d = ie_doc_new(w, h);
    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
            const int in = x > w / 4 && x < w / 2 && y > h / 4 && y < h / 2;
            p[0] = (uint8_t)((x + seed) * 3);
            p[1] = (uint8_t)(y * 5);
            p[2] = (uint8_t)(in ? 20 : 180);
            p[3] = 255;
        }
    ie_doc_add_image_layer(d, "Photo", 0, 0, w, h, px);
    ie_doc_mark_saved(d);
    free(px);
    return d;
}

static uint8_t *flat(ie_doc *d) {
    uint8_t *p = (uint8_t *)malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    ie_doc_flatten(d, p);
    return p;
}

static bool same_picture(ie_doc *a, ie_doc *b) {
    if (ie_doc_width(a) != ie_doc_width(b) || ie_doc_height(a) != ie_doc_height(b) ||
        ie_doc_layer_count(a) != ie_doc_layer_count(b))
        return false;
    uint8_t *x = flat(a), *y = flat(b);
    const bool same = !memcmp(x, y, (size_t)ie_doc_width(a) * (size_t)ie_doc_height(a) * 4);
    free(x);
    free(y);
    return same;
}

/* Every kind of thing that can be recorded. */
static void edit(ie_doc *d) {
    CHECK(ie_doc_duplicate_layer(d, 0));
    const ie_effect blur = ie_effect_default(IE_EFFECT_GAUSSIAN);
    CHECK(ie_doc_effect(d, &blur));
    ie_layer_props p = *ie_doc_layer(d, 1);
    p.opacity = 0.5f;
    p.blend = IE_BLEND_SCREEN;
    CHECK(ie_doc_set_props(d, 1, &p, "Blend"));
    ie_adjust levels = ie_adjust_default(IE_ADJUST_LEVELS);
    levels.v[0] = 0.1f;
    levels.v[1] = 0.9f;
    CHECK(ie_doc_add_adjustment(d, "Levels", &levels));
    /* A slider held and let go. */
    p = *ie_doc_layer(d, 2);
    p.adjust.v[2] = 1.4f;
    CHECK(ie_doc_preview_props(d, 2, &p));
    p.adjust.v[2] = 1.7f;
    CHECK(ie_doc_preview_props(d, 2, &p));
    ie_doc_commit_preview(d, "Edit adjustment");
    /* Go back to the layer below and give it a shadow and a filter that stays. */
    ie_doc_set_active(d, 1);
    p = *ie_doc_layer(d, 1);
    p.style.item[IE_STYLE_STROKE] = ie_style_default(IE_STYLE_STROKE);
    p.style.item[IE_STYLE_STROKE].on = 1;
    CHECK(ie_doc_set_props(d, 1, &p, "Add layer effect"));
    p = *ie_doc_layer(d, 1);
    p.filters.count = 1;
    p.filters.item[0].effect = ie_effect_default(IE_EFFECT_PIXELATE);
    CHECK(ie_doc_set_props(d, 1, &p, "Pixelate"));
    CHECK(ie_doc_select_rect(d, 5, 5, 40, 30, IE_SEL_REPLACE));
    CHECK(ie_doc_select_feather(d, 3));
    CHECK(ie_doc_layer_from_selected(d, false));
    const double turn[6] = { 0, -1, 50, 1, 0, 0 };
    CHECK(ie_doc_transform(d, turn, IE_FILTER_SMOOTH));
    CHECK(ie_doc_select_none(d));
    CHECK(ie_doc_add_layer(d, "Wash"));
    ie_gradient g;
    memset(&g, 0, sizeof g);
    g.x1 = 60;
    g.from[0] = 200, g.from[3] = 90, g.to[2] = 250, g.to[3] = 20;
    g.opacity = 1;
    CHECK(ie_doc_gradient(d, &g));
    CHECK(ie_doc_add_mask(d, ie_doc_active(d), IE_MASK_SHOW_ALL));
    const uint8_t black[4] = { 0, 0, 0, 255 };
    CHECK(ie_doc_fill(d, 1, 1, black, 0));
    CHECK(ie_doc_turn_image(d, IE_FLIP_X));
    CHECK(ie_doc_set_canvas(d, 0, 0, 56, 44, false, "Canvas size"));
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16));
}

static void record_and_play(void) {
    ie_doc *a = picture(64, 48, 0), *b = picture(64, 48, 40), *c = picture(64, 48, 40);
    ie_recorder *r = ie_record_start(a);
    CHECK(r != NULL);
    CHECK(ie_record_start(a) == NULL);
    edit(a);
    int left = -1;
    const int n = ie_record_count(r);
    for (int i = 0; i < n; i++)
        if (!ie_record_can_replay(r, i)) printf("cannot replay: %s\n", ie_record_title(r, i));
    ie_action *act = ie_record_stop(r, &left);
    CHECK(left == 0);
    CHECK(ie_action_count(act) == n && n >= 18);

    /* The same edits by hand and by action give the same picture. */
    edit(c);
    ie_buf text = { 0 };
    CHECK(ie_action_write(act, &text));
    char err[200] = "";
    ie_action *back = ie_action_read((const char *)text.data, text.len, err, sizeof err);
    CHECK(back != NULL);
    CHECK(ie_action_count(back) == ie_action_count(act));
    const bool played = back && ie_action_play(back, b, err, sizeof err);
    CHECK(played);
    if (!played) printf("%s\n%.*s\n", err, (int)text.len, (char *)text.data);
    CHECK(same_picture(b, c));
    CHECK(ie_doc_format(b) == IE_FMT_RGBA16);

    /* One undo takes it all back, one redo brings it again. */
    ie_doc *clean = picture(64, 48, 40);
    CHECK(!strcmp(ie_doc_undo_label(b), "Play action"));
    CHECK(ie_doc_undo(b));
    CHECK(!ie_doc_can_undo(b) || ie_doc_layer_count(b) == 1);
    CHECK(same_picture(b, clean));
    CHECK(ie_doc_redo(b));
    CHECK(same_picture(b, c));

    ie_buf_free(&text);
    ie_action_free(back);
    ie_action_free(act);
    ie_doc_free(a);
    ie_doc_free(b);
    ie_doc_free(c);
    ie_doc_free(clean);
}

/* Several picked layers moved together cannot be replayed, and say so. */
static void several_moved(void) {
    ie_doc *d = picture(64, 48, 1);
    CHECK(ie_doc_duplicate_layer(d, 0));
    ie_recorder *r = ie_record_start(d);
    ie_doc_pick_layer(d, 0, true);
    CHECK(ie_doc_picked_count(d) == 2);
    const double m[6] = { 1, 0, 5, 0, 1, 3 };
    CHECK(ie_doc_transform(d, m, IE_FILTER_SMOOTH));
    CHECK(ie_record_count(r) == 1 && !ie_record_can_replay(r, 0));
    int left = 0;
    ie_action *a = ie_record_stop(r, &left);
    CHECK(left == 1 && ie_action_count(a) == 0);
    ie_action_free(a);
    ie_doc_free(d);
}

static void undo_while_recording(void) {
    ie_doc *d = picture(32, 32, 0);
    ie_recorder *r = ie_record_start(d);
    CHECK(ie_doc_add_layer(d, "One"));
    CHECK(ie_doc_add_layer(d, "Two"));
    CHECK(ie_record_count(r) == 2);
    CHECK(ie_doc_undo(d));
    CHECK(ie_record_count(r) == 1);
    CHECK(ie_doc_redo(d));
    CHECK(ie_record_count(r) == 2);
    CHECK(ie_doc_undo(d));
    CHECK(ie_doc_add_layer(d, "Three"));
    CHECK(ie_record_count(r) == 2);
    /* A brush stroke is listed and left out. */
    ie_brush brush;
    memset(&brush, 0, sizeof brush);
    brush.size = 4, brush.opacity = 1, brush.hardness = 1;
    CHECK(ie_doc_stroke_begin(d, &brush, 4, 4, 1));
    ie_doc_stroke_to(d, 20, 20, 1);
    CHECK(ie_doc_stroke_end(d));
    CHECK(ie_record_count(r) == 3 && !ie_record_can_replay(r, 2));
    int left = 0;
    ie_action *a = ie_record_stop(r, &left);
    CHECK(left == 1 && ie_action_count(a) == 2);
    ie_action_free(a);
    /* Nothing listens any more, and a closed document leaves the recorder be. */
    CHECK(ie_doc_add_layer(d, "Four"));
    r = ie_record_start(d);
    CHECK(ie_doc_add_layer(d, "Five"));
    ie_doc_free(d);
    a = ie_record_stop(r, NULL);
    CHECK(ie_action_count(a) == 1);
    ie_action_free(a);
}

static void other_sizes(void) {
    ie_doc *a = picture(200, 100, 0), *b = picture(300, 300, 0);
    ie_recorder *r = ie_record_start(a);
    CHECK(ie_doc_scale_image(a, 100, 50, IE_FILTER_SMOOTH));
    CHECK(ie_doc_set_canvas(a, -10, -10, 120, 70, false, "Canvas size"));
    ie_action *act = ie_record_stop(r, NULL);
    char err[200];
    CHECK(ie_action_play(act, b, err, sizeof err));
    /* Longest side 100, same shape, then 10 pixels more on every side... of the
     * recorded canvas, centred. */
    CHECK(ie_doc_width(b) == 120 && ie_doc_height(b) == 70);
    ie_action_free(act);
    ie_doc_free(a);
    ie_doc_free(b);
}

static void failures_change_nothing(void) {
    static const char TEXT[] = "[action]\nformat = 1\n[step 1]\ndo = new-layer\nname = x\n"
                               "[step 2]\ndo = remove-mask\napply = no\n";
    ie_doc *d = picture(16, 16, 0);
    char err[200] = "";
    ie_action *a = ie_action_read(TEXT, sizeof TEXT - 1, err, sizeof err);
    CHECK(a != NULL);
    CHECK(!ie_action_play(a, d, err, sizeof err));
    CHECK(strstr(err, "Step 2") != NULL);
    CHECK(ie_doc_layer_count(d) == 1 && !ie_doc_modified(d));
    ie_action_free(a);
    static const char *const BAD[] = { "", "hello", "[action]\nformat = 2\n", "[step 1]\ndo = x\n",
                                       "[action]\nformat = 1\n[step 1]\n" };
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++)
        CHECK(!ie_action_read(BAD[i], strlen(BAD[i]), err, sizeof err));
    /* Values that are missing, wrong or huge are refused, not acted on. */
    static const char *const ODD[] = { "do = resize",
                                       "do = crop\nx = 1e99\ny = nan\nwidth = 5\nheight = -1",
                                       "do = filter\nfilter = Nothing|0|1",
                                       "do = fly",
                                       "do = set\nblend = none",
                                       "do = transform\nmatrix = 1 2" };
    for (size_t i = 0; i < sizeof ODD / sizeof *ODD; i++) {
        char text[300];
        snprintf(text, sizeof text, "[action]\nformat = 1\n[step 1]\n%s\n", ODD[i]);
        a = ie_action_read(text, strlen(text), err, sizeof err);
        CHECK(a != NULL);
        CHECK(a && !ie_action_play(a, d, err, sizeof err));
        ie_action_free(a);
    }
    CHECK(ie_doc_layer_count(d) == 1 && ie_doc_width(d) == 16);
    ie_doc_free(d);
}

static void batch_names(void) {
    char out[64];
    CHECK(ie_batch_name("/a/b/cat.jpg", "/out", ".png", 1, out, sizeof out) && !strcmp(out, "/out/cat.png"));
    CHECK(ie_batch_name("/a/b/cat.jpg", "/out/", ".png", 3, out, sizeof out) && !strcmp(out, "/out/cat (3).png"));
    CHECK(ie_batch_name("/a/b/cat.jpg", NULL, ".jpg", 2, out, sizeof out) && !strcmp(out, "/a/b/cat (2).jpg"));
    CHECK(ie_batch_name("/a.b/.hidden", "/o", ".png", 1, out, sizeof out) && !strcmp(out, "/o/.hidden.png"));
    CHECK(!ie_batch_name("/a/b/cat.jpg", "/out", ".png", 1, out, 8));
}

int main(void) {
    record_and_play();
    undo_while_recording();
    several_moved();
    other_sizes();
    failures_change_nothing();
    batch_names();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
