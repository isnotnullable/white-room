/* SPDX-License-Identifier: MIT */
/* WebP, through Google's libwebp (BSD). Written lossless, so that nothing in
 * the image changes. */
#include "formats.h"

#include <stdlib.h>
#include <string.h>

#include "src/webp/decode.h"
#include "src/webp/demux.h"
#include "src/webp/encode.h"

bool webp_is(const uint8_t *d, size_t n) { return n >= 16 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4); }

bool webp_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e) {
    WebPBitstreamFeatures f;
    if (WebPGetFeatures(data, len, &f) != VP8_STATUS_OK) return fmt_fail(e, "The WebP image is damaged.");
    if (!fmt_size_ok(f.width, f.height, e)) return false;
    /* The densest still images need about a bit for every 200 pixels. */
    if ((size_t)f.width * (size_t)f.height / 20000 > len)
        return fmt_fail(e, "The image is damaged: most of it is missing.");
    const size_t bytes = (size_t)f.width * (size_t)f.height * 4;
    int orientation = 0;
    const WebPData whole = { data, len };
    WebPDemuxer *dm = WebPDemux(&whole);
    if (dm) {
        const uint32_t flags = WebPDemuxGetI(dm, WEBP_FF_FORMAT_FLAGS);
        WebPChunkIterator c;
        if ((flags & ICCP_FLAG) && WebPDemuxGetChunk(dm, "ICCP", 1, &c)) {
            im->profile = fmt_rgb_profile(c.chunk.bytes, c.chunk.size);
            WebPDemuxReleaseChunkIterator(&c);
        }
        if ((flags & EXIF_FLAG) && WebPDemuxGetChunk(dm, "EXIF", 1, &c)) {
            const bool head = c.chunk.size > 6 && !memcmp(c.chunk.bytes, "Exif\0\0", 6);
            orientation = head ? fmt_orientation(c.chunk.bytes + 6, c.chunk.size - 6)
                               : fmt_orientation(c.chunk.bytes, c.chunk.size);
            WebPDemuxReleaseChunkIterator(&c);
        }
        WebPDemuxDelete(dm);
    }
    im->w = f.width;
    im->h = f.height;
    if (!(im->px = (uint8_t *)malloc(bytes))) return fmt_fail(e, "Out of memory.");
    bool ok = false;
    if (f.has_animation) {
        WebPAnimDecoderOptions o;
        WebPAnimDecoder *a = WebPAnimDecoderOptionsInit(&o) ? WebPAnimDecoderNew(&whole, &o) : NULL;
        uint8_t *frame = NULL;
        int time = 0;
        if (a && WebPAnimDecoderGetNext(a, &frame, &time)) {
            memcpy(im->px, frame, bytes);
            ok = true;
        }
        WebPAnimDecoderDelete(a);
        im->simplified = true;
        fmt_note(im, "Only the first picture of the animation was opened.");
    } else
        ok = WebPDecodeRGBAInto(data, len, im->px, bytes, f.width * 4) != NULL;
    if (!ok) {
        free(im->px);
        im->px = NULL;
        return fmt_fail(e, "The WebP image is damaged.");
    }
    im->px = io_orient(im->px, im->fmt, &im->w, &im->h, orientation);
    return im->px || fmt_fail(e, "Out of memory.");
}

static int sink(const uint8_t *data, size_t n, const WebPPicture *p) {
    ie_buf *b = (ie_buf *)p->custom_ptr;
    ie_buf_append(b, data, n);
    return !b->failed;
}

static void chunk(ie_buf *b, const char *name, const void *data, size_t n) {
    const uint8_t len[4] = { (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24) };
    ie_buf_append(b, name, 4);
    ie_buf_append(b, len, 4);
    ie_buf_append(b, data, n);
    if (n & 1) ie_buf_append(b, "", 1);
}

/* The file again in the extended layout of the WebP container, which has room for a profile. */
static bool with_profile(ie_buf *out, const ie_profile *profile, int w, int h, bool alpha) {
    size_t n = 0;
    const void *icc = ie_profile_bytes(profile, &n);
    if (!icc) return true;
    const uint8_t x[10] = { (uint8_t)(ICCP_FLAG | (alpha ? ALPHA_FLAG : 0)),
                            0,
                            0,
                            0,
                            (uint8_t)(w - 1),
                            (uint8_t)((w - 1) >> 8),
                            0,
                            (uint8_t)(h - 1),
                            (uint8_t)((h - 1) >> 8),
                            0 };
    ie_buf b;
    memset(&b, 0, sizeof b);
    ie_buf_append(&b, "RIFF\0\0\0\0WEBP", 12);
    chunk(&b, "VP8X", x, sizeof x);
    chunk(&b, "ICCP", icc, n);
    ie_buf_append(&b, out->data + 12, out->len - 12);
    if (b.failed || b.len > 0xFFFFFFF0u) {
        ie_buf_free(&b);
        return false;
    }
    for (int i = 0; i < 4; i++) b.data[4 + i] = (uint8_t)((b.len - 8) >> (8 * i));
    ie_buf_free(out);
    *out = b;
    return true;
}

bool webp_encode(const uint8_t *px, int w, int h, const ie_profile *profile, ie_buf *out, fmt_err e) {
    if (w > WEBP_MAX_DIMENSION || h > WEBP_MAX_DIMENSION)
        return fmt_fail(e, "A WebP image can have at most %d pixels on a side. Use PNG or TIFF for this one.",
                        WEBP_MAX_DIMENSION);
    WebPConfig c;
    WebPPicture p;
    if (!WebPConfigInit(&c) || !WebPPictureInit(&p)) return fmt_fail(e, "The WebP encoder is not available.");
    /* Large images get the quicker setting: the result is a few percent larger. */
    WebPConfigLosslessPreset(&c, (int64_t)w * h > 16000000 ? 1 : 4);
    c.exact = 1; /* keep colours under transparent pixels */
    p.use_argb = 1;
    p.width = w;
    p.height = h;
    p.writer = sink;
    p.custom_ptr = out;
    bool ok = WebPPictureImportRGBA(&p, px, w * 4) && WebPEncode(&c, &p);
    WebPPictureFree(&p);
    bool alpha = false;
    for (size_t i = 0, n = (size_t)w * (size_t)h; ok && profile && !alpha && i < n; i++) alpha = px[i * 4 + 3] != 255;
    ok = ok && with_profile(out, profile, w, h, alpha);
    return ok || fmt_fail(e, "The image could not be encoded (out of memory).");
}
