/* SPDX-License-Identifier: MIT */
#ifndef IE_DEFLATE_H
#define IE_DEFLATE_H

/* zlib stream (RFC 1950/1951) in a malloc'd buffer, or NULL when memory runs
 * out or the result would not fit an int. `quality` is how many earlier
 * matches to try at each position. */
unsigned char *ie_zlib_compress(unsigned char *data, int len, int *out_len, int quality);

#endif
