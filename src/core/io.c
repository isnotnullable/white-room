/* SPDX-License-Identifier: MIT */
/* Image files and OpenRaster projects.
 *
 * Sources: the OpenRaster specification (openraster.org), PKWARE's APPNOTE
 * for the ZIP container, the EXIF/TIFF 6.0 layout for the orientation tag.
 * PNG, JPEG, BMP and TGA go through stb_image / stb_image_write, and so does
 * reading GIF. The other formats have files of their own, see formats.h. */
#include "ie/ie_canvas.h"
#include "ie/ie_composite.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"
#include "ie/ie_shape.h"
#include "ie/ie_export.h"
#include "formats.h"
#include "infinite_io.h"
#include "deflate.h"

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
            if (cap > SIZE_MAX / 2) {
                b->failed = true;
                return;
            }
            cap *= 2;
        }
        uint8_t *d = (uint8_t *)realloc(b->data, cap);
        if (!d) {
            b->failed = true;
            return;
        }
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

void ie_buf_free(ie_buf *b) {
    free(b->data);
    memset(b, 0, sizeof *b);
}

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
    while (*ext && *want && tolower((unsigned char)*ext) == *want) {
        ext++;
        want++;
    }
    return *ext == 0 && *want == 0;
}

ie_file_kind ie_io_kind_from_path(const char *path) {
    const char *dot = NULL;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            dot = NULL;
        else if (*p == '.')
            dot = p + 1;
    }
    if (!dot) return IE_FILE_UNKNOWN;
    if (ext_is(dot, "ora")) return IE_FILE_ORA;
    if (ext_is(dot, "iem")) return IE_FILE_IEM;
    if (ext_is(dot, "png")) return IE_FILE_PNG;
    if (ext_is(dot, "jpg") || ext_is(dot, "jpeg")) return IE_FILE_JPEG;
    if (ext_is(dot, "bmp")) return IE_FILE_BMP;
    if (ext_is(dot, "tga")) return IE_FILE_TGA;
    if (ext_is(dot, "psd")) return IE_FILE_PSD;
    if (ext_is(dot, "webp")) return IE_FILE_WEBP;
    if (ext_is(dot, "tif") || ext_is(dot, "tiff")) return IE_FILE_TIFF;
    if (ext_is(dot, "gif")) return IE_FILE_GIF;
    if (ext_is(dot, "pdf")) return IE_FILE_PDF;
    if (ext_is(dot, "exr")) return IE_FILE_EXR;
    if (ext_is(dot, "hdr")) return IE_FILE_HDR;
    return IE_FILE_UNKNOWN;
}

/* ---- flat images ---- */

/* EXIF orientation 1..8 of a JPEG, 0 when absent or damaged. */
int io_jpeg_orientation(const uint8_t *d, size_t n) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    size_t i = 2;
    while (i + 4 <= n && d[i] == 0xFF) {
        const uint8_t marker = d[i + 1];
        if (marker == 0xFF) {
            i++;
            continue;
        } /* fill byte */
        if (marker == 0xDA || marker == 0xD9) break; /* image data */
        const size_t len = ((size_t)d[i + 2] << 8) | d[i + 3];
        if (len < 2 || len > n - i - 2) break;
        if (marker == 0xE1 && len >= 16 && memcmp(d + i + 4, "Exif\0\0", 6) == 0)
            return fmt_orientation(d + i + 10, len - 8);
        i += 2 + len;
    }
    return 0;
}

static unsigned rd16(const uint8_t *p) { return (unsigned)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static unsigned be16(const uint8_t *p) { return (unsigned)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }
#define PER_METRE 0.0254

/* Pixels per inch of a PNG, JPEG or BMP file, 0 when it does not say. */
static double flat_dpi(const uint8_t *d, size_t n) {
    if (n >= 46 && d[0] == 'B' && d[1] == 'M')
        return rd32(d + 14) >= 40 && rd32(d + 38) < 1u << 30 ? rd32(d + 38) * PER_METRE : 0;
    if (n >= 33 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
        for (size_t p = 8; n - p >= 12;) {
            const size_t len = be32(d + p);
            if (len > n - p - 12 || !memcmp(d + p + 4, "IDAT", 4)) break;
            if (!memcmp(d + p + 4, "pHYs", 4) && len == 9) return d[p + 16] == 1 ? be32(d + p + 8) * PER_METRE : 0;
            p += 12 + len;
        }
        return 0;
    }
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    double exif = 0;
    for (size_t i = 2; i + 4 <= n && d[i] == 0xFF;) {
        const uint8_t marker = d[i + 1];
        if (marker == 0xFF) {
            i++;
            continue;
        }
        if (marker == 0xDA || marker == 0xD9) break;
        const size_t len = be16(d + i + 2);
        if (len < 2 || len > n - i - 2) break;
        const uint8_t *b = d + i + 4;
        if (marker == 0xE0 && len >= 16 && !memcmp(b, "JFIF", 5) && (b[7] == 1 || b[7] == 2))
            return be16(b + 8) * (b[7] == 2 ? 2.54 : 1);
        if (marker == 0xE1 && len >= 16 && !memcmp(b, "Exif\0\0", 6)) exif = fmt_resolution(b + 6, len - 8);
        i += 2 + len;
    }
    return exif;
}

/* Returns a new upright image, the input when nothing needs doing, or NULL when
 * memory runs out. Takes over src. */
uint8_t *io_orient(uint8_t *src, ie_format fmt, int *w, int *h, int o) {
    if (o <= 1) return src;
    const size_t bpp = ie_format_bpp(fmt);
    const int sw = *w, sh = *h;
    const bool turn = o >= 5;
    const int dw = turn ? sh : sw, dh = turn ? sw : sh;
    uint8_t *dst = (uint8_t *)malloc((size_t)dw * (size_t)dh * bpp);
    if (!dst) {
        stbi_image_free(src);
        return NULL;
    }
    for (int y = 0; y < dh; y++) {
        for (int x = 0; x < dw; x++) {
            int sx = turn ? y : x, sy = turn ? x : y;
            if (o == 2 || o == 3 || o == 7 || o == 8) sx = sw - 1 - sx;
            if (o == 3 || o == 4 || o == 6 || o == 7) sy = sh - 1 - sy;
            memcpy(dst + ((size_t)y * (size_t)dw + (size_t)x) * bpp, src + ((size_t)sy * (size_t)sw + (size_t)sx) * bpp,
                   bpp);
        }
    }
    stbi_image_free(src);
    *w = dw;
    *h = dh;
    return dst;
}

/* The colour profile in a PNG or JPEG file; malloc'd, or NULL. */
static uint8_t *flat_profile(const uint8_t *d, size_t n, size_t *len) {
    *len = 0;
    if (n >= 33 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
        for (size_t p = 8; n - p >= 12;) {
            const size_t size = be32(d + p);
            if (size > n - p - 12 || !memcmp(d + p + 4, "IDAT", 4)) break;
            if (!memcmp(d + p + 4, "iCCP", 4)) {
                const uint8_t *b = d + p + 8, *e = (const uint8_t *)memchr(b, 0, size < 80 ? size : 80);
                if (!e || (size_t)(e - b) + 2 >= size || size > 8u << 20) return NULL;
                int got = 0;
                char *icc = stbi_zlib_decode_malloc((const char *)e + 2, (int)(size - (size_t)(e - b) - 2), &got);
                *len = icc ? (size_t)got : 0;
                return (uint8_t *)icc;
            }
            p += 12 + size;
        }
        return NULL;
    }
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return NULL;
    /* In a JPEG it is cut into numbered parts. */
    const uint8_t *part[256];
    size_t size[256], all = 0;
    unsigned count = 0;
    memset(part, 0, sizeof part);
    for (size_t i = 2; i + 4 <= n && d[i] == 0xFF;) {
        const uint8_t marker = d[i + 1];
        if (marker == 0xFF) {
            i++;
            continue;
        }
        if (marker == 0xDA || marker == 0xD9) break;
        const size_t seg = be16(d + i + 2);
        if (seg < 2 || seg > n - i - 2) break;
        const uint8_t *b = d + i + 4;
        if (marker == 0xE2 && seg > 16 && !memcmp(b, "ICC_PROFILE", 12) && b[12] && !part[b[12]]) {
            part[b[12]] = b + 14;
            size[b[12]] = seg - 16;
            all += seg - 16;
            count = b[13];
        }
        i += 2 + seg;
    }
    uint8_t *icc = count && all ? (uint8_t *)malloc(all) : NULL;
    size_t k = 0;
    for (unsigned i = 1; icc && i <= count; i++) {
        if (!part[i]) {
            free(icc);
            return NULL;
        }
        memcpy(icc + k, part[i], size[i]);
        k += size[i];
    }
    *len = icc ? k : 0;
    return icc;
}

/* PNG features that a document drops. */
static bool png_simplified(const uint8_t *d, size_t n) {
    if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    for (size_t p = 8; n - p >= 12;) {
        const size_t len = (size_t)d[p] << 24 | (size_t)d[p + 1] << 16 | (size_t)d[p + 2] << 8 | d[p + 3];
        const char *t = (const char *)d + p + 4;
        if (!memcmp(t, "eXIf", 4) || !memcmp(t, "acTL", 4)) return true;
        if (len > n - p - 12) break;
        p += 12 + len;
    }
    return false;
}

/* *fmt says what the pixels are; without it they are RGBA8. */
static uint8_t *decode_flat(const uint8_t *data, size_t len, ie_format *fmt, int *w, int *h, char *err, size_t errlen) {
    int comp = 0;
    if (len > INT_MAX) {
        set_err(err, errlen, "The file is too large.");
        return NULL;
    }
    if (!stbi_info_from_memory(data, (int)len, w, h, &comp)) {
        const char *why = stbi_failure_reason();
        if (why && strstr(why, "too large"))
            set_err(err, errlen, "The image is larger than %d pixels on a side.", IE_DOC_MAX_SIDE);
        else
            set_err(err, errlen, "This is not an image file the editor can read.");
        return NULL;
    }
    if (!ie_doc_size_ok(*w, *h)) {
        set_err(err, errlen, "The image is %d x %d. The limit is %d pixels on a side and %d megapixels.", *w, *h,
                IE_DOC_MAX_SIDE, IE_DOC_MAX_PIXELS / 1000000);
        return NULL;
    }
    /* No format here packs this many pixels into a byte, so the file is cut
     * short or lying. Do not allocate a gigabyte for it. */
    if ((size_t)*w * (size_t)*h / 20000 > len) {
        set_err(err, errlen, "The image is damaged: most of it is missing.");
        return NULL;
    }
    const bool deep = fmt && stbi_is_16_bit_from_memory(data, (int)len);
    if (fmt) *fmt = deep ? IE_FMT_RGBA16 : IE_FMT_RGBA8;
    uint8_t *px = deep ? (uint8_t *)stbi_load_16_from_memory(data, (int)len, w, h, &comp, 4)
                       : stbi_load_from_memory(data, (int)len, w, h, &comp, 4);
    if (!px) {
        const char *why = stbi_failure_reason();
        set_err(err, errlen, "The image is damaged or not supported (%s).", why ? why : "unknown");
        return NULL;
    }
    px = io_orient(px, deep ? IE_FMT_RGBA16 : IE_FMT_RGBA8, w, h, io_jpeg_orientation(data, len));
    if (!px) set_err(err, errlen, "Out of memory.");
    return px;
}

/* What decode_flat has read, through the profile in the file. */
static bool manage_flat(const uint8_t *data, size_t len, fmt_image *im) {
    size_t n = 0;
    uint8_t *icc = flat_profile(data, len, &n);
    int w = 0, h = 0, comp = 0;
    if (len <= INT_MAX) (void)stbi_info_from_memory(data, (int)len, &w, &h, &comp);
    uint8_t *ink = im->fmt == IE_FMT_RGBA8 && len >= 2 && data[0] == 0xFF && data[1] == 0xD8
                       ? jpeg_ink(data, len, &w, &h)
                       : NULL;
    bool ok = true;
    if (ink) {
        ie_convert *c = fmt_to_srgb(IE_PROFILE_CMYK, icc, n);
        const size_t W = (size_t)w;
        uint16_t *in = (uint16_t *)malloc(W * 8), *out = (uint16_t *)malloc(W * 8);
        ok = c && in && out;
        for (size_t y = 0; ok && y < (size_t)h; y++) {
            uint8_t *o = ink + y * W * 4;
            for (size_t x = 0; x < W * 4; x++) in[x] = (uint16_t)(o[x] * 257);
            ie_convert_row(c, out, in, W);
            for (size_t x = 0; x < W; x++) out[x * 4 + 3] = 65535;
            ie_rgba_convert(IE_FMT_RGBA8, o, IE_FMT_RGBA16, out, W);
        }
        free(in);
        free(out);
        ie_convert_free(c);
        if (ok) {
            stbi_image_free(im->px);
            im->w = w;
            im->h = h;
            im->px = io_orient(ink, IE_FMT_RGBA8, &im->w, &im->h, io_jpeg_orientation(data, len));
            im->simplified = true;
            ok = im->px != NULL;
        } else
            free(ink);
    } else if (icc && comp < 3)
        fmt_manage_grey(im, icc, n);
    else if (icc)
        im->profile = fmt_rgb_profile(icc, n);
    free(icc);
    return ok;
}

/* Any image file as one layer of pixels. */
static bool decode_image(const uint8_t *data, size_t len, fmt_image *im, char *err, size_t errlen) {
    const fmt_err e = { err, errlen };
    const int known = fmt_decode(data, len, im, e);
    if (known) return known > 0;
    if (psd_is(data, len)) {
        ie_doc *d = psd_decode(data, len, NULL, &im->simplified, im->note, sizeof im->note, e);
        if (!d) return false;
        im->w = ie_doc_width(d);
        im->h = ie_doc_height(d);
        im->fmt = ie_doc_format(d);
        im->profile = ie_profile_ref(ie_doc_profile(d));
        im->px = (uint8_t *)malloc((size_t)im->w * (size_t)im->h * ie_format_bpp(im->fmt));
        const bool ok = im->px && ie_doc_flatten_px(d, im->fmt, im->px);
        ie_doc_free(d);
        if (!ok) {
            free(im->px);
            ie_profile_unref(im->profile);
            im->px = NULL;
            im->profile = NULL;
            set_err(err, errlen, "Out of memory.");
        }
        return ok;
    }
    im->simplified = png_simplified(data, len);
    im->px = decode_flat(data, len, &im->fmt, &im->w, &im->h, err, errlen);
    im->dpi = flat_dpi(data, len);
    if (!im->px) return false;
    if (manage_flat(data, len, im)) return true;
    stbi_image_free(im->px);
    im->px = NULL;
    set_err(err, errlen, "Out of memory.");
    return false;
}

/* ---- CRC-32 (ISO 3309), as ZIP uses it ---- */

uint32_t ie_io_crc32(const uint8_t *p, size_t n) {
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
    ie_buf dir;
    int count;
} zip_out;

static void zip_add(zip_out *z, const char *name, const uint8_t *data, size_t n) {
    /* No ZIP64: everything must stay below 4 GB. */
    if (n > 0xF0000000u || z->out->len > 0xF0000000u - n || z->count >= 65000) {
        z->out->failed = true;
        return;
    }
    const uint32_t at = (uint32_t)z->out->len, crc = ie_io_crc32(data, n);
    const unsigned nl = (unsigned)strlen(name);
    buf_u32(z->out, 0x04034b50);
    buf_u16(z->out, 20);
    buf_u16(z->out, 0);
    buf_u16(z->out, 0);
    buf_u16(z->out, 0);
    buf_u16(z->out, 0x21); /* 1980-01-01 */
    buf_u32(z->out, crc);
    buf_u32(z->out, (uint32_t)n);
    buf_u32(z->out, (uint32_t)n);
    buf_u16(z->out, nl);
    buf_u16(z->out, 0);
    ie_buf_append(z->out, name, nl);
    ie_buf_append(z->out, data, n);

    buf_u32(&z->dir, 0x02014b50);
    buf_u16(&z->dir, 20);
    buf_u16(&z->dir, 20);
    buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0x21);
    buf_u32(&z->dir, crc);
    buf_u32(&z->dir, (uint32_t)n);
    buf_u32(&z->dir, (uint32_t)n);
    buf_u16(&z->dir, nl);
    buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0);
    buf_u16(&z->dir, 0);
    buf_u32(&z->dir, 0);
    buf_u32(&z->dir, at);
    ie_buf_append(&z->dir, name, nl);
    z->count++;
}

static void zip_finish(zip_out *z) {
    const uint32_t at = (uint32_t)z->out->len;
    ie_buf_append(z->out, z->dir.data, z->dir.len);
    buf_u32(z->out, 0x06054b50);
    buf_u16(z->out, 0);
    buf_u16(z->out, 0);
    buf_u16(z->out, (unsigned)z->count);
    buf_u16(z->out, (unsigned)z->count);
    buf_u32(z->out, (uint32_t)z->dir.len);
    buf_u32(z->out, at);
    buf_u16(z->out, 0);
    if (z->dir.failed) z->out->failed = true;
    ie_buf_free(&z->dir);
}

/* ---- ZIP reading ---- */

uint8_t *ie_io_unzip(const uint8_t *z, size_t n, const char *name, size_t *out_len) {
    if (n < 22) return NULL;
    size_t e = n - 22;
    const size_t stop = n > 22 + 65535 ? n - 22 - 65535 : 0;
    while (rd32(z + e) != 0x06054b50) {
        if (e == stop) return NULL;
        e--;
    }
    const unsigned count = rd16(z + e + 10);
    size_t p = rd32(z + e + 16);
    const size_t want = strlen(name);
    for (unsigned i = 0; i < count; i++) {
        if (p > n || n - p < 46 || rd32(z + p) != 0x02014b50) return NULL;
        const size_t nl = rd16(z + p + 28), xl = rd16(z + p + 30), cl = rd16(z + p + 32);
        if (n - p - 46 < nl) return NULL;
        if (nl != want || memcmp(z + p + 46, name, nl) != 0) {
            p += 46 + nl + xl + cl;
            continue;
        }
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
        if (method == 0)
            memcpy(buf, z + at, us);
        else if (stbi_zlib_decode_noheader_buffer((char *)buf, (int)us, (const char *)z + at, (int)cs) != (int)us) {
            free(buf);
            return NULL;
        }
        if (ie_io_crc32(buf, us) != crc) {
            free(buf);
            return NULL;
        }
        buf[us] = 0;
        *out_len = us;
        return buf;
    }
    return NULL;
}

/* Our own files inside a project. Other programs ignore them. This is the name
 * the app had first, as is urn:img-edit-modern below: both are part of the file
 * format, and changing them would lose data from projects already saved. */
#define EXTRA_DIR "img_edit_modern/"

static bool load_extras(ie_doc *d, const uint8_t *z, size_t n) {
    if (n < 22) return true;
    size_t e = n - 22;
    const size_t stop = n > 22 + 65535 ? n - 22 - 65535 : 0;
    while (rd32(z + e) != 0x06054b50) {
        if (e == stop) return true;
        e--;
    }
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
            uint8_t *data = ie_io_unzip(z, n, name, &len);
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
    double dpi;
    bool visible, closing, selfclosing;
    /* Our own attributes, see encode_ora. */
    int depth;                  /* bits per channel */
    char deep[64], profile[64]; /* files in the archive */
    bool wrap, pass_through, has_adjust, has_text, mask_off, local_only, clip, srgb_blending, own;
    const char *recipe, *recipe_end; /* still escaped */
    const char *shape, *shape_end;
    const char *rich, *rich_end; /* the rest of a text, still escaped */
    char mask[64];
    long mask_x, mask_y;
    ie_adjust adjust;
    ie_text text;
    ie_style style;
    ie_filters filters;
} tag;

static void put_utf8(char *dst, size_t cap, size_t *n, unsigned long c) {
    char b[4];
    size_t k;
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return;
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
        memcpy(dst + *n, b, k);
        *n += k;
    }
}

static void unescape(char *dst, size_t cap, const char *s, const char *e) {
    size_t n = 0;
    while (s < e) {
        if (*s != '&') {
            if (n + 1 < cap) dst[n++] = *s;
            s++;
            continue;
        }
        const char *semi = (const char *)memchr(s, ';', (size_t)(e - s));
        if (!semi) break;
        const size_t len = (size_t)(semi - s) - 1;
        const char *b = s + 1;
        if (len == 3 && !memcmp(b, "amp", 3))
            put_utf8(dst, cap, &n, '&');
        else if (len == 2 && !memcmp(b, "lt", 2))
            put_utf8(dst, cap, &n, '<');
        else if (len == 2 && !memcmp(b, "gt", 2))
            put_utf8(dst, cap, &n, '>');
        else if (len == 4 && !memcmp(b, "quot", 4))
            put_utf8(dst, cap, &n, '"');
        else if (len == 4 && !memcmp(b, "apos", 4))
            put_utf8(dst, cap, &n, '\'');
        else if (len > 1 && b[0] == '#')
            put_utf8(dst, cap, &n, b[1] == 'x' ? strtoul(b + 2, NULL, 16) : strtoul(b + 1, NULL, 10));
        s = semi + 1;
    }
    dst[n] = 0;
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static long clamp_long(double v) { /* accepts "12" and "12.0" */ return v > -1e9 && v < 1e9 ? (long)v : 0; }

/* Locale-independent decimal parser: strtod reads "0,5" in some locales. */
static double parse_num(const char *s) {
    double v = 0, scale = 1, sign = 1;
    while (is_space(*s)) s++;
    if (*s == '-') {
        sign = -1;
        s++;
    } else if (*s == '+')
        s++;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++) {
            scale /= 10;
            v += (*s - '0') * scale;
        }
    if (*s == 'e' || *s == 'E') v *= pow(10.0, (double)strtol(s + 1, NULL, 10));
    return sign * v;
}

/* Names in project files. Do not change or reorder existing ones. */
static const char *const ADJUSTS[IE_ADJUST_COUNT] = { "brightness", "levels",    "curves",    "hue",
                                                      "invert",     "threshold", "posterize", "balance",
                                                      "vibrance",   "exposure",  "white",     "mono",
                                                      "filter",     "mixer",     "selective", "gradient" };

/* How many numbers follow the name, for the types with a fixed number. */
static int adjust_count(int type) {
    switch (type) {
    case IE_ADJUST_BALANCE: return 10;
    case IE_ADJUST_MONO: return 8;
    case IE_ADJUST_MIXER: return 13;
    case IE_ADJUST_SELECTIVE: return 37;
    default: return 5;
    }
}

/* "name n n n ..." */
static bool parse_adjust(const char *s, ie_adjust *a) {
    const size_t nl = strcspn(s, " ");
    memset(a, 0, sizeof *a);
    for (a->type = 0; a->type < IE_ADJUST_COUNT; a->type++)
        if (strlen(ADJUSTS[a->type]) == nl && !memcmp(ADJUSTS[a->type], s, nl)) break;
    if (a->type == IE_ADJUST_COUNT) return false;
    int n = 0;
    for (s += nl; *s; n++) {
        while (*s == ' ') s++;
        if (!*s) break;
        const float v = (float)parse_num(s);
        if (a->type == IE_ADJUST_GRADIENT) { /* stops, reverse, then position, r, g, b of each */
            if (n == 0)
                a->npts = v >= 0 && v <= IE_CURVE_MAX ? (int32_t)v : 0;
            else if (n == 1)
                a->v[24] = v;
            else if (n - 2 < IE_CURVE_MAX * 4) {
                if ((n - 2) % 4 == 0)
                    a->px[(n - 2) / 4] = v;
                else
                    a->v[(n - 2) / 4 * 3 + (n - 2) % 4 - 1] = v;
            }
        } else if (a->type != IE_ADJUST_CURVES) {
            if (n < adjust_count(a->type)) a->v[n] = v;
        } else if (n < IE_CURVE_MAX * 2) {
            if (n & 1) {
                a->py[n / 2] = v;
                a->npts = n / 2 + 1;
            } else
                a->px[n / 2] = v;
        }
        while (*s && *s != ' ') s++;
    }
    return true;
}

/* Layer effects, the names in the order of ie_style_kind. */
static const char *const STYLES[IE_STYLE_COUNT] = { "drop-shadow", "outer-glow", "inner-shadow", "inner-glow",
                                                    "overlay",     "bevel",      "stroke" };
#define STYLE_NUMBERS 17

static void style_numbers(const ie_style_item *t, float v[STYLE_NUMBERS]) {
    const float all[STYLE_NUMBERS] = {
        (float)t->on,          (float)t->blend,   (float)t->where,  t->opacity,       t->size,
        t->distance,           t->angle,          t->spread,        t->soften,        t->shade_opacity,
        (float)t->shade_blend, (float)t->rgb[0],  (float)t->rgb[1], (float)t->rgb[2], (float)t->shade[0],
        (float)t->shade[1],    (float)t->shade[2]
    };
    memcpy(v, all, sizeof all);
}

/* Editable filters, the names in the order of ie_effect_type. */
static const char *const FILTERS[IE_EFFECT_COUNT] = {
    "gaussian", "box",     "motion", "spin",  "zoom",  "lens",    "surface", "sharpen", "high-pass",
    "noise",    "denoise", "median", "twirl", "bulge", "ripples", "waves",   "polar",   "pixelate"
};

/* "name off n n n n n n; ..." */
static void parse_filters(const char *s, ie_filters *out) {
    out->count = 0;
    while (*s && out->count < IE_LAYER_FILTERS) {
        while (*s == ' ' || *s == ';') s++;
        if (!*s) break;
        const size_t nl = strcspn(s, " ;");
        int k = 0;
        while (k < IE_EFFECT_COUNT && !(strlen(FILTERS[k]) == nl && !memcmp(FILTERS[k], s, nl))) k++;
        s += nl;
        float v[1 + IE_EFFECT_PARAMS] = { 0 };
        for (int n = 0; *s && *s != ';'; n++) {
            while (*s == ' ') s++;
            if (!*s || *s == ';') break;
            if (n < 1 + IE_EFFECT_PARAMS) v[n] = (float)parse_num(s);
            while (*s && *s != ' ' && *s != ';') s++;
        }
        if (k == IE_EFFECT_COUNT) continue; /* from a newer version */
        ie_layer_filter *f = &out->item[out->count++];
        f->effect.type = k;
        f->off = v[0] != 0;
        memcpy(f->effect.v, v + 1, sizeof f->effect.v);
    }
}

/* "name n n ...; name n n ..." */
static void parse_style(const char *s, ie_style *out) {
    while (*s) {
        while (*s == ' ' || *s == ';') s++;
        const size_t nl = strcspn(s, " ;");
        int k = 0;
        while (k < IE_STYLE_COUNT && !(strlen(STYLES[k]) == nl && !memcmp(STYLES[k], s, nl))) k++;
        s += nl;
        float v[STYLE_NUMBERS] = { 0 };
        for (int n = 0; *s && *s != ';'; n++) {
            while (*s == ' ') s++;
            if (!*s || *s == ';') break;
            if (n < STYLE_NUMBERS) v[n] = (float)parse_num(s);
            while (*s && *s != ' ' && *s != ';') s++;
        }
        if (k == IE_STYLE_COUNT) continue; /* from a newer version */
        ie_style_item *t = &out->item[k];
#define WHOLE(i) (v[i] >= 0 && v[i] <= 255 ? (int)v[i] : 0)
        t->on = WHOLE(0);
        t->blend = WHOLE(1);
        t->where = WHOLE(2);
        t->opacity = v[3];
        t->size = v[4];
        t->distance = v[5];
        t->angle = v[6];
        t->spread = v[7];
        t->soften = v[8];
        t->shade_opacity = v[9];
        t->shade_blend = WHOLE(10);
        for (int c = 0; c < 3; c++) {
            t->rgb[c] = (uint8_t)WHOLE(11 + c);
            t->shade[c] = (uint8_t)WHOLE(14 + c);
        }
#undef WHOLE
    }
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
        } else
            break;
    }
    memset(t, 0, sizeof *t);
    t->opacity = 1.0f;
    t->visible = true;
    t->text.line = 1.0f;
    p++;
    if (p < end && *p == '/') {
        t->closing = true;
        p++;
    }
    size_t n = 0;
    while (p < end && !is_space(*p) && *p != '>' && *p != '/') {
        if (n + 1 < sizeof t->name) t->name[n++] = *p;
        p++;
    }
    for (;;) {
        while (p < end && is_space(*p)) p++;
        if (p >= end) return NULL;
        if (*p == '>') return p + 1;
        if (*p == '/') {
            t->selfclosing = true;
            p++;
            continue;
        }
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
        char num[256];
        unescape(num, sizeof num, v, p);
#define KEY(s) (kl == sizeof(s) - 1 && !memcmp(k, s, kl))
        if (KEY("src"))
            unescape(t->src, sizeof t->src, v, p);
        else if (KEY("name"))
            unescape(t->label, sizeof t->label, v, p);
        else if (KEY("composite-op"))
            unescape(t->op, sizeof t->op, v, p);
        else if (KEY("visibility"))
            t->visible = strcmp(num, "hidden") != 0;
        else if (KEY("opacity"))
            t->opacity = (float)parse_num(num);
        else if (KEY("iem:shape")) {
            t->shape = v;
            t->shape_end = p;
        } else if (KEY("iem:recipe")) {
            t->recipe = v;
            t->recipe_end = p;
        } else if (KEY("iem:local-only"))
            t->local_only = num[0] == '1';
        else if (KEY("xmlns:iem"))
            t->own = true;
        else if (KEY("iem:clip"))
            t->clip = num[0] == '1';
        else if (KEY("iem:blending"))
            t->srgb_blending = !strcmp(num, "srgb");
        else if (KEY("iem:depth"))
            t->depth = !strcmp(num, "32") ? 32 : !strcmp(num, "16") ? 16 : 8;
        else if (KEY("iem:deep"))
            unescape(t->deep, sizeof t->deep, v, p);
        else if (KEY("iem:profile"))
            unescape(t->profile, sizeof t->profile, v, p);
        else if (KEY("iem:wrap"))
            t->wrap = num[0] == '1';
        else if (KEY("xres"))
            t->dpi = parse_num(num);
        else if (KEY("w"))
            t->w = clamp_long(parse_num(num));
        else if (KEY("h"))
            t->h = clamp_long(parse_num(num));
        else if (KEY("x"))
            t->x = clamp_long(parse_num(num));
        else if (KEY("y"))
            t->y = clamp_long(parse_num(num));
        else if (KEY("isolation"))
            t->pass_through = !strcmp(num, "auto");
        else if (KEY("iem:adjust")) {
            char all[1024]; /* selective colour has many numbers */
            unescape(all, sizeof all, v, p);
            t->has_adjust = parse_adjust(all, &t->adjust);
        } else if (KEY("iem:effects")) {
            char all[2048];
            unescape(all, sizeof all, v, p);
            parse_style(all, &t->style);
        } else if (KEY("iem:filters")) {
            char all[2048];
            unescape(all, sizeof all, v, p);
            parse_filters(all, &t->filters);
        } else if (KEY("iem:mask"))
            unescape(t->mask, sizeof t->mask, v, p);
        else if (KEY("iem:mask-x"))
            t->mask_x = clamp_long(parse_num(num));
        else if (KEY("iem:mask-y"))
            t->mask_y = clamp_long(parse_num(num));
        else if (KEY("iem:mask-off"))
            t->mask_off = num[0] == '1';
        else if (KEY("iem:text")) {
            unescape(t->text.text, sizeof t->text.text, v, p);
            t->has_text = true;
        } else if (KEY("iem:text-rich")) {
            t->rich = v;
            t->rich_end = p;
        } else if (KEY("iem:font"))
            unescape(t->text.font, sizeof t->text.font, v, p);
        else if (KEY("iem:text-x"))
            t->text.x = parse_num(num);
        else if (KEY("iem:text-y"))
            t->text.y = parse_num(num);
        else if (KEY("iem:text-size"))
            t->text.size = (float)parse_num(num);
        else if (KEY("iem:text-line"))
            t->text.line = (float)parse_num(num);
        else if (KEY("iem:text-align"))
            t->text.align = (int32_t)clamp_long(parse_num(num));
        else if (KEY("iem:text-colour")) {
            const long c = clamp_long(parse_num(num));
            t->text.rgb[0] = (uint8_t)(c >> 16);
            t->text.rgb[1] = (uint8_t)(c >> 8);
            t->text.rgb[2] = (uint8_t)c;
        }
#undef KEY
        p++;
    }
}

static const char *const OPS[IE_BLEND_COUNT] = {
    "svg:src-over", "svg:multiply", "svg:screen", "svg:overlay", "svg:darken", "svg:lighten", "svg:color-dodge",
    "svg:color-burn", "svg:hard-light", "svg:soft-light", "svg:difference", "svg:exclusion", "svg:hue",
    "svg:saturation", "svg:color", "svg:luminosity",
    /* OpenRaster names none of these but Add, its "plus"; Exclusion is named like the rest of its family. */
    "iem:dissolve", "iem:linear-burn", "svg:plus", "iem:darker-colour", "iem:lighter-colour", "iem:vivid-light",
    "iem:linear-light", "iem:pin-light", "iem:hard-mix", "iem:subtract", "iem:divide", "iem:soft-darken",
    "iem:soft-lighten", "iem:exposure", "iem:contrast", "iem:shade", "iem:tint", "iem:tone"
};

/* ---- OpenRaster ---- */

#define MAX_DEPTH (IE_DOC_MAX_DEPTH + 1)

/* The mask picture is grey: white shows, black hides. */
static bool load_mask(ie_doc *d, const uint8_t *data, size_t len, const tag *t, long x, long y, char *err,
                      size_t errlen) {
    size_t pn = 0;
    int w = 0, h = 0;
    uint8_t *png = ie_io_unzip(data, len, t->mask, &pn);
    if (!png) {
        set_err(err, errlen, "The project file is damaged: the mask of layer \"%.64s\" is missing.", t->label);
        return false;
    }
    uint8_t *px = decode_flat(png, pn, NULL, &w, &h, err, errlen);
    free(png);
    if (!px) return false;
    const size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) px[i] = (uint8_t)(255 - px[i * 4]);
    const bool ok = ie_doc_load_mask(d, (int)(t->mask_x + x), (int)(t->mask_y + y), w, h, px);
    stbi_image_free(px);
    if (!ok) set_err(err, errlen, "Out of memory.");
    return ok;
}

static ie_doc *decode_ora(const uint8_t *data, size_t len, bool *simplified, char *err, size_t errlen) {
    size_t xn = 0;
    char *xml = (char *)ie_io_unzip(data, len, "stack.xml", &xn);
    if (!xml) {
        set_err(err, errlen, "The project file is damaged: its layer list cannot be read.");
        return NULL;
    }
    const char *p = xml, *end = xml + xn;
    tag t;
    ie_doc *d = NULL;
    /* stack.xml lists the top layer first, so remember positions and load
     * from the last one up. */
    struct ref {
        const char *at;
        int depth;
        long x, y;
    } *refs = NULL;
    int count = 0;
    struct {
        long x, y;
    } group[MAX_DEPTH + 1];
    int depth = 0;
    group[0].x = group[0].y = 0;

    refs = (struct ref *)malloc(IE_DOC_MAX_LAYERS * sizeof *refs);
    if (!refs) {
        set_err(err, errlen, "Out of memory.");
        goto fail;
    }
    for (;;) {
        const char *at = p;
        p = next_tag(p, end, &t);
        if (!p) break;
        if (!strcmp(t.name, "image") && !t.closing && !d) {
            if (!ie_doc_size_ok(t.w, t.h)) {
                set_err(err, errlen, "The project's canvas size, %ld x %ld, is not supported.", t.w, t.h);
                goto fail;
            }
            d = ie_doc_new((int)t.w, (int)t.h);
            if (!d || !ie_doc_set_wrap(d, t.wrap) ||
                (t.depth > 8 && !ie_doc_load_format(d, t.depth == 32 ? IE_FMT_RGBA32F : IE_FMT_RGBA16))) {
                set_err(err, errlen, "Out of memory.");
                goto fail;
            }
            if (t.profile[0]) {
                size_t pn = 0;
                uint8_t *icc = ie_io_unzip(data, len, t.profile, &pn);
                ie_profile *own = fmt_rgb_profile(icc, pn);
                if (!own) *simplified = true;
                (void)ie_doc_load_profile(d, own);
                ie_profile_unref(own);
                free(icc);
            }
            ie_doc_set_local_only(d, t.local_only);
            ie_doc_set_dpi(d, t.dpi);
            /* Other programs blend plain sRGB values; so did not ours before it said so. */
            ie_doc_set_srgb_blending(d, t.srgb_blending || !t.own);
        } else if (!strcmp(t.name, "stack")) {
            if (t.closing) {
                if (depth > 0) depth--;
                continue;
            }
            if (depth > 0) { /* a group; the outermost stack is the image */
                if (count == IE_DOC_MAX_LAYERS) {
                    set_err(err, errlen, "The project has more than %d layers.", IE_DOC_MAX_LAYERS);
                    goto fail;
                }
                refs[count].at = at;
                refs[count].depth = depth - 1;
                refs[count].x = group[depth].x;
                refs[count].y = group[depth].y;
                count++;
            }
            if (t.selfclosing) continue;
            if (depth >= MAX_DEPTH) {
                set_err(err, errlen, "The project's layer groups are nested too deeply.");
                goto fail;
            }
            depth++;
            group[depth].x = group[depth - 1].x + t.x;
            group[depth].y = group[depth - 1].y + t.y;
        } else if (!strcmp(t.name, "layer") && !t.closing) {
            if (count == IE_DOC_MAX_LAYERS) {
                set_err(err, errlen, "The project has more than %d layers.", IE_DOC_MAX_LAYERS);
                goto fail;
            }
            refs[count].at = at;
            refs[count].depth = depth > 0 ? depth - 1 : 0;
            refs[count].x = group[depth].x;
            refs[count].y = group[depth].y;
            count++;
        } else if (!t.closing && strcmp(t.name, "image"))
            *simplified = true; /* text, filters */
    }
    if (!d || count == 0) {
        set_err(err, errlen, "The project file has no layers.");
        goto fail;
    }
    for (int i = count - 1; i >= 0; i--) {
        if (!next_tag(refs[i].at, end, &t)) goto fail; /* parsed before */
        const bool is_group = !strcmp(t.name, "stack");
        const ie_layer_kind kind = is_group ? IE_LAYER_GROUP : t.has_adjust ? IE_LAYER_ADJUST : IE_LAYER_RASTER;
        ie_layer_props props;
        memset(&props, 0, sizeof props);
        snprintf(props.name, sizeof props.name, "%.127s", t.label[0] ? t.label : is_group ? "Group" : "Layer");
        props.opacity = t.opacity;
        props.visible = t.visible;
        props.pass_through = is_group && t.pass_through;
        props.mask_off = t.mask_off;
        props.clip = t.clip;
        props.adjust = t.adjust;
        props.style = t.style;
        props.filters = t.filters;
        bool known = t.op[0] == 0;
        for (int b = 0; b < IE_BLEND_COUNT; b++)
            if (!strcmp(t.op, OPS[b])) {
                props.blend = (ie_blend)b;
                known = true;
            }
        if (!known) *simplified = true;
        const long x = t.x + refs[i].x, y = t.y + refs[i].y;
        int w = 0, h = 0;
        uint8_t *px = NULL;
        ie_format fmt = IE_FMT_RGBA8;
        if (kind == IE_LAYER_RASTER) {
            size_t pn = 0;
            uint8_t *png = t.deep[0] ? ie_io_unzip(data, len, t.deep, &pn) : NULL;
            const bool real = png != NULL; /* else what is there for other programs will do */
            if (!png) png = ie_io_unzip(data, len, t.src, &pn);
            if (!png) {
                set_err(err, errlen, "The project file is damaged: layer \"%.64s\" is missing.", t.label);
                goto fail;
            }
            if (real) {
                const fmt_err e = { err, errlen };
                fmt_image im;
                memset(&im, 0, sizeof im);
                if (tiff_is(png, pn) ? tiff_decode(png, pn, &im, e) : fmt_fail(e, "The project file is damaged.")) {
                    px = im.px;
                    fmt = im.fmt;
                    w = im.w;
                    h = im.h;
                    ie_profile_unref(im.profile);
                }
            } else
                px = decode_flat(png, pn, &fmt, &w, &h, err, errlen);
            if (png_simplified(png, pn)) *simplified = true;
            free(png);
            if (!px) goto fail;
            if (labs(x) > IE_DOC_MAX_SIDE * 4 || labs(y) > IE_DOC_MAX_SIDE * 4) {
                *simplified = true;
                w = h = 0;
            } /* nowhere near */
        }
        /* Other programs do not say it for the whole. */
        const bool finer = ie_format_bpp(fmt) > ie_format_bpp(ie_doc_format(d));
        if (t.has_text && t.rich) {
            const size_t cap = (size_t)(t.rich_end - t.rich) + 1;
            char *rich = (char *)malloc(cap);
            if (rich) unescape(rich, cap, t.rich, t.rich_end);
            if (!rich || !ie_text_read(rich, &t.text)) *simplified = true; /* damaged: plain text */
            free(rich);
        }
        const bool ok = (!finer || ie_doc_load_format(d, fmt)) &&
                        ie_doc_load_entry_px(d, kind, refs[i].depth, &props, (int)x, (int)y, w, h, fmt, px) &&
                        (!t.has_text || ie_doc_load_text(d, &t.text));
        stbi_image_free(px);
        if (!ok) {
            set_err(err, errlen, "Out of memory.");
            goto fail;
        }
        if (t.shape) {
            const size_t cap = (size_t)(t.shape_end - t.shape) + 1;
            char *path = (char *)malloc(cap);
            ie_shape sh;
            ie_anchor *anchors = NULL;
            if (path) unescape(path, cap, t.shape, t.shape_end);
            if (path && ie_shape_read(path, &sh, &anchors))
                ie_doc_load_shape(d, &sh); /* damaged or unknown: the pixels are still there */
            free(anchors);
            free(path);
        }
        if (t.recipe) {
            char *text = (char *)malloc(IE_RECIPE_MAX);
            if (text) {
                unescape(text, IE_RECIPE_MAX, t.recipe, t.recipe_end);
                ie_doc_load_recipe(d, ie_doc_layer_count(d) - 1, text);
            }
            free(text);
        }
        if (t.mask[0] && labs(t.mask_x + refs[i].x) <= IE_DOC_MAX_SIDE * 4 &&
            labs(t.mask_y + refs[i].y) <= IE_DOC_MAX_SIDE * 4 &&
            !load_mask(d, data, len, &t, refs[i].x, refs[i].y, err, errlen))
            goto fail;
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

/* A document with this picture as its only layer. Frees what the picture holds. */
static ie_doc *whole(fmt_image *im, const char *layer_name, char *err, size_t errlen) {
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "%s", layer_name && layer_name[0] ? layer_name : "Background");
    p.opacity = 1.0f;
    p.visible = true;
    ie_doc *d = ie_doc_new(im->w, im->h);
    if (!d || !ie_doc_load_format(d, im->fmt) || !ie_doc_load_profile(d, im->profile) ||
        !ie_doc_load_entry_px(d, IE_LAYER_RASTER, 0, &p, 0, 0, im->w, im->h, im->fmt, im->px)) {
        ie_doc_free(d);
        d = NULL;
        set_err(err, errlen, "Out of memory.");
    } else {
        ie_doc_set_dpi(d, im->dpi);
        ie_doc_set_srgb_blending(d, im->fmt != IE_FMT_RGBA32F); /* as other programs do */
        ie_doc_mark_saved(d);
    }
    free(im->px);
    ie_profile_unref(im->profile);
    return d;
}

static const char NO_PDF[] = "PDF files can be exported, but not opened.";
static bool is_pdf(const uint8_t *data, size_t len) { return len >= 5 && !memcmp(data, "%PDF-", 5); }

ie_doc *ie_io_decode(const uint8_t *data, size_t len, const char *layer_name, bool *simplified, char *err,
                     size_t errlen) {
    bool unused;
    if (!simplified) simplified = &unused;
    *simplified = false;
    if (len >= 4 && rd32(data) == 0x04034b50) return decode_ora(data, len, simplified, err, errlen);
    if (iem_is(data, len)) return iem_decode(data, len, simplified, err, errlen);
    if (is_pdf(data, len)) {
        set_err(err, errlen, NO_PDF);
        return NULL;
    }
    fmt_image im;
    memset(&im, 0, sizeof im);
    ie_doc *d = NULL;
    if (psd_is(data, len)) {
        const fmt_err e = { err, errlen };
        d = psd_decode(data, len, layer_name, &im.simplified, im.note, sizeof im.note, e);
    } else if (decode_image(data, len, &im, err, errlen))
        d = whole(&im, layer_name, err, errlen);
    if (d) {
        *simplified = im.simplified;
        set_err(err, errlen, "%s", im.note);
    }
    return d;
}

/* Frees the pixels. */
static bool place(ie_doc *d, fmt_image *im, const char *layer_name, char *err, size_t errlen) {
    int x = (ie_doc_width(d) - im->w) / 2, y = (ie_doc_height(d) - im->h) / 2;
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE) {
        const ie_view *v = ie_doc_view(d);
        x = (int)floor(v->x + (v->w / v->zoom - im->w) * 0.5);
        y = (int)floor(v->y + (v->h / v->zoom - im->h) * 0.5);
    }
    const bool ok = ie_doc_add_image_layer_from(d, layer_name, x, y, im->w, im->h, im->fmt, im->px, im->profile);
    free(im->px);
    ie_profile_unref(im->profile);
    if (!ok)
        set_err(err, errlen, "The layer could not be added (layer limit or memory).");
    else
        set_err(err, errlen, "%s", im->note);
    return ok;
}

bool ie_io_import_layer(ie_doc *d, const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen) {
    if ((len >= 4 && rd32(data) == 0x04034b50) || iem_is(data, len)) {
        set_err(err, errlen, "Projects cannot be imported as a layer yet. Open it instead.");
        return false;
    }
    if (is_pdf(data, len)) {
        set_err(err, errlen, NO_PDF);
        return false;
    }
    fmt_image im;
    memset(&im, 0, sizeof im);
    return decode_image(data, len, &im, err, errlen) && place(d, &im, layer_name, err, errlen);
}

bool ie_io_import_dib(ie_doc *d, const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen) {
    const fmt_err e = { err, errlen };
    fmt_image im;
    memset(&im, 0, sizeof im);
    return dib_decode(data, len, &im, e) && place(d, &im, layer_name, err, errlen);
}

ie_doc *ie_io_decode_dib(const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen) {
    const fmt_err e = { err, errlen };
    fmt_image im;
    memset(&im, 0, sizeof im);
    ie_doc *d = dib_decode(data, len, &im, e) ? whole(&im, layer_name, err, errlen) : NULL;
    if (d) set_err(err, errlen, "%s", im.note);
    return d;
}

/* ---- encoding ---- */

static void png_chunk(ie_buf *b, const char *type, const uint8_t *data, size_t n) {
    const size_t at = b->len;
    uint8_t v[4];
    for (int i = 0; i < 4; i++) v[i] = (uint8_t)(n >> (24 - 8 * i));
    ie_buf_append(b, v, 4);
    ie_buf_append(b, type, 4);
    ie_buf_append(b, data, n);
    if (b->failed) return;
    const uint32_t crc = ie_io_crc32(b->data + at + 4, n + 4);
    for (int i = 0; i < 4; i++) v[i] = (uint8_t)(crc >> (24 - 8 * i));
    ie_buf_append(b, v, 4);
}

/* What stb does not write. Each row gets the filter whose bytes are smallest,
 * as the PNG specification suggests. */
static bool encode_png16(const uint16_t *px, int w, int h, ie_buf *out) {
    const size_t line = (size_t)w * 8, total = (line + 1) * (size_t)h;
    if (total > INT_MAX) return false;
    uint8_t *z = NULL, *all = (uint8_t *)malloc(total), *row = (uint8_t *)calloc(2, line + 8),
            *tryout = (uint8_t *)malloc(line);
    int zn = 0;
    bool ok = all && row && tryout;
    /* Two rows, each with a clear pixel before it. */
    uint8_t *cur = row + 8, *up = ok ? row + line + 16 : NULL;
    for (int y = 0; ok && y < h; y++) {
        uint8_t *best = all + (size_t)y * (line + 1);
        uint64_t least = UINT64_MAX;
        for (size_t i = 0; i < (size_t)w * 4; i++) {
            const uint16_t v = px[(size_t)y * (size_t)w * 4 + i];
            cur[i * 2] = (uint8_t)(v >> 8);
            cur[i * 2 + 1] = (uint8_t)v;
        }
        for (int f = 0; f < 5; f++) {
            uint64_t sum = 0;
            const uint8_t *a = cur - 8, *c = up - 8;
            switch (f) {
            case 0: memcpy(tryout, cur, line); break;
            case 1:
                for (size_t i = 0; i < line; i++) tryout[i] = (uint8_t)(cur[i] - a[i]);
                break;
            case 2:
                for (size_t i = 0; i < line; i++) tryout[i] = (uint8_t)(cur[i] - up[i]);
                break;
            case 3:
                for (size_t i = 0; i < line; i++) tryout[i] = (uint8_t)(cur[i] - ((a[i] + up[i]) >> 1));
                break;
            default:
                for (size_t i = 0; i < line; i++) {
                    const int pa = abs(up[i] - c[i]), pb = abs(a[i] - c[i]), pc = abs(a[i] + up[i] - 2 * c[i]);
                    tryout[i] = (uint8_t)(cur[i] - (pa <= pb && pa <= pc ? a[i] : pb <= pc ? up[i] : c[i]));
                }
                break;
            }
            for (size_t i = 0; i < line; i++) sum += tryout[i] < 128 ? tryout[i] : 256u - tryout[i];
            if (sum >= least) continue;
            least = sum;
            best[0] = (uint8_t)f;
            memcpy(best + 1, tryout, line);
        }
        uint8_t *t = cur;
        cur = up;
        up = t;
    }
    if (ok) z = ie_zlib_compress(all, (int)total, &zn, 8);
    free(all);
    free(row);
    free(tryout);
    if (!z) return false;
    uint8_t head[13] = { (uint8_t)(w >> 24),
                         (uint8_t)(w >> 16),
                         (uint8_t)(w >> 8),
                         (uint8_t)w,
                         (uint8_t)(h >> 24),
                         (uint8_t)(h >> 16),
                         (uint8_t)(h >> 8),
                         (uint8_t)h,
                         16,
                         6,
                         0,
                         0,
                         0 };
    ie_buf_append(out, "\x89PNG\r\n\x1a\n", 8);
    png_chunk(out, "IHDR", head, sizeof head);
    png_chunk(out, "IDAT", z, (size_t)zn);
    png_chunk(out, "IEND", NULL, 0);
    free(z);
    return !out->failed;
}

static bool encode_png(const uint8_t *px, int w, int h, ie_buf *out) {
    return stbi_write_png_to_func(stb_sink, out, w, h, 4, px, w * 4) && !out->failed;
}

/* stb writes no resolution, so put it into what it made. */
static bool insert(ie_buf *b, size_t at, const void *p, size_t n);

static bool add_dpi(ie_buf *b, ie_file_kind kind, double dpi) {
    if (!(dpi > 0) || b->failed) return !b->failed;
    const uint32_t metre = (uint32_t)(dpi / PER_METRE + 0.5), inch = (uint32_t)(dpi + 0.5);
    if (kind == IE_FILE_BMP && b->len >= 54) {
        for (size_t i = 0; i < 8; i++) b->data[38 + i] = (uint8_t)(metre >> (i % 4 * 8));
    } else if (kind == IE_FILE_JPEG && b->len >= 20 && !memcmp(b->data + 6, "JFIF", 5)) {
        b->data[13] = 1;
        b->data[14] = b->data[16] = (uint8_t)(inch >> 8);
        b->data[15] = b->data[17] = (uint8_t)inch;
    } else if (kind == IE_FILE_PNG && b->len >= 33) {
        uint8_t c[21] = { 0, 0, 0, 9, 'p', 'H', 'Y', 's' };
        for (size_t i = 0; i < 8; i++) c[8 + i] = (uint8_t)(metre >> (24 - i % 4 * 8));
        c[16] = 1;
        const uint32_t crc = ie_io_crc32(c + 4, 13);
        for (size_t i = 0; i < 4; i++) c[17 + i] = (uint8_t)(crc >> (24 - i * 8));
        return insert(b, 33, c, sizeof c);
    }
    return true;
}

/* Puts bytes into a file that was just made. */
static bool insert(ie_buf *b, size_t at, const void *p, size_t n) {
    if (b->failed || at > b->len) return false;
    const size_t rest = b->len - at;
    ie_buf_append(b, p, n); /* make room, then move the rest up */
    if (b->failed) return false;
    memmove(b->data + at + n, b->data + at, rest);
    memcpy(b->data + at, p, n);
    return true;
}

/* stb writes no colour profile either. */
static bool add_profile(ie_buf *b, ie_file_kind kind, const ie_profile *p) {
    size_t n = 0;
    const uint8_t *icc = (const uint8_t *)ie_profile_bytes(p, &n);
    if (!icc) return !b->failed;
    ie_buf s;
    memset(&s, 0, sizeof s);
    bool ok = !b->failed;
    size_t at = 0;
    if (kind == IE_FILE_PNG) {
        ie_buf c;
        memset(&c, 0, sizeof c);
        int zn = 0;
        uint8_t *z = n < INT_MAX ? ie_zlib_compress((unsigned char *)(uintptr_t)icc, (int)n, &zn, 8) : NULL;
        ie_buf_append(&c, "ICC profile\0", 13); /* its name, and the way of packing */
        if (z) ie_buf_append(&c, z, (size_t)zn);
        ok = ok && z && !c.failed;
        if (ok) png_chunk(&s, "iCCP", c.data, c.len);
        free(z);
        ie_buf_free(&c);
        at = 33;
    } else if (kind == IE_FILE_JPEG) {
        const size_t most = 65519, parts = (n + most - 1) / most;
        ok = ok && parts <= 255 && b->len > 20;
        for (size_t i = 0; ok && i < parts; i++) {
            const size_t k = n - i * most < most ? n - i * most : most, seg = k + 16;
            const uint8_t head[4] = { 0xFF, 0xE2, (uint8_t)(seg >> 8), (uint8_t)seg },
                          num[2] = { (uint8_t)(i + 1), (uint8_t)parts };
            ie_buf_append(&s, head, 4);
            ie_buf_append(&s, "ICC_PROFILE", 12);
            ie_buf_append(&s, num, 2);
            ie_buf_append(&s, icc + i * most, k);
        }
        at = 20; /* after the JFIF header */
    }
    ok = ok && !s.failed && insert(b, at, s.data, s.len);
    ie_buf_free(&s);
    return ok;
}

bool ie_write_png(const uint8_t *px, int w, int h, ie_buf *out) { return encode_png(px, w, h, out); }

bool ie_write_png_px(ie_format fmt, const void *px, int w, int h, ie_buf *out) {
    if (fmt == IE_FMT_RGBA32F) { /* PNG has no floats */
        const size_t n = (size_t)w * (size_t)h;
        uint16_t *q = (uint16_t *)malloc(n * 8);
        if (q) ie_rgba_convert(IE_FMT_RGBA16, q, fmt, px, n);
        const bool ok = q && encode_png16(q, w, h, out);
        free(q);
        return ok;
    }
    return fmt == IE_FMT_RGBA16 ? encode_png16((const uint16_t *)px, w, h, out)
                                : encode_png((const uint8_t *)px, w, h, out);
}

static void xml_escape(ie_buf *b, const char *s) {
    for (; *s; s++) {
        switch (*s) {
        case '&': buf_str(b, "&amp;"); break;
        case '<': buf_str(b, "&lt;"); break;
        case '>': buf_str(b, "&gt;"); break;
        case '"': buf_str(b, "&quot;"); break;
        case '\n': buf_str(b, "&#10;"); break;
        default:
            if ((unsigned char)*s >= 0x20) ie_buf_append(b, s, 1);
            break;
        }
    }
}

typedef struct bounds {
    int64_t x0, y0, x1, y1;
} bounds;
static void bounds_visit(ie_tile_key k, const ie_tile *t, void *user) {
    bounds *b = (bounds *)user;
    (void)t;
    if (k.tx < b->x0) b->x0 = k.tx;
    if (k.ty < b->y0) b->y0 = k.ty;
    if (k.tx + 1 > b->x1) b->x1 = k.tx + 1;
    if (k.ty + 1 > b->y1) b->y1 = k.ty + 1;
}

/* Is the last tile column clear from x on? The same for rows. */
static bool part_empty(const ie_tile_store *s, const bounds *b, int from, bool row) {
    const size_t bpp = ie_format_bpp(ie_tile_store_format(s));
    const int64_t last = (row ? b->y1 : b->x1) - 1;
    const int start = (int)(from - last * IE_TILE_SIZE);
    for (int64_t i = row ? b->x0 : b->y0; i < (row ? b->x1 : b->y1); i++) {
        const ie_tile *t = ie_tile_store_get(s, row ? ie_key(0, i, last) : ie_key(0, last, i));
        if (!t) continue;
        const uint8_t *p = (const uint8_t *)ie_tile_data(t);
        for (int y = row ? start : 0; y < IE_TILE_SIZE; y++)
            for (int x = row ? 0 : start; x < IE_TILE_SIZE; x++) {
                const uint8_t *a = p + ((size_t)y * IE_TILE_SIZE + (size_t)x + 1) * bpp; /* the end of its alpha */
                if (a[-1] || (bpp >= 8 && a[-2])) return false;
            }
    }
    return true;
}
static bool column_empty(const ie_tile_store *s, const bounds *b, int x) { return part_empty(s, b, x, false); }
static bool row_empty(const ie_tile_store *s, const bounds *b, int y) { return part_empty(s, b, y, true); }

/* The used part of a layer, or of a mask as grey, as a contiguous image. Parts
 * outside the canvas are included as long as the whole stays a legal image. */
uint8_t *io_store_pixels(const ie_doc *d, const ie_tile_store *s, int *x, int *y, int *w, int *h) {
    const bool mask = ie_tile_store_format(s) == IE_FMT_A8;
    const size_t bpp = mask ? 4 : ie_format_bpp(ie_tile_store_format(s));
    bounds b = { INT64_MAX, INT64_MAX, INT64_MIN, INT64_MIN };
    ie_tile_store_foreach(s, bounds_visit, &b);
    if (b.x0 >= b.x1) {
        *x = *y = 0;
        *w = *h = 1;
        uint8_t *one = (uint8_t *)calloc(1, bpp);
        if (one && mask) memset(one, 255, 4);
        return one;
    }
    int64_t x0 = b.x0 * IE_TILE_SIZE, y0 = b.y0 * IE_TILE_SIZE, x1 = b.x1 * IE_TILE_SIZE, y1 = b.y1 * IE_TILE_SIZE;
    const int dw = ie_doc_width(d), dh = ie_doc_height(d);
    if (b.x1 == (dw + IE_TILE_SIZE - 1) / IE_TILE_SIZE && column_empty(s, &b, dw))
        x1 = dw; /* the usual case: ends with the canvas */
    if (b.y1 == (dh + IE_TILE_SIZE - 1) / IE_TILE_SIZE && row_empty(s, &b, dh)) y1 = dh;
    if (!ie_doc_size_ok(x1 - x0, y1 - y0)) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > dw) x1 = dw;
        if (y1 > dh) y1 = dh;
        if (x0 >= x1 || y0 >= y1) {
            x0 = y0 = 0;
            x1 = y1 = 1;
        }
    }
    *x = (int)x0;
    *y = (int)y0;
    *w = (int)(x1 - x0);
    *h = (int)(y1 - y0);
    uint8_t *px = (uint8_t *)calloc((size_t)*w * (size_t)*h, bpp);
    if (!px) return NULL;
    for (int64_t ty = ie_floordiv(y0, IE_TILE_SIZE); ty * IE_TILE_SIZE < y1; ty++) {
        for (int64_t tx = ie_floordiv(x0, IE_TILE_SIZE); tx * IE_TILE_SIZE < x1; tx++) {
            const ie_tile *t = ie_tile_store_get(s, ie_key(0, tx, ty));
            if (!t && !mask) continue;
            const int64_t ox = tx * IE_TILE_SIZE - x0, oy = ty * IE_TILE_SIZE - y0;
            const int sx = ox < 0 ? (int)-ox : 0, sy = oy < 0 ? (int)-oy : 0;
            const int cw = *w - ox < IE_TILE_SIZE ? (int)(*w - ox) : IE_TILE_SIZE;
            const int ch = *h - oy < IE_TILE_SIZE ? (int)(*h - oy) : IE_TILE_SIZE;
            for (int r = sy; r < ch; r++) {
                uint8_t *o = px + ((size_t)(oy + r) * (size_t)*w + (size_t)(ox + sx)) * bpp;
                if (!mask) {
                    memcpy(o, (const uint8_t *)ie_tile_data(t) + ((size_t)r * IE_TILE_SIZE + (size_t)sx) * bpp,
                           (size_t)(cw - sx) * bpp);
                    continue;
                }
                const uint8_t *m = t ? (const uint8_t *)ie_tile_data(t) + (size_t)r * IE_TILE_SIZE : NULL;
                for (int c = sx; c < cw; c++, o += 4) {
                    o[0] = o[1] = o[2] = (uint8_t)(255 - (m ? m[c] : 0));
                    o[3] = 255;
                }
            }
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

/* Written digit by digit so no locale can turn the point into a comma. */
static void buf_num(ie_buf *b, double v) {
    char s[48];
    const long long n = llrint(fabs(v) * 1000000.0);
    snprintf(s, sizeof s, "%s%lld.%06lld", v < 0 && n ? "-" : "", n / 1000000, n % 1000000);
    buf_str(b, s);
}

/* What OpenRaster has no word for goes into attributes of our own, prefixed
 * "iem:". Other programs ignore them: they show a text layer's pixels, no
 * masks, and an adjustment as an empty layer. */
static void own_attributes(ie_buf *b, const ie_doc *d, int i) {
    const ie_layer_props *p = ie_doc_layer(d, i);
    const ie_text *t = ie_doc_text(d, i);
    const char *recipe = ie_doc_layer_recipe(d, i);
    char s[96];
    if (p->clip) buf_str(b, " iem:clip=\"1\"");
    bool styled = false;
    for (int k = 0; k < IE_STYLE_COUNT; k++) {
        /* What was set up is kept, also when it is switched off. */
        static const ie_style_item NONE;
        if (!memcmp(&p->style.item[k], &NONE, sizeof NONE)) continue;
        float v[STYLE_NUMBERS];
        style_numbers(&p->style.item[k], v);
        buf_str(b, styled ? "; " : " iem:effects=\"");
        buf_str(b, STYLES[k]);
        for (int n = 0; n < STYLE_NUMBERS; n++) {
            buf_str(b, " ");
            buf_num(b, v[n]);
        }
        styled = true;
    }
    if (styled) buf_str(b, "\"");
    for (int k = 0; k < p->filters.count; k++) {
        const ie_layer_filter *f = &p->filters.item[k];
        buf_str(b, k ? "; " : " iem:filters=\"");
        buf_str(b, FILTERS[f->effect.type]);
        buf_str(b, f->off ? " 1" : " 0");
        for (int n = 0; n < IE_EFFECT_PARAMS; n++) {
            buf_str(b, " ");
            buf_num(b, f->effect.v[n]);
        }
    }
    if (p->filters.count) buf_str(b, "\"");
    if (recipe) {
        buf_str(b, " iem:recipe=\"");
        xml_escape(b, recipe);
        buf_str(b, "\"");
    }
    if (ie_doc_layer_kind(d, i) == IE_LAYER_ADJUST) {
        const ie_adjust *a = &p->adjust;
        const int n = a->type == IE_ADJUST_CURVES     ? a->npts * 2
                      : a->type == IE_ADJUST_GRADIENT ? 2 + a->npts * 4
                                                      : adjust_count(a->type);
        buf_str(b, " iem:adjust=\"");
        buf_str(b, ADJUSTS[a->type]);
        for (int k = 0; k < n; k++) {
            buf_str(b, " ");
            float v = a->v[k < IE_ADJUST_VALUES ? k : 0];
            if (a->type == IE_ADJUST_CURVES)
                v = k & 1 ? a->py[k / 2] : a->px[k / 2];
            else if (a->type == IE_ADJUST_GRADIENT)
                v = k == 0             ? (float)a->npts
                    : k == 1           ? a->v[24]
                    : (k - 2) % 4 == 0 ? a->px[(k - 2) / 4]
                                       : a->v[(k - 2) / 4 * 3 + (k - 2) % 4 - 1];
            buf_num(b, v);
        }
        buf_str(b, "\"");
    }
    const ie_shape *shape = ie_doc_shape(d, i);
    char *path = shape ? ie_shape_write(shape) : NULL;
    if (path) {
        buf_str(b, " iem:shape=\"");
        buf_str(b, path); /* numbers and spaces only */
        buf_str(b, "\"");
        free(path);
    } else if (shape)
        b->failed = true;
    if (t) {
        buf_str(b, " iem:text=\"");
        xml_escape(b, t->text);
        buf_str(b, "\" iem:font=\"");
        xml_escape(b, t->font);
        buf_str(b, "\" iem:text-x=\"");
        buf_num(b, t->x);
        buf_str(b, "\" iem:text-y=\"");
        buf_num(b, t->y);
        buf_str(b, "\" iem:text-size=\"");
        buf_num(b, t->size);
        buf_str(b, "\" iem:text-line=\"");
        buf_num(b, t->line);
        snprintf(s, sizeof s, "\" iem:text-align=\"%d\" iem:text-colour=\"%d\"", (int)t->align,
                 t->rgb[0] << 16 | t->rgb[1] << 8 | t->rgb[2]);
        buf_str(b, s);
        char *rich = ie_text_write(t, &b->failed);
        if (rich) {
            buf_str(b, " iem:text-rich=\"");
            xml_escape(b, rich);
            buf_str(b, "\"");
            free(rich);
        }
    }
}

/* Takes over `flat` and frees it before the layers, to keep the peak low. NULL:
 * leave the pictures of the whole out. */
static bool encode_ora(ie_doc *d, uint8_t *flat, ie_buf *out) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    zip_out z;
    ie_buf xml, png;
    char line[400], file[64];
    const bool real = ie_doc_format(d) == IE_FMT_RGBA32F;
    size_t iccn = 0;
    const uint8_t *icc = (const uint8_t *)ie_profile_bytes(ie_doc_profile(d), &iccn);
    memset(&z, 0, sizeof z);
    memset(&xml, 0, sizeof xml);
    memset(&png, 0, sizeof png);
    z.out = out;
    bool ok = true;
    /* The specification wants this entry first and stored. */
    zip_add(&z, "mimetype", (const uint8_t *)"image/openraster", 16);
    if (flat && (ok = encode_png(flat, w, h, &png))) zip_add(&z, "mergedimage.png", png.data, png.len);
    if (flat && ok) {
        int tw, th;
        uint8_t *t = thumbnail(flat, w, h, &tw, &th);
        png.len = 0;
        if ((ok = t && encode_png(t, tw, th, &png))) zip_add(&z, "Thumbnails/thumbnail.png", png.data, png.len);
        free(t);
    }
    free(flat);
    char res[64] = ""; /* whole numbers, says OpenRaster */
    const int dpi = (int)lrint(ie_doc_dpi(d));
    if (dpi > 0) snprintf(res, sizeof res, " xres=\"%d\" yres=\"%d\"", dpi, dpi);
    snprintf(
        line, sizeof line,
        "<?xml version='1.0' encoding='UTF-8'?>\n<image version=\"0.0.3\" xmlns:iem=\"urn:img-edit-modern:1\" w=\"%d\" h=\"%d\"%s%s%s%s%s%s>\n <stack>\n",
        w, h, res, ie_doc_mode(d) == IE_CANVAS_WRAP ? " iem:wrap=\"1\"" : "",
        ie_doc_local_only(d) ? " iem:local-only=\"1\"" : "", ie_doc_srgb_blending(d) ? " iem:blending=\"srgb\"" : "",
        real                                ? " iem:depth=\"32\""
        : ie_doc_format(d) == IE_FMT_RGBA16 ? " iem:depth=\"16\""
                                            : "",
        icc ? " iem:profile=\"data/profile.icc\"" : "");
    if (icc) zip_add(&z, "data/profile.icc", icc, iccn);
    buf_str(&xml, line);
    int depth = 0;
    for (int i = ie_doc_layer_count(d) - 1; ok && i >= 0; i--) {
        const ie_layer_props *p = ie_doc_layer(d, i);
        const ie_layer_kind kind = ie_doc_layer_kind(d, i);
        const bool group = kind == IE_LAYER_GROUP;
        for (; depth > ie_doc_layer_depth(d, i); depth--) buf_str(&xml, "  </stack>\n");
        buf_str(&xml, group ? "  <stack name=\"" : "  <layer name=\"");
        xml_escape(&xml, p->name);
        if (!group) {
            int lx, ly, lw, lh;
            uint8_t *px = io_store_pixels(d, ie_doc_layer_store(d, i), &lx, &ly, &lw, &lh);
            png.len = 0;
            if (px && real) { /* the numbers as they are in a file of their own, and 8 bits for others */
                const size_t n = (size_t)lw * (size_t)lh;
                uint8_t *plain = (uint8_t *)malloc(n * 4);
                for (int r = 0; plain && r < lh; r++)
                    ie_rgba_dither(plain + (size_t)r * (size_t)lw * 4, IE_FMT_RGBA32F, px + (size_t)r * (size_t)lw * 16,
                                   (size_t)lw, 0, r);
                fmt_light same;
                memset(&same, 0, sizeof same); /* no profile here: light by the curve of sRGB */
                fmt_light_rows(&same, (float *)(void *)px, n);
                const tiff_picture pic = { px, IE_FMT_RGBA32F, IE_PROFILE_RGB, lw, lh, 0, NULL };
                ok = plain && tiff_encode(&pic, &png);
                snprintf(file, sizeof file, "data/layer%d.tif", i);
                if (ok) zip_add(&z, file, png.data, png.len);
                png.len = 0;
                ok = ok && encode_png(plain, lw, lh, &png);
                free(plain);
            } else
                ok = px && ie_write_png_px(ie_doc_format(d), px, lw, lh, &png);
            ok = ok && add_profile(&png, IE_FILE_PNG, ie_doc_profile(d));
            free(px);
            if (!ok) break;
            snprintf(file, sizeof file, "data/layer%d.png", i);
            zip_add(&z, file, png.data, png.len);
            snprintf(line, sizeof line, "\" src=\"%s\" x=\"%d\" y=\"%d", file, lx, ly);
            buf_str(&xml, line);
            line[0] = 0;
            if (real) snprintf(line, sizeof line, "\" iem:deep=\"data/layer%d.tif", i);
            buf_str(&xml, line);
        } else
            buf_str(&xml, p->pass_through ? "\" isolation=\"auto" : "\" isolation=\"isolate");
        buf_str(&xml, "\" opacity=\"");
        buf_num(&xml, p->opacity);
        snprintf(line, sizeof line, "\" visibility=\"%s\" composite-op=\"%s\"", p->visible ? "visible" : "hidden",
                 OPS[p->blend]);
        buf_str(&xml, line);
        own_attributes(&xml, d, i);
        if (ie_doc_has_mask(d, i)) {
            int mx, my, mw, mh;
            uint8_t *px = io_store_pixels(d, ie_doc_mask_store(d, i), &mx, &my, &mw, &mh);
            png.len = 0;
            ok = px && encode_png(px, mw, mh, &png);
            free(px);
            if (!ok) break;
            snprintf(file, sizeof file, "data/mask%d.png", i);
            zip_add(&z, file, png.data, png.len);
            snprintf(line, sizeof line, " iem:mask=\"%s\" iem:mask-x=\"%d\" iem:mask-y=\"%d\" iem:mask-off=\"%d\"",
                     file, mx, my, p->mask_off ? 1 : 0);
            buf_str(&xml, line);
        }
        buf_str(&xml, group ? ">\n" : "/>\n");
        if (group) depth++;
    }
    for (; depth > 0; depth--) buf_str(&xml, "  </stack>\n");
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

bool ie_io_encode_copy(ie_doc *d, ie_buf *out, char *err, size_t errlen) {
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE) return ie_io_encode(d, IE_FILE_IEM, out, NULL, err, errlen);
    if (encode_ora(d, NULL, out)) return true;
    set_err(err, errlen, "Out of memory, or the image is too large for a project file.");
    return false;
}

bool ie_io_encode(ie_doc *d, ie_file_kind kind, ie_buf *out, bool *complete, char *err, size_t errlen) {
    if ((ie_doc_mode(d) == IE_CANVAS_INFINITE) != (kind == IE_FILE_IEM)) {
        set_err(err, errlen,
                kind == IE_FILE_IEM ? "Only infinite canvases are saved as .iem. Use .ora for this image."
                                    : "An infinite canvas is saved as .iem.");
        return false;
    }
    if (kind == IE_FILE_IEM) {
        if (!iem_encode(d, out)) {
            set_err(err, errlen, "Out of memory.");
            return false;
        }
        if (complete) *complete = true;
        return true;
    }
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    const size_t n = (size_t)w * (size_t)h;
    const ie_format own = ie_doc_format(d);
    const bool light = kind == IE_FILE_EXR || kind == IE_FILE_HDR;
    const ie_format most = light || kind == IE_FILE_TIFF || kind == IE_FILE_PSD ? IE_FMT_RGBA32F
                           : kind == IE_FILE_PNG                                ? IE_FMT_RGBA16
                                                                                : IE_FMT_RGBA8;
    const bool room = ie_format_bpp(own) <= ie_format_bpp(most);
    const ie_format fmt = light ? IE_FMT_RGBA32F : room ? own : most;
    uint8_t *px = (uint8_t *)malloc(n * ie_format_bpp(fmt));
    /* The preview inside a project always shows the colour channel. */
    const ie_channel shown = ie_doc_view_channel(d);
    if (kind == IE_FILE_ORA || kind == IE_FILE_PSD) ie_doc_set_view_channel(d, IE_CH_COLOUR);
    /* Files that have room for a profile get the document's own numbers, others sRGB. */
    const ie_profile *profile = ie_channel_is_colour(ie_doc_view_channel(d)) ? ie_doc_profile(d) : NULL;
    const bool tagged = kind == IE_FILE_PNG || kind == IE_FILE_JPEG || kind == IE_FILE_TIFF || kind == IE_FILE_PSD ||
                        kind == IE_FILE_WEBP;
    const bool flat = px && (tagged || light ? ie_doc_flatten_px(d, fmt, px) : ie_doc_flatten(d, px));
    ie_doc_set_view_channel(d, shown);
    if (!flat) {
        free(px);
        set_err(err, errlen, "Out of memory.");
        return false;
    }
    bool ok = false, whole = kind == IE_FILE_ORA || (ie_doc_is_flat(d) && room && (tagged || !profile));
    switch (kind) {
    case IE_FILE_ORA:
        ok = encode_ora(d, px, out);
        px = NULL;
        break;
    case IE_FILE_PNG: ok = ie_write_png_px(fmt, px, w, h, out); break;
    case IE_FILE_BMP:
    case IE_FILE_JPEG: {
        /* No alpha in these. */
        if (ie_rgba8_on_white(px, n)) whole = false;
        for (size_t i = 0; i < n; i++) memmove(px + i * 3, px + i * 4, 3);
        ok = kind == IE_FILE_BMP ? stbi_write_bmp_to_func(stb_sink, out, w, h, 3, px)
                                 : stbi_write_jpg_to_func(stb_sink, out, w, h, 3, px, 92);
        break;
    }
    case IE_FILE_TGA: ok = stbi_write_tga_to_func(stb_sink, out, w, h, 4, px); break;
    case IE_FILE_PSD:
        ok = psd_encode(d, px, out, &whole);
        for (int i = 0; i < ie_doc_layer_count(d); i++) /* effects are not written */
            if (ie_style_any(&ie_doc_layer(d, i)->style)) whole = false;
        break;
    case IE_FILE_TIFF: {
        tiff_picture pic = { px, fmt, IE_PROFILE_RGB, w, h, ie_doc_dpi(d), profile };
        fmt_light l;
        memset(&l, 0, sizeof l);
        ok = true;
        if (fmt == IE_FMT_RGBA32F && (ok = fmt_light_open(&l, profile)) == true) {
            fmt_light_rows(&l, (float *)(void *)px, n);
            pic.profile = l.icc;
        }
        ok = ok && tiff_encode(&pic, out);
        fmt_light_close(&l);
        break;
    }
    case IE_FILE_EXR:
    case IE_FILE_HDR: {
        ok = true;
        if (profile) { /* these have the primaries of sRGB */
            ie_convert *c = ie_convert_new(profile, fmt, NULL, fmt, IE_INTENT_RELATIVE, false);
            float *line = (float *)malloc((size_t)w * 16);
            ok = c && line;
            for (int y = 0; ok && y < h; y++) {
                float *r = (float *)(void *)px + (size_t)y * (size_t)w * 4;
                memcpy(line, r, (size_t)w * 16);
                ie_convert_row(c, r, line, (size_t)w);
            }
            ie_convert_free(c);
            free(line);
        }
        fmt_light l;
        memset(&l, 0, sizeof l);
        fmt_light_rows(&l, (float *)(void *)px, n);
        if (kind == IE_FILE_HDR) whole = false; /* its colours have 8 bits and a shared exponent */
        ok = ok && (kind == IE_FILE_EXR ? exr_encode : hdr_encode)((const float *)(const void *)px, w, h, out);
        break;
    }
    /* Never the whole document, because it cannot be opened again. */
    case IE_FILE_PDF:
        ok = pdf_encode(px, w, h, ie_doc_dpi(d), out);
        whole = false;
        break;
    case IE_FILE_WEBP: {
        const fmt_err e = { err, errlen };
        if (!webp_encode(px, w, h, profile, out, e)) {
            free(px);
            return false;
        }
        ok = true;
        break;
    }
    case IE_FILE_GIF: {
        bool exact;
        ok = gif_encode(px, w, h, out, &exact);
        whole = whole && exact;
        break;
    }
    case IE_FILE_IEM:
    case IE_FILE_UNKNOWN:
    default:
        set_err(err, errlen, "Unknown file type.");
        free(px);
        return false;
    }
    free(px);
    ok = ok && add_dpi(out, kind, ie_doc_dpi(d));
    if (kind == IE_FILE_PNG || kind == IE_FILE_JPEG) ok = ok && add_profile(out, kind, profile);
    if (!ok || out->failed) {
        set_err(err, errlen, "The image could not be encoded (out of memory or too large for this file type).");
        return false;
    }
    if (complete) *complete = whole;
    return true;
}

bool ie_io_encode_print(ie_doc *d, const ie_profile *to, ie_intent intent, bool black_point, ie_buf *out, char *err,
                        size_t errlen) {
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    if (ie_doc_mode(d) == IE_CANVAS_INFINITE || !ie_channel_is_colour(ie_doc_view_channel(d))) {
        set_err(err, errlen, "Only pictures with edges, and only their colours, can be converted for print.");
        return false;
    }
    const size_t W = (size_t)w, n = W * (size_t)h;
    const ie_profile_kind kind = ie_profile_kind_of(to);
    const ie_format fmt = ie_doc_format(d) == IE_FMT_RGBA8 ? IE_FMT_RGBA8 : IE_FMT_RGBA16;
    const size_t bpp = ie_format_bpp(fmt), made = bpp / 4 *
                                                  (kind == IE_PROFILE_GREY  ? 1
                                                   : kind == IE_PROFILE_LAB ? 3
                                                                            : 4);
    uint8_t *px = (uint8_t *)malloc(n * bpp), *line = (uint8_t *)malloc(W * bpp);
    ie_convert *c = ie_convert_new(ie_doc_profile(d), fmt, to, fmt, intent, black_point);
    bool ok = px && line && c && ie_doc_flatten_px(d, fmt, px);
    for (size_t y = 0; ok && y < (size_t)h; y++) {
        uint8_t *r = px + y * W * bpp;
        if (kind != IE_PROFILE_RGB) { /* none of the others has alpha: on white */
            float f[4];
            for (size_t x = 0; x < W; x++) {
                ie_channel_load(IE_CH_COLOUR, fmt, f, r + x * bpp, 1);
                if (f[3] >= 1.0f) continue;
                for (int k = 0; k < 3; k++) f[k] += 1.0f - f[3];
                f[3] = 1.0f;
                ie_channel_store(IE_CH_COLOUR, fmt, r + x * bpp, f, 1);
            }
        }
        memcpy(line, r, W * bpp);
        ie_convert_row(c, px + y * W * made, line, W); /* never more bytes than before */
    }
    ie_convert_free(c);
    free(line);
    const tiff_picture pic = { px, fmt, kind, w, h, ie_doc_dpi(d), kind == IE_PROFILE_LAB ? NULL : to };
    ok = ok && tiff_encode(&pic, out);
    free(px);
    if (!ok) set_err(err, errlen, "The image could not be converted (out of memory, or the profile has no way back).");
    return ok;
}
