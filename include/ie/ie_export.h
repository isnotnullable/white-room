/* SPDX-License-Identifier: MIT */
#ifndef IE_EXPORT_H
#define IE_EXPORT_H

#include "ie_doc.h"
#include "ie_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Texture files the way game engines expect them. */
typedef enum ie_export_preset {
    IE_EXPORT_GODOT = 0,   /* and glTF: normals green up; AO, roughness, metallic in one file */
    IE_EXPORT_UNREAL,      /* the same with normals green down (DirectX) */
    IE_EXPORT_UNITY,       /* green up; metallic with smoothness in alpha; AO by itself */
    IE_EXPORT_SEPARATE,    /* one file per channel, green up */
    IE_EXPORT_PRESET_COUNT
} ie_export_preset;

typedef struct ie_export_file {
    const char *suffix;    /* goes after the base name, like "_normal" */
    bool        colour;    /* sRGB; otherwise plain numbers */
} ie_export_file;

const char *ie_export_preset_name(ie_export_preset p);
/* The files a document gives: only channels that have layers. */
int         ie_export_list(const ie_doc *d, ie_export_preset p, ie_export_file *out, int cap);
/* The pixels of one of them, W*H*4 bytes. */
bool        ie_export_pixels(ie_doc *d, ie_export_preset p, const char *suffix, uint8_t *rgba);
/* The same as RGBA8 or RGBA16. */
bool        ie_export_pixels_px(ie_doc *d, ie_export_preset p, const char *suffix, ie_format fmt, void *px);

/* KTX2 with all mip levels, RGBA8 without compression. `normal_map` keeps the
 * smaller levels at unit length. */
bool        ie_write_ktx2(const uint8_t *rgba, int w, int h, bool colour, bool normal_map, ie_buf *out);
bool        ie_write_png(const uint8_t *rgba, int w, int h, ie_buf *out);
bool        ie_write_png_px(ie_format fmt, const void *px, int w, int h, ie_buf *out);

#ifdef __cplusplus
}
#endif
#endif
