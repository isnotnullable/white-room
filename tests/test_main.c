/* SPDX-License-Identifier: MIT */
#include "ie/ie_tile.h"
#include "ie/ie_undo.h"
#include "ie/ie_composite.h"
#include "ie/ie_material.h"
#include "ie/ie_coords.h"
#include "ie/ie_plugin_api.h"
#include "ie/ie_platform.h"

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

static void test_store_basic(void) {
    ie_tile_store *s = ie_tile_store_new(IE_FMT_RGBA8);
    CHECK(ie_tile_store_get(s, ie_key(0, 0, 0)) == NULL);
    /* Many keys, including negative and huge indices (infinite canvas). */
    for (int64_t i = -500; i < 500; i++) {
        uint8_t *p = (uint8_t *)ie_tile_store_write(s, ie_key((int32_t)(i % 7), i * 1000003, -i));
        p[0] = (uint8_t)(i & 0xff);
    }
    uint8_t *far = (uint8_t *)ie_tile_store_write(s, ie_key(40, INT64_MAX / 2, INT64_MIN / 2));
    far[1] = 77;
    CHECK(ie_tile_store_count(s) == 1001);
    for (int64_t i = -500; i < 500; i++) {
        const ie_tile *t = ie_tile_store_get(s, ie_key((int32_t)(i % 7), i * 1000003, -i));
        CHECK(t && ((const uint8_t *)ie_tile_data(t))[0] == (uint8_t)(i & 0xff));
    }
    CHECK(((const uint8_t *)ie_tile_data(ie_tile_store_get(s, ie_key(40, INT64_MAX / 2, INT64_MIN / 2))))[1] == 77);
    /* Remove every other key, the rest must stay reachable. */
    for (int64_t i = -500; i < 500; i += 2)
        ie_tile_unref(ie_tile_store_swap(s, ie_key((int32_t)(i % 7), i * 1000003, -i), NULL));
    CHECK(ie_tile_store_count(s) == 501);
    for (int64_t i = -499; i < 500; i += 2)
        CHECK(ie_tile_store_get(s, ie_key((int32_t)(i % 7), i * 1000003, -i)) != NULL);
    for (int64_t i = -500; i < 500; i += 2)
        CHECK(ie_tile_store_get(s, ie_key((int32_t)(i % 7), i * 1000003, -i)) == NULL);
    ie_tile_store_free(s);
}

static void test_copy_on_write(void) {
    ie_tile_store *s = ie_tile_store_new(IE_FMT_A8);
    uint8_t *p = (uint8_t *)ie_tile_store_write(s, ie_key(0, 1, 1));
    p[5] = 10;
    ie_tile *snap = ie_tile_ref((ie_tile *)ie_tile_store_get(s, ie_key(0, 1, 1)));
    CHECK(ie_tile_refcount(snap) == 2);
    uint8_t *q = (uint8_t *)ie_tile_store_write(s, ie_key(0, 1, 1));
    CHECK(q != p); /* cloned */
    q[5] = 20;
    CHECK(((const uint8_t *)ie_tile_data(snap))[5] == 10);
    CHECK(ie_tile_refcount(snap) == 1);
    ie_tile_unref(snap);
    ie_tile_store_free(s);
}

static void fill_rgba8(ie_tile_store *s, ie_tile_key k, uint8_t r, uint8_t g, uint8_t b, uint8_t a, ie_undo *u) {
    uint8_t *p = (uint8_t *)ie_undo_write_tile(u, s, k);
    for (size_t i = 0; i < IE_TILE_PIXELS; i++) {
        p[i * 4] = r;
        p[i * 4 + 1] = g;
        p[i * 4 + 2] = b;
        p[i * 4 + 3] = a;
    }
}

static int g_layer_count = 0;
static void cmd_add(void *d) {
    (void)d;
    g_layer_count++;
}
static void cmd_remove(void *d) {
    (void)d;
    g_layer_count--;
}

static void test_undo(void) {
    ie_tile_store *s = ie_tile_store_new(IE_FMT_RGBA8);
    ie_undo *u = ie_undo_new(3);
    const ie_tile_key k = ie_key(0, 0, 0), k2 = ie_key(0, 1, 0);

    ie_undo_begin(u, "Fill red");
    fill_rgba8(s, k, 255, 0, 0, 255, u);
    ie_undo_end(u);

    ie_undo_begin(u, "Fill green + new tile + add layer");
    fill_rgba8(s, k, 0, 255, 0, 255, u);
    fill_rgba8(s, k, 0, 254, 0, 255, u); /* same key twice: one entry */
    fill_rgba8(s, k2, 1, 2, 3, 4, u);
    static const ie_undo_command add = { cmd_add, cmd_remove, NULL };
    cmd_add(NULL);
    ie_undo_record_command(u, &add, NULL);
    ie_undo_end(u);

    ie_undo_begin(u, "Nothing"); /* empty: dropped */
    ie_undo_end(u);

    CHECK(ie_undo_depth(u) == 2);
    CHECK(strcmp(ie_undo_label(u), "Fill green + new tile + add layer") == 0);
    CHECK(g_layer_count == 1);

    CHECK(ie_undo_undo(u));
    CHECK(((const uint8_t *)ie_tile_data(ie_tile_store_get(s, k)))[0] == 255);
    CHECK(ie_tile_store_get(s, k2) == NULL);
    CHECK(g_layer_count == 0);

    CHECK(ie_undo_redo(u));
    CHECK(((const uint8_t *)ie_tile_data(ie_tile_store_get(s, k)))[1] == 254);
    CHECK(ie_tile_store_get(s, k2) != NULL);
    CHECK(g_layer_count == 1);

    CHECK(ie_undo_undo(u) && ie_undo_undo(u));
    CHECK(!ie_undo_undo(u));
    CHECK(ie_tile_store_get(s, k) == NULL);
    CHECK(ie_undo_redo_depth(u) == 2);

    /* New edit clears redo; max_steps = 3 trims the oldest. */
    for (int i = 0; i < 5; i++) {
        ie_undo_begin(u, "step");
        fill_rgba8(s, k, (uint8_t)i, 0, 0, 255, u);
        ie_undo_end(u);
    }
    CHECK(ie_undo_depth(u) == 3 && ie_undo_redo_depth(u) == 0);
    while (ie_undo_undo(u)) {}
    CHECK(((const uint8_t *)ie_tile_data(ie_tile_store_get(s, k)))[0] == 1);

    ie_undo_free(u);
    ie_tile_store_free(s);
}

static void test_lod(void) {
    ie_tile_store *s = ie_tile_store_new(IE_FMT_RGBA32F);
    /* Only child (2,2) at level 1 is opaque white; parent (1,1) at level 0. */
    float *p = (float *)ie_tile_store_write(s, ie_key(1, 2, 2));
    for (size_t i = 0; i < IE_TILE_PIXELS * 4; i++) p[i] = 1.0f;
    CHECK(ie_tile_store_build_parent(s, ie_key(0, 1, 1)));
    const float *q = (const float *)ie_tile_data(ie_tile_store_get(s, ie_key(0, 1, 1)));
    CHECK(q[3] == 1.0f); /* top-left quadrant */
    CHECK(q[((size_t)(IE_TILE_SIZE - 1) * IE_TILE_SIZE + (IE_TILE_SIZE - 1)) * 4 + 3] == 0.0f);
    /* Children gone -> parent removed. */
    ie_tile_unref(ie_tile_store_swap(s, ie_key(1, 2, 2), NULL));
    CHECK(ie_tile_store_build_parent(s, ie_key(0, 1, 1)));
    CHECK(ie_tile_store_get(s, ie_key(0, 1, 1)) == NULL);
    ie_tile_store_free(s);
}

static void test_composite(void) {
    for (int i = 0; i < 256; i++) {
        float v = (float)i / 255.0f;
        CHECK(NEAR(ie_linear_to_srgb(ie_srgb_to_linear(v)), v, 1e-5));
    }
    float dst[4] = { 0.2f, 0.2f, 0.2f, 1.0f };
    const float src[4] = { 0.4f, 0.0f, 0.0f, 0.5f }; /* premultiplied */
    ie_composite_span(dst, src, 1, IE_BLEND_NORMAL, 1.0f);
    CHECK(NEAR(dst[0], 0.5f, 1e-6) && NEAR(dst[1], 0.1f, 1e-6) && NEAR(dst[3], 1.0f, 1e-6));

    float m[4] = { 0.5f, 0.5f, 0.5f, 1.0f };
    const float w[4] = { 1.0f, 0.5f, 0.0f, 1.0f };
    ie_composite_span(m, w, 1, IE_BLEND_MULTIPLY, 1.0f);
    CHECK(NEAR(m[0], 0.5f, 1e-6) && NEAR(m[1], 0.25f, 1e-6) && NEAR(m[2], 0.0f, 1e-6));

    /* Any mode over an empty backdrop equals the source; Dissolve keeps no partial coverage. */
    for (int mode = 0; mode < IE_BLEND_COUNT; mode++) {
        if (mode == IE_BLEND_DISSOLVE) continue;
        float e[4] = { 0, 0, 0, 0 };
        const float c[4] = { 0.3f, 0.2f, 0.1f, 0.6f };
        ie_composite_span(e, c, 1, (ie_blend)mode, 1.0f);
        CHECK(NEAR(e[0], 0.3f, 1e-6) && NEAR(e[3], 0.6f, 1e-6));
    }

    const uint8_t px[8] = { 255, 128, 0, 255, 10, 20, 30, 0 };
    float f[8];
    uint8_t back[8];
    ie_rgba8_to_f32(f, px, 2);
    ie_f32_to_rgba8(back, f, 2);
    CHECK(memcmp(back, px, 4) == 0);
    CHECK(back[7] == 0);
}

static void test_coords(void) {
    ie_wpos a = { 0, 10, -3, 300.0f, -20.0f };
    ie_wpos_normalize(&a);
    CHECK(a.tx == 11 && NEAR(a.fx, 44.0, 1e-4));
    CHECK(a.ty == -4 && NEAR(a.fy, 236.0, 1e-4));

    /* 30 levels finer and back lands on the same spot. */
    ie_wpos p = { 0, -123456789, 987654321, 17.25f, 200.5f };
    ie_wpos deep = ie_wpos_to_level(p, 30);
    ie_wpos back = ie_wpos_to_level(deep, 0);
    CHECK(back.tx == p.tx && back.ty == p.ty);
    CHECK(NEAR(back.fx, p.fx, 1e-3) && NEAR(back.fy, p.fy, 1e-3));

    /* Far from the origin, a small delta is still exact. */
    ie_wpos far1 = { 50, INT64_MAX / 4, INT64_MIN / 4, 10.0f, 10.0f };
    ie_wpos far2 = ie_wpos_offset(far1, 1000.5, -0.25);
    double dx, dy;
    ie_wpos_delta(far1, far2, &dx, &dy);
    CHECK(NEAR(dx, 1000.5, 1e-6) && NEAR(dy, -0.25, 1e-6));

    /* Delta across levels: one pixel at level 1 is half a pixel at level 0. */
    ie_wpos l0 = { 0, 0, 0, 0.0f, 0.0f };
    ie_wpos l1 = { 1, 0, 0, 1.0f, 0.0f };
    ie_wpos_delta(l0, l1, &dx, &dy);
    CHECK(NEAR(dx, 0.5, 1e-6) && NEAR(dy, 0.0, 1e-6));
}

static void test_plugin(const char *path) {
    ie_dynlib *lib = ie_dynlib_open(path);
    CHECK(lib != NULL);
    if (!lib) {
        fprintf(stderr, "dlopen %s: %s\n", path, ie_dynlib_error());
        return;
    }
    ie_plugin_entry_fn entry = (ie_plugin_entry_fn)(uintptr_t)ie_dynlib_symbol(lib, IE_PLUGIN_ENTRY_SYMBOL);
    CHECK(entry != NULL);
    ie_provider prov;
    CHECK(entry && entry(IE_PLUGIN_API_VERSION, &prov));
    CHECK(prov.vtbl->model_count(prov.self) == 1);
    ie_model_info info;
    memset(&info, 0, sizeof info);
    info.struct_size = sizeof info;
    CHECK(prov.vtbl->model_info(prov.self, 0, &info));
    CHECK(info.task_mask & IE_TASK_PBR_MAPS);
    CHECK(info.kind == IE_KIND_LOCAL_OPEN);
    CHECK(!(info.caps & IE_CAP_DATA_LEAVES));
    CHECK(prov.vtbl->configure(prov.self, NULL, 0, NULL, 0));

    char err[128] = "";
    CHECK(prov.vtbl->session_open(prov.self, "nope", err, sizeof err) == NULL && err[0]);
    void *sess = prov.vtbl->session_open(prov.self, info.id, err, sizeof err);
    CHECK(sess != NULL);

    enum { W = 8, Hh = 8 };
    uint8_t img[W * Hh * 4];
    for (int i = 0; i < W * Hh; i++) {
        img[i * 4] = img[i * 4 + 1] = img[i * 4 + 2] = 100;
        img[i * 4 + 3] = 255;
    }
    /* A bright column at x = 4 creates slopes on either side. */
    for (int y = 0; y < Hh; y++) {
        uint8_t *q = img + (y * W + 4) * 4;
        q[0] = q[1] = q[2] = 255;
    }

    ie_infer_request req;
    memset(&req, 0, sizeof req);
    req.struct_size = sizeof req;
    req.task = IE_TASK_PBR_MAPS;
    req.input.width = W;
    req.input.height = Hh;
    req.input.stride = W * 4;
    req.input.format = IE_FMT_RGBA8;
    req.input.data = img;
    req.wrap_edges = 1;
    ie_cost_estimate cost;
    memset(&cost, 0, sizeof cost);
    cost.struct_size = sizeof cost;
    CHECK(prov.vtbl->estimate(sess, &req, &cost) && cost.amount == 0.0 && cost.currency == NULL);
    ie_job_id job = prov.vtbl->submit(sess, &req);
    CHECK(job != 0);
    ie_job_status st;
    memset(&st, 0, sizeof st);
    st.struct_size = sizeof st;
    CHECK(prov.vtbl->poll(sess, job, &st));
    CHECK(st.state == IE_JOB_DONE && st.output_count == 2);
    if (st.state == IE_JOB_DONE) {
        const uint8_t *n = (const uint8_t *)st.outputs[1].data;
        const uint8_t *flat = n + (0 * W + 1) * 4; /* x=1: far from the ridge */
        CHECK(flat[0] == 128 && flat[1] == 128 && flat[2] == 255);
        const uint8_t *left = n + (0 * W + 3) * 4; /* rising toward +x: normal tilts to -x */
        const uint8_t *right = n + (0 * W + 5) * 4;
        CHECK(left[0] < 128 && right[0] > 128);
    }
    prov.vtbl->release(sess, job);
    prov.vtbl->session_close(sess);
    prov.vtbl->destroy(prov.self);
    ie_dynlib_close(lib);
}

static void test_16bit(void) {
    const float *lin = ie_srgb16_to_linear_table();
    int bad = 0, off = 0, back = 0;
    for (int i = 0; i < 65536; i++) {
        bad += ie_linear_to_srgb16(lin[i]) != i;
        off += ie_to8((uint16_t)i) != (uint8_t)((i + 128) / 257);
    }
    for (int i = 0; i < 256; i++) back += ie_to8(ie_to16((uint8_t)i)) != i;
    CHECK(bad == 0);
    CHECK(off == 0);
    CHECK(back == 0);
    CHECK(ie_linear_to_srgb16(-1.0f) == 0 && ie_linear_to_srgb16(2.0f) == 65535);
    /* Loading and storing gives the same pixel back, whatever its alpha. */
    for (int ch = 0; ch < 2; ch++) {
        int wrong = 0;
        for (unsigned i = 0; i < 65536; i++) {
            const uint16_t p[4] = { (uint16_t)i, (uint16_t)(i * 7919), (uint16_t)(65535 - i), (uint16_t)(i * 31 | 1) };
            uint16_t q[4];
            float f[4];
            ie_channel_load((ie_channel)ch, IE_FMT_RGBA16, f, p, 1);
            ie_channel_store((ie_channel)ch, IE_FMT_RGBA16, q, f, 1);
            wrong += memcmp(p, q, 8) != 0;
        }
        CHECK(wrong == 0);
    }
}

int main(int argc, char **argv) {
    test_store_basic();
    test_copy_on_write();
    test_undo();
    test_lod();
    test_composite();
    test_coords();
    test_16bit();
    if (argc > 1) test_plugin(argv[1]);
    CHECK(ie_tile_live_count() == 0); /* no leaked tiles */
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
