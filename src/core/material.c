/* SPDX-License-Identifier: MIT */
/* Texture channels and the dense textures made from them. */
#include "ie/ie_material.h"
#include "ie/ie_doc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *tag, *label; bool colour; uint8_t def[4]; } CH[IE_CH_COUNT] = {
    { "",          "Colour",            true,  { 255, 255, 255, 255 } },
    { "normal",    "Normal",            false, { 128, 128, 255, 255 } },
    { "roughness", "Roughness",         false, { 128, 128, 128, 255 } },
    { "metallic",  "Metallic",          false, { 0, 0, 0, 255 } },
    { "ao",        "Ambient occlusion", false, { 255, 255, 255, 255 } },
    { "height",    "Height",            false, { 128, 128, 128, 255 } },
    { "emissive",  "Emissive",          true,  { 0, 0, 0, 255 } },
    { "texture1",  "Texture 1",         false, { 0, 0, 0, 255 } },
    { "texture2",  "Texture 2",         false, { 0, 0, 0, 255 } },
    { "texture3",  "Texture 3",         false, { 0, 0, 0, 255 } },
    { "texture4",  "Texture 4",         false, { 0, 0, 0, 255 } },
};

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* Length of the tag with its brackets, 0 when there is none we know. */
static size_t find_tag(const char *name, ie_channel *ch) {
    *ch = IE_CH_COLOUR;
    if (!name || name[0] != '[') return 0;
    const char *end = strchr(name, ']');
    if (!end) return 0;
    const size_t n = (size_t)(end - name) - 1;
    for (int c = 1; c < IE_CH_COUNT; c++) {
        if (strlen(CH[c].tag) != n) continue;
        size_t i = 0;
        while (i < n && lower(name[1 + i]) == CH[c].tag[i]) i++;
        if (i == n) { *ch = (ie_channel)c; return n + 2; }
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
    name += find_tag(name, &ch);
    if (ch != IE_CH_COLOUR) while (*name == ' ') name++;
    return name;
}

void ie_channel_layer_name(char *out, size_t cap, ie_channel ch, const char *name) {
    const char *plain = ie_channel_plain_name(name);
    if (!known(ch) || ch == IE_CH_COLOUR) snprintf(out, cap, "%s", plain);
    else snprintf(out, cap, "[%s] %s", CH[ch].tag, plain);
}

const char *ie_channel_label(ie_channel ch) { return known(ch) ? CH[ch].label : ""; }
bool ie_channel_is_colour(ie_channel ch) { return known(ch) && CH[ch].colour; }
void ie_channel_default(ie_channel ch, uint8_t rgba[4]) { memcpy(rgba, CH[known(ch) ? ch : 0].def, 4); }

const float *ie_channel_decode_table(ie_channel ch) {
    static float plain[256];
    if (ie_channel_is_colour(ch)) return ie_srgb8_to_linear_table();
    if (plain[255] == 0.0f) for (int i = 0; i < 256; i++) plain[i] = (float)i / 255.0f;
    return plain;
}

const uint8_t *ie_channel_encode_table(ie_channel ch) {
    static uint8_t plain[65536];
    if (ie_channel_is_colour(ch)) return ie_linear_to_srgb8_table();
    if (plain[65535] == 0) for (int i = 0; i < 65536; i++) plain[i] = (uint8_t)((i + 128) / 257);
    return plain;
}

void ie_channel_to_f32(ie_channel ch, float *dst, const uint8_t *src, size_t n) {
    if (ie_channel_is_colour(ch)) { ie_rgba8_to_f32(dst, src, n); return; }
    for (size_t i = 0; i < n; i++, dst += 4, src += 4) {
        const float a = (float)src[3] / 255.0f, k = a / 255.0f;
        for (int c = 0; c < 3; c++) dst[c] = (float)src[c] * k;
        dst[3] = a;
    }
}

void ie_channel_from_f32(ie_channel ch, uint8_t *dst, const float *src, size_t n) {
    if (ie_channel_is_colour(ch)) { ie_f32_to_rgba8(dst, src, n); return; }
    for (size_t i = 0; i < n; i++, dst += 4, src += 4) {
        const float a = src[3];
        if (!(a > 0.0f)) { memset(dst, 0, 4); continue; }
        for (int c = 0; c < 3; c++) {
            const float v = src[c] / a;
            dst[c] = (uint8_t)((v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f) * 255.0f + 0.5f);
        }
        dst[3] = (uint8_t)((a < 1.0f ? a : 1.0f) * 255.0f + 0.5f);
    }
}

/* ---- textures ---- */

struct ie_material {
    int       docw, doch, shift;    /* texture = document >> shift, rounded up */
    int       w, h, nx, ny;
    uint32_t *seen;                 /* document tile versions */
    uint8_t  *px[IE_CH_COUNT];
    int       dirty[IE_CH_COUNT][4];/* x0 y0 x1 y1, empty when x0 >= x1 */
    bool      present[IE_CH_COUNT];
    int       cursor;
};

static bool layer_counts(const ie_layer_props *p, ie_channel ch) {
    return p->visible && p->opacity > 0.0f && ie_channel_of_layer(p->name) == ch;
}

bool ie_material_has_channel(const ie_doc *d, ie_channel ch) {
    for (int i = 0; i < ie_doc_layer_count(d); i++) if (layer_counts(ie_doc_layer(d, i), ch)) return true;
    return false;
}

/* One document tile of one channel, over the channel's default. The colour
 * channel keeps its transparency, which shaders can use for cut-outs. */
static void flatten_tile(const ie_doc *d, ie_channel ch, int tx, int ty, uint8_t *out) {
    const ie_tile_key k = ie_key(0, tx, ty);
    float acc[IE_TILE_SIZE * 4], src[IE_TILE_SIZE * 4], def[4];
    uint8_t def8[4];
    ie_channel_default(ch, def8);
    ie_channel_to_f32(ch, def, def8, 1);
    for (size_t y = 0; y < IE_TILE_SIZE; y++) {
        const size_t row = y * IE_TILE_SIZE * 4;
        if (ch == IE_CH_COLOUR) memset(acc, 0, sizeof acc);
        else for (size_t x = 0; x < IE_TILE_SIZE; x++) memcpy(acc + x * 4, def, sizeof def);
        for (int i = 0; i < ie_doc_layer_count(d); i++) {
            const ie_layer_props *p = ie_doc_layer(d, i);
            if (!layer_counts(p, ch)) continue;
            const ie_tile *t = ie_tile_store_get(ie_doc_layer_store(d, i), k);
            if (!t) continue;
            ie_channel_to_f32(ch, src, (const uint8_t *)ie_tile_data(t) + row, IE_TILE_SIZE);
            ie_composite_span(acc, src, IE_TILE_SIZE, p->blend, p->opacity);
        }
        ie_channel_from_f32(ch, out + row, acc, IE_TILE_SIZE);
    }
}

ie_material *ie_material_new(const ie_doc *d, int max_side) {
    ie_material *m = (ie_material *)calloc(1, sizeof *m);
    if (!m) return NULL;
    m->docw = ie_doc_width(d); m->doch = ie_doc_height(d);
    const int side = m->docw > m->doch ? m->docw : m->doch;
    while (((side + (1 << m->shift) - 1) >> m->shift) > max_side && m->shift < 8) m->shift++;
    m->w = (m->docw + (1 << m->shift) - 1) >> m->shift;
    m->h = (m->doch + (1 << m->shift) - 1) >> m->shift;
    m->nx = (m->docw + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    m->ny = (m->doch + IE_TILE_SIZE - 1) / IE_TILE_SIZE;
    m->seen = (uint32_t *)calloc((size_t)m->nx * (size_t)m->ny, sizeof(uint32_t));
    if (!m->seen) { free(m); return NULL; }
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
    int cw = m->docw - tx * IE_TILE_SIZE, chh = m->doch - ty * IE_TILE_SIZE;     /* used part */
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
                        for (int c = 0; c < 4; c++) sum[c] += tile[((size_t)j * IE_TILE_SIZE + (size_t)i) * 4 + (size_t)c];
                for (int c = 0; c < 4; c++) row[x * 4 + c] = (uint8_t)((sum[c] + n / 2) / n);
            }
            src = row;
        }
        uint8_t *dst = m->px[ch] + ((size_t)(oy + y) * (size_t)m->w + (size_t)ox) * 4;
        if (memcmp(dst, src, (size_t)tw * 4) != 0) { memcpy(dst, src, (size_t)tw * 4); changed = true; }
    }
    if (!changed) return;
    int *r = m->dirty[ch];
    if (r[0] >= r[2]) { r[0] = ox; r[1] = oy; r[2] = ox + tw; r[3] = oy + th; return; }
    if (ox < r[0]) r[0] = ox;
    if (oy < r[1]) r[1] = oy;
    if (ox + tw > r[2]) r[2] = ox + tw;
    if (oy + th > r[3]) r[3] = oy + th;
}

bool ie_material_update(ie_material *m, const ie_doc *d, int max_tiles) {
    if (ie_doc_width(d) != m->docw || ie_doc_height(d) != m->doch) return false;
    const size_t n = (size_t)m->nx * (size_t)m->ny;
    for (int c = 0; c < IE_CH_COUNT; c++) {
        const bool has = ie_material_has_channel(d, (ie_channel)c);
        if (has && !m->present[c]) {
            const size_t bytes = (size_t)m->w * (size_t)m->h * 4;
            m->px[c] = (uint8_t *)malloc(bytes);
            if (!m->px[c]) continue;                     /* shown as if it had no layers */
            uint8_t def[4];
            ie_channel_default((ie_channel)c, def);
            if (c == IE_CH_COLOUR) memset(def, 0, 4);
            for (size_t i = 0; i < bytes; i += 4) memcpy(m->px[c] + i, def, 4);
            m->present[c] = true;
            m->dirty[c][0] = m->dirty[c][1] = 0;
            m->dirty[c][2] = m->w; m->dirty[c][3] = m->h;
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
        if (max_tiles-- <= 0) { m->cursor = (int)at; more = true; break; }
        if (!tile && !(tile = (uint8_t *)malloc(IE_TILE_PIXELS * 4))) { more = true; break; }
        for (int c = 0; c < IE_CH_COUNT; c++) {
            if (!m->present[c]) continue;
            flatten_tile(d, (ie_channel)c, tx, ty, tile);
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
    r->x = q[0]; r->y = q[1]; r->w = q[2] - q[0]; r->h = q[3] - q[1];
    q[0] = q[2] = 0;
    return true;
}

bool ie_material_flatten(const ie_doc *d, ie_channel ch, uint8_t *rgba) {
    uint8_t *tile = (uint8_t *)malloc(IE_TILE_PIXELS * 4);
    if (!tile) return false;
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    for (int ty = 0; ty * IE_TILE_SIZE < h; ty++) {
        for (int tx = 0; tx * IE_TILE_SIZE < w; tx++) {
            flatten_tile(d, ch, tx, ty, tile);
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int cw = w - ox < IE_TILE_SIZE ? w - ox : IE_TILE_SIZE;
            for (int y = 0; y < IE_TILE_SIZE && oy + y < h; y++)
                memcpy(rgba + ((size_t)(oy + y) * (size_t)w + (size_t)ox) * 4,
                       tile + (size_t)y * IE_TILE_SIZE * 4, (size_t)cw * 4);
        }
    }
    free(tile);
    return true;
}
