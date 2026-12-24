/* SPDX-License-Identifier: MIT */
#ifndef IE_CCITT_H
#define IE_CCITT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum ccitt_kind { CCITT_RLE, CCITT_G3, CCITT_G4 } ccitt_kind;   /* TIFF compression 2, 3, 4 */
/* Fax data (ITU-T T.4 and T.6) to packed rows, 1 = black, most significant bit
 * first. out[] must be zeroed. Damaged data leaves the rest of the picture
 * white; false only when nothing could be read. */
bool ccitt_decode(const uint8_t *d, size_t n, ccitt_kind kind, bool two_d, bool lsb_first,
                  int w, int h, uint8_t *out);
#endif
