/* SPDX-License-Identifier: MIT */
/* The "descriptor" structures of PSD files, from Adobe's published
 * specification, and the text of a type layer's engine data, which has the
 * same shape of a tree. Shared by the psd_*.c files only. */
#ifndef IE_PSD_DESC_H
#define IE_PSD_DESC_H

#include "ie/ie_core.h"
#include "ie/ie_io.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- reading ----
 * A node is a value with a name. Its type is one of the format's four letters;
 * engine data uses "Objc", "VlLs", "TEXT", "doub" and "bool". */
typedef struct pd_node pd_node;
struct pd_node {
    char key[40], type[5];
    double num;          /* numbers and booleans */
    char *str;           /* UTF-8 text, or the value of an enum */
    const uint8_t *data; /* raw bytes, inside what was parsed */
    size_t len;
    pd_node *child, *next;
};

/* A descriptor that starts at p (after its version number). NULL when damaged. */
pd_node *pd_parse(const uint8_t *p, size_t n, size_t *used);
pd_node *pd_parse_engine(const uint8_t *p, size_t n);
void pd_free(pd_node *d);
/* The member with this name, or, for "a/b/c", further down. A number names a
 * place in a list. NULL when there is none. */
const pd_node *pd_get(const pd_node *d, const char *path);
double pd_num(const pd_node *d, const char *path, double def);
const char *pd_str(const pd_node *d, const char *path); /* "" when there is none */

/* ---- writing descriptors ----
 * An object or list counts its own members: each pd_put_* and pd_open counts
 * one for the object or list that is open. */
#define PD_DEPTH 12
typedef struct pd_out {
    ie_buf *b;
    int depth;
    size_t at[PD_DEPTH];
    uint32_t count[PD_DEPTH];
    bool list[PD_DEPTH];
} pd_out;

void pd_begin(pd_out *o, ie_buf *b, const char *class_id); /* the outermost object */
void pd_end(pd_out *o);                                    /* the object or list last opened */
void pd_open(pd_out *o, const char *key, const char *class_id);
void pd_open_list(pd_out *o, const char *key);
void pd_put_bool(pd_out *o, const char *key, bool v);
void pd_put_long(pd_out *o, const char *key, long v);
void pd_put_double(pd_out *o, const char *key, double v);
void pd_put_unit(pd_out *o, const char *key, const char *unit, double v);
void pd_put_enum(pd_out *o, const char *key, const char *type, const char *value);
void pd_put_text(pd_out *o, const char *key, const char *utf8);
void pd_put_data(pd_out *o, const char *key, const void *data, size_t len);

/* ---- numbers and text, big-endian ---- */
void pd_w8(ie_buf *b, unsigned v);
void pd_w16(ie_buf *b, unsigned v);
void pd_w32(ie_buf *b, uint32_t v);
void pd_wf64(ie_buf *b, double v);
/* The next UTF-8 character of *s, which moves past it; 0 at the end. */
uint32_t pd_utf8_next(const char **s);
size_t pd_utf8_put(char *o, uint32_t c); /* 1 to 4 bytes */

#endif
