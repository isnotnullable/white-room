/* SPDX-License-Identifier: MIT */
/* The stb implementations, compiled in one place with only what is used. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_MAX_DIMENSIONS 16384
#include "stb/stb_image.h"

/* stb turns the inks of a CMYK file into RGB by simple arithmetic. This gives
 * them as they are, 0 = none, for a colour profile to convert. It is the inner
 * part of stb's load_jpeg_image, for four components. NULL for other files. */
unsigned char *jpeg_ink(const unsigned char *data, size_t len, int *w, int *h);
unsigned char *jpeg_ink(const unsigned char *data, size_t len, int *w, int *h) {
    stbi__context s;
    stbi__jpeg *z;
    stbi_uc *out = NULL;
    if (len > 0x7FFFFFFF || !(z = (stbi__jpeg *)calloc(1, sizeof *z))) return NULL;
    stbi__start_mem(&s, data, (int)len);
    z->s = &s;
    stbi__setup_jpeg(z);
    s.img_n = 0;
    if (!stbi__decode_jpeg_image(z) || s.img_n != 4) {
        stbi__cleanup_jpeg(z);
        free(z);
        return NULL;
    }
    stbi__resample res[4];
    int ok = 1;
    for (int k = 0; k < 4; k++) {
        stbi__resample *r = &res[k];
        ok = ok && (z->img_comp[k].linebuf = (stbi_uc *)stbi__malloc(s.img_x + 3)) != NULL;
        r->hs = z->img_h_max / z->img_comp[k].h;
        r->vs = z->img_v_max / z->img_comp[k].v;
        r->ystep = r->vs >> 1;
        r->w_lores = (int)(s.img_x + (unsigned)r->hs - 1) / r->hs;
        r->ypos = 0;
        r->line0 = r->line1 = z->img_comp[k].data;
        r->resample = r->hs == 1 && r->vs == 1   ? resample_row_1
                      : r->hs == 1 && r->vs == 2 ? stbi__resample_row_v_2
                      : r->hs == 2 && r->vs == 1 ? stbi__resample_row_h_2
                      : r->hs == 2 && r->vs == 2 ? z->resample_row_hv_2_kernel
                                                 : stbi__resample_row_generic;
    }
    if (ok) out = (stbi_uc *)stbi__malloc_mad3(4, (int)s.img_x, (int)s.img_y, 4); /* the kernel may write past a row */
    for (unsigned j = 0; out && j < s.img_y; j++) {
        stbi_uc *o = out + (size_t)4 * s.img_x * j, *in[4];
        for (int k = 0; k < 4; k++) {
            stbi__resample *r = &res[k];
            const int bottom = r->ystep >= (r->vs >> 1);
            in[k] = r->resample(z->img_comp[k].linebuf, bottom ? r->line1 : r->line0, bottom ? r->line0 : r->line1,
                                r->w_lores, r->hs);
            if (++r->ystep >= r->vs) {
                r->ystep = 0;
                r->line0 = r->line1;
                if (++r->ypos < z->img_comp[k].y) r->line1 += z->img_comp[k].w2;
            }
        }
        if (z->app14_color_transform == 2) {
            z->YCbCr_to_RGB_kernel(o, in[0], in[1], in[2], (int)s.img_x, 4);
            for (unsigned i = 0; i < s.img_x; i++, o += 4)
                o[3] = (stbi_uc)(255 - in[3][i]); /* the others: 255 - (255 - x) */
        } else                                    /* with Adobe's mark they are stored as light */
            for (unsigned i = 0; i < s.img_x; i++, o += 4)
                for (int k = 0; k < 4; k++) o[k] = z->app14_color_transform == 0 ? (stbi_uc)(255 - in[k][i]) : in[k][i];
    }
    stbi__cleanup_jpeg(z);
    *w = (int)s.img_x;
    *h = (int)s.img_y;
    free(z);
    return out;
}

/* stb's own compressor keeps writing after a failed allocation, so PNG data
 * goes through ours. */
#include "deflate.h"
#define STBIW_ZLIB_COMPRESS ie_zlib_compress
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb/stb_image_write.h"
