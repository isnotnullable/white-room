/* SPDX-License-Identifier: MIT */
/* Finds the right reader for a file, and what those readers share. */
#include "formats.h"
#include "ie/ie_composite.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool fmt_fail(fmt_err e, const char *fmt, ...) {
    if (e.text && e.len) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(e.text, e.len, fmt, ap);
        va_end(ap);
    }
    return false;
}

bool fmt_size_ok(int64_t w, int64_t h, fmt_err e) {
    if (ie_doc_size_ok(w, h)) return true;
    return fmt_fail(e, "The image is %lld x %lld. The limit is %d pixels on a side and %d megapixels.", (long long)w,
                    (long long)h, IE_DOC_MAX_SIDE, IE_DOC_MAX_PIXELS / 1000000);
}

void fmt_note(fmt_image *im, const char *text) { snprintf(im->note, sizeof im->note, "%s", text); }

int fmt_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e) {
    memset(im, 0, sizeof *im);
    bool ok;
    if (webp_is(data, len))
        ok = webp_decode(data, len, im, e);
    else if (raw_is(data, len))
        ok = raw_decode(data, len, im, e);
    else if (tiff_is(data, len))
        ok = tiff_decode(data, len, im, e);
    else if (svg_is(data, len))
        ok = svg_decode(data, len, im, e);
    else if (exr_is(data, len))
        ok = exr_decode(data, len, im, e);
    else if (hdr_is(data, len))
        ok = hdr_decode(data, len, im, e);
    else
        return 0;
    if (ok) return 1;
    ie_profile_unref(im->profile);
    im->profile = NULL;
    return -1;
}

ie_profile *fmt_rgb_profile(const uint8_t *icc, size_t len) {
    ie_profile *p = ie_profile_from_bytes(icc, len);
    if (p && ie_profile_kind_of(p) == IE_PROFILE_RGB && !ie_profile_is_srgb(p)) return p;
    ie_profile_unref(p);
    return NULL;
}

ie_convert *fmt_to_srgb(ie_profile_kind kind, const uint8_t *icc, size_t len) {
    ie_profile *p = ie_profile_from_bytes(icc, len);
    if (p && ie_profile_kind_of(p) != kind) {
        ie_profile_unref(p);
        p = NULL;
    }
    if (!p && kind == IE_PROFILE_CMYK) p = ie_profile_builtin(IE_PROFILE_CMYK_EUROPE); /* the usual guess */
    ie_convert *c = p && !ie_profile_is_srgb(p)
                        ? ie_convert_new(p, IE_FMT_RGBA16, NULL, IE_FMT_RGBA16, IE_INTENT_RELATIVE, true)
                        : NULL;
    ie_profile_unref(p);
    return c;
}

void fmt_manage_grey(fmt_image *im, const uint8_t *icc, size_t len) {
    ie_convert *c = im->fmt == IE_FMT_RGBA32F ? NULL : fmt_to_srgb(IE_PROFILE_GREY, icc, len);
    if (!c) return;
    const size_t w = (size_t)im->w, bpp = ie_format_bpp(im->fmt);
    uint16_t *in = (uint16_t *)malloc(w * 2), *line = (uint16_t *)malloc(w * 8);
    for (size_t y = 0; in && line && y < (size_t)im->h; y++) {
        uint8_t *o = im->px + y * w * bpp;
        ie_rgba_convert(IE_FMT_RGBA16, line, im->fmt, o, w);
        for (size_t x = 0; x < w; x++) in[x] = line[x * 4];
        ie_convert_row(c, line, in, w);
        ie_rgba_convert(im->fmt, o, IE_FMT_RGBA16, line, w);
    }
    free(in);
    free(line);
    ie_convert_free(c);
    im->simplified = true;
}

int fmt_orientation(const uint8_t *tiff, size_t len) {
    tiff_file t;
    tiff_ifd ifd;
    if (!tiff_open(&t, tiff, len) || !tiff_read_ifd(&t, t.first, &ifd)) return 0;
    const uint64_t v = tiff_int(&t, &ifd, 0x0112, 0, 0);
    return v >= 1 && v <= 8 ? (int)v : 0;
}

double fmt_resolution(const uint8_t *tiff, size_t len) {
    tiff_file t;
    tiff_ifd ifd;
    return tiff_open(&t, tiff, len) && tiff_read_ifd(&t, t.first, &ifd) ? tiff_dpi(&t, &ifd) : 0;
}
