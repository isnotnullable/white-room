/* SPDX-License-Identifier: MIT */
#ifndef IE_ICC_DATA_H
#define IE_ICC_DATA_H

#include <stddef.h>

/* The profiles in third_party/icc; cmake/embed_profiles.cmake makes the file. */
extern const unsigned char icc_fogra39[], icc_gracol[];
extern const size_t icc_fogra39_size, icc_gracol_size;

#endif
