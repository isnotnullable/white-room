/* SPDX-License-Identifier: MIT */
/* Finds the right reader for a file, and what those readers share. */
#include "formats.h"

#include <stdarg.h>
#include <stdio.h>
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
    else
        return 0;
    return ok ? 1 : -1;
}

bool fmt_foreign_profile(const uint8_t *icc, size_t len) {
    if (!icc || len < 128) return false;
    /* The description is plain text in version 2 profiles and UTF-16 in version 4. */
    for (size_t i = 128; i + 4 <= len; i++) {
        if (icc[i] != 's') continue;
        if (!memcmp(icc + i, "sRGB", 4)) return false;
        if (i + 7 <= len && icc[i + 2] == 'R' && icc[i + 4] == 'G' && icc[i + 6] == 'B') return false;
    }
    return true;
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
