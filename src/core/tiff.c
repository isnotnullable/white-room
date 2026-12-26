/* SPDX-License-Identifier: MIT */
/* TIFF. Sources: the TIFF 6.0 specification (Aldus/Adobe, 1992), its technical
 * notes on JPEG and on the floating point predictor (Adobe), and the published
 * layout of BigTIFF. Deflate and JPEG data go through stb_image. */
#include "formats.h"
#include "ccitt.h"
#include "deflate.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"

/* ---- the tag structure, also used by raw photos and EXIF ---- */

static uint64_t get(const tiff_file *t, size_t at, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | t->d[at + (size_t)(t->le ? n - 1 - i : i)];
    return v;
}

bool tiff_open(tiff_file *t, const uint8_t *d, size_t n) {
    memset(t, 0, sizeof *t);
    if (n < 16 || !((d[0] == 'I' && d[1] == 'I') || (d[0] == 'M' && d[1] == 'M'))) return false;
    t->d = d;
    t->n = n;
    t->le = d[0] == 'I';
    const uint64_t magic = get(t, 2, 2);
    t->big = magic == 43;
    t->first = t->big ? get(t, 8, 8) : get(t, 4, 4);
    return true; /* some cameras use a magic number of their own */
}

static int type_size(unsigned type) {
    static const uint8_t S[19] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4, 0, 0, 8, 8, 8 };
    return type < 19 ? S[type] : 0;
}

bool tiff_read_ifd(const tiff_file *t, uint64_t off, tiff_ifd *ifd) {
    ifd->n = 0;
    ifd->next = 0;
    const size_t head = t->big ? 8 : 2, entry = t->big ? 20 : 12, inl = t->big ? 8 : 4;
    if (off < 8 || off > t->n || t->n - off < head) return false;
    const uint64_t count = get(t, (size_t)off, (int)head);
    size_t p = (size_t)off + head;
    if (count == 0 || count > 65535 || (t->n - p) / entry < count) return false;
    for (uint64_t i = 0; i < count; i++, p += entry) {
        tiff_tag g;
        g.id = (uint16_t)get(t, p, 2);
        g.type = (uint16_t)get(t, p + 2, 2);
        g.count = get(t, p + 4, t->big ? 8 : 4);
        const uint64_t size = (uint64_t)type_size(g.type);
        if (!size || !g.count || g.count > t->n / size) continue;
        const size_t val = p + entry - inl;
        const uint64_t at = g.count * size <= inl ? val : get(t, val, (int)inl);
        if (at > t->n || t->n - at < g.count * size) continue;
        g.at = (size_t)at;
        if (ifd->n < TIFF_TAGS_MAX) ifd->tag[ifd->n++] = g;
    }
    if (t->n - p >= inl) ifd->next = get(t, p, (int)inl);
    return ifd->n > 0;
}

const tiff_tag *tiff_find(const tiff_ifd *ifd, unsigned id) {
    for (int i = 0; i < ifd->n; i++)
        if (ifd->tag[i].id == id) return &ifd->tag[i];
    return NULL;
}

double tiff_num(const tiff_file *t, const tiff_tag *g, uint64_t i, double def) {
    if (!g || i >= g->count) return def;
    const size_t p = g->at + (size_t)i * (size_t)type_size(g->type);
    switch (g->type) {
    case 1:
    case 2:
    case 7: return t->d[p];
    case 6: return (int8_t)t->d[p];
    case 3: return (double)get(t, p, 2);
    case 8: return (int16_t)get(t, p, 2);
    case 4:
    case 13: return (double)get(t, p, 4);
    case 9: return (int32_t)get(t, p, 4);
    case 5: {
        const double b = (double)get(t, p + 4, 4);
        return b != 0 ? (double)get(t, p, 4) / b : def;
    }
    case 10: {
        const double b = (int32_t)get(t, p + 4, 4);
        return b != 0 ? (int32_t)get(t, p, 4) / b : def;
    }
    case 11: {
        const uint32_t u = (uint32_t)get(t, p, 4);
        float f;
        memcpy(&f, &u, 4);
        return fmt_finite(f) ? (double)f : def;
    }
    case 12: {
        const uint64_t u = get(t, p, 8);
        double f;
        memcpy(&f, &u, 8);
        return fmt_finite(f) ? f : def;
    }
    case 16:
    case 18: return (double)get(t, p, 8);
    case 17: return (double)(int64_t)get(t, p, 8);
    default: return def;
    }
}

uint64_t tiff_int(const tiff_file *t, const tiff_ifd *ifd, unsigned id, uint64_t i, uint64_t def) {
    const double v = tiff_num(t, tiff_find(ifd, id), i, -1);
    return v >= 0 && v < 9e18 ? (uint64_t)v : def;
}

/* ---- strips and tiles ---- */

bool tiff_get_layout(const tiff_file *t, const tiff_ifd *ifd, tiff_layout *l, fmt_err e) {
    memset(l, 0, sizeof *l);
    l->w = tiff_int(t, ifd, 256, 0, 0);
    l->h = tiff_int(t, ifd, 257, 0, 0);
    if (!l->w || !l->h || l->w > INT_MAX || l->h > INT_MAX)
        return fmt_fail(e, "The TIFF image is damaged: it has no size.");
    l->comp = (unsigned)tiff_int(t, ifd, 259, 0, 1);
    l->bps = (unsigned)tiff_int(t, ifd, 258, 0, 1);
    l->spp = (unsigned)tiff_int(t, ifd, 277, 0, 1);
    l->pred = (unsigned)tiff_int(t, ifd, 317, 0, 1);
    l->photo = (unsigned)tiff_int(t, ifd, 262, 0, l->spp >= 3 ? 2 : 1);
    l->fill = (unsigned)tiff_int(t, ifd, 266, 0, 1);
    l->sample = (unsigned)tiff_int(t, ifd, 339, 0, 1);
    l->t4 = (uint32_t)tiff_int(t, ifd, 292, 0, 0);
    l->planar = tiff_int(t, ifd, 284, 0, 1) == 2 && l->spp > 1;
    l->yuv = l->photo == 6;
    l->sub_x = l->sub_y = 1;
    if (l->photo == 6 && l->comp != 7) {
        l->sub_x = (unsigned)tiff_int(t, ifd, 530, 0, 2);
        l->sub_y = (unsigned)tiff_int(t, ifd, 530, 1, 2);
        if (l->bps != 8 || l->spp != 3 || l->planar || !l->sub_x || !l->sub_y || l->sub_x > 4 || l->sub_y > 4)
            return fmt_fail(e, "This kind of YCbCr TIFF image is not supported.");
    }
    if (!l->bps || l->bps > 64 || !l->spp || l->spp > 64) return fmt_fail(e, "The TIFF image is damaged.");
    const tiff_tag *b = tiff_find(ifd, 258);
    for (unsigned i = 1; b && i < l->spp && i < b->count; i++)
        if ((unsigned)tiff_num(t, b, i, 0) != l->bps)
            return fmt_fail(e, "TIFF images with channels of different depth are not supported.");
    l->tiled = tiff_find(ifd, 322) != NULL;
    if (l->tiled) {
        l->cw = tiff_int(t, ifd, 322, 0, 0);
        l->ch = tiff_int(t, ifd, 323, 0, 0);
        l->off = tiff_find(ifd, 324);
        l->cnt = tiff_find(ifd, 325);
        if (!l->off) {
            l->off = tiff_find(ifd, 273);
            l->cnt = tiff_find(ifd, 279);
        }
    } else {
        l->cw = l->w;
        l->ch = tiff_int(t, ifd, 278, 0, l->h);
        if (l->ch > l->h) l->ch = l->h;
        l->off = tiff_find(ifd, 273);
        l->cnt = tiff_find(ifd, 279);
    }
    l->tables = tiff_find(ifd, 347);
    if (!l->cw || !l->ch || l->cw > 65536 || l->ch > INT_MAX || !l->off)
        return fmt_fail(e, "The TIFF image is damaged: its data is missing.");
    l->across = (l->w + l->cw - 1) / l->cw;
    l->down = (l->h + l->ch - 1) / l->ch;
    l->chunk_spp = l->planar ? 1 : l->spp;
    if (l->off->count < l->across * l->down * (l->planar ? l->spp : 1))
        return fmt_fail(e, "The TIFF image is damaged: part of it is missing.");
    return true;
}

uint64_t tiff_chunk_rows(const tiff_layout *l, uint64_t i) {
    if (l->tiled) return l->ch;
    const uint64_t y = i % l->down * l->ch;
    return l->h - y < l->ch ? l->h - y : l->ch;
}

size_t tiff_row_bytes(const tiff_layout *l) { return ((size_t)l->cw * l->chunk_spp * l->bps + 7) / 8; }

/* PackBits, TIFF 6.0 section 9. */
static void unpack_bits(const uint8_t *s, size_t n, uint8_t *o, size_t on) {
    size_t i = 0, k = 0;
    while (i < n && k < on) {
        const int c = (int8_t)s[i++];
        if (c >= 0) {
            size_t m = (size_t)c + 1;
            if (m > n - i) m = n - i;
            if (m > on - k) m = on - k;
            memcpy(o + k, s + i, m);
            i += m;
            k += m;
        } else if (c != -128 && i < n) {
            size_t m = (size_t)(1 - c);
            if (m > on - k) m = on - k;
            memset(o + k, s[i++], m);
            k += m;
        }
    }
}

/* LZW, section 13: codes from the top bit down, one entry early. */
static bool unpack_lzw(const uint8_t *s, size_t n, uint8_t *o, size_t on) {
    typedef struct ent {
        size_t at;
        uint32_t len;
    } ent; /* a string that already is in the output */
    ent *tab = (ent *)malloc(4097 * sizeof *tab);
    if (!tab) return false;
    uint32_t acc = 0;
    int have = 0, size = 9;
    unsigned next = 258;
    size_t i = 0, k = 0, prev_at = 0, prev_len = 0;
    while (k < on) {
        while (have < size && i < n) {
            acc = acc << 8 | s[i++];
            have += 8;
        }
        if (have < size) break;
        const unsigned c = acc >> (have - size) & ((1u << size) - 1);
        have -= size;
        if (c == 257) break;
        if (c == 256) {
            size = 9;
            next = 258;
            prev_len = 0;
            continue;
        }
        size_t from = 0, len = 1;
        if (c >= 258) {
            if (c < next) {
                from = tab[c].at;
                len = tab[c].len;
            } else if (c == next && prev_len) {
                from = prev_at;
                len = prev_len + 1;
            } /* the string being made */
            else
                break;
        }
        const size_t at = k;
        if (c < 256)
            o[k++] = (uint8_t)c;
        else
            for (size_t j = 0; j < len && k < on; j++, k++) o[k] = o[from + j];
        if (prev_len && next < 4097) { /* the previous string and the byte after it */
            tab[next].at = prev_at;
            tab[next].len = (uint32_t)prev_len + 1;
            next++;
        }
        prev_at = at;
        prev_len = len;
        size = next >= 2047 ? 12 : next >= 1023 ? 11 : next >= 511 ? 10 : 9;
    }
    free(tab);
    return true;
}

/* TIFF technical note 2: the tables are in a file of their own, and the
 * colour space is that of the TIFF tags. */
static bool unpack_jpeg(const tiff_file *t, const tiff_layout *l, const uint8_t *s, size_t n, uint8_t *o, size_t rows) {
    static const uint8_t PLAIN[16] = { 0xFF, 0xEE, 0, 14, 'A', 'd', 'o', 'b', 'e', 0, 100, 0, 0, 0, 0, 0 };
    const size_t tn = l->tables && l->tables->count >= 4 ? (size_t)l->tables->count - 4 : 0;
    if (n < 4 || s[0] != 0xFF || s[1] != 0xD8 || n > 0x40000000 || tn > 0x1000000) return false;
    const bool ink = l->chunk_spp == 4, plain = !l->yuv && l->chunk_spp == 3; /* say that these are not YCbCr */
    uint8_t *j = (uint8_t *)malloc(n + tn + sizeof PLAIN);
    if (!j) return false;
    size_t k = 2;
    memcpy(j, s, 2);
    if (tn) {
        memcpy(j + k, t->d + l->tables->at + 2, tn);
        k += tn;
    }
    if (plain) {
        memcpy(j + k, PLAIN, sizeof PLAIN);
        k += sizeof PLAIN;
    }
    memcpy(j + k, s + 2, n - 2);
    k += n - 2;
    int w = 0, h = 0, comp = 0;
    bool ok = false;
    if (ink) {
        uint8_t *px = jpeg_ink(j, k, &w, &h);
        const size_t row = tiff_row_bytes(l), sr = (size_t)w * 4;
        ok = px != NULL;
        for (size_t y = 0; ok && y < rows && y < (size_t)h; y++) memcpy(o + y * row, px + y * sr, sr < row ? sr : row);
        stbi_image_free(px);
    } else if (stbi_info_from_memory(j, (int)k, &w, &h, &comp) && comp == (int)l->chunk_spp && (uint64_t)w <= 65536 &&
               (uint64_t)h <= 65536) {
        uint8_t *px = stbi_load_from_memory(j, (int)k, &w, &h, &comp, 0);
        const size_t row = tiff_row_bytes(l), sr = (size_t)w * (size_t)comp;
        ok = px != NULL;
        for (size_t y = 0; ok && y < rows && y < (size_t)h; y++) memcpy(o + y * row, px + y * sr, sr < row ? sr : row);
        stbi_image_free(px);
    }
    free(j);
    return ok;
}

static void undo_predictor(const tiff_file *t, const tiff_layout *l, uint8_t *o, size_t rows) {
    const size_t row = tiff_row_bytes(l), step = l->chunk_spp, n = (size_t)l->cw * step;
    if (l->pred == 2) {
        for (size_t y = 0; y < rows; y++, o += row) {
            if (l->bps == 8)
                for (size_t x = step; x < n; x++) o[x] = (uint8_t)(o[x] + o[x - step]);
            else if (l->bps == 16 || l->bps == 32) {
                const size_t b = l->bps / 8;
                for (size_t x = step; x < n; x++) {
                    unsigned carry = 0;
                    for (size_t k = 0; k < b; k++) {
                        const size_t at = t->le ? k : b - 1 - k;
                        carry += (unsigned)o[x * b + at] + o[(x - step) * b + at];
                        o[x * b + at] = (uint8_t)carry;
                        carry >>= 8;
                    }
                }
            }
        }
    } else if (l->pred == 3 && l->bps >= 16 && l->bps % 8 == 0) {
        /* Bytes of equal weight were put next to each other, highest first. */
        const size_t b = l->bps / 8;
        uint8_t *tmp = (uint8_t *)malloc(row);
        for (size_t y = 0; tmp && y < rows; y++, o += row) {
            for (size_t x = step; x < row; x++) o[x] = (uint8_t)(o[x] + o[x - step]);
            memcpy(tmp, o, row);
            for (size_t x = 0; x < n; x++)
                for (size_t k = 0; k < b; k++) o[x * b + (t->le ? b - 1 - k : k)] = tmp[k * n + x];
        }
        free(tmp);
    }
}

uint8_t *tiff_chunk(const tiff_file *t, const tiff_layout *l, uint64_t i, fmt_err e) {
    const uint64_t rows = tiff_chunk_rows(l, i);
    size_t row = tiff_row_bytes(l), want = row * (size_t)rows;
    if (l->sub_x * l->sub_y > 1) /* YCbCr blocks: all Y, then Cb and Cr */
        want = (size_t)((l->cw + l->sub_x - 1) / l->sub_x * ((rows + l->sub_y - 1) / l->sub_y) *
                        (l->sub_x * l->sub_y + 2));
    const double at = tiff_num(t, l->off, i, -1);
    if (at < 0 || at > (double)t->n || want == 0 || want > INT_MAX) {
        fmt_fail(e, "The TIFF image is damaged: part of it is missing.");
        return NULL;
    }
    const uint8_t *s = t->d + (size_t)at;
    size_t n = t->n - (size_t)at;
    const double cnt = tiff_num(t, l->cnt, i, (double)n);
    if (cnt >= 0 && cnt < (double)n) n = (size_t)cnt;
    if (want / 5000 > n) {
        fmt_fail(e, "The TIFF image is damaged: part of it is missing.");
        return NULL;
    }
    uint8_t *turned = NULL;
    if (l->fill == 2 && l->comp != 7 && (l->comp < 2 || l->comp > 4)) {
        if (!(turned = (uint8_t *)malloc(n ? n : 1))) {
            fmt_fail(e, "Out of memory.");
            return NULL;
        }
        for (size_t k = 0; k < n; k++) {
            unsigned v = s[k];
            v = (v & 0xF0) >> 4 | (v & 0x0F) << 4;
            v = (v & 0xCC) >> 2 | (v & 0x33) << 2;
            v = (v & 0xAA) >> 1 | (v & 0x55) << 1;
            turned[k] = (uint8_t)v;
        }
        s = turned;
    }
    uint8_t *o = (uint8_t *)calloc(want, 1);
    if (!o) {
        free(turned);
        fmt_fail(e, "Out of memory.");
        return NULL;
    }
    bool ok = true, known = true;
    switch (l->comp) {
    case 1: memcpy(o, s, n < want ? n : want); break;
    case 2:
    case 3:
    case 4:
        known = l->bps == 1 && l->chunk_spp == 1;
        ok = known && ccitt_decode(s, n,
                                   l->comp == 2   ? CCITT_RLE
                                   : l->comp == 3 ? CCITT_G3
                                                  : CCITT_G4,
                                   l->t4 & 1, l->fill == 2, (int)l->cw, (int)rows, o);
        break;
    case 5: ok = unpack_lzw(s, n, o, want); break;
    case 7:
        known = l->bps == 8;
        ok = known && unpack_jpeg(t, l, s, n, o, (size_t)rows);
        break;
    case 8:
    case 32946:
        /* A wrong length at the end leaves the rows that came before. */
        ok = n <= INT_MAX && stbi_zlib_decode_buffer((char *)o, (int)want, (const char *)s, (int)n) > 0;
        if (!ok && n <= INT_MAX) { /* some writers pack more than belongs there */
            int got = 0;
            char *more = stbi_zlib_decode_malloc_guesssize((const char *)s, (int)n, (int)want, &got);
            if ((ok = more && got > 0)) memcpy(o, more, (size_t)got < want ? (size_t)got : want);
            free(more);
        }
        break;
    case 32773: unpack_bits(s, n, o, want); break;
    default: known = ok = false; break;
    }
    free(turned);
    if (!ok) {
        free(o);
        if (known)
            fmt_fail(e, "The TIFF image is damaged.");
        else if (l->comp == 7)
            fmt_fail(e, "TIFF images with this kind of JPEG compression are not supported.");
        else
            fmt_fail(e, "This TIFF image uses a compression the editor does not support (number %u).", l->comp);
        return NULL;
    }
    if (l->pred > 1 && (l->comp == 5 || l->comp == 8 || l->comp == 32946)) undo_predictor(t, l, o, (size_t)rows);
    return o;
}

uint32_t tiff_sample(const uint8_t *r, size_t s, unsigned bps, bool le) {
    switch (bps) {
    case 8: return r[s];
    case 16: r += s * 2; return le ? (uint32_t)(r[0] | r[1] << 8) : (uint32_t)(r[0] << 8 | r[1]);
    case 24:
        r += s * 3;
        return le ? (uint32_t)(r[0] | r[1] << 8 | r[2] << 16) : (uint32_t)(r[0] << 16 | r[1] << 8 | r[2]);
    case 32:
        r += s * 4;
        return le ? (uint32_t)r[0] | (uint32_t)r[1] << 8 | (uint32_t)r[2] << 16 | (uint32_t)r[3] << 24
                  : (uint32_t)r[3] | (uint32_t)r[2] << 8 | (uint32_t)r[1] << 16 | (uint32_t)r[0] << 24;
    default: {
        uint32_t v = 0;
        const size_t at = s * bps;
        for (unsigned i = 0; i < bps && i < 32; i++)
            v = v << 1 | (uint32_t)(r[(at + i) >> 3] >> (7 - ((at + i) & 7)) & 1);
        return v;
    }
    }
}

float tiff_sample_f(const uint8_t *r, size_t s, unsigned bps, bool le) {
    if (bps == 32) {
        const uint32_t u = tiff_sample(r, s, 32, le);
        float f;
        memcpy(&f, &u, 4);
        return fmt_finite(f) ? f : 0;
    }
    if (bps == 16) { /* IEEE 754 half */
        const uint32_t u = tiff_sample(r, s, 16, le), x = u >> 10 & 31, m = u & 1023;
        const float v = x == 31 ? 0 : x ? ldexpf((float)(m | 1024), (int)x - 25) : ldexpf((float)m, -24);
        return u >> 15 ? -v : v;
    }
    if (bps == 64) {
        uint64_t u = 0;
        for (int i = 0; i < 8; i++) u = u << 8 | r[s * 8 + (size_t)(le ? 7 - i : i)];
        double f;
        memcpy(&f, &u, 8);
        return fmt_finite(f) && fabs(f) < 1e30 ? (float)f : 0;
    }
    return 0;
}

/* ---- colours ---- */

typedef struct painter {
    const tiff_file *t;
    const tiff_layout *l;
    const tiff_tag *map; /* palette */
    double map_scale;
    int colours, alpha; /* sample number of the alpha, or -1 */
    bool premul;
    ie_format fmt;         /* to write */
    const ie_convert *ink; /* from these numbers with 16 bits to RGBA16 */
    float yuv[3], ref[6];
} painter;

void fmt_lab_to_rgb(float L, float a, float b, float o[3]) {
    /* CIE 1976 L*a*b* with a D50 white, to linear sRGB (Bradford-adapted). */
    const float fy = (L + 16) / 116, f[3] = { fy + a / 500, fy, fy - b / 200 }, white[3] = { 0.9642f, 1.0f, 0.8251f };
    float x[3];
    for (int i = 0; i < 3; i++)
        x[i] = white[i] * (f[i] > 6.0f / 29 ? f[i] * f[i] * f[i] : (f[i] - 4.0f / 29) * 108 / 841);
    static const float M[9] = { 3.1338561f, -1.6168667f, -0.4906146f, -0.9787684f, 1.9161415f,
                                0.0334540f, 0.0719453f,  -0.2289914f, 1.4052427f };
    for (int i = 0; i < 3; i++) {
        const float v = M[i * 3] * x[0] + M[i * 3 + 1] * x[1] + M[i * 3 + 2] * x[2];
        o[i] = v <= 0 ? 0 : ie_linear_to_srgb(v < 1 ? v : 1);
    }
}

/* n pixels through a colour profile. */
static void paint_managed(const painter *p, const uint8_t *const *plane, size_t stride, size_t n, uint8_t *o) {
    enum { MOST = 256 };
    const tiff_layout *l = p->l;
    const bool le = p->t->le, fl = l->sample == 3;
    const float top = l->bps >= 32 ? 4294967295.0f : (float)((1u << l->bps) - 1);
    uint16_t in[MOST * 4], out[MOST * 4], alpha[MOST];
    for (size_t from = 0, k; from < n; from += k, o += k * ie_format_bpp(p->fmt)) {
        k = n - from < MOST ? n - from : MOST;
        for (size_t i = 0; i < k; i++) {
            float v[5];
            for (int c = 0; c <= p->colours; c++) {
                const int from_c = c < p->colours ? c : p->alpha;
                v[c] = 1;
                if (from_c < 0) continue;
                const uint8_t *r = plane[l->planar ? from_c : 0];
                const size_t s = l->planar ? from + i : (from + i) * stride + (size_t)from_c;
                v[c] = fl ? tiff_sample_f(r, s, l->bps, le) : (float)tiff_sample(r, s, l->bps, le) / top;
            }
            const float a = v[p->colours] > 0 ? (v[p->colours] < 1 ? v[p->colours] : 1) : 0;
            alpha[i] = (uint16_t)(a * 65535 + 0.5f);
            for (int c = 0; c < p->colours; c++) {
                float q = p->premul && a > 0 ? v[c] / a : v[c];
                if (l->photo == 0) q = 1 - q;
                in[i * (size_t)p->colours + (size_t)c] = (uint16_t)((q > 0 ? (q < 1 ? q : 1) : 0) * 65535 + 0.5f);
            }
        }
        ie_convert_row(p->ink, out, in, k);
        for (size_t i = 0; i < k; i++) out[i * 4 + 3] = alpha[i];
        ie_rgba_convert(p->fmt, o, IE_FMT_RGBA16, out, k);
    }
}

/* n pixels; v[] holds the samples of one pixel as 0..1. */
static void paint_row(const painter *p, const uint8_t *const *plane, size_t stride, size_t from, size_t n, uint8_t *o) {
    const tiff_layout *l = p->l;
    if (p->ink) {
        paint_managed(p, plane, stride, n, o);
        return;
    }
    const bool le = p->t->le, fl = l->sample == 3, light = p->fmt == IE_FMT_RGBA32F;
    const float top = l->bps >= 32 ? 4294967295.0f : (float)((1u << l->bps) - 1);
    const int need = p->alpha >= p->colours ? p->alpha + 1 : p->colours;
    float v[66], out[4];
    const float full = p->fmt == IE_FMT_RGBA16 ? 65535.0f : 255.0f;
    for (size_t i = 0; i < n; i++) {
        for (int c = 0; c < need; c++) {
            if (c >= p->colours && c != p->alpha) continue;
            const uint8_t *r = plane[l->planar ? c : 0];
            const size_t s = l->planar ? from + i : (from + i) * stride + (size_t)c;
            if (fl) {
                v[c] = tiff_sample_f(r, s, l->bps, le);
                if (!light && c < p->colours && l->photo < 5)
                    v[c] = v[c] <= 0 ? 0 : ie_linear_to_srgb(v[c] < 1 ? v[c] : 1);
            } else {
                uint32_t u = tiff_sample(r, s, l->bps, le);
                if (l->sample == 2 && l->photo != 8) u ^= 1u << (l->bps - 1); /* signed: middle at zero */
                v[c] = (float)u / top;
            }
        }
        float a = p->alpha >= 0 ? v[p->alpha] : 1;
        a = a < 0 ? 0 : a > 1 ? 1 : a;
        if (p->premul && a > 0)
            for (int c = 0; c < p->colours; c++) v[c] /= a;
        switch (l->photo) {
        case 0: out[0] = out[1] = out[2] = 1 - v[0]; break;
        case 3: {
            const uint64_t k = tiff_sample(plane[0], l->planar ? from + i : (from + i) * stride, l->bps, le),
                           m = p->map->count / 3;
            for (uint64_t c = 0; c < 3; c++)
                out[c] = (float)(tiff_num(p->t, p->map, c * m + (k < m ? k : 0), 0) * p->map_scale);
            break;
        }
        case 5:
            for (int c = 0; c < 3; c++) out[c] = (1 - v[c]) * (1 - v[3]);
            break;
        case 6: {
            const float y = (v[0] * 255 - p->ref[0]) / (p->ref[1] - p->ref[0]);
            const float cb = (v[1] * 255 - p->ref[2]) / (p->ref[3] - p->ref[2]) * 0.5f,
                        cr = (v[2] * 255 - p->ref[4]) / (p->ref[5] - p->ref[4]) * 0.5f;
            const float r = y + cr * (2 - 2 * p->yuv[0]), b = y + cb * (2 - 2 * p->yuv[2]);
            out[0] = r;
            out[2] = b;
            out[1] = (y - p->yuv[0] * r - p->yuv[2] * b) / p->yuv[1];
            break;
        }
        case 8: {
            const float a8 = v[1] * 255, b8 = v[2] * 255; /* two's complement */
            if (l->bps == 8)
                fmt_lab_to_rgb(v[0] * 100, a8 > 127.5f ? a8 - 256 : a8, b8 > 127.5f ? b8 - 256 : b8, out);
            else {
                const float a16 = v[1] * 65535, b16 = v[2] * 65535;
                fmt_lab_to_rgb(v[0] * 100, (a16 > 32767.5f ? a16 - 65536 : a16) / 256,
                               (b16 > 32767.5f ? b16 - 65536 : b16) / 256, out);
            }
            break;
        }
        default:
            out[0] = v[0];
            out[1] = p->colours > 1 ? v[1] : out[0];
            out[2] = p->colours > 1 ? v[2] : out[0];
            break;
        }
        out[3] = a;
        if (light) { /* decode_ifd makes colours of these */
            memcpy(o + i * 16, out, 16);
            continue;
        }
        for (int c = 0; c < 4; c++) {
            const float q = out[c] <= 0 ? 0 : out[c] >= 1 ? full : out[c] * full + 0.5f;
            if (p->fmt == IE_FMT_RGBA16)
                ((uint16_t *)(void *)o)[i * 4 + (size_t)c] = (uint16_t)q;
            else
                o[i * 4 + (size_t)c] = (uint8_t)q;
        }
    }
}

/* YCbCr with shared colour samples, spread out to one of each per pixel. */
static uint8_t *spread_yuv(const tiff_layout *l, const uint8_t *s, uint64_t rows) {
    const size_t w = (size_t)l->cw, bw = l->sub_x, bh = l->sub_y, unit = bw * bh + 2, across = (w + bw - 1) / bw;
    uint8_t *o = (uint8_t *)malloc(w * (size_t)rows * 3);
    for (size_t y = 0; o && y < rows; y++)
        for (size_t x = 0; x < w; x++) {
            const uint8_t *b = s + (y / bh * across + x / bw) * unit;
            uint8_t *q = o + (y * w + x) * 3;
            q[0] = b[y % bh * bw + x % bw];
            q[1] = b[bw * bh];
            q[2] = b[bw * bh + 1];
        }
    return o;
}

/* Compression 6 of TIFF 6.0, long since replaced: a whole JPEG file inside. */
static bool old_jpeg(const tiff_file *t, const tiff_ifd *ifd, fmt_image *im, fmt_err e) {
    const uint64_t at = tiff_int(t, ifd, 513, 0, 0);
    int comp;
    if (!at || at >= t->n || t->n - at > INT_MAX)
        return fmt_fail(e, "TIFF images with this old kind of JPEG compression are not supported.");
    const int len = (int)(t->n - at);
    if (!stbi_info_from_memory(t->d + at, len, &im->w, &im->h, &comp))
        return fmt_fail(e, "TIFF images with this old kind of JPEG compression are not supported.");
    if (!fmt_size_ok(im->w, im->h, e)) return false;
    im->px = stbi_load_from_memory(t->d + at, len, &im->w, &im->h, &comp, 4);
    return im->px || fmt_fail(e, "The TIFF image is damaged.");
}

double tiff_dpi(const tiff_file *t, const tiff_ifd *ifd) {
    const uint64_t unit = tiff_int(t, ifd, 296, 0, 2); /* 2 = inches, 3 = centimetres */
    const double v = tiff_num(t, tiff_find(ifd, 282), 0, 0);
    return !fmt_finite(v) || v <= 0 ? 0 : unit == 2 ? v : unit == 3 ? v * 2.54 : 0;
}

/* Floats are light, unless the file's profile says otherwise. */
static bool from_light(fmt_image *im, const uint8_t *icc, size_t len, fmt_err e) {
    ie_profile *p = ie_profile_from_bytes(icc, len);
    const size_t w = (size_t)im->w;
    float *px = (float *)(void *)im->px;
    if (p && ie_profile_kind_of(p) != IE_PROFILE_RGB) {
        ie_profile_unref(p);
        p = NULL;
    }
    if (p) {
        im->profile = ie_profile_with_curve(p, false);
        if (im->profile && ie_profile_is_srgb(im->profile)) {
            ie_profile_unref(im->profile);
            im->profile = NULL;
        }
    }
    if (p && !ie_profile_is_linear(p)) {
        ie_convert *c = ie_convert_new(p, IE_FMT_RGBA32F, im->profile, IE_FMT_RGBA32F, IE_INTENT_RELATIVE, false);
        float *line = (float *)malloc(w * 16);
        const bool ok = c && line;
        for (size_t y = 0; ok && y < (size_t)im->h; y++) {
            memcpy(line, px + y * w * 4, w * 16);
            ie_convert_row(c, px + y * w * 4, line, w);
        }
        ie_convert_free(c);
        free(line);
        ie_profile_unref(p);
        return ok || fmt_fail(e, "Out of memory.");
    }
    ie_profile_unref(p);
    fmt_from_light(px, w * (size_t)im->h);
    return true;
}

static bool decode_ifd(const tiff_file *t, const tiff_ifd *ifd, fmt_image *im, fmt_err e) {
    tiff_layout l;
    if (tiff_int(t, ifd, 259, 0, 1) == 6) return old_jpeg(t, ifd, im, e);
    if (!tiff_get_layout(t, ifd, &l, e) || !fmt_size_ok((int64_t)l.w, (int64_t)l.h, e)) return false;
    painter p;
    memset(&p, 0, sizeof p);
    p.t = t;
    p.l = &l;
    if (l.comp == 7 && l.photo == 6) l.photo = 2; /* the JPEG reader converts */
    const bool int_ok = l.bps <= 16 || l.bps == 24 || l.bps == 32, float_ok = l.bps == 16 || l.bps == 32 || l.bps == 64;
    if (l.sample == 3 ? !float_ok : l.sample == 5 || l.sample == 6 || !int_ok)
        return fmt_fail(e, "TIFF images with this kind of numbers are not supported.");
    switch (l.photo) {
    case 0:
    case 1: p.colours = 1; break;
    case 2: p.colours = 3; break;
    case 3:
        p.colours = 1;
        p.map = tiff_find(ifd, 320);
        if (!p.map || p.map->count < 3 || l.sample == 3 || l.bps > 16)
            return fmt_fail(e, "The TIFF image is damaged: its palette is missing.");
        p.map_scale = 1.0 / 255; /* some writers use 8 bits */
        for (uint64_t i = 0; i < p.map->count; i++)
            if (tiff_num(t, p.map, i, 0) > 255) {
                p.map_scale = 1.0 / 65535;
                break;
            }
        break;
    case 5: p.colours = 4; break;
    case 6:
    case 8: p.colours = 3; break;
    default:
        return fmt_fail(e, "This TIFF image uses a colour system the editor does not support (number %u).", l.photo);
    }
    if (l.photo == 8 && l.bps != 8 && l.bps != 16) return fmt_fail(e, "This kind of Lab TIFF image is not supported.");
    if ((int)l.spp < p.colours) return fmt_fail(e, "The TIFF image is damaged: it lacks a colour channel.");
    if (l.photo == 6) {
        static const float LUMA[3] = { 0.299f, 0.587f, 0.114f }, REF[6] = { 0, 255, 128, 255, 128, 255 };
        for (unsigned i = 0; i < 3; i++) p.yuv[i] = (float)tiff_num(t, tiff_find(ifd, 529), i, LUMA[i]);
        for (unsigned i = 0; i < 6; i++) p.ref[i] = (float)tiff_num(t, tiff_find(ifd, 532), i, REF[i]);
        if (p.yuv[1] < 0.01f || p.ref[1] <= p.ref[0] || p.ref[3] <= p.ref[2] || p.ref[5] <= p.ref[4])
            return fmt_fail(e, "The TIFF image is damaged.");
    }
    p.alpha = -1;
    const int extra = (int)l.spp - p.colours;
    for (int i = 0; i < extra && p.alpha < 0; i++) {
        /* 1 = colours multiplied by alpha, 2 = not, 0 = not said. An RGB image
         * with a fourth channel and no such tag is taken to have alpha. */
        const uint64_t kind = tiff_int(t, ifd, 338, (uint64_t)i, tiff_find(ifd, 338) || extra > 1 ? 0 : 2);
        if (kind == 1 || kind == 2) {
            p.alpha = p.colours + i;
            p.premul = kind == 1;
        }
    }
    const tiff_tag *icc = tiff_find(ifd, 34675);
    const uint8_t *cp = icc ? t->d + icc->at : NULL;
    const size_t cpn = icc ? (size_t)icc->count : 0;
    const bool light = l.sample == 3 && l.photo < 3;
    ie_convert *ink = NULL;
    if (l.photo == 5 && !(p.ink = ink = fmt_to_srgb(IE_PROFILE_CMYK, cp, cpn))) return fmt_fail(e, "Out of memory.");
    if (l.photo < 2 && l.sample == 1 && l.bps > 1) p.ink = ink = fmt_to_srgb(IE_PROFILE_GREY, cp, cpn);
    if (!light && l.photo != 5 && l.photo != 8 && l.photo > 1) im->profile = fmt_rgb_profile(cp, cpn);
    im->simplified = (l.bps > 16 && !light) || (l.sample != 1 && !light) || l.photo == 5 || l.photo == 8 || extra > 1 ||
                     (extra == 1 && p.alpha < 0) || (p.premul && !light) || ink;
    if (tiff_find(ifd, 37724)) {
        im->simplified = true;
        fmt_note(im, "Its layers are in a private format, so it was opened as one flat image.");
    }

    im->fmt = p.fmt = light ? IE_FMT_RGBA32F : l.bps > 8 ? IE_FMT_RGBA16 : IE_FMT_RGBA8;
    const size_t bpp = ie_format_bpp(im->fmt);
    im->w = (int)l.w;
    im->h = (int)l.h;
    if (l.w * l.h / 40000 > t->n) {
        ie_convert_free(ink);
        return fmt_fail(e, "The TIFF image is damaged: most of it is missing.");
    }
    if (!(im->px = (uint8_t *)malloc((size_t)l.w * (size_t)l.h * bpp))) {
        ie_convert_free(ink);
        return fmt_fail(e, "Out of memory.");
    }
    const unsigned planes = l.planar ? (p.alpha >= p.colours ? (unsigned)p.alpha + 1 : (unsigned)p.colours) : 1;
    const size_t row = tiff_row_bytes(&l);
    bool ok = true;
    for (uint64_t c = 0; ok && c < l.across * l.down; c++) {
        uint8_t *data[65];
        memset(data, 0, sizeof data);
        const uint64_t rows = tiff_chunk_rows(&l, c), x0 = c % l.across * l.cw, y0 = c / l.across * l.ch;
        const size_t n = (size_t)(l.w - x0 < l.cw ? l.w - x0 : l.cw);
        for (unsigned k = 0; ok && k < planes; k++)
            ok = (data[k] = tiff_chunk(t, &l, c + k * l.across * l.down, e)) != NULL;
        if (ok && l.sub_x * l.sub_y > 1) {
            uint8_t *full = spread_yuv(&l, data[0], rows);
            free(data[0]);
            data[0] = full;
            ok = full || fmt_fail(e, "Out of memory.");
        }
        for (uint64_t y = 0; ok && y < rows && y0 + y < l.h; y++) {
            const uint8_t *r[65];
            for (unsigned k = 0; k < planes; k++) r[k] = data[k] + (size_t)y * row;
            paint_row(&p, r, l.chunk_spp, 0, n, im->px + ((size_t)(y0 + y) * (size_t)l.w + (size_t)x0) * bpp);
        }
        for (unsigned k = 0; k < planes; k++) free(data[k]);
    }
    ie_convert_free(ink);
    return ok && (!light || from_light(im, cp, cpn, e));
}

bool tiff_is(const uint8_t *d, size_t n) {
    return n >= 16 &&
           (!memcmp(d, "II*\0", 4) || !memcmp(d, "MM\0*", 4) || !memcmp(d, "II+\0", 4) || !memcmp(d, "MM\0+", 4));
}

bool tiff_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e) {
    tiff_file t;
    tiff_ifd *ifd = (tiff_ifd *)malloc(sizeof *ifd * 2);
    if (!ifd) return fmt_fail(e, "Out of memory.");
    if (!tiff_open(&t, data, len) || !tiff_read_ifd(&t, t.first, ifd)) {
        free(ifd);
        return fmt_fail(e, "The TIFF image is damaged.");
    }
    /* The first page that is not a small copy or a mask of another. */
    int pages = 0;
    bool have = false;
    tiff_ifd *at = ifd + 1;
    *at = *ifd;
    for (int i = 0; i < 1000; i++) {
        if ((tiff_int(&t, at, 254, 0, 0) & 5) == 0) {
            pages++;
            if (!have) {
                ifd[0] = *at;
                have = true;
            }
        }
        if (!at->next || !tiff_read_ifd(&t, at->next, at)) break;
    }
    bool ok = decode_ifd(&t, ifd, im, e);
    im->dpi = tiff_dpi(&t, ifd);
    if (ok && pages > 1) {
        im->simplified = true;
        fmt_note(im, "Only the first of its pages was opened.");
    }
    if (ok) {
        im->px = io_orient(im->px, im->fmt, &im->w, &im->h, (int)tiff_int(&t, ifd, 274, 0, 1));
        ok = im->px || fmt_fail(e, "Out of memory.");
    }
    if (!ok) {
        free(im->px);
        ie_profile_unref(im->profile);
        im->px = NULL;
        im->profile = NULL;
    }
    free(ifd);
    return ok;
}

/* ---- writing: RGBA, or RGB when nothing is transparent, or other colours without
 * alpha; Deflate, with predictor 2, or 3 for floats ---- */

static void w16(ie_buf *b, unsigned v) {
    const uint8_t p[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    ie_buf_append(b, p, 2);
}
static void w32(ie_buf *b, uint32_t v) {
    w16(b, v & 0xFFFF);
    w16(b, v >> 16);
}
static void entry(ie_buf *b, unsigned id, unsigned type, uint32_t count, uint32_t v) {
    w16(b, id);
    w16(b, type);
    w32(b, count);
    w32(b, v);
}

/* A row as the file has it: the change from the pixel to the left. `step` numbers
 * lie from one pixel to the next, of which the first spp count. */
static uint8_t *delta_row(const uint8_t *px, ie_format fmt, int w, int step, int spp, uint8_t *o) {
    if (fmt == IE_FMT_RGBA32F) { /* bytes of equal weight together, highest first */
        const size_t n = (size_t)w * (size_t)spp;
        for (size_t x = 0; x < n; x++) {
            uint32_t v;
            memcpy(&v, px + (x / (size_t)spp * (size_t)step + x % (size_t)spp) * 4, 4);
            for (size_t k = 0; k < 4; k++) o[k * n + x] = (uint8_t)(v >> (24 - 8 * k));
        }
        for (size_t x = n * 4 - 1; x >= (size_t)spp; x--) o[x] = (uint8_t)(o[x] - o[x - (size_t)spp]);
        return o + n * 4;
    }
    const uint16_t *r16 = (const uint16_t *)(const void *)px;
    for (int x = 0; x < w * step; x += step)
        for (int c = 0; c < spp; c++) {
            if (fmt != IE_FMT_RGBA16) {
                *o++ = (uint8_t)(px[x + c] - (x ? px[x + c - step] : 0));
                continue;
            }
            const unsigned v = (unsigned)r16[x + c] - (x ? r16[x + c - step] : 0u);
            *o++ = (uint8_t)v;
            *o++ = (uint8_t)(v >> 8);
        }
    return o;
}

/* a and b of Lab have a sign in the file: turn the row that ie_convert made. */
static void sign_lab(uint8_t *row, ie_format fmt, int w) {
    uint16_t *r16 = (uint16_t *)(void *)row;
    for (int i = 0; i < w * 3; i++) {
        if (i % 3 == 0) continue;
        if (fmt == IE_FMT_RGBA16)
            r16[i] = (uint16_t)(int16_t)lrint((r16[i] / 257.0 - 128) * 256);
        else
            row[i] ^= 0x80;
    }
}

bool tiff_encode(const tiff_picture *p, ie_buf *out) {
    const int w = p->w, h = p->h, step = p->kind == IE_PROFILE_GREY ? 1 : p->kind == IE_PROFILE_LAB ? 3 : 4;
    const ie_format fmt = p->fmt;
    const uint8_t *px = (const uint8_t *)p->px;
    const int bytes = (int)ie_format_bpp(fmt) / 4;
    bool alpha = false;
    if (p->kind == IE_PROFILE_RGB)
        for (size_t i = 0, n = (size_t)w * (size_t)h; !alpha && i < n; i++) {
            const uint8_t *a = px + (i * 4 + 3) * (size_t)bytes;
            uint16_t a16 = 0;
            float f = 1;
            if (bytes == 2) memcpy(&a16, a, 2);
            if (bytes == 4) memcpy(&f, a, 4);
            alpha = bytes == 1 ? *a != 255 : bytes == 2 ? a16 != 65535 : f < 1;
        }
    const int spp = p->kind == IE_PROFILE_RGB ? (alpha ? 4 : 3) : step;
    int per = (1 << 20) / (w * spp * bytes); /* strips of about a megabyte */
    if (per < 1) per = 1;
    if (per > h) per = h;
    const uint32_t strips = (uint32_t)((h + per - 1) / per);
    const size_t row = (size_t)w * (size_t)(step * bytes);
    uint32_t *at = (uint32_t *)malloc(strips * 2 * sizeof *at);
    uint8_t *buf = (uint8_t *)malloc((size_t)w * (size_t)(spp * bytes) * (size_t)per),
            *line = p->kind == IE_PROFILE_LAB ? (uint8_t *)malloc(row) : NULL;
    bool ok = at && buf && (line || p->kind != IE_PROFILE_LAB);
    ie_buf_append(out, "II*\0\0\0\0\0", 8);
    for (uint32_t s = 0; ok && s < strips; s++) {
        const int y0 = (int)s * per, rows = h - y0 < per ? h - y0 : per;
        uint8_t *o = buf;
        for (int y = 0; y < rows; y++) {
            const uint8_t *r = px + (size_t)(y0 + y) * row;
            if (line) {
                memcpy(line, r, row);
                sign_lab(line, fmt, w);
                r = line;
            }
            o = delta_row(r, fmt, w, step, spp, o);
        }
        int zn = 0;
        uint8_t *z = ie_zlib_compress(buf, (int)(o - buf), &zn, 8);
        ok = z && out->len < 0xF0000000u - (unsigned)zn;
        if (ok) {
            at[s] = (uint32_t)out->len;
            at[strips + s] = (uint32_t)zn;
            ie_buf_append(out, z, (size_t)zn);
            if (zn & 1) ie_buf_append(out, "", 1); /* offsets must be even */
        }
        free(z);
    }
    if (ok) {
        size_t iccn = 0;
        const void *icc = ie_profile_bytes(p->profile, &iccn);
        const uint32_t icc_at = (uint32_t)out->len;
        ie_buf_append(out, icc, iccn);
        if (iccn & 1) ie_buf_append(out, "", 1);
        const uint32_t bits = (uint32_t)out->len;
        for (int c = 0; c < spp; c++) w16(out, 8 * (unsigned)bytes);
        const uint32_t sample = (uint32_t)out->len;
        for (int c = 0; c < spp; c++) w16(out, 3);
        const uint32_t res = (uint32_t)out->len;
        w32(out, p->dpi > 0 ? (uint32_t)(p->dpi * 1000 + 0.5) : 1);
        w32(out, p->dpi > 0 ? 1000 : 1);
        const uint32_t lists = (uint32_t)out->len;
        if (strips > 1)
            for (uint32_t s = 0; s < strips * 2; s++) w32(out, at[s]);
        const uint32_t dir = (uint32_t)out->len;
        static const uint8_t PHOTO[] = { 2, 1, 5, 8 };
        w16(out, 14u + alpha + (bytes == 4) + (icc != NULL));
        entry(out, 256, 4, 1, (uint32_t)w);
        entry(out, 257, 4, 1, (uint32_t)h);
        entry(out, 258, 3, (uint32_t)spp, spp > 1 ? bits : 8 * (uint32_t)bytes);
        entry(out, 259, 3, 1, 8);
        entry(out, 262, 3, 1, PHOTO[p->kind]);
        entry(out, 273, 4, strips, strips > 1 ? lists : at[0]);
        entry(out, 277, 3, 1, (uint32_t)spp);
        entry(out, 278, 4, 1, (uint32_t)per);
        entry(out, 279, 4, strips, strips > 1 ? lists + strips * 4 : at[1]);
        entry(out, 282, 5, 1, res);
        entry(out, 283, 5, 1, res);
        entry(out, 284, 3, 1, 1);
        entry(out, 296, 3, 1, p->dpi > 0 ? 2 : 1); /* inches, or no unit */
        entry(out, 317, 3, 1, bytes == 4 ? 3 : 2);
        if (alpha) entry(out, 338, 3, 1, 2);
        if (bytes == 4) entry(out, 339, 3, (uint32_t)spp, spp > 1 ? sample : 3);
        if (icc) entry(out, 34675, 7, (uint32_t)iccn, icc_at);
        w32(out, 0);
        if (!out->failed)
            for (int k = 0; k < 4; k++) out->data[4 + k] = (uint8_t)(dir >> (8 * k));
    }
    free(at);
    free(buf);
    free(line);
    return ok && !out->failed;
}
