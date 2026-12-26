/* SPDX-License-Identifier: MIT */
/* Texture channels and the dense textures made from them. */
#include "doc_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *tag, *label;
    bool colour;
    uint8_t def[4];
} CH[IE_CH_COUNT] = {
    { "colour", "Colour", true, { 255, 255, 255, 255 } },         { "normal", "Normal", false, { 128, 128, 255, 255 } },
    { "roughness", "Roughness", false, { 128, 128, 128, 255 } },  { "metallic", "Metallic", false, { 0, 0, 0, 255 } },
    { "ao", "Ambient occlusion", false, { 255, 255, 255, 255 } }, { "height", "Height", false, { 128, 128, 128, 255 } },
    { "emissive", "Emissive", true, { 0, 0, 0, 255 } },           { "texture1", "Texture 1", false, { 0, 0, 0, 255 } },
    { "texture2", "Texture 2", false, { 0, 0, 0, 255 } },         { "texture3", "Texture 3", false, { 0, 0, 0, 255 } },
    { "texture4", "Texture 4", false, { 0, 0, 0, 255 } },
};

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* Length of the tag with its brackets, 0 when there is none we know. */
static size_t find_tag(const char *name, ie_channel *ch) {
    *ch = IE_CH_COLOUR;
    if (!name || name[0] != '[') return 0;
    const char *end = strchr(name, ']');
    if (!end) return 0;
    const size_t n = (size_t)(end - name) - 1;
    for (int c = 0; c < IE_CH_COUNT; c++) {
        if (strlen(CH[c].tag) != n) continue;
        size_t i = 0;
        while (i < n && lower(name[1 + i]) == CH[c].tag[i]) i++;
        if (i == n) {
            *ch = (ie_channel)c;
            return n + 2;
        }
    }
    return 0;
}

static bool known(ie_channel ch) { return (int)ch >= 0 && ch < IE_CH_COUNT; }

ie_channel ie_channel_of_layer(const char *name) {
    ie_channel ch;
    (void)find_tag(name, &ch);
    return ch;
}

const char *ie_channel_plain_name(const char *name) {
    ie_channel ch;
    const size_t n = find_tag(name, &ch);
    name += n;
    if (n)
        while (*name == ' ') name++;
    return name;
}

void ie_channel_layer_name(char *out, size_t cap, ie_channel ch, const char *name) {
    const char *plain = ie_channel_plain_name(name);
    if (!known(ch) || ch == IE_CH_COLOUR)
        snprintf(out, cap, "%s", plain);
    else
        snprintf(out, cap, "[%s] %s", CH[ch].tag, plain);
}

const char *ie_channel_label(ie_channel ch) { return known(ch) ? CH[ch].label : ""; }
bool ie_channel_is_colour(ie_channel ch) { return known(ch) && CH[ch].colour; }
void ie_channel_default(ie_channel ch, uint8_t rgba[4]) { memcpy(rgba, CH[known(ch) ? ch : 0].def, 4); }

const float *ie_channel_decode_table(ie_channel ch) {
    static float plain[256];
    if (ie_channel_is_colour(ch)) return ie_srgb8_to_linear_table();
    if (plain[255] == 0.0f)
        for (int i = 0; i < 256; i++) plain[i] = (float)i / 255.0f;
    return plain;
}

const uint8_t *ie_channel_encode_table(ie_channel ch) {
    static uint8_t plain[65536];
    if (ie_channel_is_colour(ch)) return ie_linear_to_srgb8_table();
    if (plain[65535] == 0)
        for (int i = 0; i < 65536; i++) plain[i] = (uint8_t)((i + 128) / 257);
    return plain;
}

void ie_channel_to_f32(ie_channel ch, float *dst, const uint8_t *src, size_t n) {
    if (ie_channel_is_colour(ch)) {
        ie_rgba8_to_f32(dst, src, n);
        return;
    }
    for (size_t i = 0; i < n; i++, dst += 4, src += 4) {
        const float a = (float)src[3] / 255.0f, k = a / 255.0f;
        for (int c = 0; c < 3; c++) dst[c] = (float)src[c] * k;
        dst[3] = a;
    }
}

void ie_channel_from_f32(ie_channel ch, uint8_t *dst, const float *src, size_t n) {
    if (ie_channel_is_colour(ch)) {
        ie_f32_to_rgba8(dst, src, n);
        return;
    }
    for (size_t i = 0; i < n; i++, dst += 4, src += 4) {
        const float a = src[3];
        if (!(a > 0.0f)) {
            memset(dst, 0, 4);
            continue;
        }
        for (int c = 0; c < 3; c++) {
            const float v = src[c] / a;
            dst[c] = (uint8_t)((v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f) * 255.0f + 0.5f);
        }
        dst[3] = (uint8_t)((a < 1.0f ? a : 1.0f) * 255.0f + 0.5f);
    }
}

static void load_f32(bool colour, float *dst, const float *s, size_t n) {
    if (colour) {
        ie_rgba32f_to_linear(dst, s, n);
        return;
    }
    for (size_t i = 0; i < n; i++, dst += 4, s += 4) {
        const float a = s[3];
        for (int c = 0; c < 3; c++) dst[c] = a > 0.0f ? s[c] * a : 0.0f;
        dst[3] = a;
    }
}

static void store_f32(bool colour, float *o, const float *src, size_t n) {
    if (colour) {
        ie_linear_to_rgba32f(o, src, n);
        return;
    }
    for (size_t i = 0; i < n; i++, o += 4, src += 4) {
        const float a = src[3];
        if (!(a > 0.0f)) {
            memset(o, 0, 4 * sizeof *o);
            continue;
        }
        for (int c = 0; c < 3; c++) {
            const float v = src[c] / a;
            /* A NaN fails both comparisons and becomes 0. */
            o[c] = v > -IE_F32_MOST ? (v < IE_F32_MOST ? v : IE_F32_MOST) : v < 0.0f ? -IE_F32_MOST : 0.0f;
        }
        o[3] = a < 1.0f ? a : 1.0f;
    }
}

void ie_channel_load(ie_channel ch, ie_format fmt, float *dst, const void *src, size_t n) {
    if (fmt == IE_FMT_RGBA32F) {
        load_f32(ie_channel_is_colour(ch), dst, (const float *)src, n);
        return;
    }
    if (fmt != IE_FMT_RGBA16) {
        ie_channel_to_f32(ch, dst, (const uint8_t *)src, n);
        return;
    }
    const uint16_t *s = (const uint16_t *)src;
    const float *lin = ie_channel_is_colour(ch) ? ie_srgb16_to_linear_table() : NULL;
    for (size_t i = 0; i < n; i++, dst += 4, s += 4) {
        const float a = (float)s[3] / 65535.0f;
        for (int c = 0; c < 3; c++) dst[c] = (lin ? lin[s[c]] : (float)s[c] / 65535.0f) * a;
        dst[3] = a;
    }
}

void ie_channel_store(ie_channel ch, ie_format fmt, void *dst, const float *src, size_t n) {
    if (fmt == IE_FMT_RGBA32F) {
        store_f32(ie_channel_is_colour(ch), (float *)dst, src, n);
        return;
    }
    if (fmt != IE_FMT_RGBA16) {
        ie_channel_from_f32(ch, (uint8_t *)dst, src, n);
        return;
    }
    uint16_t *o = (uint16_t *)dst;
    const bool colour = ie_channel_is_colour(ch);
    for (size_t i = 0; i < n; i++, o += 4, src += 4) {
        const float a = src[3] < 1.0f ? src[3] : 1.0f;
        const uint16_t oa = a > 0.0f ? (uint16_t)(a * 65535.0f + 0.5f) : 0;
        if (!oa) {
            memset(o, 0, 8);
            continue;
        }
        for (int c = 0; c < 3; c++) {
            const float v = src[c] / src[3];
            o[c] = colour ? ie_linear_to_srgb16(v)
                          : (uint16_t)((v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f) * 65535.0f + 0.5f);
        }
        o[3] = oa;
    }
}

/* ---- textures ---- */

struct ie_material {
    int docw, doch, shift; /* texture = document >> shift, rounded up */
    int w, h, nx, ny;
    uint32_t *seen; /* document tile versions */
    uint8_t *px[IE_CH_COUNT];
    int dirty[IE_CH_COUNT][4]; /* x0 y0 x1 y1, empty when x0 >= x1 */
    bool present[IE_CH_COUNT];
    int cursor;
};

bool ie_material_has_channel(const ie_doc *d, ie_channel ch) {
    int hidden = IE_DOC_MAX_DEPTH + 1; /* inside a hidden group while deeper than this */
    for (int i = d->list.count - 1; i >= 0; i--) {
        const layer_item *it = &d->list.items[i];
        if (it->depth > hidden) continue;
        hidden = IE_DOC_MAX_DEPTH + 1;
        const bool on = it->props.visible && it->props.opacity > 0.0f;
        if (it->kind == IE_LAYER_GROUP) {
            if (!on) hidden = it->depth;
            continue;
        }
        if (on && it->kind != IE_LAYER_ADJUST && ie_doc_layer_channel(d, i) == ch) return true;
    }
    return false;
}

/* One document tile of one channel, over the channel's default. The colour
 * channel keeps its transparency, which shaders can use for cut-outs. */
static void flatten_tile(ie_doc *d, ie_channel ch, int tx, int ty, ie_format fmt, void *out) {
    if (!d->list.count || !doc_compose(d, 0, d->list.count, ie_key(0, tx, ty), true, ch, ch != IE_CH_COLOUR, fmt, out))
        memset(out, 0, IE_TILE_PIXELS * ie_format_bpp(fmt));
    else if (doc_managed(d, ch)) { /* textures are sRGB for everyone */
        const size_t row = IE_TILE_SIZE * ie_format_bpp(fmt);
        float line[IE_TILE_SIZE * 4];
        for (int y = 0; y < IE_TILE_SIZE; y++) {
            uint8_t *o = (uint8_t *)out + (size_t)y * row;
            memcpy(line, o, row);
            doc_out_srgb(d, ch, fmt, o, fmt, line, IE_TILE_SIZE, 0, y);
        }
    }
}

ie_material *ie_material_new(const ie_doc *d, int max_side) {
    ie_material *m = (ie_material *)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->docw = ie_doc_width(d);
    m->doch = ie_doc_height(d);
    const int side = m->docw > m->doch ? m->docw : m->doch;
    while (((side + (1 << m->shift) - 1) >> m->shift) > max_side && m->shift < 8) m->shift++;
    m->w = (m->docw + (1 << m->shift) - 1) >> m->shift;
    m->h = (m->doch + (1 << m->shift) - 1) >> m->shift;
    m->nx = (m->docw + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    m->ny = (m->doch + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    m->seen = (uint32_t *)calloc((size_t)m->nx * (size_t)m->ny, sizeof(uint32_t));
    if (!m->seen) {
        free(m);
        return NULL;
    }
    return m;
}

void ie_material_free(ie_material *m) {
    if (!m) return;
    for (int c = 0; c < IE_CH_COUNT; c++) free(m->px[c]);
    free(m->seen);
    free(m);
}

int ie_material_width(const ie_material *m) { return m->w; }
int ie_material_height(const ie_material *m) { return m->h; }
const uint8_t *ie_material_pixels(const ie_material *m, ie_channel ch) { return m->present[ch] ? m->px[ch] : NULL; }

static void put_tile(ie_material *m, ie_channel ch, int tx, int ty, const uint8_t *tile) {
    const int s = m->shift, step = 1 << s, side = IE_TILE_SIZE >> s;
    const int ox = tx * side, oy = ty * side;
    int cw = m->docw - tx * IE_TILE_SIZE, chh = m->doch - ty * IE_TILE_SIZE; /* used part */
    if (cw > IE_TILE_SIZE) cw = IE_TILE_SIZE;
    if (chh > IE_TILE_SIZE) chh = IE_TILE_SIZE;
    const int tw = (cw + step - 1) >> s, th = (chh + step - 1) >> s;
    uint8_t row[IE_TILE_SIZE * 4];
    bool changed = false;
    for (int y = 0; y < th; y++) {
        const uint8_t *src = tile + (size_t)y * IE_TILE_SIZE * 4;
        if (s) {
            for (int x = 0; x < tw; x++) {
                unsigned sum[4] = { 0, 0, 0, 0 }, n = 0;
                for (int j = y << s; j < (y + 1) << s && j < chh; j++)
                    for (int i = x << s; i < (x + 1) << s && i < cw; i++, n++)
                        for (int c = 0; c < 4; c++)
                            sum[c] += tile[((size_t)j * IE_TILE_SIZE + (size_t)i) * 4 + (size_t)c];
                for (int c = 0; c < 4; c++) row[x * 4 + c] = (uint8_t)((sum[c] + n / 2) / n);
            }
            src = row;
        }
        uint8_t *dst = m->px[ch] + ((size_t)(oy + y) * (size_t)m->w + (size_t)ox) * 4;
        if (memcmp(dst, src, (size_t)tw * 4) != 0) {
            memcpy(dst, src, (size_t)tw * 4);
            changed = true;
        }
    }
    if (!changed) return;
    int *r = m->dirty[ch];
    if (r[0] >= r[2]) {
        r[0] = ox;
        r[1] = oy;
        r[2] = ox + tw;
        r[3] = oy + th;
        return;
    }
    if (ox < r[0]) r[0] = ox;
    if (oy < r[1]) r[1] = oy;
    if (ox + tw > r[2]) r[2] = ox + tw;
    if (oy + th > r[3]) r[3] = oy + th;
}

bool ie_material_update(ie_material *m, ie_doc *d, int max_tiles) {
    if (ie_doc_width(d) != m->docw || ie_doc_height(d) != m->doch) return false;
    const size_t n = (size_t)m->nx * (size_t)m->ny;
    for (int c = 0; c < IE_CH_COUNT; c++) {
        const bool has = ie_material_has_channel(d, (ie_channel)c);
        if (has && !m->present[c]) {
            const size_t bytes = (size_t)m->w * (size_t)m->h * 4;
            m->px[c] = (uint8_t *)malloc(bytes);
            if (!m->px[c]) continue; /* shown as if it had no layers */
            uint8_t def[4];
            ie_channel_default((ie_channel)c, def);
            if (c == IE_CH_COLOUR) memset(def, 0, 4);
            for (size_t i = 0; i < bytes; i += 4) memcpy(m->px[c] + i, def, 4);
            m->present[c] = true;
            m->dirty[c][0] = m->dirty[c][1] = 0;
            m->dirty[c][2] = m->w;
            m->dirty[c][3] = m->h;
            memset(m->seen, 0, n * sizeof *m->seen);
        } else if (!has && m->present[c]) {
            free(m->px[c]);
            m->px[c] = NULL;
            m->present[c] = false;
        }
    }
    uint8_t *tile = NULL;
    bool more = false;
    for (size_t i = 0; i < n; i++) {
        /* Go on where the last call stopped, so that no area starves. */
        const size_t at = ((size_t)m->cursor + i) % n;
        const int tx = (int)(at % (size_t)m->nx), ty = (int)(at / (size_t)m->nx);
        const uint32_t v = ie_doc_view_version(d, 0, tx, ty);
        if (m->seen[at] == v) continue;
        if (max_tiles-- <= 0) {
            m->cursor = (int)at;
            more = true;
            break;
        }
        if (!tile && !(tile = (uint8_t *)malloc(IE_TILE_PIXELS * 4))) {
            more = true;
            break;
        }
        for (int c = 0; c < IE_CH_COUNT; c++) {
            if (!m->present[c]) continue;
            flatten_tile(d, (ie_channel)c, tx, ty, IE_FMT_RGBA8, tile);
            put_tile(m, (ie_channel)c, tx, ty, tile);
        }
        m->seen[at] = v;
    }
    free(tile);
    return more;
}

bool ie_material_take_dirty(ie_material *m, ie_channel ch, ie_mat_rect *r) {
    int *q = m->dirty[ch];
    if (!m->present[ch] || q[0] >= q[2]) return false;
    r->x = q[0];
    r->y = q[1];
    r->w = q[2] - q[0];
    r->h = q[3] - q[1];
    q[0] = q[2] = 0;
    return true;
}

bool ie_material_flatten(ie_doc *d, ie_channel ch, uint8_t *rgba) {
    return ie_material_flatten_px(d, ch, IE_FMT_RGBA8, rgba);
}

bool ie_material_flatten_px(ie_doc *d, ie_channel ch, ie_format fmt, void *px) {
    const size_t bpp = ie_format_bpp(fmt);
    uint8_t *tile = (uint8_t *)malloc(IE_TILE_PIXELS * bpp);
    if (!tile) return false;
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    for (int ty = 0; ty * IE_TILE_SIZE < h; ty++) {
        for (int tx = 0; tx * IE_TILE_SIZE < w; tx++) {
            flatten_tile(d, ch, tx, ty, fmt, tile);
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int cw = w - ox < IE_TILE_SIZE ? w - ox : IE_TILE_SIZE;
            for (int y = 0; y < IE_TILE_SIZE && oy + y < h; y++)
                memcpy((uint8_t *)px + ((size_t)(oy + y) * (size_t)w + (size_t)ox) * bpp,
                       tile + (size_t)y * IE_TILE_SIZE * bpp, (size_t)cw * bpp);
        }
    }
    free(tile);
    return true;
}
