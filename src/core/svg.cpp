// SPDX-License-Identifier: MIT
// SVG drawings, turned into pixels by LunaSVG (MIT).
#include "formats.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <exception>
#include <memory>

#include "lunasvg.h"
#include "stb/stb_image.h"

enum { MIN_SIDE = 512, MAX_NESTING = 512 };

static size_t skip_blank(const uint8_t *d, size_t n) {
    size_t i = n >= 3 && !memcmp(d, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (i < n && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) i++;
    return i;
}

static bool has(const uint8_t *d, size_t n, const char *word) {
    const size_t k = strlen(word);
    for (size_t i = 0; i + k <= n; i++)
        if (d[i] == (uint8_t)word[0] && !memcmp(d + i, word, k)) return true;
    return false;
}

static bool is_text(const uint8_t *d, size_t n) {
    const size_t i = skip_blank(d, n);
    return i < n && d[i] == '<' && has(d, n < 65536 ? n : 65536, "<svg");
}

// A gzip member (RFC 1952) as plain text. Returns a malloc'd buffer.
static uint8_t *unzip(const uint8_t *d, size_t n, size_t *out) {
    if (n < 18 || n > INT32_MAX || d[0] != 0x1F || d[1] != 0x8B || d[2] != 8) return nullptr;
    const int flags = d[3];
    size_t i = 10;
    if (flags & 4) i += 2 + (size_t)(d[10] | d[11] << 8);
    for (int bit = 8; bit <= 16; bit *= 2)
        if (flags & bit) {
            while (i < n && d[i]) i++;
            i++;
        }
    if (flags & 2) i += 2;
    if (i + 8 >= n) return nullptr;
    const uint32_t size = (uint32_t)d[n - 4] | (uint32_t)d[n - 3] << 8 | (uint32_t)d[n - 2] << 16 |
                          (uint32_t)d[n - 1] << 24;
    if (size == 0 || size > 200000000 || size / 1040 > n) return nullptr;
    uint8_t *b = (uint8_t *)malloc(size);
    if (b &&
        stbi_zlib_decode_noheader_buffer((char *)b, (int)size, (const char *)d + i, (int)(n - i - 8)) != (int)size) {
        free(b);
        b = nullptr;
    }
    *out = size;
    return b;
}

bool svg_is(const uint8_t *d, size_t n) {
    if (is_text(d, n)) return true;
    size_t tn = 0;
    uint8_t *t = unzip(d, n, &tn);
    const bool ok = t && is_text(t, tn);
    free(t);
    return ok;
}

// The library walks the drawing recursively, so refuse absurd nesting.
static bool nesting_ok(const uint8_t *d, size_t n) {
    int depth = 0;
    for (size_t i = 0; i + 1 < n; i++) {
        if (d[i] == '<') {
            if (d[i + 1] == '/')
                depth--;
            else if (d[i + 1] != '!' && d[i + 1] != '?' && ++depth > MAX_NESTING)
                return false;
        } else if (d[i] == '/' && d[i + 1] == '>')
            depth--;
    }
    return true;
}

static bool draw(const uint8_t *d, size_t n, fmt_image *im, fmt_err e) {
    if (!nesting_ok(d, n)) return fmt_fail(e, "The SVG drawing is nested too deeply.");
    if (!svg_guard(d, n, e)) return false;
    std::unique_ptr<lunasvg::Document> doc = lunasvg::Document::loadFromData((const char *)d, n);
    if (!doc) return fmt_fail(e, "The SVG drawing is damaged.");
    const double w = doc->width(), h = doc->height();
    if (!(w > 0 && h > 0 && w < 1e7 && h < 1e7)) return fmt_fail(e, "The SVG drawing has no size.");
    // A drawing has no pixels of its own. Icons get enlarged by a whole number,
    // and what is over the limit is made to fit.
    const double side = w > h ? w : h;
    double k = side < MIN_SIDE ? ceil(MIN_SIDE / side) : 1;
    if (side * k > IE_DOC_MAX_SIDE) k = IE_DOC_MAX_SIDE / side;
    if (w * k * h * k > IE_DOC_MAX_PIXELS) k = sqrt(IE_DOC_MAX_PIXELS / (w * h)) * 0.999;
    im->w = (int)ceil(w * k - 1e-3);
    im->h = (int)ceil(h * k - 1e-3);
    if (im->w < 1) im->w = 1;
    if (im->h < 1) im->h = 1;
    if (!fmt_size_ok(im->w, im->h, e)) return false;
    lunasvg::Bitmap b = doc->renderToBitmap(im->w, im->h, 0);
    if (b.isNull()) return fmt_fail(e, "Out of memory.");
    b.convertToRGBA();
    const size_t row = (size_t)im->w * 4;
    if (!(im->px = (uint8_t *)malloc(row * (size_t)im->h))) return fmt_fail(e, "Out of memory.");
    for (int y = 0; y < im->h; y++) memcpy(im->px + row * (size_t)y, b.data() + (size_t)b.stride() * (size_t)y, row);
    im->simplified = true; // shapes became pixels
    const char *extra = has(d, n, "<filter") || has(d, n, "<foreignObject") ? " Its filter effects are not supported."
                                                                            : "";
    if (k != 1)
        snprintf(im->note, sizeof im->note, "The drawing became pixels at %.4g times its size.%s", k, extra);
    else
        snprintf(im->note, sizeof im->note, "The drawing became pixels.%s", extra);
    return true;
}

bool svg_decode(const uint8_t *d, size_t n, fmt_image *im, fmt_err e) {
    size_t tn = 0;
    uint8_t *t = is_text(d, n) ? nullptr : unzip(d, n, &tn);
    bool ok = false;
    try {
        ok = t ? draw(t, tn, im, e) : draw(d, n, im, e);
    } catch (const std::exception &) {
        fmt_fail(e, "Out of memory.");
    }
    if (!ok) {
        free(im->px);
        im->px = nullptr;
    }
    free(t);
    return ok;
}
