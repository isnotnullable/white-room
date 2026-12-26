/* SPDX-License-Identifier: MIT */
/* PSD, TIFF, WebP, GIF, SVG and raw photos. */
#include "ie/ie_canvas.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"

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

enum { W = 301, H = 270 }; /* more than one tile, odd sizes */

static uint8_t *picture(bool alpha, int colours) {
    uint8_t *p = malloc(W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t *o = p + (y * W + x) * 4;
            o[0] = (uint8_t)(x * 255 / W);
            o[1] = (uint8_t)(y * 255 / H);
            o[2] = (uint8_t)(x * y);
            o[3] = 255;
            if (alpha) o[3] = (uint8_t)(x + y > 400 ? 0 : x + y < 255 ? 255 : 400 - x - y);
            if (colours) {
                const int c = (x / 7 + y / 5) % colours;
                o[0] = (uint8_t)c;
                o[1] = (uint8_t)(255 - c);
                o[2] = (uint8_t)(c * 3);
                if (alpha) o[3] = x < 40 ? 0 : 255;
            }
        }
    return p;
}

static ie_layer_props named(const char *name) {
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "%s", name);
    p.opacity = 1;
    p.visible = true;
    return p;
}
static ie_doc *doc_of(const uint8_t *px) {
    ie_doc *d = ie_doc_new(W, H);
    const ie_layer_props p = named("Background");
    CHECK(d && ie_doc_load_layer(d, &p, 0, 0, W, H, px));
    return d;
}
static uint8_t *flat(ie_doc *d) {
    uint8_t *p = malloc((size_t)ie_doc_width(d) * (size_t)ie_doc_height(d) * 4);
    CHECK(p && ie_doc_flatten(d, p));
    return p;
}
/* Largest difference, with colours weighted by their alpha. */
static int differs(ie_doc *d, const uint8_t *want) {
    uint8_t *p = flat(d);
    int worst = 0;
    for (size_t i = 0; i < (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d); i++) {
        const uint8_t *a = p + i * 4, *b = want + i * 4;
        int k = abs(a[3] - b[3]);
        for (int c = 0; c < 3; c++) {
            const int q = abs(a[c] * a[3] - b[c] * b[3]) / 255;
            if (q > k) k = q;
        }
        if (k > worst) worst = k;
    }
    free(p);
    return worst;
}
/* Every shorter or altered version must be refused or opened, not crash. */
static void damage(const ie_buf *b) {
    uint8_t *copy = malloc(b->len);
    for (int i = 0; i < 60; i++) {
        memcpy(copy, b->data, b->len);
        size_t n = b->len;
        if (i < 20)
            n = n * (size_t)i / 20;
        else
            for (int k = 0; k < 4; k++)
                copy[(size_t)(i * 7919 + k * 104729) % (i & 1 && b->len > 400 ? 400 : b->len)] = (uint8_t)(i * 37 +
                                                                                                           k * 85);
        ie_doc_free(ie_io_decode(copy, n, NULL, NULL, NULL, 0));
    }
    free(copy);
}

static size_t be(const uint8_t *p, int bytes) {
    size_t v = 0;
    for (int i = 0; i < bytes; i++) v = v << 8 | p[i];
    return v;
}

/* Opens the file with one number in it set to each end of the number range. */
static void far_number(const ie_buf *b, size_t at) {
    static const uint8_t FAR[2][4] = { { 0x80, 0, 0, 0 }, { 0x7F, 0xFF, 0xFF, 0xFF } };
    uint8_t *copy = malloc(b->len);
    for (int i = 0; i < 2 && at + 4 <= b->len; i++) {
        memcpy(copy, b->data, b->len);
        memcpy(copy + at, FAR[i], 4);
        ie_doc_free(ie_io_decode(copy, b->len, NULL, NULL, NULL, 0));
    }
    free(copy);
}

/* The corners of every layer and mask in a PSD file, moved far away. Returns
 * how many layers it found. */
static int far_corners(const ie_buf *b) {
    const uint8_t *d = b->data;
    size_t at = 26;          /* the header */
    at += 4 + be(d + at, 4); /* colour table */
    at += 4 + be(d + at, 4); /* resources */
    at += 4 + 4;             /* sizes of the layer section and the layer list */
    const int count = abs((int16_t)be(d + at, 2));
    at += 2;
    for (int layer = 0; layer < count && at + 34 < b->len; layer++) {
        for (int corner = 0; corner < 4; corner++) far_number(b, at + (size_t)corner * 4);
        at += 16;
        at += 2 + 6 * be(d + at, 2); /* a kind and a size for each channel */
        at += 4 + 4 + 4;             /* signature, blend mode, opacity and flags */
        const size_t extra = be(d + at, 4), mask = be(d + at + 4, 4);
        if (mask >= 16)
            for (int corner = 0; corner < 4; corner++) far_number(b, at + 8 + (size_t)corner * 4);
        at += 4 + extra;
    }
    return count;
}

static void test_flat_round_trips(void) {
    static const ie_file_kind KIND[] = { IE_FILE_TIFF, IE_FILE_WEBP, IE_FILE_PSD, IE_FILE_GIF };
    for (int a = 0; a < 2; a++)
        for (size_t k = 0; k < 4; k++) {
            uint8_t *px = picture(a == 1, KIND[k] == IE_FILE_GIF ? 200 : 0);
            ie_doc *d = doc_of(px);
            ie_buf b;
            memset(&b, 0, sizeof b);
            bool whole = false, simplified = true;
            char err[200] = "x";
            CHECK(ie_io_encode(d, KIND[k], &b, &whole, err, sizeof err) && whole);
            ie_doc *e = ie_io_decode(b.data, b.len, "Name", &simplified, err, sizeof err);
            CHECK(e && !simplified && !err[0]);
            CHECK(e && ie_doc_width(e) == W && ie_doc_height(e) == H && !ie_doc_modified(e) &&
                  differs(e, px) <= (a && KIND[k] == IE_FILE_PSD ? 1 : 0));
            CHECK(e && ie_doc_is_flat(e) &&
                  !strcmp(ie_doc_layer(e, 0)->name, KIND[k] == IE_FILE_PSD ? "Background" : "Name"));
            /* As a layer in another document. */
            CHECK(ie_io_import_layer(d, b.data, b.len, "In", err, sizeof err) && ie_doc_layer_count(d) == 2);
            ie_doc_free(e);
            damage(&b);
            ie_buf_free(&b);
            ie_doc_free(d);
            free(px);
        }
}

static void test_gif_colours(void) {
    uint8_t *px = picture(false, 0); /* far more than 256 colours */
    ie_doc *d = doc_of(px);
    ie_buf b;
    memset(&b, 0, sizeof b);
    bool whole = true;
    CHECK(ie_io_encode(d, IE_FILE_GIF, &b, &whole, NULL, 0) && !whole);
    ie_doc *e = ie_io_decode(b.data, b.len, NULL, NULL, NULL, 0);
    uint8_t *q = e ? flat(e) : NULL;
    double sum = 0;
    for (size_t i = 0; q && i < W * H * 4; i++) sum += q[i] - px[i];
    CHECK(q && sum / (W * H * 3) < 2 && sum / (W * H * 3) > -2); /* the overall colour stays */
    free(q);
    ie_doc_free(e);
    ie_buf_free(&b);
    ie_doc_free(d);
    free(px);
}

static void test_psd_layers(void) {
    uint8_t *px = picture(false, 0), *over = picture(true, 0), *hide = malloc(W * H);
    for (int i = 0; i < W * H; i++) hide[i] = (uint8_t)(i % W);
    ie_doc *d = doc_of(px);
    ie_layer_props p = named("Gr\xC3\xBC\xC3\x9F \xF0\x9F\x8E\xA8");
    p.blend = IE_BLEND_MULTIPLY;
    p.opacity = 0.6f;
    CHECK(ie_doc_load_entry(d, IE_LAYER_RASTER, 2, &p, -20, 15, W, H, over) && ie_doc_load_mask(d, 0, 0, W, H, hide));
    p = named("Curve");
    p.adjust = ie_adjust_default(IE_ADJUST_CURVES);
    p.adjust.npts = 3;
    p.adjust.px[1] = p.adjust.py[1] = 0.4f;
    p.adjust.py[1] = 0.6f;
    p.adjust.px[2] = p.adjust.py[2] = 1;
    CHECK(ie_doc_load_entry(d, IE_LAYER_ADJUST, 2, &p, 0, 0, 0, 0, NULL));
    p = named("Inner");
    p.pass_through = true;
    CHECK(ie_doc_load_entry(d, IE_LAYER_GROUP, 1, &p, 0, 0, 0, 0, NULL));
    p = named("Empty");
    CHECK(ie_doc_load_entry(d, IE_LAYER_GROUP, 1, &p, 0, 0, 0, 0, NULL));
    p = named("Outer");
    p.opacity = 0.8f;
    CHECK(ie_doc_load_entry(d, IE_LAYER_GROUP, 0, &p, 0, 0, 0, 0, NULL));
    static const ie_adjust_type MORE[] = { IE_ADJUST_LEVELS, IE_ADJUST_INVERT, IE_ADJUST_POSTERIZE,
                                           IE_ADJUST_THRESHOLD };
    for (int i = 0; i < 4; i++) {
        p = named("Adjust");
        p.visible = i < 2;
        p.adjust = ie_adjust_default(MORE[i]);
        if (i == 0) {
            p.adjust.v[0] = 0.2f;
            p.adjust.v[2] = 1.5f;
        }
        CHECK(ie_doc_load_entry(d, IE_LAYER_ADJUST, 0, &p, 0, 0, 0, 0, NULL));
    }
    p = named("Hidden");
    p.visible = false;
    CHECK(ie_doc_load_entry(d, IE_LAYER_RASTER, 0, &p, 5, 6, 40, 30, over));

    uint8_t *want = flat(d);
    ie_buf b;
    memset(&b, 0, sizeof b);
    bool whole = false, simplified = true;
    char err[200] = "";
    CHECK(ie_io_encode(d, IE_FILE_PSD, &b, &whole, NULL, 0) && whole);
    ie_doc *e = ie_io_decode(b.data, b.len, NULL, &simplified, err, sizeof err);
    CHECK(e && !simplified && !err[0] && ie_doc_layer_count(e) == ie_doc_layer_count(d) && differs(e, want) <= 3);
    for (int i = 0; e && i < ie_doc_layer_count(e); i++) {
        const ie_layer_props *x = ie_doc_layer(d, i), *y = ie_doc_layer(e, i);
        CHECK(!strcmp(x->name, y->name) && x->visible == y->visible && x->blend == y->blend &&
              x->pass_through == y->pass_through);
        CHECK(ie_doc_layer_kind(d, i) == ie_doc_layer_kind(e, i) &&
              ie_doc_layer_depth(d, i) == ie_doc_layer_depth(e, i));
        CHECK(ie_doc_has_mask(d, i) == ie_doc_has_mask(e, i) && x->adjust.type == y->adjust.type &&
              x->adjust.npts == y->adjust.npts);
    }
    ie_doc_free(e);
    damage(&b);
    CHECK(far_corners(&b) >= ie_doc_layer_count(d));
    b.len = 0;
    /* What a PSD cannot say must not count as saved. */
    CHECK(ie_doc_set_attachment(d, "model.glb", "x", 1, "Model") && ie_io_encode(d, IE_FILE_PSD, &b, &whole, NULL, 0) &&
          !whole);
    ie_buf_free(&b);
    ie_doc_free(d);
    free(px);
    free(over);
    free(hide);
    free(want);
}

static void test_svg(void) {
    static const char SVG[] =
        "<?xml version=\"1.0\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"50\">"
        "<rect width=\"50\" height=\"50\" fill=\"#ff0000\"/><image href=\"/etc/hostname\" width=\"9\" height=\"9\"/></svg>";
    bool simplified = false;
    char err[200] = "";
    uint8_t c[4];
    ie_doc *d = ie_io_decode((const uint8_t *)SVG, sizeof SVG - 1, "Logo", &simplified, err, sizeof err);
    CHECK(d && simplified && err[0] && ie_doc_width(d) == 600 && ie_doc_height(d) == 300); /* small ones are enlarged */
    CHECK(d && ie_doc_pick(d, 100, 100, c) && c[0] == 255 && c[1] == 0 && c[3] == 255);
    CHECK(d && ie_doc_pick(d, 400, 100, c) && c[3] == 0);
    ie_doc_free(d);
    static const char HTML[] = "<html><body>no drawing here</body></html>";
    CHECK(!ie_io_decode((const uint8_t *)HTML, sizeof HTML - 1, NULL, NULL, err, sizeof err));
    char *deep = malloc(400100);
    size_t n = (size_t)sprintf(deep, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"9\" height=\"9\">");
    for (int i = 0; i < 100000; i++, n += 3) memcpy(deep + n, "<g>", 3);
    CHECK(!ie_io_decode((const uint8_t *)deep, n, NULL, NULL, err, sizeof err));
    free(deep);
}

#define SVG_OPEN                                                                                                       \
    "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"600\" height=\"600\">"

/* A drawing where each part holds `fan` copies of the part before it. */
static char *svg_chain(int depth, int fan, const char *how, size_t *len) {
    char *t = malloc(200 + (size_t)depth * (60 + (size_t)fan * 60));
    size_t n = (size_t)sprintf(
        t,
        SVG_OPEN "<defs><g id=\"a0\"><rect width=\"300\" height=\"600\" fill=\"#0000ff\" fill-opacity=\"0.5\"/></g>");
    for (int i = 1; i <= depth; i++) {
        n += (size_t)sprintf(t + n, "<g id=\"a%d\">", i);
        for (int k = 0; k < fan; k++) n += (size_t)sprintf(t + n, how, i - 1);
        n += (size_t)sprintf(t + n, "</g>");
    }
    n += (size_t)sprintf(t + n, "</defs><use xlink:href=\"#a%d\"/></svg>", depth);
    *len = n;
    return t;
}

static void test_svg_limits(void) {
    char err[200] = "";
    uint8_t c[4];
    size_t n = 0;

    /* Parts inside parts: drawn once each, not once more at every level. */
    char *t = svg_chain(6, 1, "<use xlink:href=\"#a%d\"/>", &n);
    ie_doc *d = ie_io_decode((const uint8_t *)t, n, NULL, NULL, err, sizeof err);
    CHECK(d && ie_doc_pick(d, 100, 100, c) && c[2] == 255 && c[3] >= 127 && c[3] <= 128);
    CHECK(d && ie_doc_pick(d, 400, 100, c) && c[3] == 0);
    ie_doc_free(d);
    free(t);

    /* A few kilobytes that ask for a hundred million shapes. */
    static const char *const HOW[] = { "<use xlink:href=\"#a%d\"/>", "<use href='#a%d'/>", "<use href=\" #a%d\"/>",
                                       "<rect width=\"9\" height=\"9\" fill=\"url(#a%d)\"/>",
                                       "<rect width=\"9\" height=\"9\" style=\"mask: url( '#a%d' )\"/>" };
    for (size_t i = 0; i < sizeof HOW / sizeof HOW[0]; i++) {
        t = svg_chain(27, 2, HOW[i], &n);
        CHECK(!ie_io_decode((const uint8_t *)t, n, NULL, NULL, err, sizeof err) && strstr(err, "too many times"));
        free(t);
    }
    t = svg_chain(100, 1, "<use xlink:href=\"#a%d\"/>", &n); /* a long chain is a deep drawing */
    d = ie_io_decode((const uint8_t *)t, n, NULL, NULL, err, sizeof err);
    CHECK(d != NULL);
    ie_doc_free(d);
    free(t);
    t = svg_chain(100000, 1, "<use xlink:href=\"#a%d\"/>", &n);
    CHECK(!ie_io_decode((const uint8_t *)t, n, NULL, NULL, err, sizeof err));
    free(t);
    /* Not to be weighed: a name written in code, a part made of itself, and two
     * parts with one name, of which the second closes a circle. */
    static const char *const ODD[] = {
        SVG_OPEN "<g id=\"a\"><rect width=\"9\" height=\"9\"/></g><use href=\"&#35;a\"/></svg>",
        SVG_OPEN "<g id=\"a\"><use href=\"#b\"/></g><g id=\"b\"><use href=\"#a\"/></g><use href=\"#a\"/></svg>",
        SVG_OPEN
        "<g id=\"a\"><rect width=\"9\" height=\"9\"/></g><g id=\"b\"><use href=\"#a\"/></g><g id=\"a\"><use href=\"#b\"/></g></svg>"
    };
    for (size_t i = 0; i < sizeof ODD / sizeof ODD[0]; i++)
        CHECK(!ie_io_decode((const uint8_t *)ODD[i], strlen(ODD[i]), NULL, NULL, err, sizeof err) &&
              strstr(err, "not supported"));
    /* A hyperlink to the page it is on is no circle. */
    static const char LINK[] =
        "<svg id=\"top\" xmlns=\"http://www.w3.org/2000/svg\" width=\"600\" height=\"600\"><a href=\"#top\"><rect width=\"9\" height=\"9\"/></a></svg>";
    d = ie_io_decode((const uint8_t *)LINK, sizeof LINK - 1, NULL, NULL, err, sizeof err);
    CHECK(d != NULL);
    ie_doc_free(d);

    /* One gradient for many shapes is ordinary. */
    t = malloc(400 + 3000 * 80);
    n = (size_t)sprintf(
        t, SVG_OPEN
        "<defs><linearGradient id=\"g\"><stop offset=\"0\" stop-color=\"#f00\"/><stop offset=\"1\" stop-color=\"#00f\"/></linearGradient></defs>");
    for (int i = 0; i < 3000; i++)
        n += (size_t)sprintf(t + n, "<rect x=\"%d\" width=\"1\" height=\"600\" fill=\"url(#g)\"/>", i % 600);
    n += (size_t)sprintf(t + n, "</svg>");
    d = ie_io_decode((const uint8_t *)t, n, NULL, NULL, err, sizeof err);
    CHECK(d != NULL);
    ie_doc_free(d);
    free(t);

    /* Dashes: fine on a line of ordinary length, refused by the billion. */
    static const char DASHED[] = SVG_OPEN
        "<path d=\"M0 300 L600 300\" stroke=\"#000\" stroke-width=\"20\" stroke-dasharray=\"5 5\"/></svg>";
    d = ie_io_decode((const uint8_t *)DASHED, sizeof DASHED - 1, NULL, NULL, err, sizeof err);
    CHECK(d && ie_doc_pick(d, 2, 300, c) && c[3] == 255 && ie_doc_pick(d, 7, 300, c) && c[3] == 0);
    ie_doc_free(d);
    static const char *const ENDLESS[] = {
        SVG_OPEN "<path d=\"M0 0 L 1e9 1e9\" stroke=\"#000\" stroke-dasharray=\"0.0001 0.0001\"/></svg>",
        SVG_OPEN "<line x2=\"900000000\" y2=\"5\" stroke=\"#000\" style=\"stroke-dasharray: .001\"/></svg>",
        SVG_OPEN "<style>line { stroke-dasharray: 1e-3, 1e-3 }</style><line x2=\"9e8\" y2=\"5\" stroke=\"#000\"/></svg>"
    };
    for (size_t i = 0; i < sizeof ENDLESS / sizeof ENDLESS[0]; i++)
        CHECK(!ie_io_decode((const uint8_t *)ENDLESS[i], strlen(ENDLESS[i]), NULL, NULL, err, sizeof err) &&
              strstr(err, "dashes"));
}

/* ---- raw photos: a small DNG made here ---- */

static void le16(ie_buf *b, unsigned v) {
    const uint8_t p[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    ie_buf_append(b, p, 2);
}
static void le32(ie_buf *b, unsigned v) {
    le16(b, v & 0xFFFF);
    le16(b, v >> 16);
}
static void tag(ie_buf *b, unsigned id, unsigned type, unsigned count, unsigned v) {
    le16(b, id);
    le16(b, type);
    le32(b, count);
    le32(b, v);
}

/* Lossless JPEG with predictor 1. Each code is just the length in 5 bits. */
static void put_bits(ie_buf *b, uint32_t *acc, int *n, unsigned v, int k) {
    for (int i = k - 1; i >= 0; i--) {
        *acc = *acc << 1 | (v >> i & 1);
        if (++*n == 8) {
            const uint8_t c = (uint8_t)*acc;
            ie_buf_append(b, &c, 1);
            if (c == 255) ie_buf_append(b, "", 1);
            *acc = 0;
            *n = 0;
        }
    }
}
static void lossless(ie_buf *b, const uint16_t *px, int w, int h) {
    uint8_t head[] = { 0xFF,       0xD8,
                       0xFF,       0xC4,
                       0,          36,
                       0,          0,
                       0,          0,
                       0,          17,
                       0,          0,
                       0,          0,
                       0,          0,
                       0,          0,
                       0,          0,
                       0,          0,
                       1,          2,
                       3,          4,
                       5,          6,
                       7,          8,
                       9,          10,
                       11,         12,
                       13,         14,
                       15,         16,
                       0xFF,       0xC3,
                       0,          11,
                       12,         (uint8_t)(h >> 8),
                       (uint8_t)h, (uint8_t)(w >> 8),
                       (uint8_t)w, 1,
                       0,          0x11,
                       0,          0xFF,
                       0xDA,       0,
                       8,          1,
                       0,          0,
                       1,          0,
                       0 };
    ie_buf_append(b, head, sizeof head);
    uint32_t acc = 0;
    int n = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int p = x ? px[y * w + x - 1] : y ? px[(y - 1) * w] : 2048, d = px[y * w + x] - p;
            int k = 0;
            while (abs(d) >> k) k++;
            put_bits(b, &acc, &n, (unsigned)k, 5);
            put_bits(b, &acc, &n, (unsigned)(d < 0 ? d + (1 << k) - 1 : d), k);
        }
    while (n) put_bits(b, &acc, &n, 1, 1);
    ie_buf_append(b, "\xFF\xD9", 2);
}

/* A grey wall seen by a sensor whose red is half and blue a quarter as strong. */
static ie_buf make_dng(bool packed, bool dng) {
    enum { S = 64 };
    uint16_t px[S * S];
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            const int level = x < S / 2 ? 800 : 3200;
            px[y * S + x] = (uint16_t)(100 + (y & 1 ? (x & 1 ? level / 4 : level) : (x & 1 ? level : level / 2)));
        }
    ie_buf b, z;
    memset(&b, 0, sizeof b);
    memset(&z, 0, sizeof z);
    if (packed)
        lossless(&z, px, S, S);
    else
        for (int i = 0; i < S * S; i++) le16(&z, px[i]);
    if (z.len & 1) ie_buf_append(&z, "", 1);
    const unsigned matrix = 8 + (unsigned)z.len, neutral = matrix + 72;
    ie_buf_append(&b, "II*", 4);
    le32(&b, neutral + 24);
    ie_buf_append(&b, z.data, z.len);
    /* XYZ (D65) to linear sRGB, so that the camera's colours are sRGB's. */
    static const int M[9] = { 32405, -15371, -4985, -9693, 18760, 416, 556, -2040, 10572 };
    for (int i = 0; i < 9; i++) {
        le32(&b, (unsigned)M[i]);
        le32(&b, 10000);
    }
    le32(&b, 1);
    le32(&b, 2);
    le32(&b, 1);
    le32(&b, 1);
    le32(&b, 1);
    le32(&b, 4);
    le16(&b, dng ? 16 : 11);
    tag(&b, 254, 4, 1, 0);
    tag(&b, 256, 4, 1, S);
    tag(&b, 257, 4, 1, S);
    tag(&b, 258, 3, 1, 16);
    tag(&b, 259, 3, 1, packed ? 7 : 1);
    tag(&b, 262, 3, 1, 32803);
    tag(&b, 273, 4, 1, 8);
    tag(&b, 277, 3, 1, 1);
    tag(&b, 279, 4, 1, (unsigned)z.len);
    tag(&b, 33421, 3, 2, 2 | 2 << 16);
    tag(&b, 33422, 1, 4, 0x02010100);
    if (dng) {
        tag(&b, 50706, 1, 4, 0x0401);
        tag(&b, 50714, 3, 1, 100);
        tag(&b, 50717, 3, 1, 4095);
        tag(&b, 50721, 10, 9, matrix);
        tag(&b, 50728, 5, 3, neutral);
    }
    le32(&b, 0);
    ie_buf_free(&z);
    return b;
}

static void test_raw(void) {
    char err[200] = "";
    uint8_t c[2][4];
    for (int packed = 0; packed < 2; packed++) {
        ie_buf b = make_dng(packed, true);
        bool simplified = false;
        ie_doc *d = ie_io_decode(b.data, b.len, NULL, &simplified, err, sizeof err);
        CHECK(d && simplified && strstr(err, "developed") && ie_doc_width(d) == 64);
        if (d) {
            CHECK(ie_doc_pick(d, 10, 30, c[0]) && ie_doc_pick(d, 50, 31, c[1]));
            for (int i = 0; i < 2; i++)
                CHECK(abs(c[i][0] - c[i][1]) <= 2 && abs(c[i][1] - c[i][2]) <= 2 && c[i][3] == 255); /* grey again */
            CHECK(c[1][1] > c[0][1] + 60 && c[1][1] < 255);
        }
        ie_doc_free(d);
        damage(&b);
        ie_buf_free(&b);
    }
    /* A maker's own format: refused without a camera picture, opened with one. */
    ie_buf b = make_dng(false, false);
    CHECK(!ie_io_decode(b.data, b.len, NULL, NULL, err, sizeof err) && strstr(err, "DNG"));
    uint8_t *px = picture(false, 0);
    ie_doc *d = doc_of(px);
    CHECK(ie_io_encode(d, IE_FILE_JPEG, &b, NULL, NULL, 0));
    ie_doc *e = ie_io_decode(b.data, b.len, NULL, NULL, err, sizeof err);
    CHECK(e && ie_doc_width(e) == W && ie_doc_height(e) == H && strstr(err, "camera"));
    ie_doc_free(e);
    ie_doc_free(d);
    ie_buf_free(&b);
    free(px);
}

static void test_tiff_kinds(void) {
    /* 2 x 2, 16 bits, big-endian, turned by a quarter, white is zero. */
    static const uint8_t T[] = { 'M', 'M', 0, 42, 0, 0, 0, 16, 0,  0, 0x55, 0x55, 0xAA, 0xAA, 0xFF, 0xFF, 0, 9, 1,
                                 0,   0,   3, 0,  0, 0, 1, 0,  2,  0, 0,    1,    1,    0,    3,    0,    0, 0, 1,
                                 0,   2,   0, 0,  1, 2, 0, 3,  0,  0, 0,    1,    0,    16,   0,    0,    1, 3, 0,
                                 3,   0,   0, 0,  1, 0, 1, 0,  0,  1, 6,    0,    3,    0,    0,    0,    1, 0, 0,
                                 0,   0,   1, 17, 0, 4, 0, 0,  0,  1, 0,    0,    0,    8,    1,    18,   0, 3, 0,
                                 0,   0,   1, 0,  6, 0, 0, 1,  22, 0, 3,    0,    0,    0,    1,    0,    2, 0, 0,
                                 1,   23,  0, 4,  0, 0, 0, 1,  0,  0, 0,    8,    0,    0,    0,    0 };
    bool simplified = false;
    ie_doc *d = ie_io_decode(T, sizeof T, NULL, &simplified, NULL, 0);
    CHECK(d && !simplified && ie_doc_format(d) == IE_FMT_RGBA16);
    static const uint8_t WANT[4] = { 85, 255, 0, 170 };
    uint8_t c[4];
    for (int i = 0; d && i < 4; i++) CHECK(ie_doc_pick(d, i & 1, i >> 1, c) && c[0] == WANT[i]);
    ie_doc_free(d);
}

static void w32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (i * 8));
}

/* Pictures from the clipboard of Windows. */
static bool dib_is(const uint8_t *dib, size_t len, const uint8_t *want) { /* 2 x 2 */
    char err[200] = "";
    uint8_t c[4];
    ie_doc *d = ie_doc_new(2, 2);
    bool ok = ie_io_import_dib(d, dib, len, "Pasted", err, sizeof err) && ie_doc_layer_count(d) == 1;
    for (int i = 0; ok && i < 4; i++) {
        const bool there = ie_doc_pick(d, i & 1, i >> 1, c);
        ok = want[i * 4 + 3] ? there && !memcmp(c, want + i * 4, 4) : !there || c[3] == 0;
    }
    ie_doc_free(d);
    return ok;
}

static void test_dib(void) {
    static const uint8_t OPAQUE[16] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 };
    static const uint8_t CLEAR[16] = { 255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 0, 0, 255, 255, 255, 255 };
    uint8_t b[200];
    char err[200];
    /* What is written reads back, with odd widths and see-through pixels on white. */
    uint8_t *px = picture(true, 0), *dib = malloc(ie_dib_size(W, H));
    ie_dib_write(px, W, H, dib);
    ie_doc *d = ie_doc_new(W, H);
    CHECK(ie_io_import_dib(d, dib, ie_dib_size(W, H), "Pasted", err, sizeof err));
    CHECK(!strcmp(ie_doc_layer(d, 0)->name, "Pasted"));
    ie_rgba8_on_white(px, W * H);
    CHECK(differs(d, px) == 0);
    ie_doc_free(d);
    /* The same as a document of its own. */
    d = ie_io_decode_dib(dib, ie_dib_size(W, H), "Pasted", err, sizeof err);
    CHECK(d && ie_doc_width(d) == W && ie_doc_height(d) == H && ie_doc_layer_count(d) == 1 && !ie_doc_can_undo(d));
    CHECK(d && !strcmp(ie_doc_layer(d, 0)->name, "Pasted") && differs(d, px) == 0);
    ie_doc_free(d);
    CHECK(!ie_io_decode_dib(dib, 30, "x", err, sizeof err) && err[0]);
    /* Every shorter one is refused. */
    d = ie_doc_new(W, H);
    for (size_t n = 0; n < ie_dib_size(W, H); n += n < 60 ? 1 : 9973)
        CHECK(!ie_io_import_dib(d, dib, n, "x", err, sizeof err));
    CHECK(ie_doc_layer_count(d) == 0);
    ie_doc_free(d);
    free(dib);
    free(px);

    /* 32 bits, bottom row first; the fourth byte has no meaning without a mask. */
    static const uint32_t PIX[4] = { 0x000000FF, 0x00FFFFFF, 0x00FF0000, 0x0000FF00 };
    memset(b, 0, sizeof b);
    w32(b, 40);
    w32(b + 4, 2);
    w32(b + 8, 2);
    b[12] = 1;
    b[14] = 32;
    for (int i = 0; i < 4; i++) w32(b + 40 + i * 4, PIX[i]);
    CHECK(dib_is(b, 56, OPAQUE));
    /* The same from the top, with three masks after the header. */
    w32(b + 8, (uint32_t)-2);
    w32(b + 16, 3);
    w32(b + 40, 0xFF0000);
    w32(b + 44, 0xFF00);
    w32(b + 48, 0xFF);
    for (int i = 0; i < 4; i++) w32(b + 52 + i * 4, PIX[i ^ 2]);
    CHECK(dib_is(b, 68, OPAQUE));
    CHECK(!dib_is(b, 67, OPAQUE));

    /* The long header with an alpha mask; then with the masks repeated after it. */
    static const uint32_t PIXA[4] = { 0xFFFF0000, 0x8000FF00, 0x00000000, 0xFFFFFFFF };
    memset(b, 0, sizeof b);
    w32(b, 124);
    w32(b + 4, 2);
    w32(b + 8, (uint32_t)-2);
    b[12] = 1;
    b[14] = 32;
    w32(b + 16, 3);
    w32(b + 40, 0xFF0000);
    w32(b + 44, 0xFF00);
    w32(b + 48, 0xFF);
    w32(b + 52, 0xFF000000);
    for (int i = 0; i < 4; i++) w32(b + 124 + i * 4, PIXA[i]);
    CHECK(dib_is(b, 140, CLEAR));
    memcpy(b + 124, b + 40, 12);
    for (int i = 0; i < 4; i++) w32(b + 136 + i * 4, PIXA[i]);
    CHECK(dib_is(b, 152, CLEAR));
    /* Alpha that nobody filled in. */
    for (int i = 0; i < 4; i++) w32(b + 136 + i * 4, PIX[i ^ 2]);
    CHECK(dib_is(b, 152, OPAQUE));

    /* 16 bits, five for each colour. */
    memset(b, 0, sizeof b);
    w32(b, 40);
    w32(b + 4, 2);
    w32(b + 8, (uint32_t)-2);
    b[12] = 1;
    b[14] = 16;
    w32(b + 40, 0x03E07C00);
    w32(b + 44, 0x7FFF001F);
    CHECK(dib_is(b, 48, OPAQUE));
    /* A palette of four, four bits a pixel. */
    memset(b, 0, sizeof b);
    w32(b, 40);
    w32(b + 4, 2);
    w32(b + 8, (uint32_t)-2);
    b[12] = 1;
    b[14] = 4;
    w32(b + 32, 4);
    for (int i = 0; i < 4; i++) w32(b + 40 + i * 4, PIX[i ^ 2]);
    b[56] = 0x01;
    b[60] = 0x23;
    CHECK(dib_is(b, 64, OPAQUE));
    /* The oldest header, one bit a pixel. */
    static const uint8_t OLD[26] = { 12, 0,   0,   0,   2,   0,    2, 0, 1, 0,    1, 0, 0,
                                     0,  255, 255, 255, 255, 0x40, 0, 0, 0, 0x80, 0, 0, 0 };
    static const uint8_t RED_WHITE[16] = { 255, 255, 255, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 255, 255, 255 };
    CHECK(dib_is(OLD, sizeof OLD, RED_WHITE));
    /* Sizes and headers that make no sense. */
    memset(b, 0xFF, sizeof b);
    CHECK(!dib_is(b, sizeof b, OPAQUE));
    memset(b, 0, sizeof b);
    w32(b, 40);
    w32(b + 4, 0x7FFFFFFF);
    w32(b + 8, 0x80000000u);
    b[12] = 1;
    b[14] = 32;
    CHECK(!dib_is(b, sizeof b, OPAQUE));
}

int main(void) {
    CHECK(ie_io_kind_from_path("a.PSD") == IE_FILE_PSD && ie_io_kind_from_path("a.tif") == IE_FILE_TIFF &&
          ie_io_kind_from_path("a.TIFF") == IE_FILE_TIFF);
    CHECK(ie_io_kind_from_path("a.webp") == IE_FILE_WEBP && ie_io_kind_from_path("a.gif") == IE_FILE_GIF &&
          ie_io_kind_from_path("a.svg") == IE_FILE_UNKNOWN);
    test_flat_round_trips();
    test_gif_colours();
    test_psd_layers();
    test_svg();
    test_svg_limits();
    test_raw();
    test_tiff_kinds();
    test_dib();
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
