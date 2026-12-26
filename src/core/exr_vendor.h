/* SPDX-License-Identifier: MIT */
#ifndef IE_EXR_VENDOR_H
#define IE_EXR_VENDOR_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct exr_picture {
    float *px; /* malloc'd RGBA in proportion to light, colours already times alpha */
    int w, h;
    bool alpha;     /* has any */
    bool more;      /* there are channels that px does not show */
    bool primaries; /* xy says which red, green, blue and white are meant */
    float xy[8];
} exr_picture;

/* 1, or 0 with a reason in err. */
int exr_load(const unsigned char *data, size_t len, int max_side, size_t max_pixels, exr_picture *o, char *err,
             size_t errlen);
/* Red, green, blue and alpha as float planes; malloc'd bytes, or NULL. */
unsigned char *exr_save(float *const planes[4], int w, int h, size_t *len);

#ifdef __cplusplus
}
#endif
#endif
