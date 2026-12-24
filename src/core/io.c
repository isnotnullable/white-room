/* SPDX-License-Identifier: MIT */
/* Image files and OpenRaster projects.
 *
 * Sources: the OpenRaster specification (openraster.org), PKWARE's APPNOTE
 * for the ZIP container, the EXIF/TIFF 6.0 layout for the orientation tag.
 * PNG, JPEG, BMP, TGA and GIF go through stb_image / stb_image_write. */
#include "ie/ie_io.h"
#include "ie/ie_export.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_NO_STDIO
#include "stb/stb_image.h"
#define STBI_WRITE_NO_STDIO
#include "stb/stb_image_write.h"

static void set_err(char *err, size_t n, const char *fmt, ...) {
    if (!err || !n) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

/* ---- growable buffer ---- */

void ie_buf_append(ie_buf *b, const void *p, size_t n) {
    if (b->failed || n == 0) return;
    if (n > b->cap - b->len) {
        size_t cap = b->cap ? b->cap : 65536;
        while (cap - b->len < n) {
            if (cap > SIZE_MAX / 2) { b->failed = true; return; }
            cap *= 2;
        }
        uint8_t *d = (uint8_t *)realloc(b->data, cap);
        if (!d) { b->failed = true; return; }
        b->data = d; b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

void ie_buf_free(ie_buf *b) { free(b->data); memset(b, 0, sizeof *b); }

static void buf_str(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }
static void buf_u16(ie_buf *b, unsigned v) {
    uint8_t p[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    ie_buf_append(b, p, 2);
}
static void buf_u32(ie_buf *b, uint32_t v) {
    uint8_t p[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    ie_buf_append(b, p, 4);
}
static void stb_sink(void *ctx, void *data, int size) {
    if (size > 0) ie_buf_append((ie_buf *)ctx, data, (size_t)size);
}

/* ---- file kinds ---- */

static bool ext_is(const char *ext, const char *want) {
    while (*ext && *want && tolower((unsigned char)*ext) == *want) { ext++; want++; }
    return *ext == 0 && *want == 0;
}

ie_file_kind ie_io_kind_from_path(const char *path) {
    const char *dot = NULL;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') dot = NULL;
        else if (*p == '.') dot = p + 1;
    }
    if (!dot) return IE_FILE_UNKNOWN;
    if (ext_is(dot, "ora")) return IE_FILE_ORA;
    if (ext_is(dot, "png")) return IE_FILE_PNG;
    if (ext_is(dot, "jpg") || ext_is(dot, "jpeg")) return IE_FILE_JPEG;
    if (ext_is(dot, "bmp")) return IE_FILE_BMP;
    if (ext_is(dot, "tga")) return IE_FILE_TGA;
    return IE_FILE_UNKNOWN;
}

/* ---- flat images ---- */

/* EXIF orientation 1..8 of a JPEG, 1 when absent or damaged. */
static int jpeg_orientation(const uint8_t *d, size_t n) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 1;
    size_t i = 2;
    while (i + 4 <= n && d[i] == 0xFF) {
        const uint8_t marker = d[i + 1];
        if (marker == 0xFF) { i++; continue; }                 /* fill byte */
        if (marker == 0xDA || marker == 0xD9) break;           /* image data */
        const size_t len = ((size_t)d[i + 2] << 8) | d[i + 3];
        if (len < 2 || len > n - i - 2) break;
        const uint8_t *s = d + i + 4;
        const size_t sn = len - 2;
        if (marker == 0xE1 && sn >= 14 && memcmp(s, "Exif\0\0", 6) == 0) {
            const uint8_t *t = s + 6;
            const size_t tn = sn - 6;
            const bool le = t[0] == 'I';
#define R16(o) (le ? (unsigned)(t[o] | t[(o) + 1] << 8) : (unsigned)(t[o] << 8 | t[(o) + 1]))
            const uint32_t off = le ? R16(4) | (uint32_t)R16(6) << 16 : (uint32_t)R16(4) << 16 | R16(6);
            if (off <= tn && tn - off >= 2) {
                const unsigned count = R16(off);
                for (unsigned e = 0; e < count; e++) {
                    const size_t o = (size_t)off + 2 + (size_t)e * 12;
                    if (o + 12 > tn) break;
                    if (R16(o) == 0x0112) {
                        const unsigned v = R16(o + 8);
                        return v >= 1 && v <= 8 ? (int)v : 1;
                    }
                }
            }
#undef R16
            return 1;
        }
        i += 2 + len;
    }
    return 1;
}

/* Returns a new upright image, the input when nothing needs doing, or NULL when
 * memory runs out. Takes over src. */
static uint8_t *apply_orientation(uint8_t *src, int *w, int *h, int o) {
    if (o <= 1) return src;
    const int sw = *w, sh = *h;
    const bool turn = o >= 5;
    const int dw = turn ? sh : sw, dh = turn ? sw : sh;
    uint8_t *dst = (uint8_t *)malloc((size_t)dw * (size_t)dh * 4);
    if (!dst) { stbi_image_free(src); return NULL; }
    for (int y = 0; y < dh; y++) {
        for (int x = 0; x < dw; x++) {
            int sx = turn ? y : x, sy = turn ? x : y;
            if (o == 2 || o == 3 || o == 7 || o == 8) sx = sw - 1 - sx;
            if (o == 3 || o == 4 || o == 6 || o == 7) sy = sh - 1 - sy;
            memcpy(dst + ((size_t)y * (size_t)dw + (size_t)x) * 4,
                   src + ((size_t)sy * (size_t)sw + (size_t)sx) * 4, 4);
        }
    }
    stbi_image_free(src);
    *w = dw; *h = dh;
    return dst;
}

/* PNG features that an 8-bit sRGB document drops. */
static bool png_simplified(const uint8_t *d, size_t n) {
    if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    if (d[24] == 16) return true;
    for (size_t p = 8; n - p >= 12;) {
        const size_t len = (size_t)d[p] << 24 | (size_t)d[p + 1] << 16 | (size_t)d[p + 2] << 8 | d[p + 3];
        const char *t = (const char *)d + p + 4;
        if (!memcmp(t, "iCCP", 4) || !memcmp(t, "eXIf", 4) || !memcmp(t, "acTL", 4)) return true;
        if (len > n - p - 12) break;
        p += 12 + len;
    }
    return false;
}

static uint8_t *decode_flat(const uint8_t *data, size_t len, int *w, int *h, char *err, size_t errlen) {
    int comp = 0;
    if (len > INT_MAX) { set_err(err, errlen, "The file is too large."); return NULL; }
    if (!stbi_info_from_memory(data, (int)len, w, h, &comp)) {
        const char *why = stbi_failure_reason();
        if (why && strstr(why, "too large")) set_err(err, errlen, "The image is larger than %d pixels on a side.", IE_DOC_MAX_SIDE);
        else set_err(err, errlen, "This is not an image file the editor can read.");
        return NULL;
    }
    if (!ie_doc_size_ok(*w, *h)) {
        set_err(err, errlen, "The image is %d x %d. The limit is %d pixels on a side and %d megapixels.",
                *w, *h, IE_DOC_MAX_SIDE, IE_DOC_MAX_PIXELS / 1000000);
        return NULL;
    }
    /* No format here packs this many pixels into a byte, so the file is cut
     * short or lying. Do not allocate a gigabyte for it. */
    if ((size_t)*w * (size_t)*h / 20000 > len) { set_err(err, errlen, "The image is damaged: most of it is missing."); return NULL; }
    uint8_t *px = stbi_load_from_memory(data, (int)len, w, h, &comp, 4);
    if (!px) {
        const char *why = stbi_failure_reason();
        set_err(err, errlen, "The image is damaged or not supported (%s).", why ? why : "unknown");
        return NULL;
    }
    px = apply_orientation(px, w, h, jpeg_orientation(data, len));
    if (!px) set_err(err, errlen, "Out of memory.");
    return px;
}

/* ---- CRC-32 (ISO 3309), as ZIP uses it ---- */

static uint32_t crc32_of(const uint8_t *p, size_t n) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ---- ZIP writing: stored entries only, since PNG is already compressed ---- */

typedef struct zip_out {
    ie_buf *out;
    ie_buf  dir;
    int     count;
} zip_out;

static void zip_add(zip_out *z, const char *name, const uint8_t *data, size_t n) {
    /* No ZIP64: everything must stay below 4 GB. */
    if (n > 0xF0000000u || z->out->len > 0xF0000000u - n || z->count >= 65000) { z->out->failed = true; return; }
    const uint32_t at = (uint32_t)z->out->len, crc = crc32_of(data, n);
    const unsigned nl = (unsigned)strlen(name);
    buf_u32(z->out, 0x04034b50);
    buf_u16(z->out, 20); buf_u16(z->out, 0); buf_u16(z->out, 0);
    buf_u16(z->out, 0); buf_u16(z->out, 0x21);               /* 1980-01-01 */
    buf_u32(z->out, crc); buf_u32(z->out, (uint32_t)n); buf_u32(z->out, (uint32_t)n);
    buf_u16(z->out, nl); buf_u16(z->out, 0);
    ie_buf_append(z->out, name, nl);
    ie_buf_append(z->out, data, n);

    buf_u32(&z->dir, 0x02014b50);
    buf_u16(&z->dir, 20); buf_u16(&z->dir, 20); buf_u16(&z->dir, 0); buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0); buf_u16(&z->dir, 0x21);
    buf_u32(&z->dir, crc); buf_u32(&z->dir, (uint32_t)n); buf_u32(&z->dir, (uint32_t)n);
    buf_u16(&z->dir, nl); buf_u16(&z->dir, 0); buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0); buf_u16(&z->dir, 0); buf_u32(&z->dir, 0);
    buf_u32(&z->dir, at);
    ie_buf_append(&z->dir, name, nl);
    z->count++;
}

static void zip_finish(zip_out *z) {
    const uint32_t at = (uint32_t)z->out->len;
    ie_buf_append(z->out, z->dir.data, z->dir.len);
    buf_u32(z->out, 0x06054b50);
    buf_u16(z->out, 0); buf_u16(z->out, 0);
    buf_u16(z->out, (unsigned)z->count); buf_u16(z->out, (unsigned)z->count);
    buf_u32(z->out, (uint32_t)z->dir.len); buf_u32(z->out, at); buf_u16(z->out, 0);
    if (z->dir.failed) z->out->failed = true;
    ie_buf_free(&z->dir);
}

/* ---- ZIP reading ---- */

static unsigned rd16(const uint8_t *p) { return (unsigned)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Extract one entry into a malloc'd buffer with a NUL after the data. */
static uint8_t *zip_read(const uint8_t *z, size_t n, const char *name, size_t *out_len) {
    if (n < 22) return NULL;
    size_t e = n - 22;
    const size_t stop = n > 22 + 65535 ? n - 22 - 65535 : 0;
    while (rd32(z + e) != 0x06054b50) { if (e == stop) return NULL; e--; }
    const unsigned count = rd16(z + e + 10);
    size_t p = rd32(z + e + 16);
    const size_t want = strlen(name);
    for (unsigned i = 0; i < count; i++) {
        if (p > n || n - p < 46 || rd32(z + p) != 0x02014b50) return NULL;
        const size_t nl = rd16(z + p + 28), xl = rd16(z + p + 30), cl = rd16(z + p + 32);
        if (n - p - 46 < nl) return NULL;
        if (nl != want || memcmp(z + p + 46, name, nl) != 0) { p += 46 + nl + xl + cl; continue; }
        const unsigned flags = rd16(z + p + 8), method = rd16(z + p + 10);
        const uint32_t crc = rd32(z + p + 16);
        const size_t cs = rd32(z + p + 20), us = rd32(z + p + 24), lh = rd32(z + p + 42);
        if ((flags & 1) || lh > n || n - lh < 30 || rd32(z + lh) != 0x04034b50) return NULL;
        const size_t at = lh + 30 + rd16(z + lh + 26) + rd16(z + lh + 28);
        if (at > n || cs > n - at || us > INT_MAX - 1 || cs > INT_MAX) return NULL;
        /* Deflate cannot expand more than about 1032:1. */
        if (method == 0 ? cs != us : (method != 8 || us / 1040 > cs)) return NULL;
        uint8_t *buf = (uint8_t *)malloc(us + 1);
        if (!buf) return NULL;
        if (method == 0) memcpy(buf, z + at, us);
        else if (stbi_zlib_decode_noheader_buffer((char *)buf, (int)us, (const char *)z + at, (int)cs) != (int)us) {
            free(buf); return NULL;
        }
        if (crc32_of(buf, us) != crc) { free(buf); return NULL; }
        buf[us] = 0;
        *out_len = us;
        return buf;
    }
    return NULL;
}

/* Our own files inside a project. Other programs ignore them. */
#define EXTRA_DIR "img_edit_modern/"

static bool load_extras(ie_doc *d, const uint8_t *z, size_t n) {
    if (n < 22) return true;
    size_t e = n - 22;
    const size_t stop = n > 22 + 65535 ? n - 22 - 65535 : 0;
    while (rd32(z + e) != 0x06054b50) { if (e == stop) return true; e--; }
    const size_t dl = sizeof EXTRA_DIR - 1;
    size_t p = rd32(z + e + 16);
    for (unsigned i = 0, count = rd16(z + e + 10); i < count; i++) {
        if (p > n || n - p < 46 || rd32(z + p) != 0x02014b50) break;
        const size_t nl = rd16(z + p + 28);
        if (n - p - 46 < nl) break;
        char name[128];
        if (nl > dl && nl < sizeof name && !memcmp(z + p + 46, EXTRA_DIR, dl)) {
            memcpy(name, z + p + 46, nl);
            name[nl] = 0;
            size_t len = 0;
            uint8_t *data = zip_read(z, n, name, &len);
            const bool ok = data && ie_doc_load_attachment(d, name + dl, data, len);
            free(data);
            if (!ok) return false;
        }
        p += 46 + nl + rd16(z + p + 30) + rd16(z + p + 32);
    }
    return true;
}

/* ---- the small part of XML that stack.xml uses ---- */

typedef struct tag {
    char name[16];
    char src[512], label[512], op[64];
    long w, h, x, y;
    float opacity;
    bool visible, closing, selfclosing;
} tag;

static void put_utf8(char *dst, size_t cap, size_t *n, unsigned long c) {
    char b[4]; size_t k;
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return;
    if (c < 0x80)         { b[0] = (char)c; k = 1; }
    else if (c < 0x800)   { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); k = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); k = 3; }
    else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); k = 4; }
    if (*n + k < cap) { memcpy(dst + *n, b, k); *n += k; }
}

static void unescape(char *dst, size_t cap, const char *s, const char *e) {
    size_t n = 0;
    while (s < e) {
        if (*s != '&') { if (n + 1 < cap) dst[n++] = *s; s++; continue; }
        const char *semi = (const char *)memchr(s, ';', (size_t)(e - s));
        if (!semi) break;
        const size_t len = (size_t)(semi - s) - 1;
        const char *b = s + 1;
        if (len == 3 && !memcmp(b, "amp", 3)) put_utf8(dst, cap, &n, '&');
        else if (len == 2 && !memcmp(b, "lt", 2)) put_utf8(dst, cap, &n, '<');
        else if (len == 2 && !memcmp(b, "gt", 2)) put_utf8(dst, cap, &n, '>');
        else if (len == 4 && !memcmp(b, "quot", 4)) put_utf8(dst, cap, &n, '"');
        else if (len == 4 && !memcmp(b, "apos", 4)) put_utf8(dst, cap, &n, '\'');
        else if (len > 1 && b[0] == '#')
            put_utf8(dst, cap, &n, b[1] == 'x' ? strtoul(b + 2, NULL, 16) : strtoul(b + 1, NULL, 10));
        s = semi + 1;
    }
    dst[n] = 0;
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static long clamp_long(double v) {       /* accepts "12" and "12.0" */
    return v > -1e9 && v < 1e9 ? (long)v : 0;
}

/* Locale-independent decimal parser: strtod reads "0,5" in some locales. */
static double parse_num(const char *s) {
    double v = 0, scale = 1, sign = 1;
    while (is_space(*s)) s++;
    if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    if (*s == '.') for (s++; *s >= '0' && *s <= '9'; s++) { scale /= 10; v += (*s - '0') * scale; }
    if (*s == 'e' || *s == 'E') v *= pow(10.0, (double)strtol(s + 1, NULL, 10));
    return sign * v;
}

/* Next element tag, or NULL at the end or on damage. */
static const char *next_tag(const char *p, const char *end, tag *t) {
    for (;;) {
        while (p < end && *p != '<') p++;
        if (p >= end) return NULL;
        if (end - p >= 4 && !memcmp(p, "<!--", 4)) {
            p += 4;
            while (end - p >= 3 && memcmp(p, "-->", 3)) p++;
            if (end - p < 3) return NULL;
            p += 3;
        } else if (end - p >= 2 && (p[1] == '?' || p[1] == '!')) {
            while (p < end && *p != '>') p++;
        } else break;
    }
    memset(t, 0, sizeof *t);
    t->opacity = 1.0f;
    t->visible = true;
    p++;
    if (p < end && *p == '/') { t->closing = true; p++; }
    size_t n = 0;
    while (p < end && !is_space(*p) && *p != '>' && *p != '/') { if (n + 1 < sizeof t->name) t->name[n++] = *p; p++; }
    for (;;) {
        while (p < end && is_space(*p)) p++;
        if (p >= end) return NULL;
        if (*p == '>') return p + 1;
        if (*p == '/') { t->selfclosing = true; p++; continue; }
        const char *k = p;
        while (p < end && *p != '=' && *p != '>' && !is_space(*p)) p++;
        const size_t kl = (size_t)(p - k);
        while (p < end && is_space(*p)) p++;
        if (p >= end || *p != '=') return NULL;
        p++;
        while (p < end && is_space(*p)) p++;
        if (p >= end || (*p != '"' && *p != '\'')) return NULL;
        const char q = *p++;
        const char *v = p;
        while (p < end && *p != q) p++;
        if (p >= end) return NULL;
        char num[64];
        unescape(num, sizeof num, v, p);
#define KEY(s) (kl == sizeof(s) - 1 && !memcmp(k, s, kl))
        if (KEY("src")) unescape(t->src, sizeof t->src, v, p);
        else if (KEY("name")) unescape(t->label, sizeof t->label, v, p);
        else if (KEY("composite-op")) unescape(t->op, sizeof t->op, v, p);
        else if (KEY("visibility")) t->visible = strcmp(num, "hidden") != 0;
        else if (KEY("opacity")) t->opacity = (float)parse_num(num);
        else if (KEY("w")) t->w = clamp_long(parse_num(num));
        else if (KEY("h")) t->h = clamp_long(parse_num(num));
        else if (KEY("x")) t->x = clamp_long(parse_num(num));
        else if (KEY("y")) t->y = clamp_long(parse_num(num));
#undef KEY
        p++;
    }
}

static const char *const OPS[IE_BLEND_COUNT] = {
    "svg:src-over", "svg:multiply", "svg:screen", "svg:overlay", "svg:darken", "svg:lighten"
};

/* ---- OpenRaster ---- */

#define MAX_DEPTH 32

static ie_doc *decode_ora(const uint8_t *data, size_t len, bool *simplified, char *err, size_t errlen) {
    size_t xn = 0;
    char *xml = (char *)zip_read(data, len, "stack.xml", &xn);
    if (!xml) { set_err(err, errlen, "The project file is damaged: its layer list cannot be read."); return NULL; }
    const char *p = xml, *end = xml + xn;
    tag t;
    ie_doc *d = NULL;
    /* stack.xml lists the top layer first, so remember positions and load
     * from the last one up. */
    struct ref { const char *at; float opacity; bool visible; long x, y; } *refs = NULL;
    int count = 0;
    struct { float opacity; bool visible; long x, y; } group[MAX_DEPTH];
    int depth = 0;
    group[0].opacity = 1.0f; group[0].visible = true; group[0].x = group[0].y = 0;

    refs = (struct ref *)malloc(IE_DOC_MAX_LAYERS * sizeof *refs);
    if (!refs) { set_err(err, errlen, "Out of memory."); goto fail; }
    for (;;) {
        const char *at = p;
        p = next_tag(p, end, &t);
        if (!p) break;
        if (!strcmp(t.name, "image") && !t.closing && !d) {
            if (!ie_doc_size_ok(t.w, t.h)) { set_err(err, errlen, "The project's canvas size, %ld x %ld, is not supported.", t.w, t.h); goto fail; }
            d = ie_doc_new((int)t.w, (int)t.h);
            if (!d) { set_err(err, errlen, "Out of memory."); goto fail; }
        } else if (!strcmp(t.name, "stack")) {
            if (t.closing) { if (depth > 0) depth--; continue; }
            if (t.selfclosing) continue;
            if (depth > 0) *simplified = true;               /* a group */
            if (depth + 1 >= MAX_DEPTH) { set_err(err, errlen, "The project's layer groups are nested too deeply."); goto fail; }
            depth++;
            group[depth].opacity = group[depth - 1].opacity * t.opacity;
            group[depth].visible = group[depth - 1].visible && t.visible;
            group[depth].x = group[depth - 1].x + t.x;
            group[depth].y = group[depth - 1].y + t.y;
        } else if (!strcmp(t.name, "layer") && !t.closing) {
            if (count == IE_DOC_MAX_LAYERS) { set_err(err, errlen, "The project has more than %d layers.", IE_DOC_MAX_LAYERS); goto fail; }
            refs[count].at = at;
            refs[count].opacity = group[depth].opacity;
            refs[count].visible = group[depth].visible;
            refs[count].x = group[depth].x;
            refs[count].y = group[depth].y;
            count++;
        } else if (!t.closing && strcmp(t.name, "image")) *simplified = true;    /* text, filters */
    }
    if (!d || count == 0) { set_err(err, errlen, "The project file has no layers."); goto fail; }
    for (int i = count - 1; i >= 0; i--) {
        if (!next_tag(refs[i].at, end, &t)) goto fail;       /* parsed before */
        size_t pn = 0;
        uint8_t *png = zip_read(data, len, t.src, &pn);
        if (!png) { set_err(err, errlen, "The project file is damaged: layer \"%.64s\" is missing.", t.label); goto fail; }
        int w = 0, h = 0;
        uint8_t *px = decode_flat(png, pn, &w, &h, err, errlen);
        if (png_simplified(png, pn)) *simplified = true;
        free(png);
        if (!px) goto fail;
        ie_layer_props props;
        memset(&props, 0, sizeof props);
        snprintf(props.name, sizeof props.name, "%.127s", t.label[0] ? t.label : "Layer");
        props.opacity = t.opacity * refs[i].opacity;
        props.visible = t.visible && refs[i].visible;
        bool known = t.op[0] == 0;
        for (int b = 0; b < IE_BLEND_COUNT; b++) if (!strcmp(t.op, OPS[b])) { props.blend = (ie_blend)b; known = true; }
        const long x = t.x + refs[i].x, y = t.y + refs[i].y;
        if (!known || x < 0 || y < 0 || x + w > ie_doc_width(d) || y + h > ie_doc_height(d)) *simplified = true;
        const bool ok = ie_doc_load_layer(d, &props, (int)x, (int)y, w, h, px);
        stbi_image_free(px);
        if (!ok) { set_err(err, errlen, "Out of memory."); goto fail; }
    }
    if (!load_extras(d, data, len)) *simplified = true;
    ie_doc_mark_saved(d);
    free(refs);
    free(xml);
    return d;
fail:
    ie_doc_free(d);
    free(refs);
    free(xml);
    return NULL;
}

ie_doc *ie_io_decode(const uint8_t *data, size_t len, const char *layer_name, bool *simplified, char *err, size_t errlen) {
    bool unused;
    if (!simplified) simplified = &unused;
    *simplified = png_simplified(data, len);
    if (len >= 4 && rd32(data) == 0x04034b50) return decode_ora(data, len, simplified, err, errlen);
    int w = 0, h = 0;
    uint8_t *px = decode_flat(data, len, &w, &h, err, errlen);
    if (!px) return NULL;
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "%s", layer_name && layer_name[0] ? layer_name : "Background");
    p.opacity = 1.0f; p.visible = true;
    ie_doc *d = ie_doc_new(w, h);
    if (!d || !ie_doc_load_layer(d, &p, 0, 0, w, h, px)) {
        ie_doc_free(d);
        d = NULL;
        set_err(err, errlen, "Out of memory.");
    }
    stbi_image_free(px);
    return d;
}

bool ie_io_import_layer(ie_doc *d, const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen) {
    int w = 0, h = 0;
    if (len >= 4 && rd32(data) == 0x04034b50) {
        set_err(err, errlen, "Projects cannot be imported as a layer yet. Open it instead.");
        return false;
    }
    uint8_t *px = decode_flat(data, len, &w, &h, err, errlen);
    if (!px) return false;
    const bool ok = ie_doc_add_image_layer(d, layer_name, (ie_doc_width(d) - w) / 2, (ie_doc_height(d) - h) / 2, w, h, px);
    stbi_image_free(px);
    if (!ok) set_err(err, errlen, "The layer could not be added (layer limit or memory).");
    return ok;
}

/* ---- encoding ---- */

static bool encode_png(const uint8_t *px, int w, int h, ie_buf *out) {
    return stbi_write_png_to_func(stb_sink, out, w, h, 4, px, w * 4) && !out->failed;
}

bool ie_write_png(const uint8_t *px, int w, int h, ie_buf *out) { return encode_png(px, w, h, out); }

static void xml_escape(ie_buf *b, const char *s) {
    for (; *s; s++) {
        switch (*s) {
        case '&': buf_str(b, "&amp;"); break;
        case '<': buf_str(b, "&lt;"); break;
        case '>': buf_str(b, "&gt;"); break;
        case '"': buf_str(b, "&quot;"); break;
        default: if ((unsigned char)*s >= 0x20) ie_buf_append(b, s, 1); break;
        }
    }
}

typedef struct bounds { int64_t x0, y0, x1, y1; } bounds;
static void bounds_visit(ie_tile_key k, const ie_tile *t, void *user) {
    bounds *b = (bounds *)user;
    (void)t;
    if (k.tx < b->x0) b->x0 = k.tx;
    if (k.ty < b->y0) b->y0 = k.ty;
    if (k.tx + 1 > b->x1) b->x1 = k.tx + 1;
    if (k.ty + 1 > b->y1) b->y1 = k.ty + 1;
}

/* The used part of a layer as a contiguous image. */
static uint8_t *layer_pixels(const ie_doc *d, int i, int *x, int *y, int *w, int *h) {
    const ie_tile_store *s = ie_doc_layer_store(d, i);
    bounds b = { INT_MAX, INT_MAX, 0, 0 };
    ie_tile_store_foreach(s, bounds_visit, &b);
    if (b.x0 >= b.x1) { *x = *y = 0; *w = *h = 1; return (uint8_t *)calloc(1, 4); }
    *x = (int)b.x0 * IE_TILE_SIZE; *y = (int)b.y0 * IE_TILE_SIZE;
    int x1 = (int)b.x1 * IE_TILE_SIZE, y1 = (int)b.y1 * IE_TILE_SIZE;
    if (x1 > ie_doc_width(d)) x1 = ie_doc_width(d);
    if (y1 > ie_doc_height(d)) y1 = ie_doc_height(d);
    *w = x1 - *x; *h = y1 - *y;
    uint8_t *px = (uint8_t *)calloc((size_t)*w * (size_t)*h, 4);
    if (!px) return NULL;
    for (int64_t ty = b.y0; ty < b.y1; ty++) {
        for (int64_t tx = b.x0; tx < b.x1; tx++) {
            const ie_tile *t = ie_tile_store_get(s, ie_key(0, tx, ty));
            if (!t) continue;
            const int ox = (int)tx * IE_TILE_SIZE - *x, oy = (int)ty * IE_TILE_SIZE - *y;
            const int cw = *w - ox < IE_TILE_SIZE ? *w - ox : IE_TILE_SIZE;
            const int ch = *h - oy < IE_TILE_SIZE ? *h - oy : IE_TILE_SIZE;
            for (int r = 0; r < ch; r++)
                memcpy(px + ((size_t)(oy + r) * (size_t)*w + (size_t)ox) * 4,
                       (const uint8_t *)ie_tile_data(t) + (size_t)r * IE_TILE_SIZE * 4, (size_t)cw * 4);
        }
    }
    return px;
}

/* Thumbnail of at most 256 px, averaged with alpha weighting. */
static uint8_t *thumbnail(const uint8_t *px, int w, int h, int *tw, int *th) {
    const int m = w > h ? w : h;
    *tw = m <= 256 ? w : (int)((int64_t)w * 256 / m);
    *th = m <= 256 ? h : (int)((int64_t)h * 256 / m);
    if (*tw < 1) *tw = 1;
    if (*th < 1) *th = 1;
    uint8_t *out = (uint8_t *)malloc((size_t)*tw * (size_t)*th * 4);
    if (!out) return NULL;
    for (int y = 0; y < *th; y++) {
        const int y0 = (int)((int64_t)y * h / *th), y1 = (int)((int64_t)(y + 1) * h / *th);
        for (int x = 0; x < *tw; x++) {
            const int x0 = (int)((int64_t)x * w / *tw), x1 = (int)((int64_t)(x + 1) * w / *tw);
            uint64_t a = 0, c[3] = { 0, 0, 0 }, n = 0;
            for (int sy = y0; sy < y1; sy++) {
                const uint8_t *s = px + ((size_t)sy * (size_t)w + (size_t)x0) * 4;
                for (int sx = x0; sx < x1; sx++, s += 4, n++) {
                    a += s[3];
                    for (int k = 0; k < 3; k++) c[k] += (uint64_t)s[k] * s[3];
                }
            }
            uint8_t *o = out + ((size_t)y * (size_t)*tw + (size_t)x) * 4;
            for (int k = 0; k < 3; k++) o[k] = (uint8_t)(a ? c[k] / a : 0);
            o[3] = (uint8_t)(n ? a / n : 0);
        }
    }
    return out;
}

/* Takes over `flat` and frees it before the layers, to keep the peak low. */
static bool encode_ora(ie_doc *d, uint8_t *flat, ie_buf *out) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    zip_out z;
    ie_buf xml, png;
    char line[256], file[64];
    memset(&z, 0, sizeof z);
    memset(&xml, 0, sizeof xml);
    memset(&png, 0, sizeof png);
    z.out = out;
    bool ok = true;
    /* The specification wants this entry first and stored. */
    zip_add(&z, "mimetype", (const uint8_t *)"image/openraster", 16);
    if ((ok = encode_png(flat, w, h, &png))) zip_add(&z, "mergedimage.png", png.data, png.len);
    if (ok) {
        int tw, th;
        uint8_t *t = thumbnail(flat, w, h, &tw, &th);
        png.len = 0;
        if ((ok = t && encode_png(t, tw, th, &png))) zip_add(&z, "Thumbnails/thumbnail.png", png.data, png.len);
        free(t);
    }
    free(flat);
    snprintf(line, sizeof line, "<?xml version='1.0' encoding='UTF-8'?>\n<image version=\"0.0.3\" w=\"%d\" h=\"%d\">\n <stack>\n", w, h);
    buf_str(&xml, line);
    for (int i = ie_doc_layer_count(d) - 1; ok && i >= 0; i--) {
        const ie_layer_props *p = ie_doc_layer(d, i);
        int lx, ly, lw, lh;
        uint8_t *px = layer_pixels(d, i, &lx, &ly, &lw, &lh);
        png.len = 0;
        ok = px && encode_png(px, lw, lh, &png);
        free(px);
        if (!ok) break;
        snprintf(file, sizeof file, "data/layer%d.png", i);
        zip_add(&z, file, png.data, png.len);
        buf_str(&xml, "  <layer name=\"");
        xml_escape(&xml, p->name);
        /* Written digit by digit so no locale can turn the point into a comma. */
        const int o = (int)lrintf(p->opacity * 1000000.0f);
        snprintf(line, sizeof line, "\" src=\"%s\" x=\"%d\" y=\"%d\" opacity=\"%d.%06d\" visibility=\"%s\" composite-op=\"%s\"/>\n",
                 file, lx, ly, o / 1000000, o % 1000000, p->visible ? "visible" : "hidden", OPS[p->blend]);
        buf_str(&xml, line);
    }
    buf_str(&xml, " </stack>\n</image>\n");
    if (ok && !xml.failed) zip_add(&z, "stack.xml", xml.data, xml.len);
    for (int i = 0; ok && i < ie_doc_attachment_count(d); i++) {
        size_t n = 0;
        const char *name = ie_doc_attachment_name(d, i);
        const void *data = ie_doc_attachment(d, name, &n);
        snprintf(file, sizeof file, EXTRA_DIR "%s", name);
        zip_add(&z, file, (const uint8_t *)data, n);
    }
    zip_finish(&z);
    ok = ok && !xml.failed && !out->failed;
    ie_buf_free(&xml);
    ie_buf_free(&png);
    return ok;
}

bool ie_io_encode(ie_doc *d, ie_file_kind kind, ie_buf *out, bool *complete, char *err, size_t errlen) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *px = (uint8_t *)malloc(n * 4);
    /* The preview inside a project always shows the colour channel. */
    const ie_channel shown = ie_doc_view_channel(d);
    if (kind == IE_FILE_ORA) ie_doc_set_view_channel(d, IE_CH_COLOUR);
    const bool flat = px && ie_doc_flatten(d, px);
    ie_doc_set_view_channel(d, shown);
    if (!flat) { free(px); set_err(err, errlen, "Out of memory."); return false; }
    bool ok = false, whole = kind == IE_FILE_ORA || ie_doc_is_flat(d);
    switch (kind) {
    case IE_FILE_ORA: ok = encode_ora(d, px, out); px = NULL; break;
    case IE_FILE_PNG: ok = encode_png(px, w, h, out); break;
    case IE_FILE_BMP:
    case IE_FILE_JPEG: {
        /* No alpha in these: put the image on white, in linear light. */
        const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
        for (size_t i = 0; i < n; i++) {
            if (px[i * 4 + 3] != 255) {
                whole = false;
                float a[4], b[4];
                memcpy(a, white, sizeof a);
                ie_rgba8_to_f32(b, px + i * 4, 1);
                ie_composite_span(a, b, 1, IE_BLEND_NORMAL, 1.0f);
                ie_f32_to_rgba8(px + i * 4, a, 1);
            }
            memmove(px + i * 3, px + i * 4, 3);
        }
        ok = kind == IE_FILE_BMP ? stbi_write_bmp_to_func(stb_sink, out, w, h, 3, px)
                                 : stbi_write_jpg_to_func(stb_sink, out, w, h, 3, px, 92);
        break;
    }
    case IE_FILE_TGA: ok = stbi_write_tga_to_func(stb_sink, out, w, h, 4, px); break;
    case IE_FILE_UNKNOWN:
    default: set_err(err, errlen, "Unknown file type."); free(px); return false;
    }
    free(px);
    if (!ok || out->failed) { set_err(err, errlen, "The image could not be encoded (out of memory or over 4 GB)."); return false; }
    if (complete) *complete = whole;
    return true;
}
