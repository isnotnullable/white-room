/* SPDX-License-Identifier: MIT */
/* Device-independent bitmaps, which is how Windows programs hand pictures to
 * each other: a BMP file without its file header. Source: Microsoft's
 * documentation of BITMAPCOREHEADER, BITMAPINFOHEADER and BITMAPV5HEADER. */
#include "formats.h"

#include <stdlib.h>
#include <string.h>

#include "ie/ie_composite.h"

enum { BI_RGB = 0, BI_BITFIELDS = 3, BI_ALPHABITFIELDS = 6 };

static unsigned rd16(const uint8_t *p) { return (unsigned)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | (uint32_t)rd16(p + 2) << 16; }
static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (i * 8));
}

/* One channel of a 16 or 32 bit pixel: its bits, and their largest value. */
typedef struct field {
    uint32_t mask, max;
    int shift;
} field;
static field field_of(uint32_t mask) {
    field f = { mask, 0, 0 };
    if (!mask) return f;
    while (!(mask >> f.shift & 1)) f.shift++;
    f.max = mask >> f.shift;
    return f;
}
static uint8_t field_get(const field *f, uint32_t v) {
    return (uint8_t)(((uint64_t)((v & f->mask) >> f->shift) * 255 + f->max / 2) / f->max);
}

bool dib_decode(const uint8_t *d, size_t len, fmt_image *im, fmt_err e) {
    const size_t head = len >= 16 ? rd32(d) : 0;
    const bool core = head == 12;
    if (head > len || !(core || (head >= 40 && head <= 1024)))
        return fmt_fail(e, "The picture on the clipboard is damaged.");
    const int64_t w = core ? (int64_t)rd16(d + 4) : (int32_t)rd32(d + 4);
    const int64_t hh = core ? (int64_t)rd16(d + 6) : (int32_t)rd32(d + 8), h = hh < 0 ? -hh : hh;
    const unsigned bpp = rd16(d + (core ? 10 : 14));
    const uint32_t comp = core ? BI_RGB : rd32(d + 16);
    if (!fmt_size_ok(w, h, e)) return false;
    const bool fields = (comp == BI_BITFIELDS || comp == BI_ALPHABITFIELDS) && (bpp == 16 || bpp == 32);
    if ((comp != BI_RGB && !fields) || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32))
        return fmt_fail(e, "The picture on the clipboard is stored in a way the editor cannot read.");

    /* What lies between the header and the pixels: masks and a palette. */
    size_t at = head;
    uint32_t mask[4] = { 0, 0, 0, 0 };
    if (fields) {
        const size_t n = comp == BI_ALPHABITFIELDS ? 4 : 3;
        const size_t in_head = head >= 56 ? 4 : head >= 52 ? 3 : 0;
        if (in_head) {
            for (size_t i = 0; i < in_head; i++) mask[i] = rd32(d + 40 + i * 4);
            /* Some programs write the masks a second time after such a header. */
            if (len - at >= 12 && !memcmp(d + at, d + 40, 12)) at += 12;
        } else {
            if (len - at < n * 4) return fmt_fail(e, "The picture on the clipboard is damaged.");
            for (size_t i = 0; i < n; i++) mask[i] = rd32(d + at + i * 4);
            at += n * 4;
        }
    } else if (bpp == 16) {
        mask[0] = 0x7C00;
        mask[1] = 0x03E0;
        mask[2] = 0x001F;
    } else {
        mask[0] = 0xFF0000;
        mask[1] = 0xFF00;
        mask[2] = 0xFF;
    } /* a fourth byte means nothing here */
    field f[4];
    for (int i = 0; i < 4; i++) f[i] = field_of(mask[i]);

    const size_t entry = core ? 3 : 4;
    uint32_t colours = core ? 0 : rd32(d + 32);
    if (bpp <= 8 && (colours == 0 || colours > 1u << bpp)) colours = 1u << bpp;
    if (colours > (len - at) / entry) return fmt_fail(e, "The picture on the clipboard is damaged.");
    const uint8_t *pal = d + at;
    at += colours * entry;
    const size_t row = ((size_t)w * bpp + 31) / 32 * 4;
    if ((len - at) / row < (size_t)h)
        return fmt_fail(e, "The picture on the clipboard is damaged: part of it is missing.");

    uint8_t *px = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!px) return fmt_fail(e, "Out of memory.");
    bool seen = false; /* any alpha at all */
    for (size_t y = 0; y < (size_t)h; y++) {
        const uint8_t *s = d + at + (hh < 0 ? y : (size_t)h - 1 - y) * row;
        uint8_t *o = px + y * (size_t)w * 4;
        for (size_t x = 0; x < (size_t)w; x++, o += 4) {
            o[3] = 255;
            if (bpp <= 8) {
                const uint32_t i = s[x * bpp / 8] >> (8 - bpp - x * bpp % 8) & ((1u << bpp) - 1);
                const uint8_t *c = pal + i * entry;
                if (i < colours) {
                    o[0] = c[2];
                    o[1] = c[1];
                    o[2] = c[0];
                } else
                    o[0] = o[1] = o[2] = 0;
            } else if (bpp == 24) {
                o[0] = s[x * 3 + 2];
                o[1] = s[x * 3 + 1];
                o[2] = s[x * 3];
            } else {
                const uint32_t v = bpp == 16 ? rd16(s + x * 2) : rd32(s + x * 4);
                for (int i = 0; i < 3; i++) o[i] = f[i].max ? field_get(&f[i], v) : 0;
                if (f[3].max) {
                    o[3] = field_get(&f[3], v);
                    seen = seen || o[3];
                }
            }
        }
    }
    /* Programs that never fill in the alpha still announce it. */
    if (f[3].max && !seen)
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) px[i * 4 + 3] = 255;
    im->px = px;
    im->w = (int)w;
    im->h = (int)h;
    return true;
}

size_t ie_dib_size(int w, int h) { return 40 + ((size_t)w * 3 + 3) / 4 * 4 * (size_t)h; }

void ie_dib_write(const uint8_t *rgba, int w, int h, uint8_t *out) {
    const size_t row = ((size_t)w * 3 + 3) / 4 * 4;
    memset(out, 0, 40);
    wr32(out, 40);
    wr32(out + 4, (uint32_t)w);
    wr32(out + 8, (uint32_t)h);
    out[12] = 1;
    out[14] = 24;
    wr32(out + 20, (uint32_t)(row * (size_t)h));
    for (int y = 0; y < h; y++) {
        const uint8_t *s = rgba + (size_t)(h - 1 - y) * (size_t)w * 4;
        uint8_t *o = out + 40 + (size_t)y * row;
        for (size_t x = (size_t)w * 3; x < row; x++) o[x] = 0;
        for (int x = 0; x < w; x++, s += 4, o += 3) {
            uint8_t c[4];
            memcpy(c, s, 4);
            if (c[3] != 255) ie_rgba8_on_white(c, 1);
            o[0] = c[2];
            o[1] = c[1];
            o[2] = c[0];
        }
    }
}
