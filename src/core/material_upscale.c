/* SPDX-License-Identifier: MIT */
/* A material at a larger size, channel by channel. */
#include "ie/ie_layout.h"
#include "ie/ie_canvas.h"
#include "ie/ie_doc.h"
#include "ie/ie_material.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* A copy that shows one channel, to composite it with its transparency. */
static ie_doc *view_of(const ie_doc *d, ie_channel ch) {
    ie_doc *c = ie_doc_snapshot(d);
    if (c) ie_doc_set_view_channel(c, ch);
    return c;
}

bool ie_material_channel_rgba(const ie_doc *d, ie_channel ch, uint8_t *rgba) {
    ie_doc *c = view_of(d, ch);
    const bool ok = c && ie_doc_flatten(c, rgba);
    ie_doc_free(c);
    return ok;
}

/* Catmull-Rom: the four source pixels and weights for pixel i of the result. */
typedef struct tap {
    int at[4];
    float w[4];
} tap;

static tap *taps_for(int from, int to, bool wrap) {
    tap *t = (tap *)malloc((size_t)to * sizeof *t);
    for (int i = 0; t && i < to; i++) {
        const double c = (i + 0.5) * from / to - 0.5;
        const int base = (int)floor(c);
        const float x = (float)(c - base), x2 = x * x, x3 = x2 * x;
        t[i].w[0] = 0.5f * (-x3 + 2 * x2 - x);
        t[i].w[1] = 0.5f * (3 * x3 - 5 * x2 + 2);
        t[i].w[2] = 0.5f * (-3 * x3 + 4 * x2 + x);
        t[i].w[3] = 0.5f * (x3 - x2);
        for (int k = 0; k < 4; k++) {
            const int at = base - 1 + k;
            t[i].at[k] = wrap ? (at % from + from) % from : at < 0 ? 0 : at >= from ? from - 1 : at;
        }
    }
    return t;
}

/* Straight from the premultiplied sum: a direction of length one again. */
static void unit_normal(float *p) {
    if (p[3] <= 0) return;
    float n[3], len = 0;
    for (int c = 0; c < 3; c++) {
        n[c] = p[c] / p[3] * 2 - 1;
        len += n[c] * n[c];
    }
    len = sqrtf(len);
    if (len < 1e-6f) return;
    for (int c = 0; c < 3; c++) p[c] = (n[c] / len * 0.5f + 0.5f) * p[3];
}

static uint8_t *unit_normals(const uint8_t *rgba, size_t n) {
    uint8_t *out = (uint8_t *)malloc(n * 4);
    for (size_t i = 0; out && i < n; i++) {
        float p[4];
        for (int c = 0; c < 4; c++) p[c] = (float)rgba[i * 4 + (size_t)c] / 255;
        for (int c = 0; c < 3; c++) p[c] *= p[3];
        unit_normal(p);
        for (int c = 0; c < 3; c++) out[i * 4 + (size_t)c] = p[3] > 0 ? (uint8_t)(p[c] / p[3] * 255 + 0.5f) : 0;
        out[i * 4 + 3] = rgba[i * 4 + 3];
    }
    return out;
}

static void *resized(ie_channel ch, ie_format fmt, const void *src, int sw, int sh, int w, int h, bool wrap) {
    const size_t bpp = ie_format_bpp(fmt);
    tap *tx = taps_for(sw, w, wrap), *ty = taps_for(sh, h, wrap);
    uint8_t *dst = (uint8_t *)malloc((size_t)w * (size_t)h * bpp);
    float *rows = (float *)malloc((size_t)sw * 4 * 4 * sizeof *rows); /* four source rows */
    float *line = (float *)malloc((size_t)w * 4 * sizeof *line);
    int held[4] = { -1, -1, -1, -1 };
    const bool ok = tx && ty && dst && rows && line;
    for (int y = 0; ok && y < h; y++) {
        const float *in[4];
        for (int k = 0; k < 4; k++) {
            const int at = ty[y].at[k], slot = at & 3;
            /* Across a wrapped edge two rows can want one slot: find a free one. */
            int s = slot;
            for (int n = 0; n < 4; n++) {
                if (held[(slot + n) & 3] == at) {
                    s = (slot + n) & 3;
                    break;
                }
                bool wanted = false;
                for (int j = 0; j < 4; j++) wanted = wanted || held[(slot + n) & 3] == ty[y].at[j];
                if (!wanted) s = (slot + n) & 3;
            }
            float *row = rows + (size_t)s * (size_t)sw * 4;
            if (held[s] != at) {
                ie_channel_load(ch, fmt, row, (const uint8_t *)src + (size_t)at * (size_t)sw * bpp, (size_t)sw);
                held[s] = at;
            }
            in[k] = row;
        }
        for (int x = 0; x < w; x++) {
            float *out = line + (size_t)x * 4;
            for (int c = 0; c < 4; c++) {
                float sum = 0;
                for (int k = 0; k < 4; k++) {
                    float across = 0;
                    for (int j = 0; j < 4; j++) across += in[k][(size_t)tx[x].at[j] * 4 + (size_t)c] * tx[x].w[j];
                    sum += across * ty[y].w[k];
                }
                out[c] = sum < 0 ? 0 : sum;
            }
            if (out[3] > 1) out[3] = 1;
            if (ch == IE_CH_NORMAL) unit_normal(out);
        }
        ie_channel_store(ch, fmt, dst + (size_t)y * (size_t)w * bpp, line, (size_t)w);
    }
    free(tx);
    free(ty);
    free(rows);
    free(line);
    if (ok) return dst;
    free(dst);
    return NULL;
}

ie_doc *ie_material_upscaled(const ie_doc *d, int scale, const uint8_t *const made[IE_CH_COUNT]) {
    const int sw = ie_doc_width(d), sh = ie_doc_height(d);
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE || scale < 1 || !ie_doc_size_ok((int64_t)sw * scale, (int64_t)sh * scale))
        return NULL;
    const int w = sw * scale, h = sh * scale;
    const ie_format fmt = ie_doc_format(d);
    const bool wrap = ie_doc_mode(d) == IE_CANVAS_WRAP;
    ie_doc *out = ie_doc_new(w, h);
    bool ok = out && (fmt == ie_doc_format(out) || ie_doc_set_format(out, fmt)) && ie_doc_set_wrap(out, wrap);
    if (ok && !ie_profile_same(ie_doc_profile(out), ie_doc_profile(d)))
        ok = ie_doc_assign_profile(out, ie_doc_profile(d));
    /* Colour on top, as it is what people look for first. */
    for (int c = IE_CH_COUNT - 1; ok && c >= 0; c--) {
        const ie_channel ch = (ie_channel)c;
        if (!ie_material_has_channel(d, ch)) continue;
        char name[IE_LAYER_NAME_MAX];
        ie_channel_layer_name(name, sizeof name, ch, "Upscaled");
        ie_doc_set_active(out, ie_doc_layer_count(out) - 1);
        if (made[c]) {
            /* A model knows nothing about directions. */
            uint8_t *unit = ch == IE_CH_NORMAL ? unit_normals(made[c], (size_t)w * (size_t)h) : NULL;
            const ie_generated g = { name, NULL, false, 0, 0, w, h, unit ? unit : made[c] };
            ok = (ch != IE_CH_NORMAL || unit) && ie_doc_add_generated(out, &g, 1, false, "Upscale");
            free(unit);
            continue;
        }
        ie_doc *view = view_of(d, ch);
        void *src = view ? malloc((size_t)sw * (size_t)sh * ie_format_bpp(fmt)) : NULL;
        void *big = src && ie_doc_flatten_px(view, fmt, src) ? resized(ch, fmt, src, sw, sh, w, h, wrap) : NULL;
        ok = big && ie_doc_add_image_layer_px(out, name, 0, 0, w, h, fmt, big);
        free(big);
        free(src);
        ie_doc_free(view);
    }
    for (int i = 0; ok && i < ie_doc_attachment_count(d); i++) {
        size_t n = 0;
        const char *name = ie_doc_attachment_name(d, i);
        const void *data = ie_doc_attachment(d, name, &n);
        ok = ie_doc_load_attachment(out, name, data, n);
    }
    ie_guide guides[IE_MAX_GUIDES];
    const int nguides = ie_doc_guides(d, guides, IE_MAX_GUIDES);
    for (int i = 0; i < nguides; i++) guides[i].at *= guides[i].vertical ? (double)w / sw : (double)h / sh;
    if (ok && nguides) ok = ie_doc_load_guides(out, guides, nguides);
    ie_doc *done = NULL;
    if (ok) {
        ie_doc_set_srgb_blending(out, ie_doc_srgb_blending(d));
        ie_doc_set_local_only(out, ie_doc_local_only(d));
        ie_doc_set_dpi(out, ie_doc_dpi(d));
        done = ie_doc_snapshot(out); /* without the history of putting it together */
        if (done) ie_doc_mark_unsaved(done);
    }
    ie_doc_free(out);
    return done;
}
