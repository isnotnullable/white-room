/* SPDX-License-Identifier: MIT */
#ifndef APP_FONTS_H
#define APP_FONTS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* The fonts installed on this computer, sorted by name. The list is made on
 * first use; font files are only read when needed. */
int         fonts_count(void);
const char *fonts_name(int i);
int         fonts_find(const char *name);     /* -1 when it is not installed */
int         fonts_default(void);              /* a common sans-serif, or -1 */
/* The file's bytes, kept until another font is loaded. NULL when unreadable. */
const uint8_t *fonts_load(int i, size_t *len, int *index);
void        fonts_quit(void);

#ifdef __cplusplus
}
#endif
#endif
