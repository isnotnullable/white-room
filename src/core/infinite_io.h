/* SPDX-License-Identifier: MIT */
#ifndef IE_INFINITE_IO_H
#define IE_INFINITE_IO_H

#include "ie/ie_io.h"

bool     iem_is(const uint8_t *data, size_t len);
bool     iem_encode(const ie_doc *d, ie_buf *out);
ie_doc  *iem_decode(const uint8_t *data, size_t len, bool *simplified, char *err, size_t errlen);
uint32_t ie_io_crc32(const uint8_t *p, size_t n);          /* in io.c */

#endif
