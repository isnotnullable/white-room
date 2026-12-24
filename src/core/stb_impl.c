/* SPDX-License-Identifier: MIT */
/* The stb implementations, compiled in one place with only what is used. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_MAX_DIMENSIONS 16384
#include "stb/stb_image.h"

/* stb's own compressor keeps writing after a failed allocation, so PNG data
 * goes through ours. */
#include "deflate.h"
#define STBIW_ZLIB_COMPRESS ie_zlib_compress
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb/stb_image_write.h"
