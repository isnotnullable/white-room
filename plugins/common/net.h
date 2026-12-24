/* SPDX-License-Identifier: MIT */
/* What the hosted-model adapters share. */
#ifndef IP_NET_H
#define IP_NET_H

#include "ie/ie_http.h"
#include "provider.h"
#include "yyjson/yyjson.h"

typedef struct ip_form { ie_buf b; } ip_form;       /* multipart/form-data, RFC 7578 */
void ip_form_text(ip_form *f, const char *name, const char *value);
void ip_form_int(ip_form *f, const char *name, long long value);
void ip_form_file(ip_form *f, const char *name, const char *file, const char *type, const void *data, size_t n);

/* Sends a form (freeing it), or JSON (likewise), or nothing, to base + path.
 * `auth` is a whole header line or NULL. Any status outside 200..299 is an
 * error, with the server's own message in err when it gave one. */
bool ip_post_form(const char *base, const char *path, const char *auth, const char *accept, ip_form *f, ie_buf *answer, char *err, size_t errlen);
bool ip_post_json(const char *base, const char *path, const char *auth, yyjson_mut_doc *d, ie_buf *answer, char *err, size_t errlen);
bool ip_get(const char *base, const char *path, const char *auth, int timeout_s, ie_buf *answer, char *err, size_t errlen);

bool     ip_png_encode(const ie_image *im, ie_buf *out);
bool     ip_mask_png(const uint8_t *mask, int w, int h, ie_buf *out);        /* white = change, opaque */
bool     ip_image_decode(const void *data, size_t n, ie_image *out);
char    *ip_base64(const void *data, size_t n);                              /* malloc'd, NUL-terminated */
bool     ip_image_from_base64(const char *s, size_t n, ie_image *out);       /* also accepts a data: URL */

/* Image with a border that repeats its edges, to reach another size. */
bool     ip_pad(const ie_image *in, int w, int h, ie_image *out, int *x, int *y);
/* Undo ip_pad on a result of any resolution: scale to w x h, cut at x, y. */
bool     ip_unpad(const ie_image *in, int w, int h, int x, int y, int cw, int ch, ie_image *out);

/* "Authorization: Bearer <key>" from the api_key setting, or NULL. */
const char *ip_bearer(char *buf, size_t cap);
const char *ip_prompt(const ie_infer_request *q);     /* the user's, or one that suits the task */
/* Price per request: what the user entered, else `list`; negative = unknown. */
bool        ip_price(double list, ie_cost_estimate *out);

#endif
