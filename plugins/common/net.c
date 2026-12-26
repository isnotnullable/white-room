/* SPDX-License-Identifier: MIT */
/* Sources: RFC 4648 (base64), RFC 7578 (multipart/form-data). */
#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb/stb_image.h"
#include "stb/stb_image_write.h"

#define BOUNDARY "ie-9f1c4b7a2e6d4085b3a1"

static void put(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }

/* ---- forms ---- */

static void part(ip_form *f, const char *name, const char *file, const char *type) {
    char head[512];
    if (file)
        snprintf(head, sizeof head,
                 "--" BOUNDARY
                 "\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\nContent-Type: %s\r\n\r\n",
                 name, file, type);
    else
        snprintf(head, sizeof head, "--" BOUNDARY "\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n", name);
    put(&f->b, head);
}

void ip_form_text(ip_form *f, const char *name, const char *value) {
    part(f, name, NULL, NULL);
    put(&f->b, value);
    put(&f->b, "\r\n");
}

void ip_form_int(ip_form *f, const char *name, long long value) {
    char t[32];
    snprintf(t, sizeof t, "%lld", value);
    ip_form_text(f, name, t);
}

void ip_form_file(ip_form *f, const char *name, const char *file, const char *type, const void *data, size_t n) {
    part(f, name, file, type);
    ie_buf_append(&f->b, data, n);
    put(&f->b, "\r\n");
}

/* ---- requests ---- */

/* Finds the message in the usual shapes of error answers. */
static bool server_message(const ie_buf *a, char *out, size_t cap) {
    out[0] = 0;
    yyjson_doc *d = a->len ? yyjson_read((const char *)a->data, a->len, 0) : NULL;
    if (!d) return false;
    yyjson_val *root = yyjson_doc_get_root(d), *e = yyjson_obj_get(root, "error");
    const char *s = yyjson_get_str(yyjson_obj_get(e, "message"));
    if (!s) s = yyjson_get_str(e);
    if (!s) s = yyjson_get_str(yyjson_obj_get(root, "message"));
    if (!s) s = yyjson_get_str(yyjson_obj_get(root, "detail"));
    if (!s) s = yyjson_get_str(yyjson_arr_get_first(yyjson_obj_get(root, "errors")));
    if (s) snprintf(out, cap, "%.300s", s);
    yyjson_doc_free(d);
    return out[0] != 0;
}

static bool request(const char *method, const char *base, const char *path, const char *auth, const char *accept,
                    const char *type, const void *body, size_t len, int timeout_s, ie_buf *answer, char *err,
                    size_t errlen) {
    char url[2048], ct[128], ac[128];
    const char *headers[3];
    int n = 0, status = 0;
    size_t b = strlen(base);
    while (b > 0 && base[b - 1] == '/') b--;
    memset(answer, 0, sizeof *answer);
    if ((size_t)snprintf(url, sizeof url, "%.*s%s", (int)b, base, path) >= sizeof url) {
        snprintf(err, errlen, "The address is too long.");
        return false;
    }
    if (auth) headers[n++] = auth;
    if (accept) {
        snprintf(ac, sizeof ac, "Accept: %s", accept);
        headers[n++] = ac;
    }
    if (type) {
        snprintf(ct, sizeof ct, "Content-Type: %s", type);
        headers[n++] = ct;
    }
    ie_http_request r;
    memset(&r, 0, sizeof r);
    r.method = method;
    r.url = url;
    r.headers = headers;
    r.header_count = n;
    r.body = body;
    r.body_len = len;
    r.timeout_s = timeout_s;
    if (!ie_http_send(&r, &status, answer, err, errlen)) {
        ie_buf_free(answer);
        return false;
    }
    if (status >= 200 && status < 300) return true;
    char said[320];
    const char *why = "The server reported an error";
    if (status == 401)
        why = "The server refused the API key";
    else if (status == 402)
        why = "The account has no credit left";
    else if (status == 403)
        why = "The server refused the request";
    else if (status == 404)
        why = "The server does not know this address or model";
    else if (status == 413)
        why = "The image is too large for the server";
    else if (status == 429)
        why = "The server is busy or the account's limit is reached";
    else if (status >= 300 && status < 400)
        why = "The server moved to another address";
    if (server_message(answer, said, sizeof said))
        snprintf(err, errlen, "%s (%d): %s", why, status, said);
    else
        snprintf(err, errlen, "%s (%d).", why, status);
    ie_buf_free(answer);
    return false;
}

bool ip_post_form(const char *base, const char *path, const char *auth, const char *accept, ip_form *f, ie_buf *answer,
                  char *err, size_t errlen) {
    put(&f->b, "--" BOUNDARY "--\r\n");
    bool ok = !f->b.failed;
    if (!ok) snprintf(err, errlen, "Out of memory.");
    ok = ok && request("POST", base, path, auth, accept, "multipart/form-data; boundary=" BOUNDARY, f->b.data, f->b.len,
                       0, answer, err, errlen);
    ie_buf_free(&f->b);
    return ok;
}

bool ip_post_json(const char *base, const char *path, const char *auth, yyjson_mut_doc *d, ie_buf *answer, char *err,
                  size_t errlen) {
    size_t n = 0;
    char *s = d ? yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &n) : NULL;
    yyjson_mut_doc_free(d);
    if (!s) {
        snprintf(err, errlen, "Out of memory.");
        return false;
    }
    const bool ok = request("POST", base, path, auth, "application/json", "application/json", s, n, 0, answer, err,
                            errlen);
    free(s);
    return ok;
}

bool ip_get(const char *base, const char *path, const char *auth, int timeout_s, ie_buf *answer, char *err,
            size_t errlen) {
    return request("GET", base, path, auth, "application/json", NULL, NULL, 0, timeout_s, answer, err, errlen);
}

/* ---- images ---- */

static void sink(void *user, void *data, int n) { ie_buf_append((ie_buf *)user, data, (size_t)n); }

bool ip_png_encode(const ie_image *im, ie_buf *out) {
    memset(out, 0, sizeof *out);
    return stbi_write_png_to_func(sink, out, im->w, im->h, 4, im->px, im->w * 4) && !out->failed;
}

bool ip_mask_png(const uint8_t *mask, int w, int h, ie_buf *out) {
    memset(out, 0, sizeof *out);
    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3);
    for (size_t i = 0; rgb && i < (size_t)w * (size_t)h; i++) rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = mask[i];
    const bool ok = rgb && stbi_write_png_to_func(sink, out, w, h, 3, rgb, w * 3) && !out->failed;
    free(rgb);
    return ok;
}

bool ip_image_decode(const void *data, size_t n, ie_image *out) {
    int w = 0, h = 0, c = 0;
    memset(out, 0, sizeof *out);
    if (n > INT32_MAX) return false;
    uint8_t *px = stbi_load_from_memory((const stbi_uc *)data, (int)n, &w, &h, &c, 4);
    if (!px) return false;
    const ie_image got = { w, h, px };
    const bool ok = ie_image_copy(out, &got);
    stbi_image_free(px);
    return ok;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char *ip_base64(const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    char *s = (char *)malloc((n + 2) / 3 * 4 + 1), *o = s;
    if (!s) return NULL;
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) |
                           (i + 2 < n ? p[i + 2] : 0);
        *o++ = B64[v >> 18];
        *o++ = B64[v >> 12 & 63];
        *o++ = i + 1 < n ? B64[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? B64[v & 63] : '=';
    }
    *o = 0;
    return s;
}

bool ip_image_from_base64(const char *s, size_t n, ie_image *out) {
    memset(out, 0, sizeof *out);
    if (!s) return false;
    if (n > 5 && memcmp(s, "data:", 5) == 0) {
        const char *c = (const char *)memchr(s, ',', n);
        if (!c) return false;
        n -= (size_t)(c + 1 - s);
        s = c + 1;
    }
    uint8_t *raw = (uint8_t *)malloc(n / 4 * 3 + 3);
    size_t len = 0;
    uint32_t v = 0;
    int bits = 0;
    if (!raw) return false;
    for (size_t i = 0; i < n && s[i] != '='; i++) {
        const char c = s[i];
        int d;
        if (c >= 'A' && c <= 'Z')
            d = c - 'A';
        else if (c >= 'a' && c <= 'z')
            d = c - 'a' + 26;
        else if (c >= '0' && c <= '9')
            d = c - '0' + 52;
        else if (c == '+' || c == '-')
            d = 62;
        else if (c == '/' || c == '_')
            d = 63;
        else if (c == '\n' || c == '\r')
            continue;
        else
            break;
        v = v << 6 | (uint32_t)d;
        if ((bits += 6) >= 8) {
            bits -= 8;
            raw[len++] = (uint8_t)(v >> bits);
        }
    }
    const bool ok = ip_image_decode(raw, len, out);
    free(raw);
    return ok;
}

bool ip_pad(const ie_image *in, int w, int h, ie_image *out, int *x, int *y) {
    *x = (w - in->w) / 2;
    *y = (h - in->h) / 2;
    return ie_image_window(out, in, -*x, -*y, w, h, false);
}

bool ip_unpad(const ie_image *in, int w, int h, int x, int y, int cw, int ch, ie_image *out) {
    ie_image full;
    if (!ie_image_resize(&full, in, w, h, false)) return false;
    const bool ok = ie_image_window(out, &full, x, y, cw, ch, false);
    ie_image_free(&full);
    return ok;
}

/* ---- settings ---- */

const char *ip_bearer(char *buf, size_t cap) {
    const char *key = ip_setting("api_key", NULL);
    if (!key) return NULL;
    snprintf(buf, cap, "Authorization: Bearer %s", key);
    return buf;
}

const char *ip_prompt(const ie_infer_request *q) {
    if (q->prompt && q->prompt[0]) return q->prompt;
    switch (q->task) {
    case IE_TASK_INPAINT:
        return "Fill the area so that it continues the surrounding image naturally, with the same texture, colours and lighting.";
    case IE_TASK_OUTPAINT:
        return "Extend the image naturally into the empty area, with the same style, perspective and lighting.";
    case IE_TASK_BG_REMOVE: return "Remove the background completely and keep the main subject exactly as it is.";
    default: return "Improve the image while keeping its content and composition.";
    }
}

bool ip_price(double list, ie_cost_estimate *out) {
    const double own = (double)ip_number(ip_setting("price", NULL), -1.0f), price = own >= 0.0 ? own : list;
    if (price < 0.0) return false;
    out->amount = price;
    out->currency = "USD";
    return true;
}
