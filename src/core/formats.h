/* SPDX-License-Identifier: MIT */
#ifndef IE_FORMATS_H
#define IE_FORMATS_H

/* The image formats that stb does not cover, one per source file. Everything
 * here is private to the core; the public door is ie_io.h. */
#include "ie/ie_colour.h"
#include "ie/ie_io.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fmt_image {
    uint8_t *px;   /* malloc'd, straight alpha */
    ie_format fmt; /* of px: RGBA8, which is 0, RGBA16 or RGBA32F */
    int w, h;
    ie_profile *profile; /* of px; NULL for sRGB */
    double dpi;          /* 0 = not known */
    bool simplified;     /* as in ie_io_decode */
    char note[640];      /* a remark for the user, or empty */
} fmt_image;

typedef struct fmt_err {
    char *text;
    size_t len;
} fmt_err;

/* Always returns false, so that a failure can be reported in one statement. */
bool fmt_fail(fmt_err e, const char *fmt, ...);
bool fmt_size_ok(int64_t w, int64_t h, fmt_err e);
void fmt_note(fmt_image *im, const char *text);

/* 1 = decoded, 0 = none of these formats, -1 = failed. PSD is not among them,
 * because it makes whole documents. */
int fmt_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);

/* The profile in a file with colours of this kind, which may have none: RGB
 * gives the one for the document. For grey, ink and Lab there may be a converter
 * to RGBA16 in sRGB, from numbers of 16 bits; ink always has one unless memory
 * runs out, and grey only if it needs one. */
ie_profile *fmt_rgb_profile(const uint8_t *icc, size_t len);
ie_convert *fmt_to_srgb(ie_profile_kind kind, const uint8_t *icc, size_t len);
/* Grey pixels that were read as RGB get the look of their own profile. */
void fmt_manage_grey(fmt_image *im, const uint8_t *icc, size_t len);
/* EXIF orientation 1..8 from a TIFF block, 0 when it has none. */
int fmt_orientation(const uint8_t *tiff, size_t len);
/* Pixels per inch from a TIFF block, 0 when it does not say. */
double fmt_resolution(const uint8_t *tiff, size_t len);

void fmt_lab_to_rgb(float L, float a, float b, float rgb[3]); /* CIE L*a*b*, D50, to 0..1 */
static inline bool fmt_finite(double v) { return v - v == 0; }

/* ---- hdr.c ---- */
/* From numbers in proportion to light to those of a document, straight alpha. */
void fmt_from_light(float *px, size_t n);
/* The other way, for a document with this profile. icc says what comes out. */
typedef struct fmt_light {
    ie_profile *icc;
    ie_convert *c;
} fmt_light;
bool fmt_light_open(fmt_light *l, const ie_profile *p);
void fmt_light_rows(const fmt_light *l, float *px, size_t n);
void fmt_light_close(fmt_light *l);
bool exr_is(const uint8_t *data, size_t len);
bool exr_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);
bool hdr_is(const uint8_t *data, size_t len);
bool hdr_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);
/* Both take light, sRGB primaries, straight alpha. */
bool exr_encode(const float *px, int w, int h, ie_buf *out);
bool hdr_encode(const float *px, int w, int h, ie_buf *out);

/* ---- stb_impl.c ---- */
/* The four inks of a CMYK JPEG, 0 = none; malloc'd. NULL when it is something else. */
uint8_t *jpeg_ink(const uint8_t *data, size_t len, int *w, int *h);

/* ---- webp.c ---- */
bool webp_is(const uint8_t *data, size_t len);
bool webp_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);
bool webp_encode(const uint8_t *px, int w, int h, const ie_profile *profile, ie_buf *out, fmt_err e);

/* ---- svg.cpp ---- */
bool svg_is(const uint8_t *data, size_t len);
bool svg_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);

/* ---- svg_guard.c ---- */
/* False, with a reason, for a drawing that would take more memory or time
 * than there is: parts that copy each other without end, or endless dashes. */
bool svg_guard(const uint8_t *data, size_t len, fmt_err e);

/* ---- gif.c ---- */
/* *exact tells whether every colour was kept. */
bool gif_encode(const uint8_t *px, int w, int h, ie_buf *out, bool *exact);

/* ---- dib.c ---- */
bool dib_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);

/* ---- tiff.c ---- */
#define TIFF_TAGS_MAX 512
typedef struct tiff_tag {
    uint16_t id, type;
    uint64_t count;
    size_t at;
} tiff_tag;
typedef struct tiff_ifd {
    int n;
    tiff_tag tag[TIFF_TAGS_MAX];
    uint64_t next;
} tiff_ifd;
typedef struct tiff_file {
    const uint8_t *d;
    size_t n;
    bool le, big;
    uint64_t first;
} tiff_file;

bool tiff_open(tiff_file *t, const uint8_t *data, size_t len);
double tiff_dpi(const tiff_file *t, const tiff_ifd *ifd);
bool tiff_read_ifd(const tiff_file *t, uint64_t off, tiff_ifd *ifd);
const tiff_tag *tiff_find(const tiff_ifd *ifd, unsigned id);
/* Value i of a tag of any number type; `def` when there is none. */
double tiff_num(const tiff_file *t, const tiff_tag *g, uint64_t i, double def);
uint64_t tiff_int(const tiff_file *t, const tiff_ifd *ifd, unsigned id, uint64_t i, uint64_t def);

/* How one picture in the file is stored. */
typedef struct tiff_layout {
    uint64_t w, h;
    unsigned spp, bps, sample, comp, pred, photo, fill, sub_x, sub_y;
    bool planar, tiled, yuv; /* yuv: colours in JPEG data are YCbCr */
    uint64_t cw, ch;         /* size of a strip or tile */
    uint64_t across, down;
    unsigned chunk_spp; /* samples per pixel within a chunk */
    const tiff_tag *off, *cnt, *tables;
    uint32_t t4;
} tiff_layout;
bool tiff_get_layout(const tiff_file *t, const tiff_ifd *ifd, tiff_layout *l, fmt_err e);
/* Rows that chunk number i really holds. */
uint64_t tiff_chunk_rows(const tiff_layout *l, uint64_t i);
size_t tiff_row_bytes(const tiff_layout *l);
/* One strip or tile, decompressed and without its predictor, samples wider than
 * 8 bits in the file's byte order (tiff_sample reads them). malloc'd. */
uint8_t *tiff_chunk(const tiff_file *t, const tiff_layout *l, uint64_t i, fmt_err e);
/* Sample s of a row, as the integer that is stored. */
uint32_t tiff_sample(const uint8_t *row, size_t s, unsigned bps, bool le);
float tiff_sample_f(const uint8_t *row, size_t s, unsigned bps, bool le);

bool tiff_is(const uint8_t *data, size_t len);
bool tiff_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);
typedef struct tiff_picture {
    const void *px;
    ie_format fmt;        /* the depth of each number; floats are light */
    ie_profile_kind kind; /* RGB: RGBA pixels. Others: packed, as ie_convert_new has them */
    int w, h;
    double dpi;
    const ie_profile *profile; /* to embed, or NULL */
} tiff_picture;
bool tiff_encode(const tiff_picture *p, ie_buf *out);

/* ---- pdf.c ---- */
/* One page of the picture's size. px is changed on the way. */
bool pdf_encode(uint8_t *px, int w, int h, double dpi, ie_buf *out);

/* ---- ljpeg.c: lossless JPEG, for raw photos ---- */
/* Fills out[] with `want` samples in reading order. */
bool ljpeg_decode(const uint8_t *data, size_t len, uint16_t *out, size_t want);

/* ---- raw.c: digital camera files ---- */
bool raw_is(const uint8_t *data, size_t len);
bool raw_decode(const uint8_t *data, size_t len, fmt_image *im, fmt_err e);

/* ---- psd.c ---- */
bool psd_is(const uint8_t *data, size_t len);
ie_doc *psd_decode(const uint8_t *data, size_t len, const char *layer_name, bool *simplified, char *note,
                   size_t notelen, fmt_err e);
/* flat[] is the composite of d, in its format. *whole: another reader sees all there is. */
/* note: what the file could not take as it is, or empty. */
bool psd_encode(const ie_doc *d, const uint8_t *flat, ie_buf *out, bool *whole, char *note, size_t notelen);

/* ---- io.c ---- */
/* The used part of a layer in the document's format, or of a mask as grey
 * RGBA8, 255 showing. */
uint8_t *io_store_pixels(const ie_doc *d, const ie_tile_store *s, int *x, int *y, int *w, int *h);
/* Turns an image upright. Takes over src; NULL when memory runs out. */
uint8_t *io_orient(uint8_t *src, ie_format fmt, int *w, int *h, int orientation);
int io_jpeg_orientation(const uint8_t *data, size_t len); /* 0 when there is none */

#ifdef __cplusplus
}
#endif
#endif
