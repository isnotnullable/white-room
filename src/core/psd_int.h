/* SPDX-License-Identifier: MIT */
/* The parts of the PSD reader and writer. Shared by the psd_*.c files only. */
#ifndef IE_PSD_INT_H
#define IE_PSD_INT_H

#include "psd_desc.h"

#include "ie/ie_adjust.h"
#include "ie/ie_style.h"
#include "ie/ie_text.h"

/* ---- psd_text.c: the "TySh" block ----
 * False when the text cannot be edited here; *why then says what it has that
 * the editor lacks. *rough: editing it loses some of its formatting. */
bool psd_text_read(const uint8_t *p, size_t n, ie_text *t, const char **why, bool *rough);
/* False, and nothing written, when a type layer cannot say it. */
bool psd_text_write(const ie_text *t, ie_buf *out);

/* ---- psd_fx.c: layer effects, "lfx2" and "lmfx" ---- */
enum { /* what could not be taken over */
    PSD_FX_GRADIENT = 1,
    PSD_FX_PATTERN = 2,
    PSD_FX_SATIN = 4,
    PSD_FX_COPIES = 8,
    PSD_FX_DETAIL = 16, /* kinds of bevel, noise and other details */
    PSD_FX_DAMAGED = 32
};
void psd_fx_read(const uint8_t *p, size_t n, float angle, float altitude, ie_style *s, unsigned *lost);
/* The body of an "lfx2" block. False when no effect was ever set up. */
bool psd_fx_write(const ie_style *s, ie_buf *out);

/* ---- psd_fx.c: adjustments that PSD has and that the editor calls by other
 * maths, so that they look close but not the same ---- */
bool psd_adjust_key(const char *key); /* is it one of those read below? */
bool psd_adjust_read(const char *key, const uint8_t *p, size_t n, ie_adjust *a);
/* The block that stands for adjustment `a` in other programs: its name, and
 * its body appended to out. NULL when PSD has none. */
const char *psd_adjust_write(const ie_adjust *a, ie_buf *out);

#endif
