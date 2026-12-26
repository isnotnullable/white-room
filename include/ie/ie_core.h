/* SPDX-License-Identifier: MIT */
#ifndef IE_CORE_H
#define IE_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Edge length of every tile, in pixels, at every level. */
#define IE_TILE_SIZE   256
#define IE_TILE_PIXELS (IE_TILE_SIZE * IE_TILE_SIZE)

typedef enum ie_format {
    IE_FMT_RGBA8 = 0, /* 4 x uint8, sRGB-encoded, straight alpha (I/O)        */
    IE_FMT_RGBA16,    /* 4 x uint16, the same with finer steps                 */
    IE_FMT_RGBA16F,   /* 4 x half float (stored as uint16)                     */
    IE_FMT_RGBA32F,   /* 4 x float, the same without limits: 1 is white        */
    IE_FMT_A8,        /* 1 x uint8 (masks, selections)                         */
    IE_FMT_A16,       /* 1 x uint16                                            */
    IE_FMT_COUNT
} ie_format;

/* Bytes per pixel for a format. */
size_t ie_format_bpp(ie_format fmt);

/* Address of one tile. level 0 is the document's base scale; level +n is 2^n
 * times finer, level -n is 2^n times coarser. Bounded documents only use
 * level 0 as authoritative and derive negative levels for display. */
typedef struct ie_tile_key {
    int32_t level;
    int64_t tx;
    int64_t ty;
} ie_tile_key;

static inline ie_tile_key ie_key(int32_t level, int64_t tx, int64_t ty) {
    ie_tile_key k;
    k.level = level;
    k.tx = tx;
    k.ty = ty;
    return k;
}

static inline bool ie_key_eq(ie_tile_key a, ie_tile_key b) {
    return a.level == b.level && a.tx == b.tx && a.ty == b.ty;
}

/* Floor division / modulo that behave for negative tile indices. */
static inline int64_t ie_floordiv(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) q--;
    return q;
}
static inline int64_t ie_floormod(int64_t a, int64_t b) { return a - ie_floordiv(a, b) * b; }

#ifdef __cplusplus
}
#endif
#endif
