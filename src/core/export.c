/* SPDX-License-Identifier: MIT */
/* Channel packing, and KTX2 files written after the KTX 2.0 specification. */
#include "ie/ie_export.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Where each of R, G, B, A comes from. */
typedef struct pick {
    ie_channel ch;
    char from;
} pick; /* from: r g b a, i = 255 - r, 1 = 255 */
typedef struct recipe {
    const char *suffix;
    bool colour, flip_green;
    pick p[4];
    ie_channel needs[3];
} recipe;

#define SAME(c)                                                                                                        \
    {                                                                                                                  \
        { c, 'r' }, { c, 'g' }, { c, 'b' }, { c, 'a' }                                                                 \
    }
#define SOLID(c)                                                                                                       \
    {                                                                                                                  \
        { c, 'r' }, { c, 'g' }, { c, 'b' }, { c, '1' }                                                                 \
    }
#define ONLY(c)                                                                                                        \
    { c, c, c }
#define ORM                                                                                                            \
    {                                                                                                                  \
        { IE_CH_AO, 'r' }, { IE_CH_ROUGHNESS, 'r' }, { IE_CH_METALLIC, 'r' }, { IE_CH_AO, '1' }                        \
    }
#define ORM_NEEDS                                                                                                      \
    { IE_CH_AO, IE_CH_ROUGHNESS, IE_CH_METALLIC }

static const recipe GODOT[] = { { "_albedo", true, false, SAME(IE_CH_COLOUR), ONLY(IE_CH_COLOUR) },
                                { "_normal", false, false, SOLID(IE_CH_NORMAL), ONLY(IE_CH_NORMAL) },
                                { "_orm", false, false, ORM, ORM_NEEDS },
                                { "_emission", true, false, SOLID(IE_CH_EMISSIVE), ONLY(IE_CH_EMISSIVE) },
                                { "_height", false, false, SOLID(IE_CH_HEIGHT), ONLY(IE_CH_HEIGHT) } };
static const recipe UNREAL[] = { { "_BaseColor", true, false, SAME(IE_CH_COLOUR), ONLY(IE_CH_COLOUR) },
                                 { "_Normal", false, true, SOLID(IE_CH_NORMAL), ONLY(IE_CH_NORMAL) },
                                 { "_ORM", false, false, ORM, ORM_NEEDS },
                                 { "_Emissive", true, false, SOLID(IE_CH_EMISSIVE), ONLY(IE_CH_EMISSIVE) },
                                 { "_Height", false, false, SOLID(IE_CH_HEIGHT), ONLY(IE_CH_HEIGHT) } };
static const recipe UNITY[] = {
    { "_BaseMap", true, false, SAME(IE_CH_COLOUR), ONLY(IE_CH_COLOUR) },
    { "_Normal", false, false, SOLID(IE_CH_NORMAL), ONLY(IE_CH_NORMAL) },
    { "_MetallicSmoothness",
      false,
      false,
      { { IE_CH_METALLIC, 'r' }, { IE_CH_METALLIC, 'r' }, { IE_CH_METALLIC, 'r' }, { IE_CH_ROUGHNESS, 'i' } },
      { IE_CH_METALLIC, IE_CH_ROUGHNESS, IE_CH_ROUGHNESS } },
    { "_Occlusion", false, false, SOLID(IE_CH_AO), ONLY(IE_CH_AO) },
    { "_Emission", true, false, SOLID(IE_CH_EMISSIVE), ONLY(IE_CH_EMISSIVE) },
    { "_Height", false, false, SOLID(IE_CH_HEIGHT), ONLY(IE_CH_HEIGHT) }
};
static const recipe SEPARATE[] = { { "_colour", true, false, SAME(IE_CH_COLOUR), ONLY(IE_CH_COLOUR) },
                                   { "_normal", false, false, SOLID(IE_CH_NORMAL), ONLY(IE_CH_NORMAL) },
                                   { "_roughness", false, false, SOLID(IE_CH_ROUGHNESS), ONLY(IE_CH_ROUGHNESS) },
                                   { "_metallic", false, false, SOLID(IE_CH_METALLIC), ONLY(IE_CH_METALLIC) },
                                   { "_ao", false, false, SOLID(IE_CH_AO), ONLY(IE_CH_AO) },
                                   { "_height", false, false, SOLID(IE_CH_HEIGHT), ONLY(IE_CH_HEIGHT) },
                                   { "_emissive", true, false, SOLID(IE_CH_EMISSIVE), ONLY(IE_CH_EMISSIVE) },
                                   { "_texture1", false, false, SAME(IE_CH_TEXTURE1), ONLY(IE_CH_TEXTURE1) },
                                   { "_texture2", false, false, SAME(IE_CH_TEXTURE2), ONLY(IE_CH_TEXTURE2) },
                                   { "_texture3", false, false, SAME(IE_CH_TEXTURE3), ONLY(IE_CH_TEXTURE3) },
                                   { "_texture4", false, false, SAME(IE_CH_TEXTURE4), ONLY(IE_CH_TEXTURE4) } };

#define SET(name, r)                                                                                                   \
    { name, r, (int)(sizeof r / sizeof *r) }
static const struct {
    const char *name;
    const recipe *r;
    int n;
} PRESETS[IE_EXPORT_PRESET_COUNT] = { SET("Godot, glTF", GODOT), SET("Unreal Engine", UNREAL), SET("Unity", UNITY),
                                      SET("One file per channel", SEPARATE) };

static bool valid(ie_export_preset p) { return (int)p >= 0 && p < IE_EXPORT_PRESET_COUNT; }
const char *ie_export_preset_name(ie_export_preset p) { return valid(p) ? PRESETS[p].name : ""; }

int ie_export_list(const ie_doc *d, ie_export_preset p, ie_export_file *out, int cap) {
    int n = 0;
    for (int i = 0; valid(p) && i < PRESETS[p].n && n < cap; i++) {
        const recipe *r = &PRESETS[p].r[i];
        bool any = false;
        for (int k = 0; k < 3; k++) any = any || ie_material_has_channel(d, r->needs[k]);
        if (any) {
            out[n].suffix = r->suffix;
            out[n++].colour = r->colour;
        }
    }
    return n;
}

/* Part k of the packed picture from part s of a channel. */
static void take_part(ie_format fmt, void *out, int k, char from, const void *px, size_t n) {
    const size_t s = from == 'g' ? 1 : from == 'b' ? 2 : from == 'a' ? 3 : 0;
    if (fmt == IE_FMT_RGBA32F) {
        const float *f = (const float *)px;
        float *o = (float *)out + k;
        for (size_t i = 0; i < n; i++, o += 4) {
            const float v = from == '1' ? 1.0f : f[i * 4 + s];
            *o = from == 'i' ? 1.0f - v : v;
        }
        return;
    }
    const unsigned top = fmt == IE_FMT_RGBA16 ? 65535 : 255;
    for (size_t i = 0; i < n; i++) {
        const size_t o = i * 4 + (size_t)k, q = i * 4 + s;
        unsigned v = top;
        if (from != '1') v = fmt == IE_FMT_RGBA16 ? ((const uint16_t *)px)[q] : ((const uint8_t *)px)[q];
        if (from == 'i') v = top - v;
        if (fmt == IE_FMT_RGBA16)
            ((uint16_t *)out)[o] = (uint16_t)v;
        else
            ((uint8_t *)out)[o] = (uint8_t)v;
    }
}

bool ie_export_pixels(ie_doc *d, ie_export_preset p, const char *suffix, uint8_t *rgba) {
    return ie_export_pixels_px(d, p, suffix, IE_FMT_RGBA8, rgba);
}

bool ie_export_pixels_px(ie_doc *d, ie_export_preset p, const char *suffix, ie_format fmt, void *out) {
    const recipe *r = NULL;
    for (int i = 0; valid(p) && i < PRESETS[p].n; i++)
        if (!strcmp(PRESETS[p].r[i].suffix, suffix)) r = &PRESETS[p].r[i];
    if (!r || fmt == IE_FMT_A8) return false;
    const size_t n = (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d);
    void *px = malloc(n * ie_format_bpp(fmt));
    if (!px) return false;
    bool ok = true;
    for (int c = 0; ok && c < 4; c++) {
        /* Flatten each source channel once, for all the parts it gives. */
        bool seen = false;
        for (int k = 0; k < c; k++) seen = seen || r->p[k].ch == r->p[c].ch;
        if (seen) continue;
        ok = ie_material_flatten_px(d, r->p[c].ch, fmt, px);
        for (int k = c; ok && k < 4; k++)
            if (r->p[k].ch == r->p[c].ch) take_part(fmt, out, k, r->p[k].from, px, n);
    }
    /* 128 is flat, so that it stays 128 when turned over. */
    if (r->flip_green && fmt == IE_FMT_RGBA32F) {
        float *g = (float *)out + 1;
        for (size_t i = 0; i < n; i++, g += 4) *g = 256.0f / 255.0f - *g;
    } else if (r->flip_green && fmt == IE_FMT_RGBA16) {
        uint16_t *g = (uint16_t *)out + 1;
        for (size_t i = 0; i < n; i++, g += 4) *g = (uint16_t)(*g > 257 ? 65792 - *g : 65535);
    } else if (r->flip_green) {
        uint8_t *g = (uint8_t *)out + 1;
        for (size_t i = 0; i < n; i++, g += 4) *g = (uint8_t)(*g ? 256 - *g : 255);
    }
    free(px);
    return ok;
}

/* ---- KTX2 ---- */

static void put(uint8_t *p, uint64_t v, int n) {
    for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i));
}

/* Half the size in both directions, rounding down like graphics APIs do. */
static uint8_t *halve(const uint8_t *src, int w, int h, ie_channel ch, bool unit, int *ow, int *oh) {
    const float *lin = ie_channel_decode_table(ch);
    const uint8_t *enc = ie_channel_encode_table(ch);
    *ow = w > 1 ? w / 2 : 1;
    *oh = h > 1 ? h / 2 : 1;
    uint8_t *out = (uint8_t *)malloc((size_t)*ow * (size_t)*oh * 4);
    if (!out) return NULL;
    for (int y = 0; y < *oh; y++) {
        const int y0 = (int)((int64_t)y * h / *oh), y1 = (int)((int64_t)(y + 1) * h / *oh);
        for (int x = 0; x < *ow; x++) {
            const int x0 = (int)((int64_t)x * w / *ow), x1 = (int)((int64_t)(x + 1) * w / *ow);
            float c[3] = { 0, 0, 0 }, a = 0, plain[3] = { 0, 0, 0 }, n = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++, n += 1) {
                    const uint8_t *p = src + ((size_t)j * (size_t)w + (size_t)i) * 4;
                    a += p[3];
                    /* Colour under clear pixels must not leak in; packed numbers have no such alpha. */
                    for (int k = 0; k < 3; k++) {
                        c[k] += lin[p[k]] * p[3];
                        plain[k] += lin[p[k]];
                    }
                }
            uint8_t *o = out + ((size_t)y * (size_t)*ow + (size_t)x) * 4;
            float v[3];
            for (int k = 0; k < 3; k++) v[k] = ie_channel_is_colour(ch) && a > 0 ? c[k] / a : plain[k] / n;
            if (unit) {
                float q[3], l = 0;
                for (int k = 0; k < 3; k++) {
                    q[k] = v[k] * (255.0f / 127.0f) - 128.0f / 127.0f;
                    l += q[k] * q[k];
                }
                l = sqrtf(l);
                for (int k = 0; k < 3 && l > 1e-6f; k++) v[k] = (q[k] / l + 128.0f / 127.0f) * (127.0f / 255.0f);
            }
            for (int k = 0; k < 3; k++) o[k] = enc[(int)(fminf(fmaxf(v[k], 0), 1) * 65535.0f + 0.5f)];
            o[3] = (uint8_t)(a / n + 0.5f);
        }
    }
    return out;
}

bool ie_write_ktx2(const uint8_t *rgba, int w, int h, bool colour, bool normal_map, ie_buf *out) {
    enum { DFD = 4 + 24 + 4 * 16, HEAD = 80 };
    static const uint8_t ID[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
    int levels = 1;
    for (int s = w > h ? w : h; s > 1; s >>= 1) levels++;
    const size_t dfd_at = HEAD + (size_t)levels * 24, kv_at = dfd_at + DFD;
    static const char KV[] = "KTXwriter\0White Room";
    const size_t kv_len = (4 + sizeof KV + 3) & ~(size_t)3; /* with padding */
    uint8_t *head = (uint8_t *)calloc(kv_at + kv_len, 1), *mip[16] = { NULL };
    int mw[16], mh[16];
    if (!head || levels > 16) {
        free(head);
        return false;
    }
    bool ok = true;
    mw[0] = w;
    mh[0] = h;
    for (int i = 1; ok && i < levels; i++) {
        mip[i] = halve(i == 1 ? rgba : mip[i - 1], mw[i - 1], mh[i - 1], colour ? IE_CH_COLOUR : IE_CH_HEIGHT,
                       normal_map, &mw[i], &mh[i]);
        ok = mip[i] != NULL;
    }
    memcpy(head, ID, sizeof ID);
    put(head + 12, colour ? 43 : 37, 4); /* VK_FORMAT_R8G8B8A8_SRGB or _UNORM */
    put(head + 16, 1, 4);                /* type size */
    put(head + 20, (uint64_t)w, 4);
    put(head + 24, (uint64_t)h, 4);
    put(head + 36, 1, 4); /* faces */
    put(head + 40, (uint64_t)levels, 4);
    put(head + 48, dfd_at, 4);
    put(head + 52, DFD, 4);
    put(head + 56, kv_at, 4);
    put(head + 60, kv_len, 4);
    /* Khronos basic data format descriptor: four 8-bit channels. */
    uint8_t *d = head + dfd_at;
    put(d, DFD, 4);
    put(d + 8, 2, 2);
    put(d + 10, DFD - 4, 2); /* version, block size */
    d[12] = 1;
    d[13] = 1;
    d[14] = colour ? 2 : 1; /* RGBSDA, BT.709, sRGB or linear */
    d[20] = 4;              /* bytes per pixel */
    for (int c = 0; c < 4; c++) {
        uint8_t *s = d + 28 + c * 16;
        put(s, (uint64_t)c * 8, 2);
        s[2] = 7;
        s[3] = (uint8_t)(c == 3 ? 15 | (colour ? 0x10 : 0) : c); /* alpha is never curved */
        put(s + 12, 255, 4);
    }
    put(head + kv_at, sizeof KV, 4);
    memcpy(head + kv_at + 4, KV, sizeof KV);
    /* The smallest level comes first in the file. */
    size_t at = (kv_at + kv_len + 3) & ~(size_t)3;
    for (int i = levels - 1; i >= 0 && ok; i--) {
        const size_t n = (size_t)mw[i] * (size_t)mh[i] * 4;
        put(head + HEAD + i * 24, at, 8);
        put(head + HEAD + i * 24 + 8, n, 8);
        put(head + HEAD + i * 24 + 16, n, 8);
        at += n;
    }
    if (ok) {
        static const uint8_t zero[4];
        const size_t start = out->len;
        ie_buf_append(out, head, kv_at + kv_len);
        ie_buf_append(out, zero, (4 - (out->len - start) % 4) % 4);
        for (int i = levels - 1; i >= 0; i--) ie_buf_append(out, i ? mip[i] : rgba, (size_t)mw[i] * (size_t)mh[i] * 4);
    }
    for (int i = 1; i < 16; i++) free(mip[i]);
    free(head);
    return ok && !out->failed;
}
