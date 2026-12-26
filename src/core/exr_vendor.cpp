// SPDX-License-Identifier: MIT
// TinyEXR, compiled in one place, behind two plain functions. See hdr.c.
#include "exr_vendor.h"

#define TINYEXR_IMPLEMENTATION
#define TINYEXR_USE_MINIZ    0
#define TINYEXR_USE_STB_ZLIB 1
#define TINYEXR_USE_OPENMP   0
#include "tinyexr/tinyexr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(char *err, size_t len, const char *why) {
    if (err && len) snprintf(err, len, "%s", why);
    return 0;
}

// The last part of a channel's name: "R" of "Main.R".
static const char *short_name(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot ? dot + 1 : name;
}

typedef struct picked {
    int c[4]; // R G B A, or -1
    bool grey;
    int layers; // that were not used
} picked;

// The plain R, G, B and A, or else those of the first layer that has them.
static bool pick(const EXRHeader *h, picked *p) {
    char layer[256] = "";
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 4; i++) p->c[i] = -1;
        p->grey = false;
        for (int i = 0; i < h->num_channels; i++) {
            const char *name = h->channels[i].name, *s = short_name(name);
            const size_t n = (size_t)(s - name);
            if (pass == 1 && !layer[0] && n && (!strcmp(s, "R") || !strcmp(s, "Y"))) {
                memcpy(layer, name, n);
                layer[n] = 0;
                i = -1; // again from the start, for this layer
                continue;
            }
            if (pass == 0 ? n != 0 : !layer[0] || n != strlen(layer) || strncmp(name, layer, n)) continue;
            static const char *const NAME[4] = { "R", "G", "B", "A" };
            for (int k = 0; k < 4; k++)
                if (!strcmp(s, NAME[k])) p->c[k] = i;
            if (!strcmp(s, "Y") && p->c[0] < 0) {
                p->c[0] = i;
                p->grey = true;
            }
        }
        if (p->c[0] >= 0 && (p->grey || (p->c[1] >= 0 && p->c[2] >= 0))) break;
        p->c[0] = -1;
    }
    if (p->c[0] < 0) return false;
    p->layers = 0;
    for (int i = 0; i < h->num_channels; i++)
        if (i != p->c[0] && i != p->c[1] && i != p->c[2] && i != p->c[3]) p->layers++;
    return true;
}

static void put(exr_picture *o, const picked *p, unsigned char *const *images, int w, int x0, int y0, int nw, int nh) {
    for (int k = 0; k < 4; k++) {
        const int from = p->grey && k < 3 ? p->c[0] : p->c[k];
        if (from < 0) continue;
        const float *s = (const float *)(const void *)images[from];
        for (int y = 0; y < nh; y++) {
            const long long Y = (long long)y0 + y;
            if (Y < 0 || Y >= o->h) continue;
            for (int x = 0; x < nw; x++) {
                const long long X = (long long)x0 + x;
                if (X < 0 || X >= o->w) continue;
                o->px[((size_t)Y * (size_t)o->w + (size_t)X) * 4 + (size_t)k] = s[(size_t)y * (size_t)w + (size_t)x];
            }
        }
    }
}

static int load(const unsigned char *data, size_t len, int max_side, size_t max_pixels, exr_picture *o, char *err,
                size_t errlen) {
    EXRVersion v;
    EXRHeader h;
    EXRImage im;
    const char *why = NULL;
    if (ParseEXRVersionFromMemory(&v, data, len) != TINYEXR_SUCCESS)
        return fail(err, errlen, "The EXR file is damaged.");
    if (v.multipart) return fail(err, errlen, "EXR files with several parts are not supported.");
    if (v.non_image) return fail(err, errlen, "Deep EXR files are not supported.");
    InitEXRHeader(&h);
    InitEXRImage(&im);
    int r = ParseEXRHeaderFromMemory(&h, &v, data, len, &why);
    picked p;
    bool ok = r == TINYEXR_SUCCESS;
    const char *say = "The EXR file is damaged.";
    const long long w = (long long)h.data_window.max_x - h.data_window.min_x + 1,
                    ht = (long long)h.data_window.max_y - h.data_window.min_y + 1;
    long long W = (long long)h.display_window.max_x - h.display_window.min_x + 1,
              H = (long long)h.display_window.max_y - h.display_window.min_y + 1;
    if (ok && (w < 1 || ht < 1 || w > max_side || ht > max_side || (size_t)(w * ht) > max_pixels)) {
        ok = false;
        say = "The image is too large.";
    }
    /* The picture is the display window; what a sensible one leaves out is cut off. */
    const bool shown = W >= 1 && H >= 1 && W <= max_side && H <= max_side && (size_t)(W * H) <= max_pixels;
    if (!shown) {
        W = w;
        H = ht;
    }
    if (ok && !pick(&h, &p)) {
        ok = false;
        say = "The EXR file has no colour channels that the editor knows.";
    }
    for (int i = 0; ok && i < h.num_channels; i++) {
        h.requested_pixel_types[i] = TINYEXR_PIXELTYPE_FLOAT;
        if (h.pixel_types[i] == TINYEXR_PIXELTYPE_UINT && (i == p.c[0] || i == p.c[1] || i == p.c[2] || i == p.c[3])) {
            ok = false;
            say = "The EXR file holds whole numbers, not colours.";
        }
        /* TinyEXR 1.0.13 mixes these up. */
        if (h.pixel_types[i] != TINYEXR_PIXELTYPE_HALF &&
            (h.compression_type == TINYEXR_COMPRESSIONTYPE_B44 || h.compression_type == TINYEXR_COMPRESSIONTYPE_B44A)) {
            ok = false;
            say = "EXR files with B44 compression are only supported with 16-bit numbers.";
        }
        if (h.channels[i].x_sampling != 1 || h.channels[i].y_sampling != 1) {
            ok = false;
            say = "EXR files with fewer colour than brightness pixels are not supported.";
        }
    }
    if (ok && LoadEXRImageFromMemory(&im, &h, data, len, &why) != TINYEXR_SUCCESS) {
        ok = false;
        say = strstr(why ? why : "", "ompression") ? "The EXR file is packed in a way that is not supported."
                                                   : "The EXR file is damaged.";
    }
    if (ok) {
        o->w = (int)W;
        o->h = (int)H;
        o->alpha = p.c[3] >= 0;
        o->more = p.layers > 0;
        o->px = (float *)calloc((size_t)(W * H), 4 * sizeof(float));
        ok = o->px != NULL;
        say = "Out of memory.";
    }
    if (ok) {
        const int ox = shown ? h.data_window.min_x - h.display_window.min_x : 0,
                  oy = shown ? h.data_window.min_y - h.display_window.min_y : 0;
        if (!o->alpha && ox <= 0 && oy <= 0 && ox + w >= W && oy + ht >= H)
            for (size_t i = 0; i < (size_t)(W * H); i++) o->px[i * 4 + 3] = 1.0f;
        else if (!o->alpha) { /* solid where there is a picture */
            o->alpha = true;
            for (long long y = 0; y < H; y++)
                for (long long x = 0; x < W; x++)
                    if (x >= ox && y >= oy && x < ox + w && y < oy + ht) o->px[(size_t)(y * W + x) * 4 + 3] = 1.0f;
        }
        if (im.images) put(o, &p, im.images, im.width, ox, oy, im.width, im.height);
        for (int i = 0; im.tiles && i < im.num_tiles; i++) {
            const EXRTile *t = &im.tiles[i];
            if (t->level_x || t->level_y || !t->images) continue;
            put(o, &p, t->images, h.tile_size_x, ox + t->offset_x * h.tile_size_x, oy + t->offset_y * h.tile_size_y,
                t->width, t->height);
        }
        o->primaries = false;
        for (int i = 0; i < h.num_custom_attributes; i++) {
            const EXRAttribute *a = &h.custom_attributes[i];
            if (strcmp(a->name, "chromaticities") || a->size != 32) continue;
            memcpy(o->xy, a->value, 32); /* the file and every machine we run on are little-endian */
            o->primaries = true;
        }
    }
    FreeEXRImage(&im);
    FreeEXRHeader(&h); // also after a failure half way
    FreeEXRErrorMessage(why);
    return ok ? 1 : fail(err, errlen, say);
}

extern "C" int exr_load(const unsigned char *data, size_t len, int max_side, size_t max_pixels, exr_picture *o,
                        char *err, size_t errlen) {
    memset(o, 0, sizeof *o);
    try {
        if (load(data, len, max_side, max_pixels, o, err, errlen)) return 1;
    } catch (...) {
        fail(err, errlen, "The EXR file is damaged, or there is not enough memory.");
    }
    free(o->px);
    o->px = NULL;
    return 0;
}

extern "C" unsigned char *exr_save(float *const planes[4], int w, int h, size_t *len) {
    EXRHeader head;
    EXRImage im;
    static const char *const NAME[4] = { "A", "B", "G", "R" }; // in the order of the alphabet
    EXRChannelInfo info[4];
    int have[4], want[4];
    unsigned char *images[4], *out = NULL;
    const char *why = NULL;
    InitEXRHeader(&head);
    InitEXRImage(&im);
    memset(info, 0, sizeof info);
    for (int i = 0; i < 4; i++) {
        snprintf(info[i].name, sizeof info[i].name, "%s", NAME[i]);
        have[i] = TINYEXR_PIXELTYPE_FLOAT;
        want[i] = TINYEXR_PIXELTYPE_FLOAT;
        images[i] = (unsigned char *)planes[3 - i];
    }
    head.channels = info;
    head.num_channels = im.num_channels = 4;
    head.pixel_types = have;
    head.requested_pixel_types = want;
    head.compression_type = TINYEXR_COMPRESSIONTYPE_ZIP;
    im.images = images;
    im.width = w;
    im.height = h;
    try {
        *len = SaveEXRImageToMemory(&im, &head, &out, &why);
    } catch (...) {
        *len = 0;
    }
    FreeEXRErrorMessage(why);
    if (*len) return out;
    free(out);
    return NULL;
}
