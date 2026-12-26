/* SPDX-License-Identifier: MIT */
/* Text to pixels: one glyph per character, left to right, with the font's
 * kerning, set from a point, in a box or along a path. No shaping, so scripts
 * that join or reorder letters come out plain. */
#include "doc_internal.h"
#include "ie/ie_font.h"
#include "truetype.h"

#include <math.h>
#include <stdlib.h>

#define SLANT      0.21 /* of made-up italics, about 12 degrees */
#define PATH_STEPS 64

bool ie_font_ok(const uint8_t *font, size_t len, int index) {
    ie_font *f = ie_font_open(font, len, index);
    /* Counting every character is slow, and nearly every font has this one. */
    const bool ok = f && (ie_font_can_write(f, "A") || ie_font_chars(f, NULL, 0) > 0);
    ie_font_close(f);
    return ok;
}

typedef struct glyph {
    int id, at; /* at: the byte of the text */
    uint32_t c;
    ie_text_style st;
    double x, adv; /* from the start of its line */
    double y;      /* the line's baseline, from the anchor */
    double m[6];   /* upright glyph pixels to the picture */
    int box[4], ub[4];
    bool shown, moved;
} glyph;

typedef struct faces {
    tt_font *f[IE_TEXT_MAX_FONTS];
} faces;

static bool blank(uint32_t c) { return c == ' ' || c == '\t'; }

static const tt_font *face(const faces *fc, int font) {
    return font < IE_TEXT_MAX_FONTS && fc->f[font] ? fc->f[font] : fc->f[0];
}

static bool style_ok(const ie_text_style *s) {
    return s->size >= 1 && s->size <= 4096 && fabsf(s->spacing) <= 10000 && fabsf(s->baseline) <= 1e5f;
}

static bool text_ok(const ie_text *t) {
    ie_text_style s;
    ie_text_style_at(t, 0, &s);
    if (!style_ok(&s) || !(t->line > 0 && t->line <= 10) || !(fabs(t->x) < 1e6 && fabs(t->y) < 1e6)) return false;
    if (!(t->box_w >= 0 && t->box_w <= 1e6f && t->box_h >= 0 && t->box_h <= 1e6f)) return false;
    if (!(fabsf(t->paragraph) <= 1e5f && fabsf(t->path_offset) <= 1e7f)) return false;
    if (t->nruns < 0 || t->nruns > IE_TEXT_MAX_RUNS || t->path_n < 0 || t->path_n > IE_TEXT_MAX_ANCHORS) return false;
    for (int i = 0; i < t->nruns; i++)
        if (!style_ok(&t->runs[i].style)) return false;
    for (int i = 0; i < 4; i++)
        if (!(fabsf(t->m[i]) < 1000.0f)) return false;
    for (int i = 0; i < t->path_n; i++) {
        const ie_anchor *a = &t->path[i];
        const double v[6] = { a->x, a->y, a->in_x, a->in_y, a->out_x, a->out_y };
        for (int k = 0; k < 6; k++)
            if (!(fabs(v[k]) < 1e6)) return false;
    }
    return true;
}

/* How far apart two characters of the same font sit. */
static double advance(const faces *fc, const glyph *g, const glyph *next) {
    const tt_font *f = face(fc, g->st.font);
    const bool pair = next && next->st.font == g->st.font && next->st.size == g->st.size;
    double a = tt_advance(f, g->st.size, g->id, pair ? next->id : 0);
    a += (double)g->st.spacing * g->st.size / 1000.0;
    if (g->st.flags & IE_TEXT_BOLD) a += g->st.size / 25.0;
    return a;
}

/* ---- the path, as points ---- */

typedef struct path_pts {
    double (*p)[2], *s; /* points, and how far along each is */
    int n;
    bool closed;
} path_pts;

static bool path_make(const ie_text *t, path_pts *out) {
    int end = 1;
    while (end < t->path_n && !(t->path[end].flags & IE_ANCHOR_MOVE)) end++;
    out->closed = (t->path[0].flags & IE_ANCHOR_CLOSED) && end > 1;
    const int curves = end - (out->closed ? 0 : 1);
    const int most = curves * PATH_STEPS + 1;
    out->p = (double(*)[2])malloc((size_t)most * sizeof *out->p);
    out->s = (double *)malloc((size_t)most * sizeof *out->s);
    if (curves < 1 || !out->p || !out->s) return false;
    int n = 0;
    out->p[n][0] = t->path[0].x;
    out->p[n][1] = t->path[0].y;
    n++;
    for (int i = 0; i < curves; i++) {
        const ie_anchor *a = &t->path[i], *b = &t->path[i + 1 < end ? i + 1 : 0];
        for (int k = 1; k <= PATH_STEPS; k++) {
            const double u = (double)k / PATH_STEPS, v = 1 - u;
            const double w0 = v * v * v, w1 = 3 * v * v * u, w2 = 3 * v * u * u, w3 = u * u * u;
            const double x = w0 * a->x + w1 * a->out_x + w2 * b->in_x + w3 * b->x;
            const double y = w0 * a->y + w1 * a->out_y + w2 * b->in_y + w3 * b->y;
            if (hypot(x - out->p[n - 1][0], y - out->p[n - 1][1]) < 1e-6) continue;
            out->p[n][0] = x;
            out->p[n][1] = y;
            n++;
        }
    }
    if (t->path_flip)
        for (int i = 0; i < n / 2; i++)
            for (int k = 0; k < 2; k++) {
                const double v = out->p[i][k];
                out->p[i][k] = out->p[n - 1 - i][k];
                out->p[n - 1 - i][k] = v;
            }
    out->s[0] = 0;
    for (int i = 1; i < n; i++)
        out->s[i] = out->s[i - 1] + hypot(out->p[i][0] - out->p[i - 1][0], out->p[i][1] - out->p[i - 1][1]);
    out->n = n;
    return n > 1;
}

/* The place and direction at distance s; false past the ends of an open path. */
static bool path_at(const path_pts *p, double s, double at[2], double dir[2]) {
    const double len = p->s[p->n - 1];
    if (p->closed)
        s -= floor(s / len) * len;
    else if (s < 0 || s > len)
        return false;
    int lo = 0, hi = p->n - 1;
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (p->s[mid] <= s)
            lo = mid;
        else
            hi = mid;
    }
    const double d = p->s[hi] - p->s[lo], u = d > 0 ? (s - p->s[lo]) / d : 0;
    for (int k = 0; k < 2; k++) {
        at[k] = p->p[lo][k] + (p->p[hi][k] - p->p[lo][k]) * u;
        dir[k] = d > 0 ? (p->p[hi][k] - p->p[lo][k]) / d : k == 0;
    }
    return true;
}

bool ie_text_follow(ie_text *t, const ie_anchor *a, int n, int i, double u) {
    if (i < 0 || i >= n) return false;
    int first = i, end = i + 1;
    while (first > 0 && !(a[first].flags & IE_ANCHOR_MOVE)) first--;
    while (end < n && !(a[end].flags & IE_ANCHOR_MOVE)) end++;
    const int count = end - first;
    if (count < 2 || count > IE_TEXT_MAX_ANCHORS) return false;
    memcpy(t->path, a + first, (size_t)count * sizeof *a);
    t->path[0].flags |= IE_ANCHOR_MOVE;
    t->path_n = count;
    t->path_flip = false;
    t->box_w = t->box_h = 0;
    memset(t->m, 0, sizeof t->m);
    /* How far that is from the start: the points of each curve are as many. */
    path_pts p = { 0 };
    t->path_offset = 0;
    if (path_make(t, &p)) {
        const double at = ((i - first) + (u < 0 ? 0 : u > 1 ? 1 : u)) * PATH_STEPS;
        const int k = (int)at;
        t->path_offset = (float)(k >= p.n - 1 ? p.s[p.n - 1] : p.s[k] + (p.s[k + 1] - p.s[k]) * (at - k));
    }
    free(p.p);
    free(p.s);
    return true;
}

/* ---- layout ---- */

static int read_glyphs(const ie_text *t, const faces *fc, glyph *g) {
    int n = 0, run = 0;
    ie_text_style st;
    ie_text_style_at(t, 0, &st);
    for (const char *p = t->text; *p && n < IE_TEXT_MAX;) {
        const int at = (int)(p - t->text);
        const uint32_t c = tt_next_char(&p);
        while (run < t->nruns && t->runs[run].start <= at) st = t->runs[run++].style;
        if (c == '\r') continue;
        memset(&g[n], 0, sizeof g[n]);
        g[n].at = at;
        g[n].c = c;
        g[n].st = st;
        g[n].id = c == '\n' ? 0 : tt_glyph(face(fc, st.font), c == '\t' ? ' ' : c);
        n++;
    }
    return n;
}

/* One past the last glyph of the line that starts at `from`; a box wraps at
 * spaces, and in the middle of a word that is wider than the box. */
static int line_end(const faces *fc, glyph *g, int n, int from, double wrap) {
    double x = 0;
    int space = -1;
    for (int i = from; i < n; i++) {
        if (g[i].c == '\n') return i;
        const double a = advance(fc, &g[i], i + 1 < n && g[i + 1].c != '\n' ? &g[i + 1] : NULL);
        if (blank(g[i].c))
            space = i;
        else if (wrap > 0 && x + a > wrap + 0.01 && i > from)
            return space >= 0 ? space + 1 : i;
        x += a;
    }
    return n;
}

static void layout(const ie_text *t, const faces *fc, const path_pts *path, glyph *g, int n) {
    const double wrap = path ? 0 : t->box_w;
    const bool boxed = wrap > 0;
    ie_text_style last;
    ie_text_style_at(t, 0, &last);
    double y = 0;
    bool first = true, broke = false, over = false;
    for (int from = 0; from <= n;) {
        const int end = line_end(fc, g, n, from, wrap);
        const bool hard = end < n && g[end].c == '\n';
        /* The line is as tall as its tallest character. */
        float asc = 0, desc = 0, height = 0;
        for (int i = from; i < end || (i == from && end == from); i++) {
            const ie_text_style *st = i < n ? &g[i].st : &last;
            float a, d, h;
            tt_metrics(face(fc, st->font), st->size, &a, &d, &h);
            if (a > asc) asc = a;
            if (-d > desc) desc = -d;
            if (h > height) height = h;
        }
        if (first)
            y = boxed ? asc : 0;
        else
            y += (double)height * t->line + (broke ? t->paragraph : 0);
        if (boxed && t->box_h > 0 && y + desc > t->box_h + 0.01) over = true;
        double x = 0, ink = 0;
        int gaps = 0, pending = 0;
        for (int i = from; i < end; i++) {
            g[i].x = x;
            g[i].y = y;
            g[i].adv = advance(fc, &g[i], i + 1 < n && g[i + 1].c != '\n' ? &g[i + 1] : NULL);
            g[i].shown = !over;
            x += g[i].adv;
            if (blank(g[i].c)) {
                if (ink > 0) pending++;
            } else {
                ink = x;
                gaps += pending;
                pending = 0;
            }
        }
        const int align = t->align;
        /* Spaces at the end of a line in a box do not count towards its width. */
        const double width = boxed ? ink : x;
        double shift = 0;
        if (path) {
            const double room = path->s[path->n - 1] - width;
            shift = t->path_offset + (align == IE_ALIGN_CENTRE ? room / 2 : align == IE_ALIGN_RIGHT ? room : 0);
        } else if (align == IE_ALIGN_CENTRE)
            shift = boxed ? (wrap - width) / 2 : -width / 2;
        else if (align == IE_ALIGN_RIGHT)
            shift = boxed ? wrap - width : -width;
        /* Justified lines are the ones that a box broke. */
        const double extra = boxed && align == IE_ALIGN_JUSTIFY && !hard && end < n && gaps ? (wrap - ink) / gaps : 0;
        double more = 0;
        bool seen = false;
        int done = 0;
        for (int i = from; i < end; i++) {
            g[i].x += shift + more;
            if (!blank(g[i].c))
                seen = true;
            else if (seen && done < gaps) {
                more += extra;
                g[i].adv += extra;
                done++;
            }
        }
        /* Where a caret at the end of the line goes; a wrapped line passes it on. */
        g[end].x = shift + x + more;
        g[end].y = y;
        g[end].adv = 0;
        g[end].shown = !over;
        if (end > from) last = g[end - 1].st;
        if (end == n) g[end].st = last;
        first = false;
        broke = hard;
        if (end >= n) break;
        from = hard ? end + 1 : end;
        if (hard) last = g[end].st;
    }
}

/* Where each glyph goes in the picture. */
static void place(const ie_text *t, const path_pts *path, glyph *g, int n) {
    const bool plain = !t->m[0] && !t->m[1] && !t->m[2] && !t->m[3];
    const double a = plain ? 1 : t->m[0], b = plain ? 0 : t->m[1], c = plain ? 0 : t->m[2], d = plain ? 1 : t->m[3];
    for (int i = 0; i < n; i++) {
        glyph *q = &g[i];
        if (q->c == '\n') q->shown = false;
        if (!q->shown) continue;
        const double ly = q->y - q->st.baseline;
        const double slant = q->st.flags & IE_TEXT_ITALIC ? SLANT : 0;
        if (path) {
            double at[2], u[2];
            if (!path_at(path, q->x + q->adv / 2, at, u)) {
                q->shown = false;
                continue;
            }
            /* The glyph stands on the path, turned the way it runs. */
            const double m[6] = { u[0], -u[1] - u[0] * slant, at[0] - u[0] * q->adv / 2 - u[1] * ly,
                                  u[1], u[0] - u[1] * slant,  at[1] - u[1] * q->adv / 2 + u[0] * ly };
            memcpy(q->m, m, sizeof m);
            q->moved = true;
        } else {
            const double m[6] = {
                a, b - a * slant, t->x + a * q->x + b * ly, c, d - c * slant, t->y + c * q->x + d * ly
            };
            memcpy(q->m, m, sizeof m);
            q->moved = !plain || slant != 0;
        }
    }
}

/* ---- drawing ---- */

/* Letters repeat, so what was drawn once is kept for the rest of the text. */
#define KEPT_SLOTS 4096        /* a power of two */
#define KEPT_GLYPH (128 * 128) /* larger marks are drawn each time */
#define KEPT_BYTES (8 * 1024 * 1024)

typedef struct kept_key {
    const tt_font *f;
    int32_t glyph;
    float size, fx, fy; /* fx, fy: the pen, past a whole pixel */
    float m[4];
} kept_key;

typedef struct kept_glyph {
    kept_key key;
    int box[4]; /* from that whole pixel */
    uint8_t *cover;
} kept_glyph;

typedef struct canvas {
    uint8_t *rgba; /* NULL while measuring */
    int x0, y0, x1, y1;
    uint8_t *one;
    size_t one_cap;
    bool failed;
    kept_glyph *kept; /* NULL: keep nothing */
    int nkept;
    size_t kept_bytes;
} canvas;

/* Put coverage at (x, y) down in one colour; where marks meet, the stronger
 * one stays. */
static void stamp(canvas *c, const uint8_t *cover, int x, int y, int w, int h, const uint8_t ink[3]) {
    const size_t line = (size_t)(c->x1 - c->x0);
    for (int j = 0; j < h; j++) {
        uint8_t *o = c->rgba + ((size_t)(y + j - c->y0) * line + (size_t)(x - c->x0)) * 4;
        const uint8_t *s = cover + (size_t)j * (size_t)w;
        for (int i = 0; i < w; i++, o += 4)
            if (s[i] && s[i] >= o[3]) {
                memcpy(o, ink, 3);
                o[3] = s[i];
            }
    }
}

static uint8_t *room(canvas *c, size_t n) {
    if (n > c->one_cap) {
        uint8_t *p = n <= IE_DOC_MAX_PIXELS ? (uint8_t *)realloc(c->one, n) : NULL;
        if (!p) {
            c->failed = true;
            return NULL;
        }
        c->one = p;
        c->one_cap = n;
    }
    memset(c->one, 0, n);
    return c->one;
}

static void grow(canvas *c, int x0, int y0, int x1, int y1) {
    if (x0 < c->x0) c->x0 = x0;
    if (y0 < c->y0) c->y0 = y0;
    if (x1 > c->x1) c->x1 = x1;
    if (y1 > c->y1) c->y1 = y1;
}

/* A glyph from among the kept ones, drawn and kept first when it is new. NULL:
 * it is not one to keep, or there is no room. */
static const kept_glyph *kept(canvas *c, const tt_font *f, const glyph *g, const double m[6], bool moved, float fx,
                              float fy) {
    if (!c->kept) return NULL;
    kept_key key;
    memset(&key, 0, sizeof key); /* it is compared as bytes */
    key.f = f;
    key.glyph = g->id;
    key.size = g->st.size;
    key.fx = fx;
    key.fy = fy;
    key.m[0] = moved ? (float)m[0] : 1;
    key.m[1] = moved ? (float)m[1] : 0;
    key.m[2] = moved ? (float)m[3] : 0;
    key.m[3] = moved ? (float)m[4] : 1;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof key; i++) h = (h ^ ((const uint8_t *)&key)[i]) * 16777619u;
    size_t at = h & (KEPT_SLOTS - 1);
    while (c->kept[at].cover && memcmp(&c->kept[at].key, &key, sizeof key)) at = (at + 1) & (KEPT_SLOTS - 1);
    kept_glyph *k = &c->kept[at];
    if (k->cover) return k;
    if (c->nkept >= KEPT_SLOTS * 3 / 4 || g->st.size > 128) return NULL;
    const double own[6] = { m[0], m[1], fx, m[3], m[4], fy };
    int box[4];
    if (moved) {
        if (!tt_draw_mapped(f, g->st.size, g->id, own, box, NULL)) return NULL;
    } else
        tt_box(f, g->st.size, g->id, fx, fy, &box[0], &box[1], &box[2], &box[3]);
    const int w = box[2] - box[0], hh = box[3] - box[1];
    if (w <= 0 || hh <= 0 || (int64_t)w * hh > KEPT_GLYPH || c->kept_bytes + (size_t)w * (size_t)hh > KEPT_BYTES)
        return NULL;
    uint8_t *cover = (uint8_t *)calloc((size_t)w, (size_t)hh);
    if (!cover) return NULL;
    if (moved && !tt_draw_mapped(f, g->st.size, g->id, own, box, cover)) {
        free(cover);
        return NULL;
    }
    if (!moved) tt_draw(f, g->st.size, g->id, fx, fy, cover, w, hh, w);
    k->key = key;
    memcpy(k->box, box, sizeof box);
    k->cover = cover;
    c->nkept++;
    c->kept_bytes += (size_t)w * (size_t)hh;
    return k;
}

/* A mark, either measured or drawn: the glyph, or a line under or through it. */
static void mark(canvas *c, const tt_font *f, const glyph *g, const double m[6], bool moved, const double *bar,
                 const uint8_t ink[3]) {
    /* The pen to an eighth of a pixel, so that the same letter is met again. */
    const double px = floor(m[2] * 8 + 0.5) / 8, py = floor(m[5] * 8 + 0.5) / 8;
    const int bx = (int)floor(px), by = (int)floor(py);
    const float fx = (float)(px - bx), fy = (float)(py - by);
    const kept_glyph *k = bar ? NULL : kept(c, f, g, m, moved, fx, fy);
    int box[4];
    const double own[6] = { m[0], m[1], bar ? m[2] : px, m[3], m[4], bar ? m[5] : py };
    if (k) {
        box[0] = bx + k->box[0];
        box[1] = by + k->box[1];
        box[2] = bx + k->box[2];
        box[3] = by + k->box[3];
    } else if (bar) {
        if (!tt_rect_mapped(bar[0], bar[1], bar[2], bar[3], own, box, NULL)) return;
    } else if (moved) {
        if (!tt_draw_mapped(f, g->st.size, g->id, own, box, NULL)) return;
    } else {
        tt_box(f, g->st.size, g->id, fx, fy, &box[0], &box[1], &box[2], &box[3]);
        box[0] += bx;
        box[1] += by;
        box[2] += bx;
        box[3] += by;
    }
    if (box[0] >= box[2] || box[1] >= box[3]) return;
    if (!c->rgba) {
        grow(c, box[0], box[1], box[2], box[3]);
        return;
    }
    const int w = box[2] - box[0], h = box[3] - box[1];
    if (k) {
        stamp(c, k->cover, box[0], box[1], w, h, ink);
        return;
    }
    uint8_t *one = room(c, (size_t)w * (size_t)h);
    if (!one) return;
    if (bar)
        c->failed |= !tt_rect_mapped(bar[0], bar[1], bar[2], bar[3], own, box, one);
    else if (moved)
        c->failed |= !tt_draw_mapped(f, g->st.size, g->id, own, box, one);
    else
        tt_draw(f, g->st.size, g->id, fx, fy, one, w, h, w);
    stamp(c, one, box[0], box[1], w, h, ink);
}

static void draw_all(const ie_doc *d, canvas *c, const faces *fc, const glyph *g, int n) {
    uint8_t ink[3] = { 0 }, was[3] = { 0 };
    bool have = false;
    for (int i = 0; i < n && !c->failed; i++) {
        const glyph *q = &g[i];
        if (!q->shown) continue;
        if (!have || memcmp(was, q->st.rgb, 3)) {
            memcpy(was, q->st.rgb, 3);
            doc_rgb_in(d, IE_CH_COLOUR, ink, was);
            have = true;
        }
        const tt_font *f = face(fc, q->st.font);
        const double size = q->st.size;
        /* Made-up bold: the same mark a little to all sides. */
        /* Fewer directions do at small sizes, where drawing is many glyphs. */
        const int times = q->st.flags & IE_TEXT_BOLD ? (size < 80 ? 5 : 9) : 1;
        for (int k = 0; k < times; k++) {
            double m[6];
            memcpy(m, q->m, sizeof m);
            if (k) {
                const double a = (k - 1) * 6.283185307179586 / (times - 1), r = size / 50;
                m[2] += r * cos(a);
                m[5] += r * sin(a);
            }
            if (!blank(q->c)) mark(c, f, q, m, q->moved, NULL, ink);
        }
        /* Lines are straight in the glyph's frame, without the slant. */
        const double slant = q->st.flags & IE_TEXT_ITALIC ? SLANT : 0;
        double flat[6];
        memcpy(flat, q->m, sizeof flat);
        flat[1] += flat[0] * slant;
        flat[4] += flat[3] * slant;
        const double thick = size / 18 > 1 ? size / 18 : 1;
        if (q->st.flags & IE_TEXT_UNDERLINE) {
            const double bar[4] = { 0, size * 0.1, q->adv + 0.5, size * 0.1 + thick };
            mark(c, f, q, flat, true, bar, ink);
        }
        if (q->st.flags & IE_TEXT_STRIKE) {
            const double bar[4] = { 0, -size * 0.3, q->adv + 0.5, -size * 0.3 + thick };
            mark(c, f, q, flat, true, bar, ink);
        }
    }
}

layer_px *doc_text_render(const ie_doc *d, const ie_text *t, const ie_font_data *fonts, int nfonts) {
    if (!text_ok(t)) return NULL;
    faces fc = { { NULL } };
    for (int i = 0; i < nfonts && i < IE_TEXT_MAX_FONTS; i++)
        if (fonts[i].data) fc.f[i] = tt_open(fonts[i].data, fonts[i].len, fonts[i].index);
    layer_px *px = fc.f[0] ? doc_px_new(d->fmt) : NULL;
    glyph *g = px ? (glyph *)calloc(IE_TEXT_MAX + 1, sizeof *g) : NULL;
    path_pts path = { 0 };
    canvas c = { NULL, 1 << 30, 1 << 30, -(1 << 30), -(1 << 30), NULL, 0, false, NULL, 0, 0 };
    c.kept = (kept_glyph *)calloc(KEPT_SLOTS, sizeof *c.kept); /* without memory, nothing is kept */
    bool ok = g != NULL;
    if (ok) {
        /* A path too short to follow leaves the text where its anchor is. */
        const bool along = t->path_n > 1 && path_make(t, &path);
        const int n = read_glyphs(t, &fc, g);
        layout(t, &fc, along ? &path : NULL, g, n);
        place(t, along ? &path : NULL, g, n);
        draw_all(d, &c, &fc, g, n);
        if (c.x0 < c.x1) {
            const int64_t w = (int64_t)c.x1 - c.x0, h = (int64_t)c.y1 - c.y0;
            ok = w * h <= IE_DOC_MAX_PIXELS;
            if (ok) ok = (c.rgba = (uint8_t *)calloc((size_t)w * (size_t)h, 4)) != NULL;
            if (ok) draw_all(d, &c, &fc, g, n);
            ok = ok && !c.failed && doc_px_fill(d, px, c.x0, c.y0, (int)w, (int)h, IE_FMT_RGBA8, c.rgba);
        }
    }
    free(c.rgba);
    free(c.one);
    for (int i = 0; c.kept && i < KEPT_SLOTS; i++) free(c.kept[i].cover);
    free(c.kept);
    free(path.p);
    free(path.s);
    free(g);
    for (int i = 0; i < IE_TEXT_MAX_FONTS; i++)
        if (fc.f[i]) tt_close(fc.f[i]);
    if (ok) return px;
    doc_px_unref(px);
    return NULL;
}

/* A point of a glyph's own frame (x from its pen, y from its baseline, down)
 * in the document. */
static bool caret_point(const ie_text *t, const path_pts *path, const glyph *q, double x, double y, double out[2]) {
    if (path) {
        double at[2], u[2];
        /* The frame of the whole character, so that both its sides agree. */
        const double half = q->adv / 2;
        if (!path_at(path, q->x + half, at, u)) return false;
        const double ly = y - q->st.baseline;
        out[0] = at[0] + u[0] * (x - half) - u[1] * ly;
        out[1] = at[1] + u[1] * (x - half) + u[0] * ly;
        return true;
    }
    const bool plain = !t->m[0] && !t->m[1] && !t->m[2] && !t->m[3];
    const double a = plain ? 1 : t->m[0], b = plain ? 0 : t->m[1], c = plain ? 0 : t->m[2], d = plain ? 1 : t->m[3];
    const double lx = q->x + x, ly = q->y - q->st.baseline + y;
    out[0] = t->x + a * lx + b * ly;
    out[1] = t->y + c * lx + d * ly;
    return true;
}

int ie_text_carets(const ie_text *t, const ie_font_data *fonts, int nfonts, ie_text_caret *out, int cap) {
    if (!text_ok(t) || nfonts < 1) return 0;
    faces fc = { { NULL } };
    for (int i = 0; i < nfonts && i < IE_TEXT_MAX_FONTS; i++)
        if (fonts[i].data) fc.f[i] = tt_open(fonts[i].data, fonts[i].len, fonts[i].index);
    glyph *g = fc.f[0] ? (glyph *)calloc(IE_TEXT_MAX + 1, sizeof *g) : NULL;
    path_pts path = { 0 };
    int count = 0;
    if (g) {
        const bool along = t->path_n > 1 && path_make(t, &path);
        const int n = read_glyphs(t, &fc, g);
        g[n].at = (int)strlen(t->text);
        layout(t, &fc, along ? &path : NULL, g, n);
        int line = 0;
        double line_y = 0;
        for (int i = 0; i <= n && count < cap; i++) {
            const glyph *q = &g[i];
            if (i && fabs(q->y - line_y) > 1e-6) line++;
            line_y = q->y;
            if (!q->shown) continue;
            /* As tall as the character before it, which is the style typing takes. */
            const glyph *s = i && g[i - 1].c != '\n' ? &g[i - 1] : q;
            const ie_text_style *st = &s->st;
            float asc, desc, height;
            tt_metrics(face(&fc, st->font), st->size > 0 ? st->size : t->size, &asc, &desc, &height);
            ie_text_caret *c = &out[count];
            c->at = q->at;
            c->line = line;
            const double wide = q->c == '\n' ? 0 : q->adv;
            if (caret_point(t, along ? &path : NULL, q, 0, -asc, c->top) &&
                caret_point(t, along ? &path : NULL, q, 0, -desc, c->bottom) &&
                caret_point(t, along ? &path : NULL, q, wide, -asc, c->far_top) &&
                caret_point(t, along ? &path : NULL, q, wide, -desc, c->far_bottom))
                count++;
        }
    }
    free(path.p);
    free(path.s);
    free(g);
    for (int i = 0; i < IE_TEXT_MAX_FONTS; i++)
        if (fc.f[i]) tt_close(fc.f[i]);
    return count;
}
