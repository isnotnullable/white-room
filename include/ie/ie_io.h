/* SPDX-License-Identifier: MIT */
#ifndef IE_IO_H
#define IE_IO_H

#include "ie_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* File formats, memory to memory. The caller does the disk access, so paths
 * and their encodings never reach this layer. */
typedef enum ie_file_kind {
    IE_FILE_UNKNOWN = 0,
    IE_FILE_ORA, /* OpenRaster: keeps layers and the wrap mode */
    IE_FILE_PNG,
    IE_FILE_JPEG, /* flattened on white, quality 92 */
    IE_FILE_BMP,
    IE_FILE_TGA,
    IE_FILE_IEM,  /* infinite documents, and only those */
    IE_FILE_PSD,  /* keeps layers, groups, masks and most adjustments */
    IE_FILE_WEBP, /* lossless */
    IE_FILE_TIFF, /* Deflate compression */
    IE_FILE_GIF,  /* at most 256 colours */
    IE_FILE_PDF,  /* one page, lossless; cannot be opened again */
    IE_FILE_EXR,  /* OpenEXR: light without limits, with alpha */
    IE_FILE_HDR   /* Radiance: light without limits, on white */
} ie_file_kind;

typedef struct ie_buf {
    uint8_t *data;
    size_t len, cap;
    bool failed; /* an append ran out of memory */
} ie_buf;

void ie_buf_append(ie_buf *b, const void *p, size_t n);
void ie_buf_free(ie_buf *b);
/* One file out of a ZIP archive, malloc'd with a NUL after the data, or NULL. */
uint8_t *ie_io_unzip(const uint8_t *z, size_t n, const char *name, size_t *out_len);

/* By file name extension, ignoring case. */
ie_file_kind ie_io_kind_from_path(const char *path);

/* Decode a file (type detected from content) into a new document, with 16 bits
 * per channel when the file has more than 8, and 32 when it holds floating
 * point light. The document gets the file's RGB profile; CMYK, Lab and grey with
 * a profile become sRGB. Besides the kinds above it reads
 * SVG drawings, DNG raw photos, the picture inside other raw photos, and PSB.
 * On success err holds a remark for the user, or nothing. *simplified (may be
 * NULL) tells whether the file holds things the document cannot, such as
 * CMYK colour or several pages: writing the document back over that file
 * would lose them. */
ie_doc *ie_io_decode(const uint8_t *data, size_t len, const char *layer_name, bool *simplified, char *err,
                     size_t errlen);
/* Decode an image and add it as a layer, centred on the canvas or, when that
 * is infinite, on the view. One undo step. */
bool ie_io_import_layer(ie_doc *d, const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen);
/* The same for a picture as Windows keeps it on the clipboard (CF_DIB and
 * CF_DIBV5): a BMP file without its first 14 bytes. */
bool ie_io_import_dib(ie_doc *d, const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen);
/* That as a document of its own. */
ie_doc *ie_io_decode_dib(const uint8_t *data, size_t len, const char *layer_name, char *err, size_t errlen);
/* The other way: 24 bits, on white. `out` holds ie_dib_size bytes. */
size_t ie_dib_size(int w, int h);
void ie_dib_write(const uint8_t *rgba, int w, int h, uint8_t *out);
/* A document with 16 bits per channel keeps them in ORA, IEM, PNG, TIFF, PSD and
 * EXR files; the others get 8. 32 bits are kept in ORA, IEM, TIFF, PSD and EXR,
 * and PNG gets 16. ORA, IEM, PNG, JPEG, TIFF, PSD and WebP files say which
 * profile the colours have; for the others they are converted to sRGB. *complete (may be NULL) tells whether the file
 * holds the whole document: no layers were flattened, and no transparency or
 * depth was dropped. On success err holds a remark on what the file could not
 * take as it is, or nothing. */
bool ie_io_encode(ie_doc *d, ie_file_kind kind, ie_buf *out, bool *complete, char *err, size_t errlen);

/* A flat TIFF file in the colours of a printer or in Lab, for print shops: `to`
 * may be of any kind. 8 bits per channel, or 16 if the document has more. */
bool ie_io_encode_print(ie_doc *d, const ie_profile *to, ie_intent intent, bool black_point, ie_buf *out, char *err,
                        size_t errlen);

/* The document as a project file, .iem when infinite and .ora otherwise, but
 * without the pictures of the whole that an .ora has for other programs. For
 * recovery copies: faster, and the document's view is not needed. */
bool ie_io_encode_copy(ie_doc *d, ie_buf *out, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
