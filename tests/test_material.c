/* SPDX-License-Identifier: MIT */
/* Texture channels, attachments, model files, painting on models and bakes. */
#include "ie/ie_bake.h"
#include "ie/ie_canvas.h"
#include "ie/ie_doc.h"
#include "ie/ie_edit.h"
#include "ie/ie_examples.h"
#include "ie/ie_export.h"
#include "ie/ie_io.h"
#include "ie/ie_mesh.h"
#include "ie/ie_hlsl.h"
#include "ie/ie_shader.h"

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

static const uint8_t WHITE[4] = { 255, 255, 255, 255 };

static ie_doc *doc_white(int w, int h) {
    ie_doc *d = ie_doc_new(w, h);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", WHITE));
    ie_doc_mark_saved(d);
    return d;
}
static ie_brush hard(float size, uint8_t r, uint8_t g, uint8_t b) {
    ie_brush q;
    memset(&q, 0, sizeof q);
    q.size = size;
    q.hardness = 1;
    q.opacity = 1;
    q.rgb[0] = r;
    q.rgb[1] = g;
    q.rgb[2] = b;
    return q;
}
static const uint8_t *layer_px(const ie_doc *d, int layer, int x, int y) {
    static const uint8_t none[4];
    const ie_tile *t = ie_tile_store_get(ie_doc_layer_store(d, layer), ie_key(0, x / 256, y / 256));
    return t ? (const uint8_t *)ie_tile_data(t) + ((y % 256) * 256 + x % 256) * 4 : none;
}
static bool rgb_is(const uint8_t *p, int r, int g, int b, int tol) {
    return abs(p[0] - r) <= tol && abs(p[1] - g) <= tol && abs(p[2] - b) <= tol;
}

static void test_channel_names(void) {
    char s[128];
    CHECK(ie_channel_of_layer("Background") == IE_CH_COLOUR);
    CHECK(ie_channel_of_layer("[normal] Scratches") == IE_CH_NORMAL);
    CHECK(ie_channel_of_layer("[Normal]") == IE_CH_NORMAL);
    CHECK(ie_channel_of_layer("[nonsense] x") == IE_CH_COLOUR);
    CHECK(ie_channel_of_layer("[normal") == IE_CH_COLOUR && ie_channel_of_layer("") == IE_CH_COLOUR);
    CHECK(!strcmp(ie_channel_plain_name("[ao] Dirt"), "Dirt"));
    CHECK(!strcmp(ie_channel_plain_name("[draft] Dirt"), "[draft] Dirt"));
    ie_channel_layer_name(s, sizeof s, IE_CH_ROUGHNESS, "[ao] Dirt");
    CHECK(!strcmp(s, "[roughness] Dirt"));
    char t[128];
    ie_channel_layer_name(t, sizeof t, IE_CH_COLOUR, s);
    CHECK(!strcmp(t, "Dirt"));
    for (int c = 0; c < IE_CH_COUNT; c++) {
        const uint8_t *enc = ie_channel_encode_table((ie_channel)c);
        const float *dec = ie_channel_decode_table((ie_channel)c);
        bool ok = true;
        for (int i = 0; i < 256; i++) ok = ok && enc[(int)(dec[i] * 65535.0f + 0.5f)] == i;
        CHECK(ok);
    }
}

static void test_channel_view(void) {
    ie_doc *d = doc_white(300, 300);
    uint8_t p[4];
    CHECK(ie_doc_add_layer(d, "[roughness] Base"));
    ie_brush b = hard(20, 64, 64, 64);
    CHECK(ie_doc_stroke_begin(d, &b, 100, 100, 1));
    ie_doc_stroke_end(d);
    /* The colour view does not show it. */
    CHECK(ie_doc_pick(d, 100, 100, p) && rgb_is(p, 255, 255, 255, 0));
    CHECK(!ie_doc_is_flat(d) && !ie_doc_can_merge_down(d, 1));
    ie_doc_set_view_channel(d, IE_CH_ROUGHNESS);
    CHECK(ie_doc_pick(d, 100, 100, p) && rgb_is(p, 64, 64, 64, 0));
    CHECK(ie_doc_pick(d, 200, 200, p) && p[3] == 0);
    /* Half-opaque numbers mix without a curve. */
    b = hard(20, 192, 192, 192);
    b.opacity = 0.5f;
    CHECK(ie_doc_stroke_begin(d, &b, 100, 100, 1));
    ie_doc_stroke_end(d);
    CHECK(rgb_is(layer_px(d, 1, 100, 100), 128, 128, 128, 1));
    /* Moving the layer to another channel changes the view, and undo moves it back. */
    ie_layer_props q = *ie_doc_layer(d, 1);
    ie_channel_layer_name(q.name, sizeof q.name, IE_CH_COLOUR, "Base");
    CHECK(ie_doc_set_props(d, 1, &q, "Channel"));
    CHECK(ie_doc_pick(d, 100, 100, p) && p[3] == 0);
    CHECK(ie_doc_undo(d));
    CHECK(ie_doc_pick(d, 100, 100, p) && p[3] == 255);
    ie_doc_free(d);
}

static void test_material(void) {
    ie_doc *d = doc_white(600, 300);
    ie_material *m = ie_material_new(d, 4096);
    ie_mat_rect r;
    CHECK(m && ie_material_width(m) == 600 && ie_material_height(m) == 300);
    while (ie_material_update(m, d, 2)) {}
    CHECK(ie_material_pixels(m, IE_CH_COLOUR) && !ie_material_pixels(m, IE_CH_NORMAL));
    CHECK(ie_material_take_dirty(m, IE_CH_COLOUR, &r) && r.w == 600 && r.h == 300);
    CHECK(!ie_material_take_dirty(m, IE_CH_COLOUR, &r));
    ie_brush b = hard(10, 255, 0, 0);
    CHECK(ie_doc_stroke_begin(d, &b, 520, 280, 1));
    CHECK(!ie_material_update(m, d, 100));
    CHECK(ie_material_take_dirty(m, IE_CH_COLOUR, &r) && r.x == 512 && r.y == 256 && r.w == 88 && r.h == 44);
    CHECK(rgb_is(ie_material_pixels(m, IE_CH_COLOUR) + (280 * 600 + 520) * 4, 255, 0, 0, 0));
    ie_doc_stroke_cancel(d);
    ie_material_update(m, d, 100);
    CHECK(rgb_is(ie_material_pixels(m, IE_CH_COLOUR) + (280 * 600 + 520) * 4, 255, 255, 255, 0));
    CHECK(ie_doc_add_layer(d, "[normal] Empty"));
    ie_material_update(m, d, 100);
    CHECK(rgb_is(ie_material_pixels(m, IE_CH_NORMAL), 128, 128, 255, 0));
    CHECK(ie_doc_undo(d));
    ie_material_update(m, d, 100);
    CHECK(!ie_material_pixels(m, IE_CH_NORMAL));
    ie_material_free(m);

    /* Halved until it fits. */
    m = ie_material_new(d, 256);
    CHECK(m && ie_material_width(m) == 150 && ie_material_height(m) == 75);
    ie_material_update(m, d, 100);
    CHECK(rgb_is(ie_material_pixels(m, IE_CH_COLOUR) + (74 * 150 + 149) * 4, 255, 255, 255, 0));
    ie_material_free(m);
    ie_doc_free(d);
}

static void test_multi_stroke(void) {
    const int64_t live = ie_tile_live_count();
    ie_doc *d = doc_white(300, 300);
    CHECK(ie_doc_add_layer(d, "[roughness] R") && ie_doc_add_layer(d, "[height] H"));
    ie_doc_set_active(d, 0);
    const ie_stroke_target also[4] = {
        { 1, { 40, 40, 40 } }, { 2, { 200, 200, 200 } }, { 9, { 0, 0, 0 } }, { 0, { 9, 9, 9 } }
    };
    ie_doc_stroke_also(d, also, 4);
    ie_brush b = hard(30, 0, 0, 255);
    CHECK(ie_doc_stroke_begin(d, &b, 255, 150, 1));
    ie_doc_stroke_to(d, 270, 150, 1);
    ie_doc_stroke_end(d);
    CHECK(rgb_is(layer_px(d, 0, 260, 150), 0, 0, 255, 0));
    CHECK(rgb_is(layer_px(d, 1, 260, 150), 40, 40, 40, 0) && rgb_is(layer_px(d, 2, 250, 150), 200, 200, 200, 0));
    CHECK(ie_doc_undo(d)); /* one step for all three */
    CHECK(rgb_is(layer_px(d, 0, 260, 150), 255, 255, 255, 0) && layer_px(d, 1, 260, 150)[3] == 0 &&
          layer_px(d, 2, 260, 150)[3] == 0);
    CHECK(ie_doc_redo(d) && layer_px(d, 2, 260, 150)[3] == 255);
    /* The extra layers are for one stroke only. */
    CHECK(ie_doc_stroke_begin(d, &b, 50, 50, 1));
    ie_doc_stroke_end(d);
    CHECK(layer_px(d, 1, 50, 50)[3] == 0);
    ie_doc_free(d);
    CHECK(ie_tile_live_count() == live);
}

static void test_attachments(void) {
    ie_doc *d = doc_white(64, 64);
    size_t n = 0;
    CHECK(ie_doc_is_flat(d) && !ie_doc_attachment(d, "shader.hlsl", &n));
    CHECK(ie_doc_set_attachment(d, "shader.hlsl", "one", 3, "Shader"));
    CHECK(ie_doc_modified(d) && !ie_doc_is_flat(d)); /* a PNG would lose it */
    const uint32_t v = ie_doc_attachment_version(d);
    CHECK(ie_doc_set_attachment(d, "shader.hlsl", "one", 3, "Shader") && ie_doc_attachment_version(d) == v);
    CHECK(ie_doc_set_attachment(d, "shader.hlsl", "three", 5, "Shader"));
    CHECK(ie_doc_set_attachment(d, "model.glb", "\0\1\2", 3, "Model"));
    CHECK(ie_doc_undo(d) && ie_doc_undo(d));
    CHECK(!strcmp((const char *)ie_doc_attachment(d, "shader.hlsl", &n), "one") && n == 3 &&
          ie_doc_attachment_count(d) == 1);
    CHECK(ie_doc_redo(d) && ie_doc_redo(d) && ie_doc_attachment_count(d) == 2);
    CHECK(!ie_doc_set_attachment(d, "a name that is much too long to be stored in a project", "x", 1, "x"));

    ie_buf out;
    memset(&out, 0, sizeof out);
    char err[200] = "";
    bool complete = false, simplified = true;
    CHECK(ie_doc_add_layer(d, "[normal] N"));
    CHECK(ie_io_encode(d, IE_FILE_ORA, &out, &complete, err, sizeof err) && complete);
    ie_doc *e = ie_io_decode(out.data, out.len, "x", &simplified, err, sizeof err);
    CHECK(e && !simplified && !ie_doc_modified(e));
    if (e) {
        const void *p = ie_doc_attachment(e, "model.glb", &n);
        CHECK(p && n == 3 && !memcmp(p, "\0\1\2", 3));
        p = ie_doc_attachment(e, "shader.hlsl", &n);
        CHECK(p && n == 5 && !memcmp(p, "three", 5));
        CHECK(ie_channel_of_layer(ie_doc_layer(e, 1)->name) == IE_CH_NORMAL);
    }
    ie_doc_free(e);
    CHECK(ie_doc_set_attachment(d, "model.glb", NULL, 0, "Remove") && ie_doc_attachment_count(d) == 1);
    ie_buf_free(&out);
    ie_doc_free(d);
}

/* ---- models ---- */

static float dot(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/* Winding, unit normals, and tangents that follow the texture. */
static void check_mesh(const ie_mesh *m) {
    CHECK(m && m->index_count > 0 && m->index_count % 3 == 0);
    if (!m) return;
    uint32_t bad = 0, total = 0;
    for (uint32_t i = 0; i < m->index_count; i += 3) {
        const ie_vertex *v[3];
        float e1[3], e2[3], n[3];
        for (int k = 0; k < 3; k++) {
            CHECK(m->indices[i + (uint32_t)k] < m->vert_count);
            v[k] = &m->verts[m->indices[i + (uint32_t)k]];
        }
        for (int k = 0; k < 3; k++) {
            e1[k] = v[1]->pos[k] - v[0]->pos[k];
            e2[k] = v[2]->pos[k] - v[0]->pos[k];
        }
        n[0] = e1[1] * e2[2] - e1[2] * e2[1];
        n[1] = e1[2] * e2[0] - e1[0] * e2[2];
        n[2] = e1[0] * e2[1] - e1[1] * e2[0];
        for (int k = 0; k < 3; k++) {
            total++;
            if (dot(n, v[k]->normal) <= 0 || fabsf(dot(v[k]->normal, v[k]->normal) - 1) > 1e-3f) {
                bad++;
                continue;
            }
            /* Moving along +u must follow the tangent, along -v the bitangent. */
            const float *N = v[k]->normal, *T = v[k]->tangent;
            const float B[3] = { (N[1] * T[2] - N[2] * T[1]) * T[3], (N[2] * T[0] - N[0] * T[2]) * T[3],
                                 (N[0] * T[1] - N[1] * T[0]) * T[3] };
            const float u1 = v[1]->uv[0] - v[0]->uv[0], u2 = v[2]->uv[0] - v[0]->uv[0];
            const float v1 = v[1]->uv[1] - v[0]->uv[1], v2 = v[2]->uv[1] - v[0]->uv[1], det = u1 * v2 - u2 * v1;
            if (fabsf(det) < 1e-12f) continue;
            float du[3], dv[3];
            for (int c = 0; c < 3; c++) {
                du[c] = (e1[c] * v2 - e2[c] * v1) / det;
                dv[c] = (e2[c] * u1 - e1[c] * u2) / det;
            }
            if (dot(du, T) <= 0 || dot(dv, B) >= 0) bad++;
        }
    }
    CHECK(bad * 50 <= total); /* poles have a few odd corners */
}

static ie_mesh *round_trip(const ie_mesh *m) {
    ie_buf b;
    char err[200] = "";
    memset(&b, 0, sizeof b);
    CHECK(ie_mesh_save_glb(m, NULL, &b));
    ie_mesh *r = ie_mesh_load(b.data, b.len, NULL, NULL, err, sizeof err);
    if (!r) fprintf(stderr, "%s\n", err);
    ie_buf_free(&b);
    return r;
}

static const char OBJ[] = "mtllib none.mtl\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nv 0 0 -1\nv 0 1 -1\n"
                          "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
                          "usemtl front\nf 1/1 2/2 3/3 4/4\nusemtl side\nf 5/1 1/2 4/3 6/4\n";

static void test_models(void) {
    char err[200] = "";
    for (int s = 0; s < IE_SHAPE_COUNT; s++) {
        ie_mesh *m = ie_mesh_shape((ie_shape)s);
        check_mesh(m);
        ie_mesh *r = round_trip(m);
        check_mesh(r);
        CHECK(m && r && r->vert_count == m->vert_count && r->index_count == m->index_count && r->has_uv);
        ie_mesh_free(m);
        ie_mesh_free(r);
    }
    ie_mesh *o = ie_mesh_load(OBJ, sizeof OBJ - 1, NULL, NULL, err, sizeof err);
    if (!o) fprintf(stderr, "%s\n", err);
    check_mesh(o);
    CHECK(o && o->part_count == 2 && o->index_count == 12 && !strcmp(o->parts[0].name, "front"));
    if (o)
        for (uint32_t i = 0; i < o->vert_count; i++) /* V flipped to start at the top */
            if (o->verts[i].normal[2] > 0.5f) CHECK(fabsf(o->verts[i].uv[1] - (1 - o->verts[i].pos[1])) < 1e-6f);
    ie_mesh_free(o);

    /* Damaged files must fail cleanly. */
    CHECK(!ie_mesh_load("hello", 5, NULL, NULL, err, sizeof err) && err[0]);
    CHECK(!ie_mesh_load("{\"asset\":{}}", 12, NULL, NULL, err, sizeof err));
    ie_mesh *c = ie_mesh_shape(IE_SHAPE_PLANE);
    ie_buf b;
    memset(&b, 0, sizeof b);
    CHECK(ie_mesh_save_glb(c, NULL, &b));
    for (size_t cut = 0; cut < b.len; cut += b.len / 97 + 1) {
        uint8_t *part = (uint8_t *)malloc(cut + 1); /* exact size, for the address sanitizer */
        memcpy(part, b.data, cut);
        ie_mesh_free(ie_mesh_load(part, cut, NULL, NULL, err, sizeof err));
        free(part);
    }
    for (uint32_t i = 0; i < 400; i++) { /* flipped bytes in the header and JSON */
        const size_t at = (i * 7919u) % 1500;
        const uint8_t was = b.data[at];
        b.data[at] = (uint8_t)(i * 31 + 7);
        ie_mesh_free(ie_mesh_load(b.data, b.len, NULL, NULL, err, sizeof err));
        b.data[at] = was;
    }
    ie_buf_free(&b);
    ie_mesh_free(c);
}

static void test_rays(void) {
    ie_mesh *m = ie_mesh_shape(IE_SHAPE_SPHERE);
    ie_bvh *b = ie_bvh_new(m);
    CHECK(b != NULL);
    ie_hit h;
    unsigned seed = 1;
    int wrong = 0;
    for (int i = 0; i < 2000; i++) {
        float o[3], d[3];
        for (int k = 0; k < 3; k++) {
            seed = seed * 1103515245u + 12345u;
            o[k] = (float)(seed >> 16 & 1023) / 256.0f - 2.0f;
        }
        for (int k = 0; k < 3; k++) {
            seed = seed * 1103515245u + 12345u;
            d[k] = (float)(seed >> 16 & 1023) / 512.0f - 1.0f;
        }
        const float A = dot(d, d), B = dot(o, d), C = dot(o, o) - 1.0f, D = B * B - A * C;
        const bool hit = ie_bvh_ray(b, o, d, 0, 1e9f, &h);
        if (fabsf(D) < 0.02f * A || fabsf(C) < 0.02f) continue; /* near misses depend on the facets */
        const float t0 = D > 0 ? (-B - sqrtf(D)) / A : -1, t1 = D > 0 ? (-B + sqrtf(D)) / A : -1;
        const float t = t0 > 0 ? t0 : t1;
        if (hit != (t > 0) || (hit && fabsf(h.t - t) * sqrtf(A) > 0.03f)) wrong++;
    }
    CHECK(wrong == 0);
    ie_bvh_free(b);
    ie_mesh_free(m);
}

static void test_mesh_paint(void) {
    /* The sphere's texture seam runs down the back (u = 0 and 1). */
    ie_mesh *m = ie_mesh_shape(IE_SHAPE_SPHERE);
    ie_bvh *b = ie_bvh_new(m);
    ie_doc *d = doc_white(512, 256);
    ie_uvmap *u = ie_uvmap_new(m, 512, 256);
    ie_hit h;
    const float o[3] = { 0.0f, 0.0f, -3.0f }, dir[3] = { 0.0001f, 0, 1 };
    CHECK(ie_bvh_ray(b, o, dir, 0, 10, &h) && fabsf(h.t - 2.0f) < 0.01f);
    const float px = ie_mesh_pixel_size(m, h.tri, 512, 256);
    CHECK(px > 0.005f && px < 0.03f);
    ie_brush br = hard(20, 255, 0, 0);
    CHECK(ie_doc_cover_begin(d, &br, "Paint on model"));
    ie_doc_stroke_to(d, 300, 100, 1); /* must not draw a line */
    ie_mesh_dab(d, m, b, u, &h, 0.2f, 0.9f, 1.0f);
    ie_doc_cover_flush(d);
    ie_doc_stroke_end(d);
    CHECK(rgb_is(layer_px(d, 0, 2, 128), 255, 0, 0, 2) && rgb_is(layer_px(d, 0, 509, 128), 255, 0, 0, 2));
    CHECK(rgb_is(layer_px(d, 0, 256, 128), 255, 255, 255, 0) && rgb_is(layer_px(d, 0, 300, 100), 255, 255, 255, 0));
    CHECK(rgb_is(layer_px(d, 0, 40, 128), 255, 255, 255, 0));
    CHECK(ie_doc_undo(d) && rgb_is(layer_px(d, 0, 2, 128), 255, 255, 255, 0));
    ie_uvmap_free(u);
    ie_bvh_free(b);
    ie_mesh_free(m);
    ie_doc_free(d);

    /* An island in the corner of the texture: paint bleeds a little past it. */
    static const char TRI[] =
        "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt 0.25 0.25\nvt 0.75 0.25\nvt 0.75 0.75\nvt 0.25 0.75\nf 1/1 2/2 3/3 4/4\n";
    char err[200];
    m = ie_mesh_load(TRI, sizeof TRI - 1, NULL, NULL, err, sizeof err);
    b = ie_bvh_new(m);
    d = doc_white(400, 400);
    u = ie_uvmap_new(m, 400, 400);
    CHECK(ie_uvmap_used(u, 101, 200) && !ie_uvmap_used(u, 98, 200));
    const float o2[3] = { 0.0f, 0.5f, 1.0f }, dir2[3] = { 0.001f, 0, -1 };
    CHECK(ie_bvh_ray(b, o2, dir2, 0, 10, &h));
    CHECK(ie_doc_cover_begin(d, &br, "Paint on model"));
    ie_mesh_dab(d, m, b, u, &h, 0.1f, 1.0f, 1.0f);
    ie_doc_stroke_end(d);
    CHECK(rgb_is(layer_px(d, 0, 101, 200), 255, 0, 0, 0) && rgb_is(layer_px(d, 0, 98, 200), 255, 0, 0, 0));
    CHECK(rgb_is(layer_px(d, 0, 94, 200), 255, 255, 255, 0) && rgb_is(layer_px(d, 0, 125, 200), 255, 255, 255, 0));
    ie_uvmap_free(u);
    ie_bvh_free(b);
    ie_mesh_free(m);
    ie_doc_free(d);
}

static void test_height_normals(void) {
    enum { N = 32 };
    uint8_t in[N * N * 4], out[N * N * 4];
    for (int i = 0; i < N * N; i++) {
        memset(in + i * 4, 100, 3);
        in[i * 4 + 3] = 255;
    }
    ie_bake_normal_from_height(in, N, N, 4, false, out);
    CHECK(rgb_is(out, 128, 128, 255, 0));
    for (int i = 0; i < N * N; i++) memset(in + i * 4, (i % N) * 8, 3); /* rises to the right */
    ie_bake_normal_from_height(in, N, N, 8, false, out);
    CHECK(out[(16 * N + 16) * 4] < 110 && abs(out[(16 * N + 16) * 4 + 1] - 128) <= 1);
    for (int i = 0; i < N * N; i++) memset(in + i * 4, (i / N) * 8, 3); /* rises downwards */
    ie_bake_normal_from_height(in, N, N, 8, false, out);
    CHECK(out[(16 * N + 16) * 4 + 1] > 146); /* so it leans up: green */
    ie_bake_normal_from_height(in, N, N, 8, true, out);
    CHECK(out[1] < 128); /* the wrap is a cliff */
}

static void test_bakes(void) {
    ie_mesh *m = ie_mesh_shape(IE_SHAPE_SPHERE), *t = ie_mesh_shape(IE_SHAPE_TORUS);
    ie_bvh *b = ie_bvh_new(m), *tb = ie_bvh_new(t);
    ie_bake_desc q;
    memset(&q, 0, sizeof q);
    q.kind = IE_BAKE_NORMAL;
    q.low = q.high = m;
    q.low_bvh = q.high_bvh = b;
    q.width = 128;
    q.height = 64;
    q.distance = 0.02f;
    q.reach = 1;
    q.samples = 64;
    ie_bake *k = ie_bake_new(&q);
    CHECK(k != NULL);
    ie_bake_rows(k, 32, 64);
    ie_bake_rows(k, 0, 32);
    const uint8_t *p = ie_bake_finish(k);
    int off = 0;
    for (int y = 8; y < 56; y++)
        for (int x = 0; x < 128; x++)
            if (!rgb_is(p + (y * 128 + x) * 4, 128, 128, 255, 3)) off++;
    CHECK(off == 0); /* a model baked onto itself is flat */
    ie_bake_free(k);

    q.kind = IE_BAKE_AO;
    q.high = NULL;
    k = ie_bake_new(&q);
    ie_bake_rows(k, 0, 64);
    p = ie_bake_finish(k);
    CHECK(p[(32 * 128 + 64) * 4] > 245); /* nothing hides a ball */
    ie_bake_free(k);
    /* Some models keep all their coordinates in another repeat of the texture. */
    ie_mesh *far_uv = ie_mesh_shape(IE_SHAPE_SPHERE);
    for (uint32_t i = 0; i < far_uv->vert_count; i++) {
        far_uv->verts[i].uv[0] -= 2;
        far_uv->verts[i].uv[1] += 1;
    }
    q.low = far_uv;
    k = ie_bake_new(&q);
    ie_bake_rows(k, 0, 64);
    p = ie_bake_finish(k);
    CHECK(p[(32 * 128 + 64) * 4] > 245 && p[(32 * 128 + 64) * 4 + 3] == 255 && p[(10 * 128 + 5) * 4 + 3] == 255);
    ie_bake_free(k);
    ie_mesh_free(far_uv);
    q.low = t;
    q.low_bvh = tb;
    k = ie_bake_new(&q);
    ie_bake_rows(k, 0, 64);
    p = ie_bake_finish(k);
    const int inside = p[(1 * 128 + 64) * 4], rim = p[(32 * 128 + 64) * 4];
    CHECK(rim > 245 && inside < 210); /* the hole is darker than the rim */
    ie_bake_free(k);

    q.kind = IE_BAKE_CURVATURE;
    k = ie_bake_new(&q);
    ie_bake_rows(k, 0, 64);
    p = ie_bake_finish(k);
    CHECK(p[(32 * 128 + 64) * 4] > p[(1 * 128 + 64) * 4]);
    ie_bake_free(k);
    q.kind = IE_BAKE_NORMAL;
    CHECK(!ie_bake_new(&q)); /* no detailed model */
    ie_bvh_free(b);
    ie_bvh_free(tb);
    ie_mesh_free(m);
    ie_mesh_free(t);
}

/* The token that starts where `word` first does has this kind and length. */
static bool token_is(const ie_hlsl_style *style, const char *text, const char *word, ie_hlsl_kind kind, size_t len) {
    const size_t at = (size_t)(strstr(text, word) - text);
    size_t pos = 0;
    ie_hlsl_token t;
    while (ie_hlsl_next(style, text, strlen(text), &pos, &t))
        if (t.start == at) return t.kind == kind && t.len == len;
    return false;
}

static void test_hlsl_tokens(void) {
    ie_hlsl_style *st = ie_hlsl_style_new();
    const char *s = "  #define A 1 // why\n"
                    "/* two\nlines */ float4x4 m; if (x) Mine(lerp(0.5.xxx, 1e-3f, .5)); \"a\\\"b\" caf\xc3\xa9";
    CHECK(token_is(st, s, "#define", IE_HLSL_DIRECTIVE, 12));
    CHECK(token_is(st, s, "// why", IE_HLSL_COMMENT, 6));
    CHECK(token_is(st, s, "/* two", IE_HLSL_COMMENT, 15));
    CHECK(token_is(st, s, "float4x4", IE_HLSL_TYPE, 8));
    CHECK(token_is(st, s, "if", IE_HLSL_KEYWORD, 2));
    CHECK(token_is(st, s, "Mine", IE_HLSL_FUNCTION, 4));
    CHECK(token_is(st, s, "lerp", IE_HLSL_BUILTIN, 4));
    CHECK(token_is(st, s, "0.5", IE_HLSL_NUMBER, 3));
    CHECK(token_is(st, s, "1e-3f", IE_HLSL_NUMBER, 5));
    CHECK(token_is(st, s, ".5)", IE_HLSL_NUMBER, 2));
    CHECK(token_is(st, s, "\"a", IE_HLSL_STRING, 6));
    CHECK(token_is(st, s, "caf", IE_HLSL_NAME, 5));
    /* Cut off anywhere, it still comes to an end inside the text. */
    for (size_t n = 0; n <= strlen(s); n++) {
        size_t pos = 0;
        ie_hlsl_token t;
        while (ie_hlsl_next(st, s, n, &pos, &t)) CHECK(t.len && t.start + t.len <= n);
    }
    ie_hlsl_style_free(st);
}

static void test_hlsl_style(void) {
    ie_hlsl_style *st = ie_hlsl_style_new();
    char err[160];
    uint32_t c = 0;
    /* The built-in file is read whole. */
    CHECK(ie_hlsl_style_read(st, ie_hlsl_style_default, strlen(ie_hlsl_style_default), err, sizeof err));
    CHECK(ie_hlsl_style_colour(st, IE_HLSL_COMMENT, &c) && c == 0x7A8E80FFu);
    CHECK(!ie_hlsl_style_colour(st, IE_HLSL_NAME, &c));
    CHECK(token_is(st, "float4x4 x", "float4x4", IE_HLSL_TYPE, 8));
    CHECK(token_is(st, "float5 x", "float5", IE_HLSL_NAME, 6));

    const char *f = "\xef\xbb\xbf; mine\r\n[colors]\r\ncomment=#01020304 ; see-through\r\ntext = #ABCDEF\r\n"
                    "[types]\nMine\twords_2\nreturn\n[plain]\nvoid lerp";
    CHECK(ie_hlsl_style_read(st, f, strlen(f), err, sizeof err) && !err[0]);
    CHECK(ie_hlsl_style_colour(st, IE_HLSL_COMMENT, &c) && c == 0x01020304u);
    CHECK(ie_hlsl_style_colour(st, IE_HLSL_NAME, &c) && c == 0xABCDEFFFu);
    CHECK(token_is(st, "Mine a", "Mine", IE_HLSL_TYPE, 4));
    CHECK(token_is(st, "Surface a", "Surface", IE_HLSL_TYPE, 7)); /* added to, not replaced */
    CHECK(token_is(st, "return a", "return", IE_HLSL_TYPE, 6));   /* moved */
    CHECK(token_is(st, "void a", "void", IE_HLSL_NAME, 4));       /* switched off */
    CHECK(token_is(st, "lerp a", "lerp", IE_HLSL_NAME, 4));

    /* A bad line is named and left out; the others still count. */
    const char *b = "[colours]\ntype = #111111\nnumber = red\nnonsense\nstring = #222222\n";
    CHECK(!ie_hlsl_style_read(st, b, strlen(b), err, sizeof err) && !strncmp(err, "line 3:", 7));
    CHECK(ie_hlsl_style_colour(st, IE_HLSL_STRING, &c) && c == 0x222222FFu);
    CHECK(ie_hlsl_style_colour(st, IE_HLSL_NUMBER, &c) && c == 0xF0AA69FFu);
    CHECK(!ie_hlsl_style_read(st, "[types]\na-b", 11, err, sizeof err));
    CHECK(!ie_hlsl_style_read(st, "[nope]\nx", 8, err, sizeof err) && !strncmp(err, "line 1:", 7));
    CHECK(!ie_hlsl_style_read(st, "word", 4, err, sizeof err));
    CHECK(!ie_hlsl_style_read(st, "a\0b", 3, err, sizeof err) && err[0]);
    ie_hlsl_style_free(st);
}

static void test_hlsl_colours(void) {
    const char *s = "uniform float3 Tint < label = \"Tint\"; type = \"color\"; > = { 1, 0.5, 0 };\n"
                    "uniform float3 Way < label = \"Way\"; > = { 0, 1, 0 };\n"
                    "// float3(1, 1, 1)\n"
                    "a = float3(0.25, /* g */ 0.5f, 2.0) + float4(0, 0, 0, 0.5) + half3(0.6);\n"
                    "b = float3(-1, 0, 0) + float3(x, 0, 0) + float3(1, 2) + float2(1, 1) + float4(1);\n"
                    "c = srgbToLinear(float3(1, 0, 1));";
    ie_hlsl_colour c[8];
    size_t pos = 0;
    int n = 0;
    while (n < 8 && ie_hlsl_next_colour(s, strlen(s), &pos, &c[n])) n++;
    CHECK(n == 5);
    if (n != 5) return;
    CHECK(s[c[0].start] == '{' && c[0].rgba[1] == 0.5f && !c[0].srgb && c[0].setting && !c[1].setting);
    CHECK(c[1].rgba[0] == 0.25f && c[1].rgba[2] == 2.0f && !c[1].has_alpha && c[1].rgba[3] == 1.0f);
    CHECK(c[2].has_alpha && c[2].rgba[3] == 0.5f);
    CHECK(c[3].rgba[0] == 0.6f && c[3].rgba[2] == 0.6f);
    CHECK(c[4].srgb && !strncmp(s + c[4].start, "float3(1, 0, 1)", c[4].len));

    const char *d = "uniform float3 A < type = \"color\"; > = float3(1, 0, 0); float3 b = float3(0, 1, 0);";
    pos = 0;
    CHECK(ie_hlsl_next_colour(d, strlen(d), &pos, &c[0]) && c[0].setting);
    CHECK(ie_hlsl_next_colour(d, strlen(d), &pos, &c[1]) && !c[1].setting);

    CHECK(ie_hlsl_error_line("shader(12): missing ;") == 12);
    CHECK(ie_hlsl_error_line("ERROR: shader:7: 'x' : undeclared identifier") == 7);
    CHECK(ie_hlsl_error_line("The graphics driver refused this shader: no memory") == 0);
}

static void test_shader_text(void) {
    char err[300] = "";
    int line = 0;
    ie_shader *s = ie_shader_parse("// uniform float No = 1;\n"
                                   "uniform float Power < label = \"Rim power\"; min = 0.5; max = 8; > = 3.5f;\n"
                                   "uniform float3 Tint < type = \"color\"; >\n  = { 1, 0.5, 2.5e-1 };\n"
                                   "uniform int Steps = -4; uniform bool On = true;\n"
                                   "uniform float2 Both = 2;\n"
                                   "float4 surface(Surface s) { return Power; }\n",
                                   "BEFORE", "AFTER", err, sizeof err, &line);
    CHECK(s && s->param_count == 5 && s->kind == IE_SHADER_SURFACE && !s->has_vertex);
    if (!s) {
        fprintf(stderr, "%d: %s\n", line, err);
        return;
    }
    CHECK(!strcmp(s->params[0].label, "Rim power") && s->params[0].value[0] == 3.5f && s->params[0].lo == 0.5f &&
          s->params[0].hi == 8);
    CHECK(s->params[1].type == IE_PARAM_COLOUR && s->params[1].value[2] == 0.25f);
    CHECK(s->params[2].value[0] == -4 && s->params[3].value[0] == 1 && s->params[4].value[1] == 2);
    CHECK(strstr(s->code, "BEFORE") == s->code && strstr(s->code, "float Power : packoffset(c0);") &&
          !strstr(s->code, "uniform float Power"));
    /* Lines stay where they were. */
    const char *body = strstr(s->code, "#line 1 \"shader\"\n");
    int lines = 0;
    for (const char *c = body; c && c < strstr(s->code, "float4 surface"); c++) lines += *c == '\n';
    CHECK(lines == 7);
    s->params[0].value[0] = 1.25f;
    s->params[1].value[0] = 0.75f;
    char *t = ie_shader_write_values(s);
    ie_shader *u = ie_shader_parse(
        "uniform float3 Tint < type = \"colour\"; > = 0; uniform float Other = 9; uniform float Power = 0;"
        "float4 surface(Surface s) { return 0; } void vertex(inout float3 p, inout float3 n, inout float2 uv) {}",
        "", "", err, sizeof err, &line);
    CHECK(u && u->has_vertex);
    if (u && t) {
        ie_shader_read_values(u, t, strlen(t));
        CHECK(u->params[0].value[0] == 0.75f && u->params[0].value[1] == 0.5f && u->params[1].value[0] == 9 &&
              u->params[2].value[0] == 1.25f);
        ie_shader_read_values(u, "Tint 1 Power 7 Tint", 19); /* cut short */
        CHECK(u->params[0].value[0] == 0.75f && u->params[2].value[0] == 7);
        ie_shader_copy_values(s, u);
        CHECK(s->params[0].value[0] == 7);
    }
    free(t);
    ie_shader_free(u);
    ie_shader_free(s);
    static const struct {
        const char *text;
        int line;
    } BAD[] = { { "float4 other() {}", 0 },
                { "float4 surface(Surface s) {} float4 image(float2 a, float4 b) {}", 0 },
                { "\nuniform matrix M;", 2 },
                { "\n\nuniform float A = x;", 3 },
                { "uniform float A", 1 },
                { "uniform float3 A = { 1, 2 };", 1 },
                { "uniform float A < min 3; >;", 1 },
                { "uniform float A = 1;\nuniform float A = 1;", 2 },
                { "uniform", 1 },
                { "uniform float A <", 1 },
                { "/* open", 0 },
                { "", 0 } };
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++) {
        err[0] = 0;
        CHECK(!ie_shader_parse(BAD[i].text, "", "", err, sizeof err, &line) && err[0]);
        if (line != BAD[i].line) {
            fprintf(stderr, "case %d: line %d, %s\n", (int)i, line, err);
            CHECK(false);
        }
    }
}

static void add_solid(ie_doc *d, const char *name, int r, int g, int b) {
    static uint8_t px[64 * 32 * 4];
    for (int i = 0; i < 64 * 32; i++) {
        px[i * 4] = (uint8_t)r;
        px[i * 4 + 1] = (uint8_t)g;
        px[i * 4 + 2] = (uint8_t)b;
        px[i * 4 + 3] = 255;
    }
    CHECK(ie_doc_add_image_layer(d, name, 0, 0, 64, 32, px));
}

static void test_export(void) {
    ie_doc *d = doc_white(64, 32);
    ie_export_file f[IE_CH_COUNT];
    uint8_t px[64 * 32 * 4];
    CHECK(ie_export_list(d, IE_EXPORT_UNITY, f, IE_CH_COUNT) == 1 && !strcmp(f[0].suffix, "_BaseMap") && f[0].colour);
    add_solid(d, "[normal] N", 140, 200, 230);
    add_solid(d, "[roughness] R", 50, 50, 50);
    add_solid(d, "[metallic] M", 90, 90, 90);
    CHECK(ie_export_list(d, IE_EXPORT_GODOT, f, IE_CH_COUNT) == 3);
    CHECK(ie_export_pixels(d, IE_EXPORT_GODOT, "_orm", px) && px[0] == 255 && px[1] == 50 && px[2] == 90 &&
          px[3] == 255);
    CHECK(ie_export_pixels(d, IE_EXPORT_GODOT, "_normal", px) && px[0] == 140 && px[1] == 200 && px[2] == 230);
    CHECK(ie_export_pixels(d, IE_EXPORT_UNREAL, "_Normal", px) && px[0] == 140 && px[1] == 56 && px[2] == 230);
    CHECK(ie_export_pixels(d, IE_EXPORT_UNITY, "_MetallicSmoothness", px) && px[0] == 90 && px[2] == 90 &&
          px[3] == 205);
    CHECK(!ie_export_pixels(d, IE_EXPORT_UNITY, "_orm", px));

    ie_buf b;
    memset(&b, 0, sizeof b);
    CHECK(ie_write_ktx2(px, 64, 32, false, false, &b));
    const size_t levels = b.data[40], top = b.data[80] | (size_t)b.data[81] << 8;
    CHECK(levels == 7 && b.data[20] == 64 && b.data[24] == 32 && top + 64 * 32 * 4 == b.len &&
          !memcmp(b.data + top, px, sizeof px));
    const size_t last = 80 + 6 * 24, at = b.data[last] | (size_t)b.data[last + 1] << 8;
    CHECK(b.data[last + 8] == 4 && at % 4 == 0 && b.data[at] == 90 && b.data[at + 3] == 205);
    const char *dir = getenv("IE_TEST_OUT");
    if (dir) {
        char path[400];
        snprintf(path, sizeof path, "%s/test.ktx2", dir);
        FILE *o = fopen(path, "wb");
        if (o) {
            fwrite(b.data, 1, b.len, o);
            fclose(o);
        }
    }
    ie_buf_free(&b);
    ie_doc_free(d);
}

/* Channels together with groups, masks, adjustments, selections and resizing. */
static void test_channel_tree(void) {
    ie_doc *d = doc_white(300, 200);
    uint8_t p[4], *px = (uint8_t *)malloc(300 * 200 * 4);
    CHECK(px != NULL);
    if (!px) return;
    add_solid(d, "Wear", 100, 100, 100);
    CHECK(ie_doc_group_layer(d, 1, "[roughness] Metal parts"));
    CHECK(ie_doc_layer_channel(d, 1) == IE_CH_ROUGHNESS && ie_doc_layer_channel(d, 2) == IE_CH_ROUGHNESS &&
          ie_doc_layer_channel(d, 0) == IE_CH_COLOUR);
    CHECK(ie_doc_pick(d, 10, 10, p) && rgb_is(p, 255, 255, 255, 0));
    ie_doc_set_view_channel(d, IE_CH_ROUGHNESS);
    CHECK(ie_doc_pick(d, 10, 10, p) && rgb_is(p, 100, 100, 100, 0));
    CHECK(ie_material_has_channel(d, IE_CH_ROUGHNESS) && ie_material_flatten(d, IE_CH_ROUGHNESS, px) &&
          rgb_is(px, 100, 100, 100, 0));
    /* A tag of its own takes a layer out of the group's channel, in one undo step. */
    ie_layer_props q = *ie_doc_layer(d, 1);
    snprintf(q.name, sizeof q.name, "[colour] Wear");
    CHECK(ie_doc_set_props(d, 1, &q, NULL) && ie_doc_layer_channel(d, 1) == IE_CH_COLOUR);
    CHECK(ie_doc_pick(d, 10, 10, p) && p[3] == 0 && !ie_material_has_channel(d, IE_CH_ROUGHNESS));
    CHECK(!ie_doc_merge_group(d, 2)); /* would lose a channel */
    CHECK(ie_doc_undo(d) && ie_doc_pick(d, 10, 10, p) && rgb_is(p, 100, 100, 100, 0));
    /* Inverting numbers is exact: no colour curve gets in the way. */
    ie_doc_set_active(d, 1);
    const ie_adjust inv = ie_adjust_default(IE_ADJUST_INVERT);
    CHECK(ie_doc_add_adjustment(d, "Invert", &inv) && ie_doc_layer_channel(d, 2) == IE_CH_ROUGHNESS);
    CHECK(ie_doc_pick(d, 10, 10, p) && rgb_is(p, 155, 155, 155, 1));
    CHECK(ie_material_flatten(d, IE_CH_COLOUR, px) && rgb_is(px, 255, 255, 255, 0));
    /* A stroke on a model stays inside the selection. */
    ie_doc_set_active(d, 1);
    CHECK(ie_doc_select_rect(d, 0, 0, 50, 200, IE_SEL_REPLACE));
    ie_brush b = hard(10, 0, 0, 0);
    uint16_t full[100];
    for (int i = 0; i < 100; i++) full[i] = 65535;
    CHECK(ie_doc_cover_begin(d, &b, "Paint on model"));
    ie_doc_cover_span(d, 0, 20, 100, full);
    ie_doc_stroke_end(d);
    CHECK(rgb_is(layer_px(d, 1, 49, 20), 0, 0, 0, 0) && rgb_is(layer_px(d, 1, 50, 20), 100, 100, 100, 0));
    CHECK(ie_doc_select_none(d));
    /* On a mask: only the mask, and never the layers that are painted along. */
    CHECK(ie_doc_add_mask(d, 1, IE_MASK_SHOW_ALL) && ie_doc_target(d) == IE_TARGET_MASK);
    const ie_stroke_target also = { 0, { 1, 2, 3 } };
    ie_doc_stroke_also(d, &also, 1);
    CHECK(ie_doc_cover_begin(d, &b, "Paint on model"));
    ie_doc_cover_span(d, 0, 30, 100, full);
    ie_doc_stroke_end(d);
    CHECK(rgb_is(layer_px(d, 0, 10, 30), 255, 255, 255, 0) && rgb_is(layer_px(d, 1, 10, 30), 100, 100, 100, 0));
    CHECK(ie_material_flatten(d, IE_CH_ROUGHNESS, px));
    CHECK(rgb_is(px + 30 * 300 * 4 + 40, 127, 127, 127, 1)); /* the default, inverted */
    /* A hidden group takes its channel along. */
    q = *ie_doc_layer(d, 3);
    q.visible = false;
    CHECK(ie_doc_set_props(d, 3, &q, NULL) && !ie_material_has_channel(d, IE_CH_ROUGHNESS));
    CHECK(ie_doc_undo(d));
    /* Flattening keeps one layer for each channel. */
    CHECK(ie_doc_flatten_layers(d) && ie_doc_layer_count(d) == 2);
    CHECK(ie_doc_layer_channel(d, 0) == IE_CH_COLOUR && ie_doc_layer_channel(d, 1) == IE_CH_ROUGHNESS &&
          ie_doc_active(d) == 1);
    CHECK(rgb_is(layer_px(d, 1, 10, 5), 155, 155, 155, 1) && rgb_is(layer_px(d, 0, 10, 5), 255, 255, 255, 0));
    CHECK(ie_doc_undo(d) && ie_doc_layer_count(d) == 4);
    /* Textures made for the old size do not touch a resized document. */
    ie_material *m = ie_material_new(d, 4096);
    CHECK(m && !ie_material_update(m, d, 100));
    CHECK(ie_doc_scale_image(d, 700, 500, IE_FILTER_SMOOTH) && !ie_material_update(m, d, 100) &&
          ie_material_width(m) == 300);
    ie_material_free(m);
    /* Infinite canvases refuse what needs a texture. */
    ie_doc *e = ie_doc_to_infinite(d);
    CHECK(e && !ie_doc_cover_begin(e, &b, "Paint on model") && !ie_doc_in_stroke(e));
    ie_doc_free(e);
    ie_doc_free(d);
    free(px);
}

/* Example materials: complete, seamless, and with nothing to undo. */
static void test_examples(void) {
    CHECK(ie_example_count() == 42 && !ie_example_at(-1) && !ie_example_at(ie_example_count()) && !ie_example_new(-1));
    for (int i = 0; i < ie_example_count(); i++) {
        const ie_example *e = ie_example_at(i);
        ie_doc *d = ie_example_new(i);
        CHECK(d != NULL);
        if (!d) continue;
        const int w = ie_doc_width(d), h = ie_doc_height(d);
        CHECK(w == e->width && h == e->height && (ie_doc_mode(d) == IE_CANVAS_WRAP) == !e->group);
        CHECK(!ie_doc_can_undo(d) && !ie_doc_modified(d) && ie_doc_layer_channel(d, ie_doc_active(d)) == e->show);
        if (e->group) { /* an example shader: a black layer and nothing else */
            CHECK(ie_material_has_channel(d, IE_CH_COLOUR) && !ie_material_has_channel(d, IE_CH_NORMAL));
            ie_doc_free(d);
            continue;
        }
        CHECK(ie_material_has_channel(d, IE_CH_COLOUR) && ie_material_has_channel(d, IE_CH_NORMAL) &&
              ie_material_has_channel(d, IE_CH_HEIGHT));
        uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
        CHECK(px && ie_material_flatten(d, IE_CH_NORMAL, px));
        /* Normals are unit vectors that point out, lean both ways alike and differ from place to place. */
        double sum[2] = { 0, 0 };
        int wrong = 0, lean = 0;
        for (int k = 0; px && k < w * h; k++) {
            const double x = px[k * 4] - 128.0, y = px[k * 4 + 1] - 128.0, z = px[k * 4 + 2] - 128.0;
            if (fabs(sqrt(x * x + y * y + z * z) - 127.0) > 2.0 || z <= 0) wrong++;
            if (fabs(x) + fabs(y) > 12) lean++;
            sum[0] += x;
            sum[1] += y;
        }
        CHECK(wrong == 0 && lean > w * h / 50 && fabs(sum[0]) < w * h && fabs(sum[1]) < w * h);
        /* No seam: the step across the edges is like the steps inside. */
        for (int c = 0; px && c < 2; c++) {
            CHECK(ie_material_flatten(d, c ? IE_CH_HEIGHT : IE_CH_COLOUR, px));
            double edge[2] = { 0, 0 }, in[2] = { 0, 0 };
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const int here = px[(y * w + x) * 4], right = px[(y * w + (x + 1) % w) * 4],
                              down = px[((y + 1) % h * w + x) * 4];
                    *(x == w - 1 ? &edge[0] : &in[0]) += abs(here - right) / (double)(x == w - 1 ? h : h * (w - 1));
                    *(y == h - 1 ? &edge[1] : &in[1]) += abs(here - down) / (double)(y == h - 1 ? w : w * (h - 1));
                }
            if (edge[0] > in[0] * 4 + 3 || edge[1] > in[1] * 4 + 3)
                fprintf(stderr, "seam in %s: %g %g, inside %g %g\n", e->name, edge[0], edge[1], in[0], in[1]);
            CHECK(edge[0] <= in[0] * 4 + 3 && edge[1] <= in[1] * 4 + 3);
        }
        free(px);
        ie_doc_free(d);
    }
}

static void test_upscale(void) {
    ie_doc *d = ie_example_new(0);
    CHECK(d);
    if (!d) return;
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    CHECK(ie_doc_load_attachment(d, "shader", "float4 x;", 9));
    uint8_t *small = (uint8_t *)malloc((size_t)w * h * 4), *colour = (uint8_t *)malloc((size_t)w * h * 16);
    CHECK(ie_material_channel_rgba(d, IE_CH_COLOUR, small));
    for (size_t i = 0; i < (size_t)w * h * 4; i++) {
        uint8_t *p = colour + i * 4;
        p[0] = 200, p[1] = 100, p[2] = 50, p[3] = 255;
    }
    const uint8_t *made[IE_CH_COUNT] = { colour };
    ie_doc *big = ie_material_upscaled(d, 2, made);
    CHECK(big);
    if (big) {
        CHECK(ie_doc_width(big) == w * 2 && ie_doc_height(big) == h * 2);
        CHECK(!ie_doc_can_undo(big));
        CHECK(ie_doc_mode(big) == ie_doc_mode(d));
        CHECK(ie_doc_attachment_count(big) == ie_doc_attachment_count(d));
        int channels = 0;
        uint8_t *a = (uint8_t *)malloc((size_t)w * h * 4), *b = (uint8_t *)malloc((size_t)w * h * 16);
        for (int c = 0; c < IE_CH_COUNT; c++) {
            const ie_channel ch = (ie_channel)c;
            CHECK(ie_material_has_channel(big, ch) == ie_material_has_channel(d, ch));
            if (!ie_material_has_channel(d, ch)) continue;
            channels++;
            CHECK(ie_material_flatten(d, ch, a) && ie_material_flatten(big, ch, b));
            if (ch == IE_CH_COLOUR) {
                CHECK(rgb_is(b, 200, 100, 50, 0));
                continue;
            }
            /* The same picture, on average, and it still repeats. */
            double was = 0, is = 0, inside = 0, seam = 0;
            const int W = w * 2, H = h * 2;
            for (size_t i = 0; i < (size_t)w * h; i++) was += a[i * 4];
            for (size_t i = 0; i < (size_t)W * H; i++) is += b[i * 4];
            CHECK(fabs(was / (w * h) - is / (W * H)) < 2);
            for (int y = 0; y < H; y++) {
                seam += abs(b[((size_t)y * W) * 4] - b[((size_t)y * W + W - 1) * 4]);
                for (int x = 1; x < W; x++) inside += abs(b[((size_t)y * W + x) * 4] - b[((size_t)y * W + x - 1) * 4]);
            }
            CHECK(seam / H < inside / H / (W - 1) * 3 + 2);
            if (ch == IE_CH_NORMAL)
                for (size_t i = 0; i < (size_t)W * H; i += 97) {
                    double len = 0;
                    for (int k = 0; k < 3; k++) {
                        const double v = b[i * 4 + k] / 127.5 - 1;
                        len += v * v;
                    }
                    CHECK(fabs(sqrt(len) - 1) < 0.02);
                }
        }
        CHECK(ie_doc_layer_count(big) == channels);
        free(a);
        free(b);
    }
    ie_doc_free(big);
    /* A model's normals are made length one again. */
    if (ie_material_has_channel(d, IE_CH_NORMAL)) {
        const uint8_t *flat[IE_CH_COUNT] = { NULL };
        flat[IE_CH_NORMAL] = colour; /* (200, 100, 50) is no unit vector */
        big = ie_material_upscaled(d, 2, flat);
        uint8_t *b = (uint8_t *)malloc((size_t)w * h * 16);
        CHECK(big && ie_material_flatten(big, IE_CH_NORMAL, b));
        double len = 0;
        for (int k = 0; k < 3; k++) len += (b[k] / 127.5 - 1) * (b[k] / 127.5 - 1);
        CHECK(fabs(sqrt(len) - 1) < 0.02);
        free(b);
        ie_doc_free(big);
    }
    /* 16 bits stay 16 bits. */
    CHECK(ie_doc_set_format(d, IE_FMT_RGBA16));
    const uint8_t *none[IE_CH_COUNT] = { NULL };
    big = ie_material_upscaled(d, 3, none);
    CHECK(big && ie_doc_format(big) == IE_FMT_RGBA16 && ie_doc_width(big) == w * 3);
    ie_doc_free(big);
    CHECK(!ie_material_upscaled(d, 100, none));
    free(small);
    free(colour);
    ie_doc_free(d);
}

int main(void) {
    test_examples();
    test_export();
    test_channel_tree();
    test_hlsl_tokens();
    test_hlsl_style();
    test_hlsl_colours();
    test_shader_text();
    test_upscale();
    test_channel_names();
    test_channel_view();
    test_material();
    test_multi_stroke();
    test_attachments();
    test_models();
    test_rays();
    test_mesh_paint();
    test_height_normals();
    test_bakes();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
