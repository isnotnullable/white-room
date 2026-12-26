/* SPDX-License-Identifier: MIT */
/* PSD and PSB documents. Source: Adobe's published "Photoshop File Formats
 * Specification" (2019). Layers, groups, masks, type layers, layer effects and
 * adjustments are kept, and smart objects travel along; what the editor has no
 * equivalent for is reported.
 *
 * Two blocks are our own and other programs skip them: "wrAd" holds an
 * adjustment as the editor has it, "wrLy" a text or shape. Each names a
 * checksum of what other programs see, so that their changes win. */
#include "formats.h"
#include "deflate.h"
#include "psd_int.h"
#include "ie/ie_edit.h"
#include "ie/ie_layout.h"
#include "ie/ie_shape.h"

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"

/* ---- reading numbers: past the end everything is 0 and `bad` is set ---- */

typedef struct rd {
    const uint8_t *p, *end;
    bool bad;
} rd;
static size_t left_of(const rd *r) { return (size_t)(r->end - r->p); }
static const uint8_t *take(rd *r, uint64_t n) {
    if (n > left_of(r)) {
        r->bad = true;
        r->p = r->end;
        return NULL;
    }
    const uint8_t *p = r->p;
    r->p += n;
    return p;
}
static uint32_t u8(rd *r) {
    const uint8_t *p = take(r, 1);
    return p ? *p : 0;
}
static uint32_t u16(rd *r) {
    const uint8_t *p = take(r, 2);
    return p ? (uint32_t)(p[0] << 8 | p[1]) : 0;
}
static int s16(rd *r) { return (int16_t)u16(r); }
static uint32_t u32(rd *r) {
    const uint32_t a = u16(r);
    return a << 16 | u16(r);
}
static int32_t s32(rd *r) { return (int32_t)u32(r); }
static uint64_t len_of(rd *r, bool wide) {
    const uint64_t a = wide ? u32(r) : 0;
    return a << 32 | u32(r);
}
static rd part(rd *r, uint64_t n) { /* the next n bytes; shorter when the file ends */
    rd s = { r->p, r->p, false };
    if (n > left_of(r)) {
        n = left_of(r);
        r->bad = true;
    }
    s.end = r->p + n;
    r->p += n;
    return s;
}

/* bytes: of each number in the pixels, 1, 2 or, for light as RGBA32F, 4 */
typedef struct head {
    bool psb;
    int bytes;
    const ie_convert *ink; /* CMYK, or grey with a profile, to sRGB */
    int channels, w, h, depth, mode;
    const uint8_t *palette;
} head;
enum { BITMAP = 0, GREY = 1, INDEXED = 2, RGB = 3, CMYK = 4, MULTI = 7, DUOTONE = 8, LAB = 9 };

bool psd_is(const uint8_t *d, size_t n) {
    return n >= 26 && !memcmp(d, "8BPS", 4) && d[4] == 0 && (d[5] == 1 || d[5] == 2);
}

/* ---- planes ---- */

static void unpack_row(const uint8_t *s, size_t n, uint8_t *o, size_t on) {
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

static ie_format fmt_of(const head *f) {
    return f->bytes == 4 ? IE_FMT_RGBA32F : f->bytes == 2 ? IE_FMT_RGBA16 : IE_FMT_RGBA8;
}

static size_t row_bytes(const head *f, int w) {
    return f->depth == 1 ? ((size_t)w + 7) / 8 : (size_t)w * (size_t)f->depth / 8;
}

/* One row in the file's depth to numbers of so many bytes. 32-bit colour is
 * linear light. */
static void convert_row(const head *f, const uint8_t *s, int w, bool colour, int bytes, uint8_t *o) {
    uint16_t *o16 = (uint16_t *)(void *)o;
    const bool deep = bytes == 2;
    if (bytes == 4) { /* only for files with floats; to_rgb makes colours of them */
        for (int x = 0; x < w; x++) ((float *)(void *)o)[x] = tiff_sample_f(s, (size_t)x, 32, false);
        return;
    }
    if (f->depth == 8 && !deep) {
        memcpy(o, s, (size_t)w);
        return;
    }
    for (int x = 0; x < w; x++) {
        if (f->depth == 8)
            o16[x] = ie_to16(s[x]);
        else if (f->depth == 1) {
            const bool dark = s[x >> 3] >> (7 - (x & 7)) & 1;
            if (deep)
                o16[x] = dark ? 0 : 65535;
            else
                o[x] = dark ? 0 : 255;
        } else if (f->depth == 16) {
            const uint32_t v = (uint32_t)(s[x * 2] << 8 | s[x * 2 + 1]);
            if (deep)
                o16[x] = (uint16_t)v;
            else
                o[x] = (uint8_t)((v * 255 + 32767) / 65535);
        } else {
            float v = tiff_sample_f(s, (size_t)x, 32, false);
            if (colour) v = v <= 0 ? 0 : ie_linear_to_srgb(v < 1 ? v : 1);
            v = v <= 0 ? 0 : v >= 1 ? 1 : v;
            if (deep)
                o16[x] = (uint16_t)(v * 65535 + 0.5f);
            else
                o[x] = (uint8_t)(v * 255 + 0.5f);
        }
    }
}

/* A w x h plane, in the numbers of convert_row. For run lengths, `rows` points at the list of row sizes. */
static bool plane(const head *f, unsigned comp, rd rows, rd data, int w, int h, bool colour, int bytes, uint8_t *o) {
    const size_t rb = row_bytes(f, w), need = rb * (size_t)h, line_out = (size_t)w * (size_t)bytes;
    if (!need) return true;
    if (need / 1100 > left_of(&data) + left_of(&rows)) return false; /* no method packs that well */
    uint8_t *tmp = (uint8_t *)calloc(comp >= 2 ? need : rb, 1);
    if (!tmp) return false;
    bool ok = true;
    if (comp == 0) {
        for (int y = 0; y < h; y++) {
            const uint8_t *s = take(&data, rb);
            if (s)
                convert_row(f, s, w, colour, bytes, o + (size_t)y * line_out);
            else
                memset(o + (size_t)y * line_out, 0, line_out);
        }
    } else if (comp == 1) {
        for (int y = 0; y < h; y++) {
            rd s = part(&data, f->psb ? u32(&rows) : u16(&rows));
            memset(tmp, 0, rb);
            unpack_row(s.p, left_of(&s), tmp, rb);
            convert_row(f, tmp, w, colour, bytes, o + (size_t)y * line_out);
        }
    } else if (comp <= 3 && need <= INT_MAX && left_of(&data) <= INT_MAX) {
        ok = stbi_zlib_decode_buffer((char *)tmp, (int)need, (const char *)data.p, (int)left_of(&data)) > 0;
        uint8_t *line = ok && comp == 3 && f->depth == 32 ? (uint8_t *)malloc(rb) : NULL;
        if (ok && comp == 3 && f->depth == 32 && !line) ok = false;
        for (int y = 0; ok && y < h; y++) {
            uint8_t *s = tmp + (size_t)y * rb;
            if (comp == 3 && f->depth == 16) {
                for (size_t x = 2; x + 1 < rb; x += 2) {
                    const unsigned v = (unsigned)(s[x] << 8 | s[x + 1]) + (unsigned)(s[x - 2] << 8 | s[x - 1]);
                    s[x] = (uint8_t)(v >> 8);
                    s[x + 1] = (uint8_t)v;
                }
            } else if (comp == 3) {
                for (size_t x = 1; x < rb; x++) s[x] = (uint8_t)(s[x] + s[x - 1]);
                if (line) { /* bytes of equal weight were stored together */
                    for (int x = 0; x < w; x++)
                        for (int k = 0; k < 4; k++) line[x * 4 + k] = s[k * w + x];
                    memcpy(s, line, rb);
                }
            }
            convert_row(f, s, w, colour, bytes, o + (size_t)y * line_out);
        }
        free(line);
    } else
        ok = false;
    free(tmp);
    return ok;
}

static int colours_of(const head *f) {
    switch (f->mode) {
    case RGB:
    case LAB: return 3;
    case CMYK: return 4;
    default: return 1;
    }
}

/* Ink or grey through a profile. */
static void to_managed(const head *f, uint8_t *const *c, size_t n, uint8_t *o) {
    enum { MOST = 256 };
    const int colours = colours_of(f);
    uint16_t in[MOST * 4], out[MOST * 4];
    for (size_t at = 0, k; at < n; at += k) {
        k = n - at < MOST ? n - at : MOST;
        for (size_t i = 0; i < k; i++)
            for (int j = 0; j < colours; j++) {
                const uint16_t v = f->bytes == 2 ? ((const uint16_t *)(const void *)c[j])[at + i]
                                                 : ie_to16(c[j][at + i]);
                in[i * (size_t)colours + (size_t)j] = f->mode == CMYK ? (uint16_t)(65535 - v) : v; /* stored as light */
            }
        ie_convert_row(f->ink, out, in, k);
        ie_rgba_convert(fmt_of(f), o + at * 4 * (size_t)f->bytes, IE_FMT_RGBA16, out, k);
    }
}

/* Colour planes to RGB; planes and pixels have f->bytes to a number. */
static void to_rgb(const head *f, uint8_t *const *c, size_t n, uint8_t *o) {
    if (f->ink) {
        to_managed(f, c, n, o);
        return;
    }
    if (f->bytes == 4) {
        const int colours = colours_of(f);
        float *q = (float *)(void *)o;
        for (size_t i = 0; i < n; i++, q += 4) {
            for (int k = 0; k < 3; k++) q[k] = ((const float *)(const void *)c[colours == 3 ? k : 0])[i];
            q[3] = 1;
            fmt_from_light(q, 1);
        }
        return;
    }
    for (size_t i = 0; f->bytes == 1 && i < n; i++, o += 4) {
        float rgb[3];
        switch (f->mode) {
        case RGB:
            o[0] = c[0][i];
            o[1] = c[1][i];
            o[2] = c[2][i];
            break;
        case LAB:
            fmt_lab_to_rgb((float)c[0][i] * 100 / 255, (float)c[1][i] - 128, (float)c[2][i] - 128, rgb);
            for (int k = 0; k < 3; k++) o[k] = (uint8_t)(rgb[k] * 255 + 0.5f);
            break;
        case INDEXED:
            for (int k = 0; k < 3; k++) o[k] = f->palette ? f->palette[k * 256 + c[0][i]] : c[0][i];
            break;
        default: o[0] = o[1] = o[2] = c[0][i]; break;
        }
    }
    if (f->bytes == 1) return;
    const uint16_t *s[4];
    for (int k = 0; k < 4; k++) s[k] = (const uint16_t *)(const void *)c[k];
    uint16_t *q = (uint16_t *)(void *)o;
    for (size_t i = 0; i < n; i++, q += 4) {
        float rgb[3];
        switch (f->mode) {
        case RGB:
            q[0] = s[0][i];
            q[1] = s[1][i];
            q[2] = s[2][i];
            break;
        case LAB:
            fmt_lab_to_rgb((float)s[0][i] * 100 / 65535, (float)s[1][i] / 256 - 128, (float)s[2][i] / 256 - 128, rgb);
            for (int k = 0; k < 3; k++) q[k] = (uint16_t)(rgb[k] * 65535 + 0.5f);
            break;
        default: q[0] = q[1] = q[2] = s[0][i]; break;
        }
    }
}

/* A plane of alpha without holes. */
static void all_solid(const head *f, uint8_t *plane, size_t n) {
    if (f->bytes < 4)
        memset(plane, 255, n * (size_t)f->bytes);
    else
        for (size_t i = 0; i < n; i++) ((float *)(void *)plane)[i] = 1;
}

/* Alpha of RGBA pixels, from a plane of the same depth. */
static void put_alpha(const head *f, uint8_t *px, const uint8_t *plane, size_t n) {
    if (f->bytes == 4)
        for (size_t i = 0; i < n; i++) {
            const float a = ((const float *)(const void *)plane)[i];
            ((float *)(void *)px)[i * 4 + 3] = a > 0 ? (a < 1 ? a : 1) : 0;
        }
    else if (f->bytes == 2)
        for (size_t i = 0; i < n; i++) ((uint16_t *)(void *)px)[i * 4 + 3] = ((const uint16_t *)(const void *)plane)[i];
    else
        for (size_t i = 0; i < n; i++) px[i * 4 + 3] = plane[i];
}

/* ---- layer records ---- */

typedef struct chan {
    int id;
    uint64_t len;
    rd data;
} chan;
#define KEPT "psd-keep" /* the attachment that smart objects travel in */
#define SMART_BLOCKS 4

typedef struct keyed {
    char key[5];
    rd data;
} keyed;

typedef struct record {
    int32_t x0, y0, x1, y1;
    int nch;
    chan ch[56];
    char blend[5];
    int opacity, fill, section; /* section: 0 none, 1-2 group, 3 its lower end */
    bool clip, hidden, has_mask, mask_off, apart,
        odd; /* apart: clipped layers do not join its blending; odd: something the editor lacks */
    int32_t mx0, my0, mx1, my1;
    int mask_default;
    char name[IE_LAYER_NAME_MAX];
    bool adjust, missing, solid, vector, old_effects, rough_adjust;
    uint8_t rgb[3];
    ie_adjust adj;
    rd effects, type, own, own_adjust; /* "lfx2", "TySh", "wrLy", "wrAd"; empty when absent */
    uint32_t native;                   /* checksum of the adjustment other programs see */
    keyed smart[SMART_BLOCKS];
    int nsmart;
} record;

/* What the file had that the document does not, for the message. */
typedef struct losses {
    int text, rough_text, fx_group, fx_fill, fx_old, smart, shapes, adjust, rough_adjust, fill_layers, other;
    unsigned fx; /* PSD_FX_... */
    const char *why_text;
    float angle, altitude; /* of the light that effects share */
    ie_buf keep;           /* entries for the "psd-keep" attachment */
    uint32_t nkeep;
} losses;

/* FNV-1a */
static uint32_t checksum(uint32_t h, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
#define CHECK_START 2166136261u

/* Of what shows of a w x h picture at (x0, y0): where and, in 8 bits, what. */
static uint32_t pixels_checksum(ie_format fmt, const void *px, int x0, int y0, int w, int h) {
    uint32_t sum = CHECK_START;
    const size_t bpp = ie_format_bpp(fmt);
    for (int y = 0; px && y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t c[4];
            ie_rgba_convert(IE_FMT_RGBA8, c, fmt, (const uint8_t *)px + ((size_t)y * (size_t)w + (size_t)x) * bpp, 1);
            if (!c[3]) continue;
            const int32_t at[2] = { x0 + x, y0 + y };
            sum = checksum(checksum(sum, at, sizeof at), c, 4);
        }
    return sum;
}

static void put_char(char *s, size_t cap, size_t *n, uint32_t c) {
    char b[4];
    size_t k;
    if (c < 0x20) return;
    if (c < 0x80) {
        b[0] = (char)c;
        k = 1;
    } else if (c < 0x800) {
        b[0] = (char)(0xC0 | c >> 6);
        b[1] = (char)(0x80 | (c & 63));
        k = 2;
    } else if (c < 0x10000) {
        b[0] = (char)(0xE0 | c >> 12);
        b[1] = (char)(0x80 | (c >> 6 & 63));
        b[2] = (char)(0x80 | (c & 63));
        k = 3;
    } else {
        b[0] = (char)(0xF0 | c >> 18);
        b[1] = (char)(0x80 | (c >> 12 & 63));
        b[2] = (char)(0x80 | (c >> 6 & 63));
        b[3] = (char)(0x80 | (c & 63));
        k = 4;
    }
    if (*n + k < cap) {
        memcpy(s + *n, b, k);
        *n += k;
        s[*n] = 0;
    }
}

static const uint8_t *find(const rd *r, const char *key, size_t kn) {
    for (const uint8_t *p = r->p; (size_t)(r->end - p) >= kn; p++)
        if (*p == (uint8_t)key[0] && !memcmp(p, key, kn)) return p + kn;
    return NULL;
}
/* Value of a number in a descriptor, by its key and type. */
static double desc_num(const rd *r, const char *key8, double def) {
    const uint8_t *p = find(r, key8, 8);
    if (!p) return def;
    rd v = { p, r->end, false };
    if (!memcmp(key8 + 4, "long", 4)) {
        const int32_t k = s32(&v);
        return v.bad ? def : k;
    }
    const uint64_t u = (uint64_t)u32(&v) << 32;
    const uint64_t w = u | u32(&v);
    double f;
    memcpy(&f, &w, 8);
    return v.bad || !fmt_finite(f) ? def : f;
}

static void read_adjust(record *l, const char *key, rd b) {
    ie_adjust a;
    l->native = checksum(checksum(CHECK_START, key, 4), b.p, left_of(&b));
    if (psd_adjust_key(key)) {
        if (!psd_adjust_read(key, b.p, left_of(&b), &a)) {
            l->missing = true;
            return;
        }
        l->rough_adjust = true;
    } else if (!memcmp(key, "nvrt", 4))
        a = ie_adjust_default(IE_ADJUST_INVERT);
    else if (!memcmp(key, "post", 4)) {
        a = ie_adjust_default(IE_ADJUST_POSTERIZE);
        a.v[0] = (float)u16(&b);
        if (a.v[0] > 64) l->rough_adjust = true;
    } else if (!memcmp(key, "thrs", 4)) {
        a = ie_adjust_default(IE_ADJUST_THRESHOLD);
        a.v[0] = (float)u16(&b) / 255;
    } else if (!memcmp(key, "levl", 4)) {
        a = ie_adjust_default(IE_ADJUST_LEVELS);
        u16(&b);
        for (int i = 0; i < 4 && left_of(&b) >= 10; i++) {
            float v[5];
            for (int k = 0; k < 5; k++) v[k] = (float)u16(&b);
            if (i == 0) {
                a.v[0] = v[0] / 255;
                a.v[1] = v[1] / 255;
                a.v[2] = v[4] / 100;
                a.v[3] = v[2] / 255;
                a.v[4] = v[3] / 255;
            } else if (v[0] != 0 || v[1] != 255 || v[2] != 0 || v[3] != 255 || v[4] != 100)
                l->rough_adjust = true; /* one channel only */
        }
    } else if (!memcmp(key, "curv", 4)) {
        a = ie_adjust_default(IE_ADJUST_CURVES);
        const bool map = u8(&b) != 0;
        const unsigned version = u16(&b);
        const uint32_t bits = u32(&b);
        if (map || version > 4)
            l->rough_adjust = true;
        else
            for (int c = 0; c < 32; c++) {
                const bool on = version == 1 ? (bits >> c & 1) != 0 : (uint32_t)c < bits;
                if (!on || b.bad) continue;
                const unsigned n = u16(&b);
                bool plain = n == 2;
                for (unsigned i = 0; i < n && !b.bad; i++) {
                    const float y = (float)u16(&b) / 255, x = (float)u16(&b) / 255;
                    if (x != y) plain = false;
                    if (c == 0 && i < IE_CURVE_MAX) {
                        a.px[i] = x;
                        a.py[i] = y;
                        a.npts = (int32_t)i + 1;
                    }
                }
                if (c ? !plain : n > IE_CURVE_MAX) l->rough_adjust = true;
            }
    } else if (!memcmp(key, "hue2", 4)) {
        a = ie_adjust_default(IE_ADJUST_HUE);
        u16(&b);
        if (u8(&b)) l->rough_adjust = true; /* colorize */
        take(&b, 7);
        a.v[0] = (float)s16(&b);
        a.v[1] = (float)s16(&b) / 100;
        a.v[2] = (float)s16(&b) / 100;
        for (int i = 0; i < 6; i++) {
            take(&b, 8);
            if (s16(&b) | s16(&b) | s16(&b)) l->rough_adjust = true;
        }
    } else { /* "brit", or its newer form in a descriptor */
        const bool desc = !memcmp(key, "CgEd", 4);
        if (l->adjust && !desc) return;
        a = ie_adjust_default(IE_ADJUST_BRIGHTNESS);
        const double br = desc ? desc_num(&b, "Brghlong", 0) : s16(&b),
                     co = desc ? desc_num(&b, "Cntrlong", 0) : s16(&b);
        a.v[0] = (float)br / 255;
        a.v[1] = (float)co / 100;
        l->rough_adjust = true; /* close, but not the same maths */
    }
    l->adj = ie_adjust_clean(&a);
    l->adjust = true;
}

/* "wrAd", our own: the settings as the editor has them. They count unless the
 * block that other programs see has changed since. */
static void read_own_adjust(record *l) {
    rd b = l->own_adjust;
    if (!left_of(&b)) return;
    ie_adjust a;
    memset(&a, 0, sizeof a);
    a.type = (int32_t)u32(&b);
    a.npts = (int32_t)u32(&b);
    for (int i = 0; i < IE_ADJUST_VALUES + IE_CURVE_MAX; i++) {
        const uint32_t u = u32(&b);
        memcpy(i < IE_ADJUST_VALUES ? &a.v[i] : &a.px[i - IE_ADJUST_VALUES], &u, 4);
    }
    if (b.bad || a.type < 0 || a.type >= IE_ADJUST_COUNT) return;
    const uint32_t seen = left_of(&b) >= 4 ? u32(&b) : 0;
    if (l->adjust && seen != l->native) return;
    l->adj = ie_adjust_clean(&a);
    l->adjust = true;
    l->missing = l->rough_adjust = false;
}

static bool is_key(const char *k, const char *list) {
    for (; *list; list += 4)
        if (!memcmp(k, list, 4)) return true;
    return false;
}

static void read_blocks(record *l, const head *f, rd *r) {
    while (left_of(r) >= 12) {
        if (memcmp(r->p, "8BIM", 4) && memcmp(r->p, "8B64", 4)) {
            r->p++;
            continue;
        } /* padding */
        r->p += 4;
        char key[5] = "";
        memcpy(key, r->p, 4);
        r->p += 4;
        rd b = part(r, len_of(r, f->psb && is_key(key, "LMskLr16Lr32LayrMt16Mt32MtrnAlphFMsklnk2FEidFXidPxSD")));
        if (!strcmp(key, "luni")) {
            const uint32_t n = u32(&b);
            size_t at = 0;
            char s[IE_LAYER_NAME_MAX] = "";
            for (uint32_t i = 0; i < n && !b.bad; i++) {
                uint32_t c = u16(&b);
                if (c >= 0xD800 && c < 0xDC00) {
                    const uint32_t c2 = u16(&b);
                    c = 0x10000 + ((c - 0xD800) << 10) + ((c2 - 0xDC00) & 1023);
                    i++;
                }
                put_char(s, sizeof s, &at, c);
            }
            if (s[0]) memcpy(l->name, s, sizeof s);
        } else if (!strcmp(key, "lsct") || !strcmp(key, "lsdk")) {
            l->section = (int)u32(&b);
            if (left_of(&b) >= 8) {
                u32(&b);
                memcpy(l->blend, take(&b, 4), 4);
            }
        } else if (!strcmp(key, "iOpa"))
            l->fill = (int)u8(&b);
        else if (!strcmp(key, "clbl"))
            l->apart = left_of(&b) && u8(&b) == 0;
        else if (!strcmp(key, "wrAd"))
            l->own_adjust = b;
        else if (!strcmp(key, "wrLy"))
            l->own = b;
        else if (is_key(key, "nvrtpostthrslevlcurvhue2britCgEd") || psd_adjust_key(key))
            read_adjust(l, key, b);
        else if (is_key(key, "PtFlGdFlclrL"))
            l->missing = true;
        else if (!strcmp(key, "SoCo")) {
            const double c[3] = { desc_num(&b, "Rd  doub", -1), desc_num(&b, "Grn doub", -1),
                                  desc_num(&b, "Bl  doub", -1) };
            l->solid = c[0] >= 0 && c[1] >= 0 && c[2] >= 0;
            if (!l->solid) l->missing = true;
            for (int i = 0; i < 3; i++) l->rgb[i] = (uint8_t)(c[i] <= 0 ? 0 : c[i] >= 255 ? 255 : c[i] + 0.5);
            l->odd = true;
        } else if (is_key(key, "vmskvsmsvstkvscg"))
            l->vector = true;
        else if (!strcmp(key, "TySh"))
            l->type = b;
        else if (is_key(key, "SoLdPlLdSoLEplLd")) { /* these come with their pixels */
            if (l->nsmart < SMART_BLOCKS) {
                memcpy(l->smart[l->nsmart].key, key, 5);
                l->smart[l->nsmart++].data = b;
            }
        } else if (!strcmp(key, "lfx2") || (!strcmp(key, "lmfx") && !left_of(&l->effects)))
            l->effects = b;
        else if (!strcmp(key, "lrFX"))
            l->old_effects = true;
        /* Ids, label colours, locks and defaults. Anything else would be lost. */
        else if (!is_key(key, "lnsrlyidinfxknkolspflclrshmdfxrpfcmybrsttslylmgmvmgm"))
            l->odd = true;
    }
    read_own_adjust(l);
}

static void read_record(record *l, const head *f, rd *r) {
    memset(l, 0, sizeof *l);
    l->fill = 255;
    l->y0 = s32(r);
    l->x0 = s32(r);
    l->y1 = s32(r);
    l->x1 = s32(r);
    const unsigned n = u16(r);
    for (unsigned i = 0; i < n && !r->bad; i++) {
        const int id = s16(r);
        const uint64_t len = len_of(r, f->psb);
        if (l->nch < 56) {
            l->ch[l->nch].id = id;
            l->ch[l->nch++].len = len;
        } else
            r->bad = true;
    }
    u32(r); /* 8BIM */
    const uint8_t *key = take(r, 4);
    if (key) memcpy(l->blend, key, 4);
    l->opacity = (int)u8(r);
    l->clip = u8(r) != 0;
    l->hidden = (u8(r) & 2) != 0;
    u8(r);
    rd x = part(r, u32(r));
    rd m = part(&x, u32(&x));
    if (left_of(&m) >= 18) {
        l->my0 = s32(&m);
        l->mx0 = s32(&m);
        l->my1 = s32(&m);
        l->mx1 = s32(&m);
        l->mask_default = (int)u8(&m);
        l->mask_off = (u8(&m) & 2) != 0;
        l->has_mask = true;
    }
    part(&x, u32(&x)); /* blending ranges */
    const uint32_t pn = u8(&x);
    rd s = part(&x, pn);
    size_t at = 0;
    while (left_of(&s)) put_char(l->name, sizeof l->name, &at, u8(&s));
    take(&x, (4 - ((pn + 1) & 3)) & 3);
    read_blocks(l, f, &x);
}

/* From IE_BLEND_SOFT_DARKEN on, only the nearest thing the format has. */
static const char *const BLEND_KEY[IE_BLEND_COUNT] = { "norm", "mul ", "scrn", "over", "dark", "lite", "div ",
                                                       "idiv", "hLit", "sLit", "diff", "smud", "hue ", "sat ",
                                                       "colr", "lum ", "diss", "lbrn", "lddg", "dkCl", "lgCl",
                                                       "vLit", "lLit", "pLit", "hMix", "fsub", "fdiv", "dark",
                                                       "lite", "sLit", "sLit", "mul ", "colr", "lum " };
static bool blend_of(const char *k, ie_blend *b) {
    *b = IE_BLEND_NORMAL;
    for (int i = 0; i < IE_BLEND_COUNT; i++)
        if (!memcmp(k, BLEND_KEY[i], 4)) {
            *b = (ie_blend)i;
            return true;
        }
    return !memcmp(k, "pass", 4) || !k[0];
}

static const chan *channel(const record *l, int id) {
    for (int i = 0; i < l->nch; i++)
        if (l->ch[i].id == id) return &l->ch[i];
    return NULL;
}
static bool layer_plane(const head *f, const chan *c, int w, int h, bool colour, int bytes, uint8_t *o) {
    rd d = c->data;
    const unsigned comp = u16(&d);
    rd rows = { d.p, d.p, false };
    if (d.bad) return false;
    if (comp == 1) rows = part(&d, (uint64_t)h * (f->psb ? 4 : 2));
    return plane(f, comp, rows, d, w, h, colour, bytes, o);
}
static bool rect_ok(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    const int64_t w = (int64_t)x1 - x0, h = (int64_t)y1 - y0, far = IE_DOC_MAX_SIDE * 4;
    return ie_doc_size_ok(w, h) && x0 > -far && y0 > -far && x0 < far && y0 < far;
}

/* Layer pixels in fmt_of(f). NULL when there is no memory or the data is damaged. */
static uint8_t *layer_pixels(const head *f, const record *l, int w, int h) {
    const size_t n = (size_t)w * (size_t)h, size = n * (size_t)f->bytes; /* of a plane */
    const int colours = colours_of(f);
    uint8_t *px = (uint8_t *)malloc(size * 4), *buf = (uint8_t *)malloc(size * (size_t)colours);
    bool ok = px && buf;
    uint8_t *c[4] = { NULL, NULL, NULL, NULL };
    for (int i = 0; ok && i < colours; i++) {
        const chan *k = channel(l, i);
        c[i] = buf + size * (size_t)i;
        if (k)
            ok = layer_plane(f, k, w, h, true, f->bytes, c[i]);
        else
            memset(c[i], 0, size);
    }
    if (ok) {
        to_rgb(f, c, n, px);
        const chan *a = channel(l, -1);
        if (a)
            ok = layer_plane(f, a, w, h, false, f->bytes, buf);
        else
            all_solid(f, buf, n);
        if (ok) put_alpha(f, px, buf, n);
    }
    free(buf);
    if (!ok) {
        free(px);
        px = NULL;
    }
    return px;
}

/* The mask over the whole canvas, 255 = shows. Multiplied into m. */
static bool apply_mask(const head *f, const record *l, uint8_t *m) {
    const size_t W = (size_t)f->w, H = (size_t)f->h;
    /* The corners come from the file, so they can be anywhere. */
    const int64_t wide = (int64_t)l->mx1 - l->mx0, high = (int64_t)l->my1 - l->my0;
    const chan *c = channel(l, -2);
    uint8_t *p = NULL;
    int w = 0, h = 0;
    if (c && c->len > 2 && wide > 0 && high > 0) {
        if (!rect_ok(l->mx0, l->my0, l->mx1, l->my1)) return false;
        w = (int)wide;
        h = (int)high;
        if (!(p = (uint8_t *)malloc((size_t)w * (size_t)h))) return false;
        if (!layer_plane(f, c, w, h, false, 1, p)) {
            free(p);
            return false;
        }
    }
    for (size_t y = 0; y < H; y++)
        for (size_t x = 0; x < W; x++) {
            const int64_t mx = (int64_t)x - l->mx0, my = (int64_t)y - l->my0;
            const int v = p && mx >= 0 && my >= 0 && mx < w && my < h ? p[my * w + mx] : l->mask_default;
            m[y * W + x] = (uint8_t)((m[y * W + x] * v + 127) / 255);
        }
    free(p);
    return true;
}

/* ---- the picture of all layers together ---- */

static uint8_t *merged(const head *f, rd r, bool see_through, fmt_err e) {
    const size_t n = (size_t)f->w * (size_t)f->h, size = n * (size_t)f->bytes;
    const int colours = colours_of(f), planes = see_through ? colours + 1 : colours;
    if (f->channels < colours) {
        fmt_fail(e, "The PSD file is damaged: it lacks a colour channel.");
        return NULL;
    }
    const unsigned comp = u16(&r);
    if (r.bad || comp > 1) {
        fmt_fail(e, "The PSD file is damaged: its picture is missing.");
        return NULL;
    }
    uint8_t *px = (uint8_t *)malloc(size * 4), *buf = (uint8_t *)malloc(size * (size_t)planes);
    bool ok = (px && buf) || fmt_fail(e, "Out of memory.");
    rd rows = { r.p, r.p, false };
    if (comp == 1) rows = part(&r, (uint64_t)f->h * (uint64_t)f->channels * (f->psb ? 4 : 2));
    uint8_t *c[5] = { NULL, NULL, NULL, NULL, NULL };
    for (int i = 0; ok && i < planes; i++) {
        c[i] = buf + size * (size_t)i;
        rd mine = rows, data;
        uint64_t len = (uint64_t)row_bytes(f, f->w) * (uint64_t)f->h;
        if (comp == 1) {
            mine = part(&rows, (uint64_t)f->h * (f->psb ? 4 : 2));
            rd sum = mine;
            len = 0;
            for (int y = 0; y < f->h; y++) len += f->psb ? u32(&sum) : u16(&sum);
        }
        data = part(&r, len);
        ok = plane(f, comp, mine, data, f->w, f->h, i < colours, f->bytes, c[i]) ||
             fmt_fail(e, "The PSD file is damaged: its picture is missing.");
    }
    if (ok) {
        to_rgb(f, c, n, px);
        if (see_through)
            put_alpha(f, px, c[colours], n);
        else {
            all_solid(f, buf, n);
            put_alpha(f, px, buf, n);
        }
        /* Stored on white; take that out again. */
        float *real = (float *)(void *)px;
        for (size_t i = 0; f->bytes == 4 && see_through && i < n; i++, real += 4) {
            const float a = real[3];
            if (a <= 0 || a >= 1) continue;
            for (int k = 0; k < 3; k++) real[k] = (ie_srgb_to_linear(real[k]) - 1 + a) / a;
            fmt_from_light(real, 1);
        }
        const bool deep = f->bytes == 2;
        const int64_t top = deep ? 65535 : 255;
        uint16_t *q = (uint16_t *)(void *)px;
        for (size_t i = 0; f->bytes < 4 && see_through && i < n; i++) {
            const int64_t a = deep ? q[i * 4 + 3] : px[i * 4 + 3];
            if (a > 0 && a < top)
                for (size_t k = i * 4; k < i * 4 + 3; k++) {
                    int64_t v = (((deep ? q[k] : px[k]) - top + a) * top + a / 2) / a;
                    v = v < 0 ? 0 : v > top ? top : v;
                    if (deep)
                        q[k] = (uint16_t)v;
                    else
                        px[k] = (uint8_t)v;
                }
        }
    }
    free(buf);
    if (!ok) {
        free(px);
        px = NULL;
    }
    return px;
}

/* Do the layers, as this editor combines them, look like the original? */
static bool looks_same(ie_doc *d, ie_format fmt, const uint8_t *want) {
    const size_t n = (size_t)ie_doc_width(d) * (size_t)ie_doc_height(d);
    uint8_t *px = (uint8_t *)malloc(n * 4);
    if (!px || !ie_doc_flatten_px(d, IE_FMT_RGBA8, px)) {
        free(px);
        return true;
    }
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t b[4];
        ie_rgba_convert(IE_FMT_RGBA8, b, fmt, want + i * ie_format_bpp(fmt), 1);
        const uint8_t *a = px + i * 4;
        int worst = abs(a[3] - b[3]);
        for (int c = 0; c < 3; c++) {
            const int k = abs(a[c] * a[3] - b[c] * b[3]) / 255;
            if (k > worst) worst = k;
        }
        if (worst > 24) off++;
    }
    free(px);
    return off <= n / 200;
}

static bool add_flat(ie_doc *d, const char *name, bool visible, ie_format fmt, const uint8_t *px) {
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "%s", name);
    p.opacity = 1;
    p.visible = visible;
    return ie_doc_load_format(d, fmt) &&
           ie_doc_load_entry_px(d, IE_LAYER_RASTER, 0, &p, 0, 0, ie_doc_width(d), ie_doc_height(d), fmt, px);
}

static char *own_string(rd *b) {
    const uint32_t n = u32(b);
    const uint8_t *p = take(b, n);
    char *s = p ? (char *)malloc((size_t)n + 1) : NULL;
    if (s) {
        memcpy(s, p, n);
        s[n] = 0;
    }
    return s;
}

static float own_float(rd *b) {
    const uint32_t u = u32(b);
    float f;
    memcpy(&f, &u, 4);
    return f;
}

/* "wrLy": a text or a shape as the editor has it. False when it is not there, or
 * another program changed the layer since. */
static bool read_own(const record *l, uint32_t shown, ie_text *t, bool *is_text, ie_shape *shape,
                     ie_anchor **anchors) {
    rd b = l->own;
    if (u32(&b) != 1) return false;
    const uint32_t seen = u32(&b), kind = u32(&b);
    const rd type = l->type;
    if (b.bad || seen != (left_of(&type) ? checksum(CHECK_START, type.p, left_of(&type)) : shown)) return false;
    if (kind == 2) {
        char *s = own_string(&b);
        const bool ok = s && ie_shape_read(s, shape, anchors);
        free(s);
        *is_text = false;
        return ok;
    }
    if (kind != 1) return false;
    char *text = own_string(&b), *font = own_string(&b), *rich = own_string(&b);
    bool ok = text && font && rich && strlen(text) < sizeof t->text && strlen(font) < sizeof t->font;
    if (ok) {
        memset(t, 0, sizeof *t);
        memcpy(t->text, text, strlen(text) + 1);
        memcpy(t->font, font, strlen(font) + 1);
        const double x = own_float(&b), x2 = own_float(&b), y = own_float(&b), y2 = own_float(&b);
        t->x = x + x2;
        t->y = y + y2;
        t->size = own_float(&b);
        t->line = own_float(&b);
        t->align = (int32_t)u32(&b);
        for (int i = 0; i < 3; i++) t->rgb[i] = (uint8_t)u8(&b);
        ok = !b.bad && (!rich[0] || ie_text_read(rich, t));
    }
    free(text);
    free(font);
    free(rich);
    *is_text = true;
    return ok;
}

/* The last entry is a text or shape layer again, if the file says so. */
static void load_text_or_shape(ie_doc *d, const record *l, uint32_t shown, losses *lost) {
    ie_text *t = (ie_text *)malloc(sizeof *t);
    ie_shape shape;
    ie_anchor *anchors = NULL;
    bool is_text = false, done = false;
    rd type = l->type;
    if (t && left_of(&l->own) && read_own(l, shown, t, &is_text, &shape, &anchors))
        done = is_text ? ie_doc_load_text(d, t) : ie_doc_load_shape(d, &shape);
    if (!done && left_of(&type)) {
        const char *why = "damaged text";
        bool rough = false;
        done = t && psd_text_read(type.p, left_of(&type), t, &why, &rough) && ie_doc_load_text(d, t);
        if (done)
            lost->rough_text += rough;
        else {
            lost->text++;
            lost->why_text = why;
        }
    } else if (!done && l->vector)
        lost->shapes++;
    free(anchors);
    free(t);
}

/* Keeps the blocks of a smart object for saving, found again by its pixels. */
static void keep_smart(const record *l, uint32_t shown, losses *lost) {
    lost->smart++;
    pd_w32(&lost->keep, shown);
    pd_w32(&lost->keep, (uint32_t)l->nsmart);
    for (int i = 0; i < l->nsmart; i++) {
        const rd b = l->smart[i].data;
        ie_buf_append(&lost->keep, l->smart[i].key, 4);
        pd_w32(&lost->keep, (uint32_t)left_of(&b));
        ie_buf_append(&lost->keep, b.p, left_of(&b));
    }
    lost->nkeep++;
}

/* All layers into a new document, or NULL. */
static ie_doc *load_layers(const head *f, record *rec, int count, losses *lost, bool *odd) {
    ie_doc *d = ie_doc_new(f->w, f->h);
    const size_t n = (size_t)f->w * (size_t)f->h;
    int depth = 0;
    bool skipped[IE_DOC_MAX_DEPTH + 2] = { false }; /* per depth: the last layer that could be a base is missing */
    bool ok = d && ie_doc_load_format(d, fmt_of(f));
    for (int i = 0; ok && i < count; i++) {
        record *l = &rec[i];
        if (l->section == 3) {
            if (++depth <= IE_DOC_MAX_DEPTH) skipped[depth] = false;
            continue;
        }
        const bool group = l->section == 1 || l->section == 2;
        if (group && depth > 0) depth--;
        const ie_layer_kind kind = group ? IE_LAYER_GROUP : l->adjust ? IE_LAYER_ADJUST : IE_LAYER_RASTER;
        const bool sized = l->x1 > l->x0 && l->y1 > l->y0;
        ie_layer_props p;
        memset(&p, 0, sizeof p);
        snprintf(p.name, sizeof p.name, "%s", l->name[0] ? l->name : group ? "Group" : "Layer");
        p.opacity = (float)(l->opacity * l->fill) / (255.0f * 255.0f);
        p.visible = !l->hidden;
        p.mask_off = l->mask_off;
        p.adjust = l->adj;
        p.pass_through = group && !memcmp(l->blend, "pass", 4);
        if (!blend_of(l->blend, &p.blend)) *odd = true;
        if (l->odd) lost->other++;
        if (l->adjust && l->rough_adjust) lost->rough_adjust++;
        if (l->old_effects && !left_of(&l->effects)) lost->fx_old++;
        if (left_of(&l->effects)) {
            ie_style style;
            unsigned fx = 0;
            psd_fx_read(l->effects.p, left_of(&l->effects), lost->angle, lost->altitude, &style, &fx);
            lost->fx |= fx;
            if (kind == IE_LAYER_RASTER) {
                p.style = style;
                if (l->fill < 255 && ie_style_any(&style)) lost->fx_fill++;
            } else if (ie_style_any(&style))
                lost->fx_group++;
        }
        if (depth > IE_DOC_MAX_DEPTH) {
            ok = false;
            break;
        }
        if (l->missing) {
            if (l->solid || sized)
                lost->fill_layers++;
            else
                lost->adjust++;
        }
        if (l->missing && !sized) {
            if (!l->clip) skipped[depth] = true;
            continue;
        }
        if (!l->clip) skipped[depth] = false;
        p.clip = l->clip && !skipped[depth];
        const bool next_clips = !l->clip && i + 1 < count && rec[i + 1].clip && !rec[i + 1].section;
        if (next_clips && (l->apart || l->fill < 255)) *odd = true;

        uint8_t *px = NULL;
        ie_format fmt = fmt_of(f);
        int x = l->x0, y = l->y0, w = 0, h = 0;
        if (kind == IE_LAYER_RASTER && sized) {
            /* The corners come from the file: check them before subtracting. */
            if (!rect_ok(l->x0, l->y0, l->x1, l->y1)) {
                ok = false;
                break;
            }
            w = l->x1 - l->x0;
            h = l->y1 - l->y0;
            if (!(px = layer_pixels(f, l, w, h))) {
                ok = false;
                break;
            }
        } else if (kind == IE_LAYER_RASTER && l->solid && !l->vector) {
            x = y = 0;
            w = f->w;
            h = f->h;
            fmt = IE_FMT_RGBA8;
            if (!(px = (uint8_t *)malloc(n * 4))) {
                ok = false;
                break;
            }
            for (size_t k = 0; k < n; k++) {
                memcpy(px + k * 4, l->rgb, 3);
                px[k * 4 + 3] = 255;
            }
        } else
            x = y = 0;
        ok = ie_doc_load_entry_px(d, kind, depth, &p, x, y, w, h, fmt, px);
        if (ok && kind == IE_LAYER_RASTER && (left_of(&l->own) || left_of(&l->type) || l->vector || l->nsmart)) {
            const uint32_t shown = pixels_checksum(fmt, px, x, y, w, h);
            load_text_or_shape(d, l, shown, lost);
            if (l->nsmart) keep_smart(l, shown, lost);
        }

        const int at = ok ? ie_doc_layer_count(d) - 1 : 0;
        if (ok && l->clip && ie_doc_clip_base(d, at) < 0) *odd = true;
        uint8_t *m = NULL;
        if (ok && l->has_mask) {
            ok = (m = (uint8_t *)malloc(n)) != NULL;
            if (ok) {
                memset(m, 255, n);
                ok = apply_mask(f, l, m);
            }
            for (size_t k = 0; ok && k < n; k++) m[k] = (uint8_t)(255 - m[k]);
            ok = ok && ie_doc_load_mask(d, 0, 0, f->w, f->h, m);
        }
        free(m);
        free(px);
    }
    if (!ok || ie_doc_layer_count(d) == 0) {
        ie_doc_free(d);
        return NULL;
    }
    return d;
}

/* ---- what to tell ---- */

static void add(char *note, size_t cap, const char *fmt, ...) {
    const size_t n = strlen(note);
    if (n + 3 >= cap) return;
    if (n) memcpy(note + n, "; ", 3);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(note + strlen(note), cap - strlen(note), fmt, ap);
    va_end(ap);
}
static const char *s_of(int n) { return n == 1 ? "" : "s"; }

/* The list of what was not taken over, or an empty string. */
static void told(const losses *l, char *note, size_t cap) {
    note[0] = 0;
    if (l->text) add(note, cap, "%d text layer%s now pixels (%s)", l->text, s_of(l->text), l->why_text);
    if (l->rough_text)
        add(note, cap, "editing the text of %d layer%s drops some of its formatting", l->rough_text,
            s_of(l->rough_text));
    if (l->fx & PSD_FX_GRADIENT) add(note, cap, "gradient effects left out");
    if (l->fx & PSD_FX_PATTERN) add(note, cap, "pattern overlays left out");
    if (l->fx & PSD_FX_SATIN) add(note, cap, "satin left out");
    if (l->fx & PSD_FX_COPIES) add(note, cap, "only one of each kind of effect on a layer");
    if (l->fx & PSD_FX_DETAIL) add(note, cap, "some effect settings simplified");
    if (l->fx & PSD_FX_DAMAGED || l->fx_old) add(note, cap, "effects that could not be read left out");
    if (l->fx_group) add(note, cap, "effects on groups left out");
    if (l->fx_fill) add(note, cap, "fill opacity also fades effects");
    if (l->shapes) add(note, cap, "%d vector shape%s or mask%s now pixels", l->shapes, s_of(l->shapes), s_of(l->shapes));
    if (l->smart)
        add(note, cap, "%d smart object%s shown as pixels, kept in the PSD while you leave %s unpainted", l->smart,
            s_of(l->smart), l->smart == 1 ? "it" : "them");
    if (l->adjust) add(note, cap, "%d adjustment%s left out", l->adjust, s_of(l->adjust));
    if (l->rough_adjust)
        add(note, cap, "%d adjustment%s close to the original, not exact", l->rough_adjust, s_of(l->rough_adjust));
    if (l->fill_layers) add(note, cap, "%d fill layer%s simplified", l->fill_layers, s_of(l->fill_layers));
    if (l->other) add(note, cap, "other settings on %d layer%s left out", l->other, s_of(l->other));
}

/* Anything that makes the document less than the file. Smart objects travel
 * along, and adjustments of the editor's own maths are still adjustments. */
static bool any_lost(const losses *l) {
    return l->text || l->rough_text || l->fx || l->fx_group || l->fx_fill || l->fx_old || l->shapes || l->adjust ||
           l->rough_adjust || l->fill_layers || l->other;
}

/* The smart objects and what they hold become an attachment of the document. */
static void attach_smart(ie_doc *d, const losses *l, const ie_buf *global, uint32_t nglobal) {
    if (!l->nkeep || l->keep.failed || global->failed) return;
    ie_buf b;
    memset(&b, 0, sizeof b);
    ie_buf_append(&b, "PSDK", 4);
    pd_w32(&b, nglobal);
    ie_buf_append(&b, global->data, global->len);
    pd_w32(&b, l->nkeep);
    ie_buf_append(&b, l->keep.data, l->keep.len);
    if (!b.failed) (void)ie_doc_load_attachment(d, KEPT, b.data, b.len);
    ie_buf_free(&b);
}

/* The block with the layer records: its own length is not part of r. */
static record *read_layers(const head *f, rd *r, int *count, bool *see_through) {
    int n = s16(r);
    *see_through = n < 0;
    if (n < 0) n = -n;
    *count = 0;
    if (r->bad || n == 0 || (size_t)n > left_of(r) / 34) return NULL;
    record *rec = (record *)malloc((size_t)n * sizeof *rec);
    if (!rec) return NULL;
    for (int i = 0; i < n; i++) read_record(&rec[i], f, r);
    if (r->bad) {
        free(rec);
        return NULL;
    }
    for (int i = 0; i < n; i++)
        for (int c = 0; c < rec[i].nch; c++) rec[i].ch[c].data = part(r, rec[i].ch[c].len);
    *count = n;
    return rec;
}

ie_doc *psd_decode(const uint8_t *data, size_t len, const char *layer_name, bool *simplified, char *note,
                   size_t notelen, fmt_err e) {
    rd r = { data, data + len, false };
    head f;
    memset(&f, 0, sizeof f);
    take(&r, 4);
    f.psb = u16(&r) == 2;
    take(&r, 6);
    f.channels = (int)u16(&r);
    f.h = (int)u32(&r);
    f.w = (int)u32(&r);
    f.depth = (int)u16(&r);
    f.mode = (int)u16(&r);
    if (r.bad || f.channels < 1 || f.channels > 56) {
        fmt_fail(e, "The PSD file is damaged.");
        return NULL;
    }
    if (!fmt_size_ok(f.w, f.h, e)) return NULL;
    if ((f.depth != 1 && f.depth != 8 && f.depth != 16 && f.depth != 32) || (f.depth == 1) != (f.mode == BITMAP) ||
        f.mode > LAB || f.mode == 5 || f.mode == 6) {
        fmt_fail(e, "This kind of PSD file is not supported.");
        return NULL;
    }
    rd pal = part(&r, u32(&r));
    if (f.mode == INDEXED && left_of(&pal) >= 768) f.palette = pal.p;
    const bool light = f.depth == 32 && (f.mode == RGB || f.mode == GREY || f.mode == DUOTONE);
    f.bytes = light ? 4 : f.depth > 8 && f.mode != INDEXED ? 2 : 1;
    *simplified = (f.depth > 16 && !light) || (f.mode != RGB && f.mode != GREY && f.mode != INDEXED);
    rd icc = { NULL, NULL, false };
    double dpi = 0;
    bool real = true; /* does the file hold the picture as a whole? */
    losses lost;
    memset(&lost, 0, sizeof lost);
    lost.angle = 120;
    lost.altitude = 30;
    ie_buf global;
    memset(&global, 0, sizeof global);
    uint32_t nglobal = 0;
    ie_guide guides[IE_MAX_GUIDES];
    int nguides = 0;
    for (rd res = part(&r, u32(&r)); left_of(&res) >= 12;) {
        take(&res, 4);
        const unsigned id = u16(&res);
        take(&res, (u8(&res) + 2) / 2 * 2 - 1); /* a name, even with its length byte */
        const uint32_t n = u32(&res);
        rd b = part(&res, n);
        if (n & 1) take(&res, 1);
        if (id == 1039) icc = b;
        if (id >= 2000 && id < 2998) *simplified = true; /* saved paths */
        if (id == 1032) {                                /* grid and guides; positions are 1/32 pixels */
            take(&b, 12);
            const uint32_t count = u32(&b);
            if (count > IE_MAX_GUIDES) *simplified = true;
            for (uint32_t g = 0; g < count && nguides < IE_MAX_GUIDES && left_of(&b) >= 5; g++) {
                const int32_t at = (int32_t)u32(&b);
                const bool across = u8(&b) != 0; /* 1 = a horizontal line */
                guides[nguides++] = (ie_guide){ !across, at / 32.0 };
            }
        }
        if (id == 1005) { /* always per inch; the unit is for display */
            rd q = b;
            const double v = u32(&q) / 65536.0;
            if (!q.bad) dpi = v;
        }
        if (id == 1037 || id == 1049) {
            rd q = b;
            const int32_t v = s32(&q);
            if (!q.bad && v >= -360 && v <= 360) *(id == 1037 ? &lost.angle : &lost.altitude) = (float)v;
        }
        if (id == 1057) {
            u32(&b);
            const uint32_t v = u8(&b);
            if (!b.bad) real = v != 0;
        }
    }
    ie_profile *profile = f.mode == RGB || f.mode == INDEXED || light ? fmt_rgb_profile(icc.p, left_of(&icc)) : NULL;
    if (light && profile) {
        ie_profile *own = ie_profile_with_curve(profile, false);
        ie_profile_unref(profile);
        profile = own;
    }
    ie_convert *ink = NULL;
    if (f.mode == CMYK && !(ink = fmt_to_srgb(IE_PROFILE_CMYK, icc.p, left_of(&icc)))) {
        fmt_fail(e, "Out of memory.");
        return NULL;
    }
    if (f.mode == GREY && !light && (ink = fmt_to_srgb(IE_PROFILE_GREY, icc.p, left_of(&icc))) != NULL)
        *simplified = true;
    f.ink = ink;
    rd sec = part(&r, len_of(&r, f.psb));
    int count = 0;
    bool see_through = false;
    record *rec = NULL;
    if (left_of(&sec) > 4) {
        rd info = part(&sec, len_of(&sec, f.psb));
        if (left_of(&info) > 2) rec = read_layers(&f, &info, &count, &see_through);
        part(&sec, u32(&sec));                /* the global mask */
        while (left_of(&sec) >= 12) { /* deep documents have their layers here */
            if (memcmp(sec.p, "8BIM", 4) && memcmp(sec.p, "8B64", 4)) {
                sec.p++;
                continue;
            }
            sec.p += 4;
            char key[5] = "";
            memcpy(key, sec.p, 4);
            sec.p += 4;
            rd b = part(&sec,
                        len_of(&sec, f.psb && is_key(key, "LMskLr16Lr32LayrMt16Mt32MtrnAlphFMsklnk2FEidFXidPxSD")));
            if (is_key(key, "Lr16Lr32Layr")) {
                if (!rec) rec = read_layers(&f, &b, &count, &see_through);
            } else if (is_key(key, "lnk2lnkDlnk3lnkE")) { /* what smart objects hold */
                ie_buf_append(&global, key, 4);
                pd_w32(&global, (uint32_t)left_of(&b));
                ie_buf_append(&global, b.p, left_of(&b));
                nglobal++;
            }
            else if (is_key(key, "Mt16Mt32Mtrn"))
                see_through = true;
        }
    }
    int shown = 0;
    for (int i = 0; i < count; i++)
        if (rec[i].section != 3) shown++;
    if (see_through && f.channels <= colours_of(&f)) see_through = false;

    ie_doc *d = NULL;
    bool odd = false, too_many = shown > IE_DOC_MAX_LAYERS;
    if (rec && !too_many && f.mode != INDEXED && f.mode != BITMAP && f.mode != MULTI)
        d = load_layers(&f, rec, count, &lost, &odd);
    free(rec);
    fmt_err quiet = { NULL, 0 };
    uint8_t *px = real || !d ? merged(&f, r, see_through, d ? quiet : e) : NULL;
    if (d) {
        /* Other programs blend plain sRGB values, except with 32 bits. Files
         * from this one may not. */
        ie_doc_set_srgb_blending(d, !light);
        bool same = !px || looks_same(d, fmt_of(&f), px);
        if (!same) {
            ie_doc_set_srgb_blending(d, light);
            if (!(same = looks_same(d, fmt_of(&f), px))) ie_doc_set_srgb_blending(d, !light);
        }
        if (any_lost(&lost)) odd = true;
        char list[600];
        told(&lost, list, sizeof list);
        attach_smart(d, &lost, &global, nglobal);
        if (!same) {
            const int top = ie_doc_layer_count(d) - 1;
            odd = true;
            if (add_flat(d, "Original look", false, fmt_of(&f), px)) {
                ie_doc_set_active(d, top);
                snprintf(note, notelen, "It looks different here; the hidden layer \"Original look\" shows it as it was%s%s.",
                         list[0] ? ": " : "", list);
            }
        } else if (list[0])
            snprintf(note, notelen, "Changed on opening: %s.", list);
        else if (odd)
            snprintf(note, notelen, "Some of its layers use features that were simplified.");
    } else if (px) {
        if (f.channels > colours_of(&f) + (see_through ? 1 : 0)) *simplified = true; /* saved selections */
        d = ie_doc_new(f.w, f.h);
        if (!d || !add_flat(d, layer_name && layer_name[0] ? layer_name : "Background", true, fmt_of(&f), px)) {
            ie_doc_free(d);
            d = NULL;
            fmt_fail(e, "Out of memory.");
        }
        if (d && shown > 1) {
            odd = true;
            if (!real)
                snprintf(note, notelen,
                         "Its layers could not be read, and it was saved without a picture of the whole.");
            else if (too_many)
                snprintf(note, notelen, "It has more than %d layers, so it was opened as one flat image.",
                         IE_DOC_MAX_LAYERS);
            else
                snprintf(note, notelen, "Its layers could not be read, so it was opened as one flat image.");
        }
    }
    free(px);
    ie_convert_free(ink);
    ie_buf_free(&lost.keep);
    ie_buf_free(&global);
    if (odd) *simplified = true;
    if (d) {
        (void)ie_doc_load_profile(d, profile);
        ie_doc_set_dpi(d, dpi);
        (void)ie_doc_load_guides(d, guides, nguides);
        ie_doc_mark_saved(d);
    }
    ie_profile_unref(profile);
    return d;
}

/* ---- writing ---- */

static void w8(ie_buf *b, unsigned v) {
    const uint8_t p = (uint8_t)v;
    ie_buf_append(b, &p, 1);
}
static void w16(ie_buf *b, unsigned v) {
    w8(b, v >> 8);
    w8(b, v);
}
static void w32(ie_buf *b, uint32_t v) {
    w16(b, v >> 16);
    w16(b, v & 0xFFFF);
}
static void wstr(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }
static void patch32(ie_buf *b, size_t at) { /* the length of what follows */
    if (b->failed) return;
    const size_t n = b->len - at - 4;
    for (int i = 0; i < 4; i++) b->data[at + (size_t)i] = (uint8_t)(n >> (24 - 8 * i));
}

static size_t pack_row(const uint8_t *s, size_t n, size_t step, uint8_t *o) {
    size_t i = 0, k = 0;
#define S(x) s[(x) * step]
    while (i < n) {
        size_t run = 1;
        while (i + run < n && run < 128 && S(i + run) == S(i)) run++;
        if (run >= 3 || (run == 2 && i + 2 >= n)) {
            o[k++] = (uint8_t)(257 - run);
            o[k++] = S(i);
            i += run;
            continue;
        }
        const size_t from = i, at = k++;
        while (i < n && i - from < 128 && !(i + 2 < n && S(i) == S(i + 1) && S(i) == S(i + 2))) o[k++] = S(i++);
        o[at] = (uint8_t)(i - from - 1);
    }
#undef S
    return k;
}

/* A pixel's number as a big-endian float. */
static uint8_t *put_float(uint8_t *o, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    for (int k = 0; k < 4; k++) *o++ = (uint8_t)(u >> (24 - 8 * k));
    return o;
}

/* Row y of channel c of RGBA pixels, as big-endian numbers of so many bytes. */
static void plane_row(const uint8_t *px, ie_format fmt, int w, int y, int c, int bytes, uint8_t *o) {
    const size_t at = (size_t)y * (size_t)w * 4 + (size_t)c;
    const bool deep = bytes == 2;
    if (bytes == 4) { /* masks are the only ones with fewer */
        for (size_t x = 0; x < (size_t)w; x++)
            o = put_float(o, fmt == IE_FMT_RGBA32F ? ((const float *)(const void *)px)[at + x * 4]
                                                   : (float)px[at + x * 4] / 255.0f);
        return;
    }
    const uint16_t *px16 = (const uint16_t *)(const void *)px;
    for (size_t x = 0; x < (size_t)w; x++) {
        const unsigned v = fmt == IE_FMT_RGBA16 ? px16[at + x * 4] : px[at + x * 4] * 257u;
        *o++ = (uint8_t)(v >> 8);
        if (deep) *o++ = (uint8_t)v;
    }
}

/* All of a channel, 16 or 32 bits, as the change from the pixel to the left, packed. */
static bool zip_plane(const uint8_t *px, ie_format fmt, int w, int h, int c, int bytes, ie_buf *out) {
    const size_t rb = (size_t)w * (size_t)bytes, n = rb * (size_t)h;
    uint8_t *all = n <= INT_MAX ? (uint8_t *)malloc(n) : NULL, *line = bytes == 4 ? (uint8_t *)malloc(rb) : NULL;
    if (!all || (bytes == 4 && !line)) {
        free(all);
        free(line);
        return false;
    }
    for (int y = 0; y < h; y++) {
        uint8_t *r = all + (size_t)y * rb;
        plane_row(px, fmt, w, y, c, bytes, line ? line : r);
        if (line) { /* bytes of equal weight together */
            for (size_t x = 0; x < rb; x++) r[x % 4 * (size_t)w + x / 4] = line[x];
            for (size_t x = rb - 1; x > 0; x--) r[x] = (uint8_t)(r[x] - r[x - 1]);
            continue;
        }
        for (size_t x = rb - 2; x >= 2; x -= 2) {
            const unsigned v = (unsigned)(r[x] << 8 | r[x + 1]) - (unsigned)(r[x - 2] << 8 | r[x - 1]);
            r[x] = (uint8_t)(v >> 8);
            r[x + 1] = (uint8_t)v;
        }
    }
    int zn = 0;
    uint8_t *z = ie_zlib_compress(all, (int)n, &zn, 8);
    free(all);
    free(line);
    if (z) ie_buf_append(out, z, (size_t)zn);
    free(z);
    return z != NULL;
}

/* Run lengths of one channel of RGBA8 pixels: sizes go to `sizes`, data to `out`. */
static void pack_plane(const uint8_t *px, int w, int h, int c, ie_buf *sizes, ie_buf *out, uint8_t *tmp) {
    for (int y = 0; y < h; y++) {
        const size_t k = pack_row(px + (size_t)y * (size_t)w * 4 + c, (size_t)w, 4, tmp);
        w16(sizes, (unsigned)k);
        ie_buf_append(out, tmp, k);
    }
}

static void block(ie_buf *b, const char *key, const ie_buf *data) {
    wstr(b, "8BIM");
    wstr(b, key);
    const size_t pad = (4 - (data->len & 3)) & 3;
    w32(b, (uint32_t)(data->len + pad));
    ie_buf_append(b, data->data, data->len);
    ie_buf_append(b, "\0\0\0", pad);
}

/* Writes the block and frees the data. Its checksum is what a reader will see. */
static uint32_t put_block(ie_buf *to, const char *key, ie_buf *data, uint32_t start) {
    while (data->len & 3) ie_buf_append(data, "", 1);
    const uint32_t sum = checksum(start, data->data, data->failed ? 0 : data->len);
    block(to, key, data);
    if (data->failed) to->failed = true;
    ie_buf_free(data);
    return sum;
}

static unsigned q(float v, float k) { return (unsigned)(int)lrintf(v * k); }

/* The adjustment as other programs have it, then, where that is not the same
 * here, as the editor has it. */
static void write_adjust(ie_buf *rec, const ie_adjust *in) {
    const ie_adjust a = ie_adjust_clean(in);
    ie_adjust c = a;
    ie_buf b;
    memset(&b, 0, sizeof b);
    const char *key = "curv";
    bool same = true;
    if (a.type > IE_ADJUST_POSTERIZE) {
        key = psd_adjust_write(&a, &b);
        same = false;
    } else
    switch (a.type) {
    case IE_ADJUST_INVERT: key = "nvrt"; break;
    case IE_ADJUST_POSTERIZE:
        key = "post";
        w16(&b, q(a.v[0], 1));
        w16(&b, 0);
        break;
    case IE_ADJUST_THRESHOLD: {
        const unsigned t = q(a.v[0], 255);
        key = "thrs";
        w16(&b, t < 1 ? 1 : t);
        w16(&b, 0);
        break;
    }
    case IE_ADJUST_LEVELS:
        key = "levl";
        w16(&b, 2);
        w16(&b, q(a.v[0], 255));
        w16(&b, q(a.v[1], 255));
        w16(&b, q(a.v[3], 255));
        w16(&b, q(a.v[4], 255));
        w16(&b, a.v[2] > 9.99f ? 999 : q(a.v[2], 100));
        for (int i = 1; i < 29; i++) {
            w16(&b, 0);
            w16(&b, 255);
            w16(&b, 0);
            w16(&b, 255);
            w16(&b, 100);
        }
        break;
    case IE_ADJUST_HUE: {
        static const int16_t RANGE[24] = { 315, 345, 15,  45,  15,  45,  75,  105, 75,  105, 135, 165,
                                           135, 165, 195, 225, 195, 225, 255, 285, 255, 285, 315, 345 };
        key = "hue2";
        w16(&b, 2);
        w16(&b, 0);
        w16(&b, 0);
        w16(&b, 25);
        w16(&b, 0);
        w16(&b, q(a.v[0], 1));
        w16(&b, q(a.v[1], 100));
        w16(&b, q(a.v[2], 100));
        for (int i = 0; i < 6; i++) {
            for (int k = 0; k < 4; k++) w16(&b, (unsigned)RANGE[i * 4 + k]);
            w16(&b, 0);
            w16(&b, 0);
            w16(&b, 0);
        }
        same = false;
        break;
    }
    case IE_ADJUST_BRIGHTNESS: { /* a straight line, so a curve says it exactly */
        const float k = a.v[1] < 0 ? 1 + a.v[1] : 1 / (1 - a.v[1] * 0.996f), at0 = 0.5f - 0.5f * k + a.v[0];
        const float x0 = k > 1e-3f && at0 < 0 ? -at0 / k : 0, x1 = k > 1e-3f && at0 + k > 1 ? (1 - at0) / k : 1;
        c.npts = 2;
        c.px[0] = x0 > 0.99f ? 0.99f : x0;
        c.px[1] = x1 < c.px[0] + 0.005f ? c.px[0] + 0.005f : x1;
        for (int i = 0; i < 2; i++) {
            const float y = at0 + k * c.px[i];
            c.py[i] = y < 0 ? 0 : y > 1 ? 1 : y;
        }
        same = false;
    }
    /* fall through */
    default:
        w8(&b, 0);
        w16(&b, 1);
        w32(&b, 1);
        w16(&b, (unsigned)c.npts);
        for (int i = 0; i < c.npts; i++) {
            w16(&b, q(c.py[i], 255));
            w16(&b, q(c.px[i], 255));
        }
        break;
    }
    uint32_t seen = 0;
    if (key)
        seen = put_block(rec, key, &b, checksum(CHECK_START, key, 4));
    else
        ie_buf_free(&b);
    if (same) return;
    ie_buf own;
    memset(&own, 0, sizeof own);
    w32(&own, (uint32_t)a.type);
    w32(&own, (uint32_t)a.npts);
    for (int i = 0; i < IE_ADJUST_VALUES + IE_CURVE_MAX; i++) {
        const float v = i < IE_ADJUST_VALUES ? a.v[i] : a.px[i - IE_ADJUST_VALUES];
        uint32_t u;
        memcpy(&u, &v, 4);
        w32(&own, u);
    }
    w32(&own, seen);
    put_block(rec, "wrAd", &own, CHECK_START);
}

static void write_name(ie_buf *rec, const char *name) { /* UTF-8 to UTF-16 */
    ie_buf b;
    memset(&b, 0, sizeof b);
    uint32_t n = 0;
    w32(&b, 0);
    for (const uint8_t *s = (const uint8_t *)name; *s;) {
        uint32_t c = *s++;
        const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3Fu >> more;
        for (int i = 0; i < more && (*s & 0xC0) == 0x80; i++) c = c << 6 | (*s++ & 63);
        if (c >= 0x10000) {
            c -= 0x10000;
            w16(&b, 0xD800 | (c >> 10 & 1023));
            w16(&b, 0xDC00 | (c & 1023));
            n += 2;
        } else {
            w16(&b, c);
            n++;
        }
    }
    w16(&b, 0);
    if (!b.failed)
        for (int i = 0; i < 4; i++) b.data[i] = (uint8_t)((n + 1) >> (24 - 8 * i));
    block(rec, "luni", &b);
    if (b.failed) rec->failed = true;
    ie_buf_free(&b);
}

/* One record, and its channels to `data`, all with so many bytes to a number. px
 * and mask may be NULL. */
typedef struct pixels {
    const uint8_t *px;
    ie_format fmt;
    int x, y, w, h;
} pixels;
static void write_record(ie_buf *rec, ie_buf *data, const ie_layer_props *p, const char *blend, pixels im, pixels mask,
                         int section, const ie_adjust *adj, const ie_buf *more, int bytes, uint8_t *tmp) {
    static const int ID[5] = { -1, 0, 1, 2, -2 }, FROM[5] = { 3, 0, 1, 2, 0 };
    ie_buf rows;
    memset(&rows, 0, sizeof rows);
    w32(rec, (uint32_t)im.y);
    w32(rec, (uint32_t)im.x);
    w32(rec, (uint32_t)(im.y + im.h));
    w32(rec, (uint32_t)(im.x + im.w));
    const int n = mask.px ? 5 : 4;
    w16(rec, (unsigned)n);
    for (int i = 0; i < n; i++) {
        const pixels s = i == 4 ? mask : im;
        const size_t at = data->len;
        if (s.px && bytes > 1) {
            w16(data, 3);
            if (!zip_plane(s.px, s.fmt, s.w, s.h, FROM[i], bytes, data)) data->failed = true;
        } else if (s.px) {
            /* The row sizes come first, so pack into the right place afterwards. */
            ie_buf body;
            memset(&body, 0, sizeof body);
            rows.len = 0;
            pack_plane(s.px, s.w, s.h, FROM[i], &rows, &body, tmp);
            w16(data, 1);
            ie_buf_append(data, rows.data, rows.len);
            ie_buf_append(data, body.data, body.len);
            if (rows.failed || body.failed) data->failed = true;
            ie_buf_free(&body);
        } else
            w16(data, 0);
        w16(rec, (unsigned)ID[i]);
        w32(rec, (uint32_t)(data->len - at));
    }
    wstr(rec, "8BIM");
    wstr(rec, blend);
    w8(rec, (unsigned)lrintf(p->opacity * 255));
    w8(rec, p->clip);
    w8(rec, (p->visible ? 0u : 2u) | (im.px ? 8u : 24u));
    w8(rec, 0);
    const size_t extra = rec->len;
    w32(rec, 0);
    if (mask.px) {
        w32(rec, 20);
        w32(rec, (uint32_t)mask.y);
        w32(rec, (uint32_t)mask.x);
        w32(rec, (uint32_t)(mask.y + mask.h));
        w32(rec, (uint32_t)(mask.x + mask.w));
        w8(rec, 255);
        w8(rec, p->mask_off ? 2 : 0);
        w16(rec, 0);
    } else
        w32(rec, 0);
    w32(rec, 0); /* no blending ranges */
    char s[32];
    size_t k = 0;
    for (const char *c = p->name; *c && k < sizeof s - 1; c++) s[k++] = (uint8_t)*c < 0x80 ? *c : '?';
    w8(rec, (unsigned)k);
    ie_buf_append(rec, s, k);
    ie_buf_append(rec, "\0\0\0", (4 - ((k + 1) & 3)) & 3);
    write_name(rec, p->name);
    if (section) {
        ie_buf b;
        memset(&b, 0, sizeof b);
        w32(&b, (uint32_t)section);
        if (section != 3) {
            wstr(&b, "8BIM");
            wstr(&b, blend);
        }
        block(rec, "lsct", &b);
        if (b.failed) rec->failed = true;
        ie_buf_free(&b);
    }
    if (adj) write_adjust(rec, adj);
    if (more) ie_buf_append(rec, more->data, more->len);
    patch32(rec, extra);
    ie_buf_free(&rows);
}

static void own_string_out(ie_buf *b, const char *s) {
    w32(b, (uint32_t)strlen(s));
    wstr(b, s);
}
static void own_float_out(ie_buf *b, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    w32(b, u);
}

/* What saving could not write as it is. */
typedef struct written {
    int paths, shapes, filters, blends, smart_gone;
    bool recipes, extras, local;
} written;

/* The "TySh" and "wrLy" blocks of a text or shape layer, or nothing. */
static void write_text_or_shape(const ie_doc *d, int i, uint32_t shown, ie_buf *more, written *w) {
    const ie_text *t = ie_doc_text(d, i);
    const ie_shape *shape = ie_doc_shape(d, i);
    if (!t && !shape) return;
    uint32_t seen = shown;
    ie_buf b;
    memset(&b, 0, sizeof b);
    if (t) {
        if (psd_text_write(t, &b))
            seen = put_block(more, "TySh", &b, CHECK_START);
        else {
            if (b.failed) more->failed = true;
            ie_buf_free(&b);
            w->paths++;
        }
    } else
        w->shapes++;
    memset(&b, 0, sizeof b);
    w32(&b, 1);
    w32(&b, seen);
    w32(&b, t ? 1 : 2);
    bool failed = false;
    if (t) {
        char *rich = ie_text_write(t, &failed);
        own_string_out(&b, t->text);
        own_string_out(&b, t->font);
        own_string_out(&b, rich ? rich : "");
        free(rich);
        /* Each place as two floats, the second what the first one lost. */
        const double at[2] = { t->x, t->y };
        for (int k = 0; k < 2; k++) {
            own_float_out(&b, (float)at[k]);
            own_float_out(&b, (float)(at[k] - (float)at[k]));
        }
        own_float_out(&b, t->size);
        own_float_out(&b, t->line);
        w32(&b, (uint32_t)t->align);
        for (int k = 0; k < 3; k++) w8(&b, t->rgb[k]);
    } else {
        char *s = ie_shape_write(shape);
        failed = !s;
        own_string_out(&b, s ? s : "");
        free(s);
    }
    if (failed) more->failed = true;
    put_block(more, "wrLy", &b, CHECK_START);
}

/* The smart objects that came with the file. */
typedef struct kept {
    rd global, entries;
    uint32_t nglobal, count;
    uint8_t *used;
    bool any;
} kept;

static void open_kept(const ie_doc *d, kept *k) {
    memset(k, 0, sizeof *k);
    size_t n = 0;
    const uint8_t *p = (const uint8_t *)ie_doc_attachment(d, KEPT, &n);
    rd r = { p, p ? p + n : NULL, false };
    if (!p || n < 12 || memcmp(take(&r, 4), "PSDK", 4)) return;
    k->nglobal = u32(&r);
    const uint8_t *from = r.p;
    for (uint32_t i = 0; i < k->nglobal && !r.bad; i++) {
        take(&r, 4);
        take(&r, u32(&r));
    }
    k->global.p = from;
    k->global.end = r.p;
    k->count = u32(&r);
    k->entries = r;
    if (r.bad || k->count > 100000 || !(k->used = (uint8_t *)calloc(k->count + 1, 1))) k->count = k->nglobal = 0;
}

/* The blocks of the smart object that has these pixels. */
static void write_smart(kept *k, uint32_t shown, ie_buf *more) {
    rd r = k->entries;
    for (uint32_t i = 0; i < k->count && !r.bad; i++) {
        const uint32_t sum = u32(&r), n = u32(&r);
        const bool mine = sum == shown && !k->used[i];
        for (uint32_t j = 0; j < n && !r.bad; j++) {
            const uint8_t *key = take(&r, 4);
            const uint32_t len = u32(&r);
            const uint8_t *body = take(&r, len);
            if (mine && key && body) {
                wstr(more, "8BIM");
                ie_buf_append(more, key, 4);
                w32(more, len);
                ie_buf_append(more, body, len);
            }
        }
        if (mine) {
            k->used[i] = 1;
            k->any = true;
            return;
        }
    }
}

static void write_global(const kept *k, ie_buf *out) {
    rd r = k->global;
    for (uint32_t i = 0; k->any && i < k->nglobal && !r.bad; i++) {
        const uint8_t *key = take(&r, 4);
        const uint32_t len = u32(&r);
        const uint8_t *body = take(&r, len);
        if (!key || !body) return;
        const uint32_t pad = (4 - (len & 3)) & 3;
        wstr(out, "8BIM");
        ie_buf_append(out, key, 4);
        w32(out, len + pad);
        ie_buf_append(out, body, len);
        ie_buf_append(out, "\0\0\0", pad);
    }
}

static void told_saving(const written *w, char *note, size_t cap) {
    char list[500] = "";
    if (w->paths) add(list, sizeof list, "text on a path is pixels to other programs");
    if (w->shapes) add(list, sizeof list, "shapes are pixels to other programs");
    if (w->filters) add(list, sizeof list, "editable filters are now part of the pixels");
    if (w->blends) add(list, sizeof list, "%d blend mode%s PSD lacks replaced by the nearest", w->blends, s_of(w->blends));
    if (w->smart_gone)
        add(list, sizeof list, "%d painted smart object%s saved as pixels", w->smart_gone, s_of(w->smart_gone));
    if (w->extras) add(list, sizeof list, "3D models, shaders and the like are not in a PSD");
    if (w->recipes) add(list, sizeof list, "AI generation settings are not in a PSD");
    if (w->local) add(list, sizeof list, "the keep-on-this-computer mark is not in a PSD");
    note[0] = 0;
    if (list[0]) snprintf(note, cap, "In the PSD: %s.", list);
}

bool psd_encode(const ie_doc *d, const uint8_t *flat, ie_buf *out, bool *whole, char *note, size_t notelen) {
    const int w = ie_doc_width(d), h = ie_doc_height(d), layers = ie_doc_layer_count(d);
    const size_t n = (size_t)w * (size_t)h;
    const ie_format fmt = ie_doc_format(d);
    const bool deep = fmt == IE_FMT_RGBA16, real = fmt == IE_FMT_RGBA32F;
    const int bytes = real ? 4 : deep ? 2 : 1;
    bool alpha = false, ok = true;
    for (size_t i = 0; !alpha && i < n; i++)
        alpha = real   ? ((const float *)(const void *)flat)[i * 4 + 3] < 1
                : deep ? ((const uint16_t *)(const void *)flat)[i * 4 + 3] != 65535
                       : flat[i * 4 + 3] != 255;
    fmt_light light;
    memset(&light, 0, sizeof light);
    if (real && !fmt_light_open(&light, ie_doc_profile(d))) return false;
    const int channels = alpha ? 4 : 3;
    written report;
    memset(&report, 0, sizeof report);
    report.local = ie_doc_local_only(d);
    report.extras = ie_doc_extras_besides_guides(d) > (ie_doc_attachment(d, KEPT, NULL) ? 1 : 0);
    *whole = !report.extras && !report.local;

    ie_buf_append(out, "8BPS\0\1\0\0\0\0\0\0", 12);
    w16(out, (unsigned)channels);
    w32(out, (uint32_t)h);
    w32(out, (uint32_t)w);
    w16(out, 8 * (unsigned)bytes);
    w16(out, RGB);
    w32(out, 0);
    const size_t res = out->len;
    w32(out, 0);
    wstr(out, "8BIM");
    w16(out, 1005);
    w16(out, 0);
    w32(out, 16); /* pixels per inch */
    const uint32_t dpi = (uint32_t)((ie_doc_dpi(d) > 0 ? ie_doc_dpi(d) : 72) * 65536 + 0.5);
    for (int i = 0; i < 2; i++) {
        w32(out, dpi);
        w16(out, 1);
        w16(out, 1);
    }
    ie_guide guides[IE_MAX_GUIDES];
    const int nguides = ie_doc_guides(d, guides, IE_MAX_GUIDES);
    if (nguides) {
        wstr(out, "8BIM");
        w16(out, 1032);
        w16(out, 0);
        const uint32_t size = 16 + 5 * (uint32_t)nguides;
        w32(out, size);
        w32(out, 1);       /* version */
        w32(out, 18 * 32); /* grid spacing, across and down */
        w32(out, 18 * 32);
        w32(out, (uint32_t)nguides);
        for (int i = 0; i < nguides; i++) {
            w32(out, (uint32_t)(int32_t)lrint(guides[i].at * 32.0));
            w8(out, guides[i].vertical ? 0 : 1);
        }
        if (size & 1) w8(out, 0);
    }
    size_t iccn = 0;
    const void *icc = ie_profile_bytes(real ? light.icc : ie_doc_profile(d), &iccn);
    if (icc) {
        wstr(out, "8BIM");
        w16(out, 1039);
        w16(out, 0);
        w32(out, (uint32_t)iccn);
        ie_buf_append(out, icc, iccn);
        if (iccn & 1) w8(out, 0);
    }
    wstr(out, "8BIM");
    w16(out, 1057);
    w16(out, 0);
    w32(out, 4 + 1 + 4 + 4 + 4); /* a picture of the whole is there */
    w32(out, 1);
    w8(out, 1);
    w32(out, 0);
    w32(out, 0);
    w32(out, 1);
    w8(out, 0);
    patch32(out, res);

    const size_t sec = out->len;
    w32(out, 0);
    if (bytes > 1) {
        w32(out, 0);
        w32(out, 0);
        wstr(out, real ? "8BIMLr32" : "8BIMLr16");
    } /* deep documents have their layers in a block after the rest */
    const size_t info = out->len;
    w32(out, 0);
    int records = layers;
    for (int i = 0; i < layers; i++)
        if (ie_doc_layer_kind(d, i) == IE_LAYER_GROUP) records++;
    w16(out, (unsigned)(alpha ? -records : records));
    ie_buf data;
    memset(&data, 0, sizeof data);
    uint8_t *tmp = (uint8_t *)malloc((size_t)IE_DOC_MAX_SIDE * 5);
    ok = tmp != NULL;
    kept smart;
    open_kept(d, &smart);
    const pixels none = { NULL, IE_FMT_RGBA8, 0, 0, 0, 0 };
    for (int i = 0; ok && i < layers; i++) {
        /* The lower ends of all groups that start here, outermost first. */
        for (int g = layers - 1; g >= i; g--) {
            if (ie_doc_layer_kind(d, g) != IE_LAYER_GROUP || ie_doc_layer_first(d, g) != i) continue;
            ie_layer_props end;
            memset(&end, 0, sizeof end);
            snprintf(end.name, sizeof end.name, "</Layer group>");
            end.opacity = 1;
            end.visible = true;
            write_record(out, &data, &end, "norm", none, none, 3, NULL, NULL, bytes, tmp);
        }
        const ie_layer_kind kind = ie_doc_layer_kind(d, i);
        ie_layer_props own = *ie_doc_layer(d, i);
        const ie_layer_props *p = &own;
        own.clip = ie_doc_clip_base(d, i) >= 0; /* elsewhere the mark could mean something else */
        if (p->blend >= IE_BLEND_SOFT_DARKEN) report.blends++;
        pixels im = none, mask = none;
        im.fmt = fmt;
        uint8_t *px = NULL, *mx = NULL;
        const bool drawn = kind == IE_LAYER_RASTER || kind == IE_LAYER_TEXT || kind == IE_LAYER_SHAPE;
        const bool filtered = drawn && ie_filters_any(&p->filters);
        if (drawn)
            ok = (im.px = px = io_store_pixels(d, ie_doc_layer_filtered((ie_doc *)(uintptr_t)d, i), &im.x, &im.y, &im.w,
                                               &im.h)) != NULL;
        ie_buf more;
        memset(&more, 0, sizeof more);
        if (ok && drawn) {
            const uint32_t shown = pixels_checksum(fmt, px, im.x, im.y, im.w, im.h);
            if (filtered)
                report.filters++; /* a text made again from its letters would lose them */
            else
                write_text_or_shape(d, i, shown, &more, &report);
            if (kind == IE_LAYER_RASTER) write_smart(&smart, shown, &more);
            ie_buf fx;
            memset(&fx, 0, sizeof fx);
            if (psd_fx_write(&p->style, &fx))
                put_block(&more, "lfx2", &fx, CHECK_START);
            else
                ie_buf_free(&fx);
            for (int k = 0; k < IE_STYLE_COUNT; k++)
                if (p->style.item[k].on &&
                    (p->style.item[k].blend >= IE_BLEND_SOFT_DARKEN ||
                     p->style.item[k].shade_blend >= IE_BLEND_SOFT_DARKEN))
                    *whole = false;
        }
        if (px && real) fmt_light_rows(&light, (float *)(void *)px, (size_t)im.w * (size_t)im.h);
        if (ok && ie_doc_has_mask(d, i))
            ok = (mask.px = mx = io_store_pixels(d, ie_doc_mask_store(d, i), &mask.x, &mask.y, &mask.w, &mask.h)) !=
                 NULL;
        if (ie_doc_layer_recipe(d, i)) report.recipes = true;
        if (ok && !more.failed)
            write_record(out, &data, p, kind == IE_LAYER_GROUP && p->pass_through ? "pass" : BLEND_KEY[p->blend], im,
                         mask, kind == IE_LAYER_GROUP ? 1 : 0, kind == IE_LAYER_ADJUST ? &p->adjust : NULL, &more,
                         bytes, tmp);
        ok = ok && !more.failed;
        ie_buf_free(&more);
        free(px);
        free(mx);
        if (data.failed || out->failed || data.len > 0x7FFFFFFF) ok = false; /* the format ends at 2 GB */
    }
    if (ok) ie_buf_append(out, data.data, data.len);
    ie_buf_free(&data);
    while ((out->len - info) & (bytes > 1 ? 3 : 1)) w8(out, 0);
    patch32(out, info);
    if (bytes == 1) w32(out, 0); /* no global mask */
    write_global(&smart, out);
    patch32(out, sec);
    for (uint32_t i = 0; i < smart.count; i++) report.smart_gone += !smart.used[i];
    free(smart.used);
    if (report.paths || report.filters || report.blends || report.smart_gone || report.recipes) *whole = false;
    told_saving(&report, note, notelen);

    /* The whole picture; what is see-through goes on white, as is usual. */
    ie_buf body;
    memset(&body, 0, sizeof body);
    uint8_t *line = (uint8_t *)malloc((size_t)w * 4);
    float *shine = real ? (float *)malloc((size_t)w * 16) : NULL;
    ok = ok && line && (shine || !real);
    w16(out, real ? 0 : 1); /* a row of floats can be too long for the list of lengths */
    for (int c = 0; ok && c < channels; c++)
        for (int y = 0; y < h; y++) {
            const size_t at = (size_t)y * (size_t)w * 4;
            const uint8_t *s = flat + at;
            const uint16_t *s16 = (const uint16_t *)(const void *)flat + (deep ? at : 0);
            for (int x = 0; deep && x < w; x++) {
                const uint32_t a = s16[x * 4 + 3],
                               v = c == 3 ? a : (s16[x * 4 + c] * a + 65535u * (65535u - a) + 32767u) / 65535u;
                line[x * 2] = (uint8_t)(v >> 8);
                line[x * 2 + 1] = (uint8_t)v;
            }
            if (real) { /* added up as light, as 32-bit pictures are */
                memcpy(shine, flat + at * 4, (size_t)w * 16);
                fmt_light_rows(&light, shine, (size_t)w);
                uint8_t *o = line;
                for (int x = 0; x < w; x++) {
                    const float a = shine[x * 4 + 3];
                    o = put_float(o, c == 3 ? a : shine[x * 4 + c] * a + (1 - a));
                }
            }
            for (int x = 0; bytes == 1 && x < w; x++)
                line[x] = c == 3 ? s[x * 4 + 3]
                                 : (uint8_t)((s[x * 4 + c] * s[x * 4 + 3] + 255 * (255 - s[x * 4 + 3]) + 127) / 255);
            if (real) {
                ie_buf_append(&body, line, (size_t)w * 4);
                continue;
            }
            const size_t k = pack_row(line, (size_t)w * (size_t)bytes, 1, tmp);
            w16(out, (unsigned)k);
            ie_buf_append(&body, tmp, k);
        }
    ie_buf_append(out, body.data, body.len);
    ok = ok && !body.failed && !out->failed && out->len <= 0x7FFFFFFF;
    ie_buf_free(&body);
    free(line);
    free(shine);
    free(tmp);
    fmt_light_close(&light);
    return ok;
}
