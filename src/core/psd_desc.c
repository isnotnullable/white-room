/* SPDX-License-Identifier: MIT */
/* PSD descriptors: Adobe's published "Photoshop File Formats Specification",
 * "Descriptor structure". The engine data of type layers is not described
 * there; how it is written here follows the MIT-licensed ag-psd. */
#include "psd_desc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEEPEST 48
#define MOST    100000 /* nodes of one tree */

typedef struct in {
    const uint8_t *p, *end;
    bool bad;
    int nodes;
} in;

static const uint8_t *take(in *r, size_t n) {
    if (r->bad || n > (size_t)(r->end - r->p)) {
        r->bad = true;
        return NULL;
    }
    const uint8_t *p = r->p;
    r->p += n;
    return p;
}
static uint32_t r32(in *r) {
    const uint8_t *p = take(r, 4);
    return p ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] : 0;
}
static double rf64(in *r) {
    const uint64_t a = r32(r);
    const uint64_t u = a << 32 | r32(r);
    double f;
    memcpy(&f, &u, 8);
    return f - f == 0 ? f : 0;
}

uint32_t pd_utf8_next(const char **s) {
    const uint8_t *p = (const uint8_t *)*s;
    if (!*p) return 0;
    uint32_t c = *p++;
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more) c &= 0x3Fu >> more;
    for (int i = 0; i < more && (*p & 0xC0) == 0x80; i++) c = c << 6 | (*p++ & 63);
    *s = (const char *)p;
    return c;
}

size_t pd_utf8_put(char *o, uint32_t c) {
    if (c < 0x80) {
        o[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        o[0] = (char)(0xC0 | c >> 6);
        o[1] = (char)(0x80 | (c & 63));
        return 2;
    }
    if (c < 0x10000) {
        o[0] = (char)(0xE0 | c >> 12);
        o[1] = (char)(0x80 | (c >> 6 & 63));
        o[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    o[0] = (char)(0xF0 | (c >> 18 & 7));
    o[1] = (char)(0x80 | (c >> 12 & 63));
    o[2] = (char)(0x80 | (c >> 6 & 63));
    o[3] = (char)(0x80 | (c & 63));
    return 4;
}

/* n UTF-16 units, big-endian, to UTF-8. Ends at the first 0. */
static char *from16(const uint8_t *p, size_t n) {
    char *s = (char *)malloc(n * 3 + 1);
    size_t k = 0;
    for (size_t i = 0; s && i < n; i++) {
        uint32_t c = (uint32_t)p[i * 2] << 8 | p[i * 2 + 1];
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
            const uint32_t c2 = (uint32_t)p[i * 2 + 2] << 8 | p[i * 2 + 3];
            c = 0x10000 + ((c - 0xD800) << 10) + ((c2 - 0xDC00) & 1023);
            i++;
        }
        k += pd_utf8_put(s + k, c);
    }
    if (s) s[k] = 0;
    return s;
}

static char *copy(const void *p, size_t n) {
    char *s = (char *)malloc(n + 1);
    if (s) {
        memcpy(s, p, n);
        s[n] = 0;
    }
    return s;
}

/* A name or class: a length and that many letters, or four letters. */
static void id(in *r, char *out, size_t cap) {
    uint32_t n = r32(r);
    if (!n) n = 4;
    const uint8_t *p = take(r, n);
    const size_t k = !p ? 0 : n < cap - 1 ? n : cap - 1;
    if (p) memcpy(out, p, k);
    out[k] = 0;
}

static pd_node *node(in *r, const char *key) {
    pd_node *d = r->nodes < MOST ? (pd_node *)calloc(1, sizeof *d) : NULL;
    if (!d) {
        r->bad = true;
        return NULL;
    }
    r->nodes++;
    snprintf(d->key, sizeof d->key, "%s", key);
    return d;
}

static void value(in *r, pd_node *d, const char *type, int depth);

/* The members of an object, or of a list when `keyed` is false. */
static void members(in *r, pd_node *d, bool keyed, int depth) {
    const uint32_t n = r32(r);
    pd_node **tail = &d->child;
    for (uint32_t i = 0; i < n && !r->bad; i++) {
        char key[40] = "";
        if (keyed) id(r, key, sizeof key);
        const uint8_t *t = take(r, 4);
        pd_node *m = t ? node(r, key) : NULL;
        if (!m) return;
        *tail = m;
        tail = &m->next;
        char type[5] = "";
        memcpy(type, t, 4);
        value(r, m, type, depth + 1);
    }
}

static void object(in *r, pd_node *d, int depth) {
    const uint32_t n = r32(r);
    take(r, (size_t)n * 2); /* a name */
    char class_id[40];
    id(r, class_id, sizeof class_id);
    d->str = copy(class_id, strlen(class_id));
    members(r, d, true, depth);
}

static void value(in *r, pd_node *d, const char *type, int depth) {
    memcpy(d->type, type, 5);
    if (depth > DEEPEST) {
        r->bad = true;
        return;
    }
    if (!strcmp(type, "Objc") || !strcmp(type, "GlbO"))
        object(r, d, depth);
    else if (!strcmp(type, "VlLs"))
        members(r, d, false, depth);
    else if (!strcmp(type, "doub"))
        d->num = rf64(r);
    else if (!strcmp(type, "UntF")) {
        take(r, 4);
        d->num = rf64(r);
    } else if (!strcmp(type, "long"))
        d->num = (int32_t)r32(r);
    else if (!strcmp(type, "comp")) {
        const double hi = (int32_t)r32(r);
        d->num = hi * 4294967296.0 + r32(r);
    } else if (!strcmp(type, "bool")) {
        const uint8_t *p = take(r, 1);
        d->num = p ? *p : 0;
    } else if (!strcmp(type, "TEXT")) {
        const uint32_t n = r32(r);
        const uint8_t *p = take(r, (size_t)n * 2);
        if (p) d->str = from16(p, n);
    } else if (!strcmp(type, "enum")) {
        char of[40], is[40];
        id(r, of, sizeof of);
        id(r, is, sizeof is);
        d->str = copy(is, strlen(is));
    } else if (!strcmp(type, "tdta") || !strcmp(type, "alis")) {
        const uint32_t n = r32(r);
        d->data = take(r, n);
        d->len = d->data ? n : 0;
    } else if (!strcmp(type, "type") || !strcmp(type, "GlbC")) {
        const uint32_t n = r32(r);
        take(r, (size_t)n * 2);
        char class_id[40];
        id(r, class_id, sizeof class_id);
    } else
        r->bad = true; /* references and such: not in anything read here */
}

pd_node *pd_parse(const uint8_t *p, size_t n, size_t *used) {
    in r = { p, p + n, false, 0 };
    pd_node *d = node(&r, "");
    if (!d) return NULL;
    memcpy(d->type, "Objc", 5);
    object(&r, d, 0);
    if (r.bad) {
        pd_free(d);
        return NULL;
    }
    if (used) *used = (size_t)(r.p - p);
    return d;
}

void pd_free(pd_node *d) {
    while (d) {
        pd_node *next = d->next;
        pd_free(d->child);
        free(d->str);
        free(d);
        d = next;
    }
}

const pd_node *pd_get(const pd_node *d, const char *path) {
    while (d && *path) {
        const char *slash = strchr(path, '/');
        const size_t n = slash ? (size_t)(slash - path) : strlen(path);
        const pd_node *m = d->child;
        if (!strcmp(d->type, "VlLs"))
            for (long i = strtol(path, NULL, 10); m && i > 0; i--) m = m->next;
        else
            while (m && (strlen(m->key) != n || memcmp(m->key, path, n))) m = m->next;
        d = m;
        path += n + (slash ? 1 : 0);
    }
    return d;
}

double pd_num(const pd_node *d, const char *path, double def) {
    const pd_node *m = pd_get(d, path);
    return m && !m->str && !m->child ? m->num : def;
}

const char *pd_str(const pd_node *d, const char *path) {
    const pd_node *m = pd_get(d, path);
    return m && m->str ? m->str : "";
}

/* ---- engine data: << /Name value ... >>, [ ... ], (text), numbers ---- */

static void blanks(in *r) {
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\n' || *r->p == '\r' || *r->p == '\t' || *r->p == 0)) r->p++;
}
static bool word(in *r, const char *w) {
    const size_t n = strlen(w);
    if ((size_t)(r->end - r->p) < n || memcmp(r->p, w, n)) return false;
    r->p += n;
    return true;
}

static void engine_value(in *r, pd_node *d, int depth) {
    blanks(r);
    if (depth > DEEPEST || r->p >= r->end) {
        r->bad = true;
        return;
    }
    pd_node **tail = &d->child;
    if (word(r, "<<")) {
        memcpy(d->type, "Objc", 5);
        while (!r->bad) {
            blanks(r);
            if (word(r, ">>")) return;
            if (!word(r, "/")) break;
            const uint8_t *s = r->p;
            while (r->p < r->end && *r->p > ' ') r->p++;
            char key[40];
            snprintf(key, sizeof key, "%.*s", (int)(r->p - s), (const char *)s);
            pd_node *m = node(r, key);
            if (!m) return;
            *tail = m;
            tail = &m->next;
            engine_value(r, m, depth + 1);
        }
        r->bad = true;
    } else if (word(r, "[")) {
        memcpy(d->type, "VlLs", 5);
        while (!r->bad) {
            blanks(r);
            if (word(r, "]")) return;
            pd_node *m = node(r, "");
            if (!m) return;
            *tail = m;
            tail = &m->next;
            engine_value(r, m, depth + 1);
        }
    } else if (word(r, "(")) {
        memcpy(d->type, "TEXT", 5);
        uint8_t *s = (uint8_t *)malloc((size_t)(r->end - r->p) + 1);
        size_t n = 0;
        while (s && r->p < r->end && *r->p != ')') {
            if (*r->p == '\\' && r->p + 1 < r->end) r->p++;
            s[n++] = *r->p++;
        }
        if (!s || !word(r, ")"))
            r->bad = true;
        else if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF)
            d->str = from16(s + 2, (n - 2) / 2);
        else
            d->str = copy(s, n);
        free(s);
    } else if (word(r, "true") || word(r, "false")) {
        memcpy(d->type, "bool", 5);
        d->num = r->p[-2] == 'u';
    } else {
        memcpy(d->type, "doub", 5);
        const uint8_t *s = r->p;
        while (r->p < r->end && *r->p > ' ' && *r->p != ']' && *r->p != '>') r->p++;
        /* Not strtod, which follows the locale. */
        double v = 0, at = 0;
        for (const uint8_t *q = s; q < r->p; q++) {
            if (*q >= '0' && *q <= '9') {
                if (at > 0) {
                    v += (*q - '0') * at;
                    at /= 10;
                } else
                    v = v * 10 + (*q - '0');
            } else if (*q == '.')
                at = 0.1;
        }
        d->num = s < r->p && *s == '-' ? -v : v;
        if (r->p == s) r->bad = true;
    }
}

pd_node *pd_parse_engine(const uint8_t *p, size_t n) {
    in r = { p, p + n, false, 0 };
    pd_node *d = node(&r, "");
    if (!d) return NULL;
    engine_value(&r, d, 0);
    if (r.bad) {
        pd_free(d);
        return NULL;
    }
    return d;
}

/* ---- writing ---- */

void pd_w8(ie_buf *b, unsigned v) {
    const uint8_t p = (uint8_t)v;
    ie_buf_append(b, &p, 1);
}
void pd_w16(ie_buf *b, unsigned v) {
    pd_w8(b, v >> 8);
    pd_w8(b, v);
}
void pd_w32(ie_buf *b, uint32_t v) {
    pd_w16(b, v >> 16);
    pd_w16(b, v & 0xFFFF);
}
void pd_wf64(ie_buf *b, double v) {
    uint64_t u;
    memcpy(&u, &v, 8);
    pd_w32(b, (uint32_t)(u >> 32));
    pd_w32(b, (uint32_t)u);
}

static void wid(ie_buf *b, const char *s) {
    const size_t n = strlen(s);
    pd_w32(b, n == 4 ? 0 : (uint32_t)n);
    ie_buf_append(b, s, n);
}

static void wtext(ie_buf *b, const char *utf8) { /* with its ending 0 */
    uint32_t units = 1;
    for (const char *s = utf8; *s;) units += pd_utf8_next(&s) >= 0x10000 ? 2 : 1;
    pd_w32(b, units);
    for (const char *s = utf8; *s;) {
        uint32_t c = pd_utf8_next(&s);
        if (c >= 0x10000) {
            c -= 0x10000;
            pd_w16(b, 0xD800 | (c >> 10 & 1023));
            pd_w16(b, 0xDC00 | (c & 1023));
        } else
            pd_w16(b, c);
    }
    pd_w16(b, 0);
}

/* The name and type of the next member of what is open. */
static void item(pd_out *o, const char *key, const char *type) {
    o->count[o->depth]++;
    if (!o->list[o->depth]) wid(o->b, key);
    ie_buf_append(o->b, type, 4);
}

static void push(pd_out *o, bool list) {
    if (o->depth + 1 >= PD_DEPTH) { /* our own trees are far flatter */
        o->b->failed = true;
        return;
    }
    o->depth++;
    o->list[o->depth] = list;
    o->count[o->depth] = 0;
    o->at[o->depth] = o->b->len;
    pd_w32(o->b, 0);
}

static void head(ie_buf *b, const char *class_id) {
    pd_w32(b, 1);
    pd_w16(b, 0); /* an empty name */
    wid(b, class_id);
}

void pd_begin(pd_out *o, ie_buf *b, const char *class_id) {
    memset(o, 0, sizeof *o);
    o->b = b;
    head(b, class_id);
    o->at[0] = b->len;
    pd_w32(b, 0);
}

void pd_end(pd_out *o) {
    if (o->b->failed) return;
    for (int i = 0; i < 4; i++) o->b->data[o->at[o->depth] + (size_t)i] = (uint8_t)(o->count[o->depth] >> (24 - 8 * i));
    if (o->depth > 0) o->depth--;
}

void pd_open(pd_out *o, const char *key, const char *class_id) {
    item(o, key, "Objc");
    head(o->b, class_id);
    push(o, false);
}
void pd_open_list(pd_out *o, const char *key) {
    item(o, key, "VlLs");
    push(o, true);
}
void pd_put_bool(pd_out *o, const char *key, bool v) {
    item(o, key, "bool");
    pd_w8(o->b, v);
}
void pd_put_long(pd_out *o, const char *key, long v) {
    item(o, key, "long");
    pd_w32(o->b, (uint32_t)(int32_t)v);
}
void pd_put_double(pd_out *o, const char *key, double v) {
    item(o, key, "doub");
    pd_wf64(o->b, v);
}
void pd_put_unit(pd_out *o, const char *key, const char *unit, double v) {
    item(o, key, "UntF");
    ie_buf_append(o->b, unit, 4);
    pd_wf64(o->b, v);
}
void pd_put_enum(pd_out *o, const char *key, const char *type, const char *value) {
    item(o, key, "enum");
    wid(o->b, type);
    wid(o->b, value);
}
void pd_put_text(pd_out *o, const char *key, const char *utf8) {
    item(o, key, "TEXT");
    wtext(o->b, utf8);
}
void pd_put_data(pd_out *o, const char *key, const void *data, size_t len) {
    item(o, key, "tdta");
    pd_w32(o->b, (uint32_t)len);
    ie_buf_append(o->b, data, len);
}
