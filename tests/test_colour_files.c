/* SPDX-License-Identifier: MIT */
/* What depth and colour profile come to in files: every format, both ways. With
 * a folder as its argument it leaves the files there, to look at elsewhere. */
#include "ie/ie_canvas.h"
#include "ie/ie_colour.h"
#include "ie/ie_composite.h"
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

enum { W = 270, H = 40, N = W * H };
static const ie_format FMT[3] = { IE_FMT_RGBA8, IE_FMT_RGBA16, IE_FMT_RGBA32F };
static const char *g_dir;

static ie_buf encode(ie_doc *d, ie_file_kind kind, bool *complete) {
    ie_buf b;
    char err[200] = "";
    memset(&b, 0, sizeof b);
    CHECK(ie_io_encode(d, kind, &b, complete, err, sizeof err));
    if (err[0]) fprintf(stderr, "  %s\n", err);
    return b;
}
static ie_doc *decode(const ie_buf *b, bool *simplified) {
    char err[200] = "";
    ie_doc *d = ie_io_decode(b->data, b->len, "Picture", simplified, err, sizeof err);
    CHECK(d);
    if (!d) fprintf(stderr, "  %s\n", err);
    return d;
}
static void keep(const ie_buf *b, const char *name, const char *ext) {
    char path[600];
    if (!g_dir) return;
    snprintf(path, sizeof path, "%s/%s.%s", g_dir, name, ext);
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(b->data, 1, b->len, f) == b->len);
    if (f) fclose(f);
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

/* A ramp of each colour, brighter than white and see-through where asked. */
static ie_doc *picture(ie_format fmt, const ie_profile *p, bool bright, bool holes) {
    float *f = malloc(N * 16);
    uint8_t *px = malloc(N * 16);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float *q = f + (y * W + x) * 4;
            const float v = (float)x / (W - 1);
            for (int c = 0; c < 3; c++) q[c] = y / 10 == 3 || y / 10 == c ? v : 0.25f;
            if (bright && x > W / 2) q[0] *= 3;
            q[3] = holes && x < 100 ? (float)(x / 10) / 10 : 1;
            if (q[3] <= 0) q[0] = q[1] = q[2] = 0;
        }
    ie_rgba_convert(fmt, px, IE_FMT_RGBA32F, f, N);
    ie_doc *d = ie_doc_new(W, H);
    ie_layer_props l;
    memset(&l, 0, sizeof l);
    snprintf(l.name, sizeof l.name, "Picture");
    l.opacity = 1;
    l.visible = true;
    CHECK(d && ie_doc_load_format(d, fmt) && ie_doc_load_profile(d, p) &&
          ie_doc_load_entry_px(d, IE_LAYER_RASTER, 0, &l, 0, 0, W, H, fmt, px));
    ie_doc_mark_saved(d);
    free(f);
    free(px);
    return d;
}

static float *flat(ie_doc *d) {
    float *f = calloc(N, 16);
    CHECK(ie_doc_width(d) == W && ie_doc_height(d) == H && ie_doc_flatten_px(d, IE_FMT_RGBA32F, f));
    return f;
}
/* How far floats are from what a Radiance file holds: light, on eight bits for
 * the brightest colour of each pixel. */
static float apart_in_light(ie_doc *a, ie_doc *b) {
    float *p = flat(a), *q = flat(b), worst = 0;
    for (int i = 0; i < N; i++) {
        float most = 1e-6f;
        for (int k = 0; k < 2; k++)
            for (int c = 0; c < 3; c++) {
                float *v = (k ? q : p) + i * 4 + c;
                *v = fmaxf(ie_srgb_to_linear(*v), 0);
                most = fmaxf(most, *v);
            }
        for (int c = 0; c < 3; c++) worst = fmaxf(worst, fabsf(p[i * 4 + c] - q[i * 4 + c]) / most);
    }
    free(p);
    free(q);
    return worst;
}
/* Largest difference, with colours weighted by their alpha, and relative to
 * the value beyond white. `plain` is for a second document that has only 0..1. */
static float apart(ie_doc *a, ie_doc *b, bool plain) {
    float *p = flat(a), *q = flat(b), worst = 0;
    for (int i = 0; i < N; i++) {
        worst = fmaxf(worst, fabsf(p[i * 4 + 3] - q[i * 4 + 3]));
        for (int c = 0; c < 3; c++) {
            const float u = (plain ? fminf(fmaxf(p[i * 4 + c], 0), 1) : p[i * 4 + c]) * p[i * 4 + 3],
                        v = q[i * 4 + c] * q[i * 4 + 3];
            worst = fmaxf(worst, fabsf(u - v) / fmaxf(1, fabsf(u)));
        }
    }
    free(p);
    free(q);
    return worst;
}

typedef struct format {
    ie_file_kind kind;
    const char *ext;
    int depth; /* place in FMT of the most it holds */
    bool profile, alpha;
    float off; /* what its packing costs */
} format;
static const format FORMATS[] = {
    { IE_FILE_ORA, "ora", 2, true, true, 0 },   { IE_FILE_PSD, "psd", 2, true, true, 0 },
    { IE_FILE_TIFF, "tif", 2, true, true, 0 },  { IE_FILE_PNG, "png", 1, true, true, 0 },
    { IE_FILE_WEBP, "webp", 0, true, true, 0 }, { IE_FILE_JPEG, "jpg", 0, true, false, 0.12f },
    { IE_FILE_EXR, "exr", 2, false, true, 0 },  { IE_FILE_HDR, "hdr", 2, false, false, 0.009f },
    { IE_FILE_BMP, "bmp", 0, false, false, 0 },
};

static void test_every(int depth, const ie_profile *p, const char *name) {
    for (size_t i = 0; i < sizeof FORMATS / sizeof *FORMATS; i++) {
        const format *f = &FORMATS[i];
        const bool light = f->kind == IE_FILE_EXR || f->kind == IE_FILE_HDR;
        ie_doc *d = picture(FMT[depth], p, depth == 2 && f->depth == 2, f->alpha);
        bool complete = false, simplified = true;
        ie_buf b = encode(d, f->kind, &complete);
        ie_doc *t = decode(&b, &simplified);
        if (t) {
            const int want = light ? 2 : depth < f->depth ? depth : f->depth;
            CHECK(ie_doc_format(t) == FMT[want]);
            CHECK(ie_profile_same(ie_doc_profile(t), f->profile ? p : NULL));
            CHECK(!simplified);
            /* Light keeps colours that sRGB has no numbers for. */
            if (light && p) CHECK(ie_doc_set_format(d, IE_FMT_RGBA32F));
            if (!f->profile && p)
                CHECK(!complete && ie_doc_convert_profile(d, NULL, IE_INTENT_RELATIVE, false));
            else if (f->kind != IE_FILE_JPEG && f->kind != IE_FILE_HDR)
                CHECK(complete == (depth <= f->depth));
            /* 32 bits go through light and back; 8 and 16 stay as they are. */
            float room = f->off + (depth == 2 || light || (p && !f->profile) ? 0.0002f : 0.00001f);
            if (f->depth < depth || (p && !f->profile && depth == 0)) room += f->depth == 1 ? 0.0001f : 0.016f;
            const float off = f->kind == IE_FILE_HDR ? apart_in_light(d, t) : apart(d, t, f->depth < 2);
            CHECK(off <= room);
            if (off > room) fprintf(stderr, "  %s, depth %d, %s: %f\n", f->ext, depth, name, (double)off);
        }
        ie_doc_free(t);
        char file[80];
        snprintf(file, sizeof file, "%s-%d", name, 8 << depth);
        keep(&b, file, f->ext);
        if (depth == 2 || p) damage(&b);
        ie_buf_free(&b);
        ie_doc_free(d);
    }
}

/* Layers that show through each other look the same again. */
static void test_layers(ie_format fmt, const ie_profile *p, bool srgb_blending) {
    static const ie_file_kind KIND[2] = { IE_FILE_ORA, IE_FILE_PSD };
    static const uint8_t INK[4] = { 220, 40, 10, 255 };
    for (int i = 0; i < 2; i++) {
        ie_doc *d = picture(fmt, p, fmt == IE_FMT_RGBA32F, true);
        ie_doc_set_srgb_blending(d, srgb_blending);
        CHECK(ie_doc_add_layer(d, "Top") && ie_doc_fill(d, 5, 5, INK, 255));
        ie_layer_props l = *ie_doc_layer(d, 1);
        l.opacity = 0.5f;
        CHECK(ie_doc_set_props(d, 1, &l, "Opacity"));
        bool complete = false, simplified = true;
        ie_buf b = encode(d, KIND[i], &complete);
        ie_doc *t = decode(&b, &simplified);
        CHECK(t && complete && !simplified && ie_doc_layer_count(t) == 2 && ie_doc_format(t) == fmt &&
              ie_profile_same(ie_doc_profile(t), p) && ie_doc_srgb_blending(t) == srgb_blending);
        const float off = t ? apart(d, t, false) : 1, room = fmt == IE_FMT_RGBA8 ? 0.007f : 0.003f;
        CHECK(off < room); /* a PSD file has 256 steps of opacity */
        if (off >= room) fprintf(stderr, "  kind %d: %f\n", (int)KIND[i], (double)off);
        ie_doc_free(t);
        char name[80];
        snprintf(name, sizeof name, "layers-%d%s%s", 2 * (int)ie_format_bpp(fmt), p ? "-p3" : "",
                 srgb_blending ? "" : "-linear");
        keep(&b, name, i ? "psd" : "ora");
        ie_buf_free(&b);
        ie_doc_free(d);
    }
}

static void test_infinite(ie_format fmt, const ie_profile *p) {
    ie_doc *d = picture(fmt, p, true, true), *s = ie_doc_to_infinite(d);
    bool complete = false, simplified = true;
    CHECK(s && ie_doc_format(s) == fmt && ie_profile_same(ie_doc_profile(s), p));
    ie_buf b = encode(s, IE_FILE_IEM, &complete);
    CHECK(b.len > 8 && b.data[8] == (fmt == IE_FMT_RGBA32F || p ? 4 : 3));
    ie_doc *t = decode(&b, &simplified);
    CHECK(t && complete && !simplified && ie_doc_format(t) == fmt && ie_profile_same(ie_doc_profile(t), p));
    int x, y, w, h, r[4];
    ie_doc_hold(s, ie_doc_view(s)->node);
    void *a = ie_doc_copy_selected_px(s, false, fmt, &x, &y, &w, &h);
    if (t) ie_doc_hold(t, ie_doc_view(t)->node);
    void *c = t ? ie_doc_copy_selected_px(t, false, fmt, &r[0], &r[1], &r[2], &r[3]) : NULL;
    CHECK(a && c && w == r[2] && h == r[3] && !memcmp(a, c, (size_t)w * (size_t)h * ie_format_bpp(fmt)));
    free(a);
    free(c);
    damage(&b);
    ie_buf_free(&b);
    ie_doc_free(t);
    ie_doc_free(s);
    ie_doc_free(d);
}

/* An image that is added to a document looks the same there. */
static void test_place(const ie_profile *p3) {
    for (int way = 0; way < 2; way++) {
        ie_doc *from = picture(IE_FMT_RGBA16, way ? p3 : NULL, false, true),
               *to = picture(IE_FMT_RGBA16, way ? NULL : p3, false, true);
        ie_buf b = encode(from, IE_FILE_PNG, NULL);
        CHECK(ie_io_import_layer(to, b.data, b.len, "New", NULL, 0) && ie_doc_delete_layer(to, 0) &&
              ie_doc_convert_profile(from, ie_doc_profile(to), IE_INTENT_RELATIVE, true));
        CHECK(apart(from, to, false) < 0.0005f);
        ie_buf_free(&b);
        ie_doc_free(from);
        ie_doc_free(to);
    }
}

/* Files for print come back close to the look on that paper. */
static void test_print(const ie_profile *p3) {
    static const struct {
        ie_profile_id id;
        const char *name;
        int off;
    } TO[] = { { IE_PROFILE_CMYK_EUROPE, "cmyk-europe", 4 },
               { IE_PROFILE_CMYK_US, "cmyk-us", 4 },
               { IE_PROFILE_LAB_D50, "lab", 2 },
               { IE_PROFILE_ADOBE_RGB, "adobe", 2 } };
    for (int depth = 0; depth < 3; depth++)
        for (size_t i = 0; i < sizeof TO / sizeof *TO; i++) {
            ie_doc *d = picture(FMT[depth], p3, false, false);
            ie_profile *to = ie_profile_builtin(TO[i].id);
            ie_buf b;
            char err[200] = "";
            memset(&b, 0, sizeof b);
            CHECK(ie_io_encode_print(d, to, IE_INTENT_RELATIVE, true, &b, err, sizeof err));
            ie_doc *t = decode(&b, NULL);
            CHECK(t && ie_doc_format(t) == FMT[depth ? 1 : 0]);
            /* The same through the converters. */
            uint8_t *px = malloc(N * 8), *back = malloc(N * 8), *got = malloc(N * 4);
            const ie_format fmt = depth ? IE_FMT_RGBA16 : IE_FMT_RGBA8;
            ie_convert *there = ie_convert_new(p3, fmt, to, fmt, IE_INTENT_RELATIVE, true),
                       *home = ie_convert_new(to, fmt, NULL, fmt, IE_INTENT_RELATIVE, true);
            CHECK(there && home && ie_doc_flatten_px(d, fmt, px) && t && ie_doc_flatten(t, got));
            int worst = 0;
            if (there && home && t) {
                ie_convert_row(there, back, px, N);
                ie_convert_row(home, px, back, N);
                if (depth) ie_rgba_convert(IE_FMT_RGBA8, px, fmt, memcpy(back, px, N * 8), N);
                for (int k = 0; k < N * 4; k++)
                    if (k % 4 != 3 && abs(px[k] - got[k]) > worst) worst = abs(px[k] - got[k]);
            }
            CHECK(worst <= TO[i].off);
            if (worst > TO[i].off) fprintf(stderr, "  %s, depth %d: %d\n", TO[i].name, depth, worst);
            ie_convert_free(there);
            ie_convert_free(home);
            free(px);
            free(back);
            free(got);
            char name[80];
            snprintf(name, sizeof name, "%s-%d", TO[i].name, depth ? 16 : 8);
            keep(&b, name, "tif");
            if (depth == 1 && i % 2 == 0) damage(&b); /* each opening makes a large table */
            ie_buf_free(&b);
            ie_profile_unref(to);
            ie_doc_free(t);
            ie_doc_free(d);
        }
}

int main(int argc, char **argv) {
    if (argc > 1) g_dir = argv[1];
    ie_profile *p3 = ie_profile_builtin(IE_PROFILE_DISPLAY_P3);
    for (int depth = 0; depth < 3; depth++) {
        test_every(depth, NULL, "srgb");
        test_every(depth, p3, "p3");
        test_layers(FMT[depth], depth == 1 ? NULL : p3, depth != 2);
        test_layers(FMT[depth], depth == 1 ? p3 : NULL, depth == 2);
        if (depth) test_infinite(FMT[depth], NULL);
        test_infinite(FMT[depth], p3);
    }
    test_place(p3);
    test_print(p3);
    ie_profile_unref(p3);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
