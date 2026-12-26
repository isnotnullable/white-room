/* SPDX-License-Identifier: MIT */
/* Brush, eraser, clone, the retouching brushes (with retouch.c) and flood fill, on pixels or on a layer mask. A stroke
 * can paint several texture channels at once.
 *
 * A stroke keeps a coverage buffer: each dab raises coverage to at least its
 * own value (max, not add), so overlapping dabs keep the brush profile and
 * the stroke opacity is a true limit. The layer is always recomputed from the
 * pixels before the stroke plus the coverage, never painted twice.
 * Paths are smoothed with quadratic Beziers through segment midpoints.
 * Written from first principles. */
#include "ie/ie_platform.h"
#include "retouch.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct before { /* one per document tile and painted layer */
    ie_tile *base;      /* pixels before the stroke, NULL = empty */
    bool used;          /* recorded in the undo transaction */
} before;

typedef struct painted { /* a layer the stroke paints on */
    ie_tile_store *store;
    ie_channel channel;
    uint8_t rgb[3];
    before *tiles; /* NULL in infinite documents */
} painted;

typedef struct touched { /* one per document tile */
    ie_tile *cover;      /* A16 coverage */
    ie_tile *work;       /* for retouch.c, or NULL */
    int x0, y0, x1, y1;  /* dirty rectangle in the tile; x0 >= x1 = clean */
} touched;

typedef struct pt {
    double x, y;
    float p;
} pt;

struct stroke {
    ie_brush brush;
    painted on[IE_CH_COUNT + 1]; /* the active layer comes first */
    int count;                   /* layers in on[] */
    bool covered;                /* the caller supplies the coverage */
    bool mask;                   /* on[0].store is a mask: A8, how much is hidden */
    touched *tiles;
    pt prev, mid; /* last input point, end of the drawn curve */
    pt last_dab;
    double carry;  /* distance travelled since the last dab */
    uint64_t seed; /* for chance() */
    float heading; /* degrees, the way the stroke is going */
    bool waiting;  /* follow: the first dab waits for a direction */
    pt aim;        /* smoothing: the last place the pointer was */
    bool trailing; /* aim is ahead of prev */
    int points;
    double sx, sy;         /* added to every input point */
    double x0, y0, x1, y1; /* input is held inside this */
    space_paint *space;    /* infinite documents, instead of tiles */
    ie_brush_mode mode;    /* brush.mode, but known from the start of a heal */
    float opacity;         /* heal: brush.opacity is that of the preview until the end */
    smudge *finger;
    bool down;                 /* the finger has a patch */
    double bx0, by0, bx1, by1; /* heal: around all dabs */
};

typedef struct paint_ref {
    ie_doc *d;
    stroke *s;
} paint_ref;

static float clamp01(float v) { return v >= 0.0f ? (v > 1.0f ? 1.0f : v) : 0.0f; }

bool ie_doc_in_stroke(const ie_doc *d) { return d->stroke != NULL; }

static void grow(touched *t, int x0, int y0, int x1, int y1) {
    if (t->x0 >= t->x1) {
        t->x0 = x0;
        t->y0 = y0;
        t->x1 = x1;
        t->y1 = y1;
        return;
    }
    if (x0 < t->x0) t->x0 = x0;
    if (y0 < t->y0) t->y0 = y0;
    if (x1 > t->x1) t->x1 = x1;
    if (y1 > t->y1) t->y1 = y1;
}

/* Raise the coverage of [ax,bx) x [ay,by) in the tile whose corner is (ox, oy).
 * `raised` gets the rectangle of what changed, which is much less when the dab
 * before was nearly in the same place; its x0 >= x1 when nothing did. */
static void dab_tile(uint16_t *cov, const dab *b, double ox, double oy, int ax, int ay, int bx, int by, int raised[4]) {
    raised[0] = bx;
    raised[1] = by;
    raised[2] = ax;
    raised[3] = ay;

    for (int y = ay; y < by; y++) {
        const float dy = (float)(oy + y + 0.5 - b->y);
        uint16_t *row = cov + (size_t)y * IE_TILE_SIZE;
        for (int x = ax; x < bx; x++) {
            const float dx = (float)(ox + x + 0.5 - b->x);
            const float q = dx * dx + dy * dy;
            if (q >= b->outer2) continue;
            uint16_t v = b->top;
            if (q > b->inner2) {
                float k = (b->outer - sqrtf(q)) * b->band; /* 0 at the rim */
                k = k * k * (3.0f - 2.0f * k);
                v = (uint16_t)(k * b->peak * 65535.0f + 0.5f);
            }
            if (v <= row[x]) continue;
            row[x] = v;
            if (x < raised[0]) raised[0] = x;
            if (x >= raised[2]) raised[2] = x + 1;
            if (y < raised[1]) raised[1] = y;
            raised[3] = y + 1;
        }
    }
}

/* As dab_tile, for a tip, an oval or a texture. */
static void dab_shaped(uint16_t *cov, const dab *b, double ox, double oy, int ax, int ay, int bx, int by,
                       int raised[4]) {
    const dab_shape *s = b->shape;
    raised[0] = bx;
    raised[1] = by;
    raised[2] = ax;
    raised[3] = ay;
    const float peak = b->peak * 65535.0f;
    const float tw = s->tip ? (float)ie_tip_width(s->tip) : 0.0f, th = s->tip ? (float)ie_tip_height(s->tip) : 0.0f;
    const float big = tw > th ? tw : th;
    const float per_x = s->size > 0 ? big / s->size : 0.0f, per_y = per_x / s->round;

    for (int y = ay; y < by; y++) {
        const float dy = (float)(oy + y + 0.5 - b->y);
        uint16_t *row = cov + (size_t)y * IE_TILE_SIZE;
        for (int x = ax; x < bx; x++) {
            const float dx = (float)(ox + x + 0.5 - b->x);
            if (row[x] >= b->top) continue; /* cannot be raised */
            const float a = dx * s->cos + dy * s->sin, c = dy * s->cos - dx * s->sin;
            float k;
            if (s->tip) {
                const float u = a * per_x + tw * 0.5f, v = c * per_y + th * 0.5f;
                if (u <= -1.0f || v <= -1.0f || u >= tw + 1.0f || v >= th + 1.0f) continue;
                k = ie_tip_sample(s->tip, s->tip_level, u, v, 0);
            } else {
                const float e = c / s->round, r = sqrtf(a * a + e * e);
                if (r >= b->outer) continue;
                k = 1.0f;
                if (r > s->inner) {
                    k = (b->outer - r) * s->band;
                    k = k * k * (3.0f - 2.0f * k);
                }
            }
            if (s->tex && k > 0.0f) {
                const float g = ie_tip_sample(s->tex, s->tex_level, (float)((ox + x + 0.5) * s->tex_x),
                                              (float)((oy + y + 0.5) * s->tex_y), 1);
                k *= 1.0f - s->depth * (1.0f - g);
            }
            const uint16_t v = (uint16_t)(k * peak + 0.5f);
            if (v <= row[x]) continue;
            row[x] = v;
            if (x < raised[0]) raised[0] = x;
            if (x >= raised[2]) raised[2] = x + 1;
            if (y < raised[1]) raised[1] = y;
            raised[3] = y + 1;
        }
    }
}

/* The tiles of one large shaped dab, which are worth sharing out. */
typedef struct dab_part {
    uint16_t *cov;
    touched *t;
    double ox, oy;
    int ax, ay, bx, by;
    int raised[4];
} dab_part;

typedef struct dab_parts {
    const dab *b;
    dab_part *v;
} dab_parts;

static void dab_part_run(void *user, int i) {
    const dab_parts *p = (const dab_parts *)user;
    dab_part *q = &p->v[i];
    dab_shaped(q->cov, p->b, q->ox, q->oy, q->ax, q->ay, q->bx, q->by, q->raised);
}

enum { DAB_PARTS = 64 };

static void note_dab(const stroke *s, const dab_part *q) {
    if (s->mode != IE_BRUSH_PAINT) /* the others change pixels that are covered already, too */
        grow(q->t, q->ax, q->ay, q->bx, q->by);
    else if (q->raised[0] < q->raised[2])
        grow(q->t, q->raised[0], q->raised[1], q->raised[2], q->raised[3]);
}

/* Pixel centres are at +0.5. */
static void dab_bounded(ie_doc *d, stroke *s, const dab *b) {
    /* Compare as double first: the point may be far outside the canvas. */
    const double hx = b->shape ? b->shape->hx : b->outer, hy = b->shape ? b->shape->hy : b->outer;
    double fx0 = floor(b->x - hx), fy0 = floor(b->y - hy);
    double fx1 = ceil(b->x + hx), fy1 = ceil(b->y + hy);
    if (!(fx1 > 0 && fy1 > 0 && fx0 < d->w && fy0 < d->h)) return;
    const int x0 = fx0 > 0 ? (int)fx0 : 0, y0 = fy0 > 0 ? (int)fy0 : 0;
    const int x1 = fx1 < d->w ? (int)fx1 : d->w, y1 = fy1 < d->h ? (int)fy1 : d->h;

    dab_part parts[DAB_PARTS];
    int n = 0;
    const bool shared = b->shape && (x1 - x0) * (y1 - y0) > IE_TILE_PIXELS;
    for (int ty = y0 / IE_TILE_SIZE; ty * IE_TILE_SIZE < y1; ty++) {
        for (int tx = x0 / IE_TILE_SIZE; tx * IE_TILE_SIZE < x1; tx++) {
            touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
            if (!t->cover && !(t->cover = ie_tile_new(IE_FMT_A16))) continue;
            uint16_t *cov = (uint16_t *)(uintptr_t)ie_tile_data(t->cover);
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int ax = x0 > ox ? x0 - ox : 0, ay = y0 > oy ? y0 - oy : 0;
            const int bx = x1 - ox < IE_TILE_SIZE ? x1 - ox : IE_TILE_SIZE;
            const int by = y1 - oy < IE_TILE_SIZE ? y1 - oy : IE_TILE_SIZE;
            dab_part q = { cov, t, ox, oy, ax, ay, bx, by, { 0, 0, 0, 0 } };
            if (shared) {
                parts[n++] = q;
                if (n < DAB_PARTS) continue;
                dab_parts p = { b, parts };
                ie_parallel(n, dab_part_run, &p);
                while (n) note_dab(s, &parts[--n]);
                continue;
            }
            (b->shape ? dab_shaped : dab_tile)(cov, b, ox, oy, ax, ay, bx, by, q.raised);
            note_dab(s, &q);
        }
    }
    if (n) {
        dab_parts p = { b, parts };
        ie_parallel(n, dab_part_run, &p);
        while (n) note_dab(s, &parts[--n]);
    }
}

/* Once for every repeat of the canvas that the dab reaches. */
static void dab_wrap(ie_doc *d, stroke *s, const dab *b) {
    const double hx = b->shape ? b->shape->hx : b->outer, hy = b->shape ? b->shape->hy : b->outer;
    const int ix0 = (int)floor((b->x - hx) / d->w), ix1 = (int)floor((b->x + hx) / d->w);
    const int iy0 = (int)floor((b->y - hy) / d->h), iy1 = (int)floor((b->y + hy) / d->h);
    for (int iy = iy0; iy <= iy1; iy++) {
        for (int ix = ix0; ix <= ix1; ix++) {
            dab c = *b;
            c.x -= (double)ix * d->w;
            c.y -= (double)iy * d->h;
            dab_bounded(d, s, &c);
        }
    }
}

static void dab_infinite(stroke *s, const dab *b) {
    const double hx = b->shape ? b->shape->hx : b->outer, hy = b->shape ? b->shape->hy : b->outer;
    const int x0 = (int)floor(b->x - hx), y0 = (int)floor(b->y - hy);
    const int x1 = (int)ceil(b->x + hx), y1 = (int)ceil(b->y + hy);
    for (int64_t ty = ie_floordiv(y0, IE_TILE_SIZE); ty * IE_TILE_SIZE < y1; ty++) {
        for (int64_t tx = ie_floordiv(x0, IE_TILE_SIZE); tx * IE_TILE_SIZE < x1; tx++) {
            const int ox = (int)tx * IE_TILE_SIZE, oy = (int)ty * IE_TILE_SIZE;
            const int ax = x0 > ox ? x0 - ox : 0, ay = y0 > oy ? y0 - oy : 0;
            const int bx = x1 - ox < IE_TILE_SIZE ? x1 - ox : IE_TILE_SIZE;
            const int by = y1 - oy < IE_TILE_SIZE ? y1 - oy : IE_TILE_SIZE;
            uint16_t *cov = space_paint_cover(s->space, tx, ty, ax, ay, bx, by);
            int raised[4];
            if (cov) (b->shape ? dab_shaped : dab_tile)(cov, b, ox, oy, ax, ay, bx, by, raised);
        }
    }
}

static retouch_host host_for(paint_ref *r);

/* 0..1, the same sequence every time a stroke starts at the same place. */
static float chance(stroke *s) {
    s->seed += 0x9e3779b97f4a7c15u;
    uint64_t z = s->seed;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9u;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebu;
    return (float)((z ^ (z >> 31)) >> 40) * (1.0f / 16777216.0f);
}

/* Fill in what makes this dab other than a plain circle; false if nothing does. */
static bool shape_dab(const ie_doc *d, stroke *s, dab_shape *h, float size, float hardness) {
    const ie_brush *br = &s->brush;
    if (!br->tip && !br->texture && !(br->roundness < 1.0f)) return false;
    memset(h, 0, sizeof *h);
    float degrees = br->angle;
    if (br->follow) degrees += s->heading;
    if (br->angle_jitter > 0) degrees += (chance(s) * 2.0f - 1.0f) * 180.0f * br->angle_jitter;
    const float a = degrees * 0.017453292f;
    h->cos = cosf(a);
    h->sin = sinf(a);
    h->size = size;
    h->round = br->roundness;
    const float r = size * 0.5f;
    float wide = r, high = r * h->round;
    if (br->tip) {
        h->tip = br->tip;
        const int tw = ie_tip_width(br->tip), th = ie_tip_height(br->tip), big = tw > th ? tw : th;
        wide *= (float)tw / (float)big;
        high *= (float)th / (float)big;
        h->tip_level = ie_tip_level(br->tip, (float)big / (size * sqrtf(h->round)));
        h->hx = fabsf(h->cos) * wide + fabsf(h->sin) * high + 1.0f;
        h->hy = fabsf(h->sin) * wide + fabsf(h->cos) * high + 1.0f;
    } else {
        /* One antialiased pixel at least, also across the narrow way. */
        h->inner = r * hardness;
        float most = r - 0.5f / h->round;
        if (most < 0) most = 0;
        if (h->inner > most) h->inner = most;
        const float outer = r + 0.5f;
        h->band = 1.0f / (outer - h->inner);
        wide = outer;
        high = outer * h->round;
        h->hx = sqrtf(h->cos * h->cos * wide * wide + h->sin * h->sin * high * high) + 1.0f;
        h->hy = sqrtf(h->sin * h->sin * wide * wide + h->cos * h->cos * high * high) + 1.0f;
    }
    if (br->texture) {
        const float scale = br->texture_scale;
        h->tex = br->texture;
        h->depth = br->texture_depth;
        h->tex_x = h->tex_y = 1.0f / scale;
        if (d->wrap) { /* a whole number of repeats, so that the edges meet */
            const double w = ie_tip_width(br->texture), t = ie_tip_height(br->texture);
            double nx = floor(d->w / (w * scale) + 0.5), ny = floor(d->h / (t * scale) + 0.5);
            h->tex_x = (float)((nx < 1 ? 1 : nx) * w / d->w);
            h->tex_y = (float)((ny < 1 ? 1 : ny) * t / d->h);
        }
        h->tex_level = ie_tip_level(br->texture, h->tex_x);
    }
    return true;
}

static void stamp(ie_doc *d, stroke *s, pt c) {
    const float pr = clamp01(c.p);
    float size = s->brush.size * (s->brush.pressure_size ? pr : 1.0f);
    float peak = s->brush.pressure_opacity ? pr : 1.0f;
    if (s->brush.size_jitter > 0) size *= 1.0f - s->brush.size_jitter * chance(s);
    if (s->brush.opacity_jitter > 0) peak *= 1.0f - s->brush.opacity_jitter * chance(s);
    if (s->brush.scatter > 0) { /* anywhere in a circle around the point */
        const float far = sqrtf(chance(s)) * s->brush.scatter * size, way = chance(s) * 6.2831853f;
        c.x += far * cosf(way);
        c.y += far * sinf(way);
    }
    if (size < 1.0f) {
        peak *= size * size;
        size = 1.0f;
    } /* thinner than a pixel = fainter */
    if (s->finger) {
        c.x = floor(c.x) + 0.5;
        c.y = floor(c.y) + 0.5;
    } /* whole steps do not blur */
    const float r = size * 0.5f;
    const float outer = r + 0.5f;
    float inner = r * s->brush.hardness;
    if (inner > r - 0.5f) inner = r - 0.5f; /* always one antialiased pixel */
    dab_shape shape;
    const dab b = { c.x,
                    c.y,
                    inner * inner,
                    outer,
                    outer * outer,
                    1.0f / (outer - inner),
                    peak,
                    (uint16_t)lrintf(peak * 65535.0f),
                    shape_dab(d, s, &shape, size, s->brush.hardness) ? &shape : NULL };
    if (b.top == 0) return;
    if (s->mode == IE_BRUSH_HEAL) {
        if (b.x - outer < s->bx0) s->bx0 = b.x - outer;
        if (b.y - outer < s->by0) s->by0 = b.y - outer;
        if (b.x + outer > s->bx1) s->bx1 = b.x + outer;
        if (b.y + outer > s->by1) s->by1 = b.y + outer;
    }
    if (s->finger) {
        paint_ref ref = { d, s };
        const retouch_host h = host_for(&ref);
        const bool first = !s->down;
        s->down = smudge_dab(&h, s->finger, &b) || s->down;
        if (first) return; /* so far it only touches the picture */
    }
    if (s->space)
        dab_infinite(s, &b);
    else if (d->wrap)
        dab_wrap(d, s, &b);
    else
        dab_bounded(d, s, &b);
}

/* How much is hidden where paint of this colour ends up: light shows, dark hides. */
static float hides(const uint8_t rgb[3]) { return 255.0f - (0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2]); }

/* Pixels with more than 8 bits: s, premultiplied and linear, over b with weight a. */
static void mix_deep(ie_format fmt, ie_channel ch, uint8_t *o, const uint8_t *b, const float s[4], float a) {
    float v[4];
    ie_channel_load(ch, fmt, v, b, 1);
    const float keep = 1.0f - s[3] * a;
    for (int c = 0; c < 4; c++) v[c] = s[c] * a + v[c] * keep;
    ie_channel_store(ch, fmt, o, v, 1);
}

static void erase_deep(ie_format fmt, uint8_t *o, const uint8_t *b, float a) {
    if (fmt == IE_FMT_RGBA32F) {
        float f[4];
        memcpy(f, b, 16);
        f[3] *= 1.0f - a;
        if (!(f[3] > 0.0f)) memset(f, 0, 16);
        memcpy(o, f, 16);
        return;
    }
    uint16_t q[4];
    memcpy(q, b, 8);
    q[3] = (uint16_t)lrintf((float)q[3] * (1.0f - a));
    if (!q[3]) memset(q, 0, 8);
    memcpy(o, q, 8);
}

void paint_blend(const paint_in *in, uint8_t *out, const uint8_t *base, int x0, int y0, int x1, int y1) {
    const ie_brush *br = in->brush;
    if (br->mode) {
        retouch_blend(in, out, base, x0, y0, x1, y1);
        return;
    }
    const float *lin = ie_srgb8_to_linear_table();
    const uint8_t *enc = ie_linear_to_srgb8_table();
    float cr = lin[br->rgb[0]], cg = lin[br->rgb[1]], cb = lin[br->rgb[2]];
    float to_hide = br->erase ? 255.0f : hides(br->rgb);
    const float scale = br->opacity / 65535.0f;
    const bool deep = in->fmt != IE_FMT_RGBA8;
    const size_t bpp = ie_format_bpp(in->fmt);
    float ink[4] = { cr, cg, cb, 1.0f };
    for (int y = y0; y < y1; y++) {
        const size_t row = (size_t)(in->cy + (y >> in->k)) * IE_TILE_SIZE + (size_t)in->cx;
        for (int x = x0; x < x1; x++) {
            const size_t c = row + (size_t)(x >> in->k), i = (size_t)y * IE_TILE_SIZE + (size_t)x;
            if (in->cov[c] == 0) continue;
            float a = (float)in->cov[c] * scale;
            if (in->sel) a *= (float)in->sel[i] / 255.0f;
            if (deep) {
                uint8_t *o = out + i * bpp;
                const uint8_t *b = base + i * bpp;
                if (in->colour)
                    ie_channel_load(IE_CH_COLOUR, in->fmt, ink, in->colour + (in->own_colour ? i : c) * bpp, 1);
                if (br->erase)
                    erase_deep(in->fmt, o, b, a);
                else if (a * ink[3] == 0.0f)
                    memcpy(o, b, bpp);
                else
                    mix_deep(in->fmt, IE_CH_COLOUR, o, b, ink, a);
                continue;
            }
            if (in->colour) {
                const uint8_t *p = in->colour + (in->own_colour ? i : c) * 4;
                a *= (float)p[3] / 255.0f;
                if (in->mask)
                    to_hide = hides(p);
                else {
                    cr = lin[p[0]];
                    cg = lin[p[1]];
                    cb = lin[p[2]];
                }
            }
            if (in->mask) {
                out[i] = (uint8_t)lrintf((float)base[i] + (to_hide - (float)base[i]) * a);
                continue;
            }
            uint8_t *o = out + i * 4;
            const uint8_t *b = base + i * 4;
            const float ab = (float)b[3] / 255.0f;
            if (br->erase) {
                o[3] = (uint8_t)lrintf((float)b[3] * (1.0f - a));
                if (o[3])
                    memcpy(o, b, 3);
                else
                    memset(o, 0, 3);
                continue;
            }
            const float kb = ab * (1.0f - a), ao = a + kb;
            const uint8_t oa = (uint8_t)lrintf(ao * 255.0f);
            if (oa == 0 || a == 0.0f) {
                memcpy(o, b, 4);
                continue;
            }
            const float inv = 65535.0f / ao;
            o[0] = enc[(int)fminf((cr * a + lin[b[0]] * kb) * inv + 0.5f, 65535.0f)];
            o[1] = enc[(int)fminf((cg * a + lin[b[1]] * kb) * inv + 0.5f, 65535.0f)];
            o[2] = enc[(int)fminf((cb * a + lin[b[2]] * kb) * inv + 0.5f, 65535.0f)];
            o[3] = oa;
        }
    }
}

/* The pixels before the stroke, wherever they are now. */
static const uint8_t *before_tile(const ie_doc *d, const painted *on, int64_t tx, int64_t ty) {
    const ie_tile *t;
    if (tx >= 0 && ty >= 0 && tx < d->nx && ty < d->ny && on->tiles[ty * d->nx + tx].used)
        t = on->tiles[ty * d->nx + tx].base;
    else
        t = ie_tile_store_get(on->store, ie_key(0, tx, ty));
    return t ? (const uint8_t *)ie_tile_data(t) : NULL;
}

/* ---- what retouch.c needs ---- */

void doc_grey_out(uint8_t *px) {
    for (size_t i = IE_TILE_PIXELS; i-- > 0;) {
        const uint8_t v = px[i];
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = v;
        px[i * 4 + 3] = 255;
    }
}

static uint8_t *work_tile(void *user, int64_t tx, int64_t ty) {
    const paint_ref *r = (const paint_ref *)user;
    if (r->s->space) return space_paint_work(r->s->space, tx, ty);
    touched *t = &r->s->tiles[ty * r->d->nx + tx];
    if (!t->work) {
        const ie_format fmt = r->s->mask ? IE_FMT_RGBA8 : ie_tile_store_format(r->s->on[0].store);
        if (!(t->work = ie_tile_new(fmt))) return NULL;
        uint8_t *o = (uint8_t *)(uintptr_t)ie_tile_data(t->work);
        const uint8_t *was = before_tile(r->d, &r->s->on[0], tx, ty);
        const size_t n = IE_TILE_PIXELS * (r->s->mask ? 1 : ie_format_bpp(fmt));
        if (was)
            memcpy(o, was, n);
        else
            memset(o, 0, n);
        if (r->s->mask) doc_grey_out(o);
    }
    return (uint8_t *)(uintptr_t)ie_tile_data(t->work);
}

static const uint8_t *source_tile(void *user, int64_t tx, int64_t ty, uint8_t *buf) {
    const paint_ref *r = (const paint_ref *)user;
    return r->s->space ? space_paint_before(r->s->space, tx, ty, buf) : before_tile(r->d, &r->s->on[0], tx, ty);
}

static void covered_tile(void *user, int64_t tx, int64_t ty, uint8_t *in) {
    const paint_ref *r = (const paint_ref *)user;
    if (r->s->space) {
        space_paint_covered(r->s->space, tx, ty, in);
        return;
    }
    const touched *t = &r->s->tiles[ty * r->d->nx + tx];
    const uint8_t *sel = r->d->sel ? doc_sel_tile(r->d, tx, ty) : NULL;
    if (!t->cover || (r->d->sel && !sel)) return;
    const uint16_t *cov = (const uint16_t *)ie_tile_data(t->cover);
    for (int i = 0; i < IE_TILE_PIXELS; i++) in[i] = cov[i] && (!sel || sel[i]);
}

static retouch_host host_for(paint_ref *r) {
    const stroke *s = r->s;
    const retouch_host h = { r,
                             r->d->space ? 0 : r->d->w,
                             r->d->space ? 0 : r->d->h,
                             r->d->wrap,
                             s->mask ? IE_FMT_RGBA8 : ie_tile_store_format(s->on[0].store),
                             s->mask ? IE_CH_TEXTURE1 : s->on[0].channel, /* a mask holds plain numbers */
                             work_tile,
                             source_tile,
                             covered_tile };
    return h;
}

static bool only_tones(ie_brush_mode m) { return m == IE_BRUSH_DODGE || m == IE_BRUSH_BURN; }

/* One layer inside a dirty rectangle of one tile: what its pieces of work share. */
typedef struct tile_job {
    const ie_doc *d;
    const stroke *s;
    const painted *on;
    const uint8_t *sel;
    const uint16_t *cov;
    uint8_t *out;
    const uint8_t *base; /* before the stroke, NULL = empty */
    paint_in in;         /* for retouch_blend */
    bool retouch;
    int tx, ty;
    int x0, y0, x1, y1;
} tile_job;

enum { BAND = 16 }; /* rows per piece of work */

static void paint_band(const tile_job *j, int band) {
    const int y0 = j->y0 + band * BAND, y1 = y0 + BAND < j->y1 ? y0 + BAND : j->y1;
    if (j->retouch) {
        retouch_blend(&j->in, j->out, j->base, j->x0, y0, j->x1, y1);
        return;
    }
    const ie_doc *d = j->d;
    const stroke *s = j->s;
    const painted *on = j->on;
    const uint8_t *sel = j->sel, *base = j->base;
    const uint16_t *cov = j->cov;
    uint8_t *out = j->out;
    const int tx = j->tx, ty = j->ty;
    const float *lin = ie_channel_decode_table(on->channel);
    const uint8_t *enc = ie_channel_encode_table(on->channel);
    const float cr = lin[on->rgb[0]], cg = lin[on->rgb[1]], cb = lin[on->rgb[2]];
    const float scale = s->brush.opacity / 65535.0f;
    const float to_hide = s->brush.erase ? 255.0f : hides(on->rgb);
    const bool clone = s->brush.clone && on == &s->on[0]; /* the others get their own colour */
    int64_t from_tx = INT64_MIN, from_ty = 0;             /* clone: the tile `from` belongs to */
    const uint8_t *from = NULL;
    const ie_format fmt = ie_tile_store_format(on->store);
    const bool deep = !s->mask && fmt != IE_FMT_RGBA8;
    const size_t bpp = ie_format_bpp(fmt);
    static const uint8_t clear[PX_MOST] = { 0 };
    for (int y = y0; y < y1; y++) {
        for (int x = j->x0; x < j->x1; x++) {
            const size_t i = (size_t)y * IE_TILE_SIZE + (size_t)x;
            if (cov[i] == 0) continue;
            const float a = (float)cov[i] * scale * (sel ? (float)sel[i] / 255.0f : 1.0f);
            if (s->mask) {
                const float v = base ? base[i] : 0.0f;
                out[i] = (uint8_t)lrintf(v + (to_hide - v) * a);
                continue;
            }
            uint8_t *o = out + i * bpp;
            const uint8_t *b = base ? base + i * bpp : clear;
            if (deep && s->brush.erase) {
                erase_deep(fmt, o, b, a);
                continue;
            }
            const float ab = (float)b[3] / 255.0f;
            if (s->brush.erase) {
                o[3] = (uint8_t)lrintf((float)b[3] * (1.0f - a));
                if (o[3])
                    memcpy(o, b, 3);
                else
                    memset(o, 0, 3);
                continue;
            }
            float pr = cr, pg = cg, pb = cb, pa = a;
            if (clone) {
                int64_t sx = (int64_t)tx * IE_TILE_SIZE + x + s->brush.clone_dx;
                int64_t sy = (int64_t)ty * IE_TILE_SIZE + y + s->brush.clone_dy;
                if (d->wrap) {
                    sx = ie_floormod(sx, d->w);
                    sy = ie_floormod(sy, d->h);
                }
                const int64_t qx = ie_floordiv(sx, IE_TILE_SIZE), qy = ie_floordiv(sy, IE_TILE_SIZE);
                if (qx != from_tx || qy != from_ty) {
                    from = before_tile(d, on, qx, qy);
                    from_tx = qx;
                    from_ty = qy;
                }
                const uint8_t *c =
                    from ? from + ((sy - qy * IE_TILE_SIZE) * IE_TILE_SIZE + (sx - qx * IE_TILE_SIZE)) * bpp : NULL;
                if (!c || !px_filled(c, bpp)) {
                    memcpy(o, b, bpp);
                    continue;
                }
                if (deep) {
                    float ink[4];
                    ie_channel_load(on->channel, fmt, ink, c, 1);
                    mix_deep(fmt, on->channel, o, b, ink, a);
                    continue;
                }
                pr = lin[c[0]];
                pg = lin[c[1]];
                pb = lin[c[2]];
                pa = a * (float)c[3] / 255.0f;
            }
            if (deep) {
                const float ink[4] = { cr, cg, cb, 1.0f };
                mix_deep(fmt, on->channel, o, b, ink, a);
                continue;
            }
            const float kb = ab * (1.0f - pa), ao = pa + kb;
            const uint8_t oa = (uint8_t)lrintf(ao * 255.0f);
            if (oa == 0) {
                memcpy(o, b, 4);
                continue;
            }
            const float inv = 65535.0f / ao;
            o[0] = enc[(int)fminf((pr * pa + lin[b[0]] * kb) * inv + 0.5f, 65535.0f)];
            o[1] = enc[(int)fminf((pg * pa + lin[b[1]] * kb) * inv + 0.5f, 65535.0f)];
            o[2] = enc[(int)fminf((pb * pa + lin[b[2]] * kb) * inv + 0.5f, 65535.0f)];
            o[3] = oa;
        }
    }
}

/* The work of one dab or of many, gathered first and then done in one go. */
typedef struct tile_queue {
    tile_job *v;
    int *first; /* [n + 1]: the first band of each job */
    int n, cap;
} tile_queue;

static void queue_band(void *user, int i) {
    const tile_queue *q = (const tile_queue *)user;
    int lo = 0, hi = q->n - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (q->first[mid] <= i)
            lo = mid;
        else
            hi = mid - 1;
    }
    paint_band(&q->v[lo], i - q->first[lo]);
}

static void queue_add(tile_queue *q, const tile_job *j) {
    const int bands = (j->y1 - j->y0 + BAND - 1) / BAND;
    if (q->n == q->cap) {
        const int cap = q->cap ? q->cap * 2 : 32;
        tile_job *v = (tile_job *)realloc(q->v, (size_t)cap * sizeof *v);
        if (v) q->v = v;
        int *first = (int *)realloc(q->first, (size_t)(cap + 1) * sizeof *first);
        if (first) q->first = first;
        if (!v || !first) { /* no memory for the list: do it now */
            for (int i = 0; i < bands; i++) paint_band(j, i);
            return;
        }
        q->cap = cap;
    }
    if (!q->n) q->first[0] = 0;
    q->v[q->n] = *j;
    q->first[q->n + 1] = q->first[q->n] + bands;
    q->n++;
}

/* Get one layer ready inside a dirty rectangle of one tile: everything that
 * changes what the document holds, so that only the pixels are left to make. */
static void resolve_tile(ie_doc *d, const stroke *s, painted *on, const touched *t, const uint8_t *sel, int tx, int ty,
                         tile_queue *q) {
    const ie_tile_key k = ie_key(0, tx, ty);
    const uint16_t *cov = (const uint16_t *)ie_tile_data(t->cover);
    before *was = &on->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
    if (!was->used) {
        const ie_tile *cur = ie_tile_store_get(on->store, k);
        bool any = false;
        for (int y = t->y0; y < t->y1 && !any; y++)
            for (int x = t->x0; x < t->x1 && !any; x++) any = cov[y * IE_TILE_SIZE + x] != 0;
        const bool needs = s->brush.erase || only_tones(s->brush.mode); /* something to work on */
        if (!any || (!cur && needs && !s->mask)) return;                /* nothing changes here */
        ie_tile *base = ie_tile_ref((ie_tile *)(uintptr_t)cur);
        if (!ie_undo_write_tile(d->undo, on->store, k)) {
            ie_tile_unref(base);
            return;
        }
        was->base = base;
        was->used = true;
    }
    uint8_t *out = (uint8_t *)ie_tile_store_write(on->store, k);
    if (!out) return;
    const uint8_t *base = was->base ? (const uint8_t *)ie_tile_data(was->base) : NULL;
    tile_job j = { .d = d,
                   .s = s,
                   .on = on,
                   .sel = sel,
                   .cov = cov,
                   .out = out,
                   .base = base,
                   .tx = tx,
                   .ty = ty,
                   .x0 = t->x0,
                   .y0 = t->y0,
                   .x1 = t->x1,
                   .y1 = t->y1 };
    (void)ie_channel_decode_table(on->channel); /* made on first use, which must not be in several threads */
    (void)ie_channel_encode_table(on->channel);
    if (s->brush.mode) {
        static const float EMPTY[IE_TILE_PIXELS * 4];
        const paint_in in = { &s->brush,
                              s->mask,
                              cov,
                              0,
                              0,
                              0,
                              t->work ? (const uint8_t *)ie_tile_data(t->work) : NULL,
                              false,
                              sel,
                              s->mask ? IE_FMT_RGBA8 : ie_tile_store_format(on->store),
                              on->channel };
        if (!only_tones(s->brush.mode) && !in.colour) return;
        j.in = in;
        j.retouch = true;
        if (!base) j.base = (const uint8_t *)EMPTY;
    }
    queue_add(q, &j);
}

/* Recompute every painted layer inside each dirty rectangle. */
static void resolve(ie_doc *d, stroke *s) {
    if (s->space) {
        space_paint_resolve(s->space, &s->brush);
        return;
    }
    tile_queue q = { 0 };
    for (int ty = 0; ty < d->ny; ty++) {
        for (int tx = 0; tx < d->nx; tx++) {
            touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
            if (t->x0 >= t->x1) continue;
            const uint8_t *sel = d->sel ? doc_sel_tile(d, tx, ty) : NULL;
            if (!d->sel || sel) { /* else nothing is selected here */
                for (int i = 0; i < s->count; i++) resolve_tile(d, s, &s->on[i], t, sel, tx, ty, &q);
                const tile_part p = { (int16_t)t->x0, (int16_t)t->y0, (int16_t)t->x1, (int16_t)t->y1 };
                doc_invalidate_part(d, tx, ty, p);
            }
            t->x0 = t->x1 = 0;
        }
    }
    if (q.n) ie_parallel(q.first[q.n], queue_band, &q);
    free(q.v);
    free(q.first);
}

static double dab_spacing(const stroke *s, float p) {
    double size = s->brush.size * (s->brush.pressure_size ? clamp01(p) : 1.0f);
    double gap = size * s->brush.spacing;
    if (s->finger) {
        gap = size / 32.0;
        if (gap < 1.0) gap = 1.0;
    }
    return gap > 0.5 ? gap : 0.5;
}

/* Walk a straight piece from last_dab's track end to `to`, placing dabs. */
static void walk(ie_doc *d, stroke *s, pt from, pt to) {
    const double dx = to.x - from.x, dy = to.y - from.y;
    const double len = sqrt(dx * dx + dy * dy);
    double at = 0.0;
    while (len > 0.0) {
        double step = dab_spacing(s, s->last_dab.p) - s->carry;
        if (step < 0.0) step = 0.0;
        if (at + step > len) break;
        at += step;
        const double f = at / len;
        pt c = { from.x + dx * f, from.y + dy * f, from.p + (to.p - from.p) * (float)f };
        if (s->brush.follow) {
            s->heading = (float)(atan2(dy, dx) * 57.29577951308232);
            if (s->waiting) {
                s->waiting = false;
                stamp(d, s, s->last_dab);
            }
        }
        stamp(d, s, c);
        s->last_dab = c;
        s->carry = 0.0;
    }
    s->carry += len - at;
}

static void curve(ie_doc *d, stroke *s, pt a, pt ctrl, pt b) {
    const double len = hypot(ctrl.x - a.x, ctrl.y - a.y) + hypot(b.x - ctrl.x, b.y - ctrl.y);
    int n = (int)(len / 4.0) + 1;
    if (n > 64) n = 64;
    pt prev = a;
    for (int i = 1; i <= n; i++) {
        const double t = (double)i / n, u = 1.0 - t;
        pt q = { u * u * a.x + 2 * u * t * ctrl.x + t * t * b.x, u * u * a.y + 2 * u * t * ctrl.y + t * t * b.y,
                 (float)(u * u * a.p + 2 * u * t * ctrl.p + t * t * b.p) };
        walk(d, s, prev, q);
        prev = q;
    }
}

/* Input far outside the canvas adds nothing but would cost time. */
static void set_limits(const ie_doc *d, stroke *s, double x, double y) {
    const double m = 2.0 * s->brush.size + 4096.0;
    s->x0 = s->y0 = -m;
    s->x1 = d->w + m;
    s->y1 = d->h + m;
    if (!d->wrap && !d->space) return;
    /* No outside here, so stay within reach of the first point. In a wrapped
     * canvas start in the repeat that begins at 0, 0. */
    if (!(fabs(x) < 1e9)) x = 0.0;
    if (!(fabs(y) < 1e9)) y = 0.0;
    if (d->wrap) {
        s->sx = -floor(x / d->w) * d->w;
        s->sy = -floor(y / d->h) * d->h;
        x += s->sx;
        y += s->sy;
    }
    s->x0 = x - 65536.0;
    s->y0 = y - 65536.0;
    s->x1 = x + 65536.0;
    s->y1 = y + 65536.0;
}

static pt limit(const stroke *s, double x, double y, float p) {
    pt c = { x + s->sx, y + s->sy, p };
    if (!(c.x > s->x0)) c.x = s->x0; /* also catches NaN */
    if (!(c.y > s->y0)) c.y = s->y0;
    if (c.x > s->x1) c.x = s->x1;
    if (c.y > s->y1) c.y = s->y1;
    return c;
}

static void free_stroke(ie_doc *d, stroke *s) {
    const size_t n = (size_t)d->nx * (size_t)d->ny;
    for (int l = 0; l < s->count; l++) {
        for (size_t i = 0; s->on[l].tiles && i < n; i++) ie_tile_unref(s->on[l].tiles[i].base);
        free(s->on[l].tiles);
    }
    for (size_t i = 0; s->tiles && i < n; i++) {
        ie_tile_unref(s->tiles[i].cover);
        ie_tile_unref(s->tiles[i].work);
    }
    free(s->tiles);
    space_paint_free(s->space);
    smudge_free(s->finger);
    ie_tip_unref((ie_tip *)(uintptr_t)s->brush.tip);
    ie_tip_unref((ie_tip *)(uintptr_t)s->brush.texture);
    free(s);
}

static bool add_target(ie_doc *d, stroke *s, int layer, ie_tile_store *store, const uint8_t rgb[3]) {
    for (int i = 0; i < s->count; i++)
        if (s->on[i].store == store) return true;
    painted *on = &s->on[s->count];
    if (!d->space && !(on->tiles = (before *)calloc((size_t)d->nx * (size_t)d->ny, sizeof(before)))) return false;
    on->store = store;
    on->channel = ie_doc_layer_channel(d, layer);
    if (s->mask)
        memcpy(on->rgb, rgb, 3);
    else
        doc_rgb_in(d, on->channel, on->rgb, rgb);
    if (!s->count) memcpy(s->brush.rgb, on->rgb, 3);
    s->count++;
    return true;
}

static bool open_stroke(ie_doc *d, const ie_brush *b, double x, double y, const char *label) {
    const int also = d->nalso;
    d->nalso = 0;
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    ie_target what;
    layer_px *px = doc_target_px(d, &what);
    const bool heal = b->mode == IE_BRUSH_HEAL;
    if (!px || ((b->clone || heal) && what != IE_TARGET_PIXELS)) return false;
    stroke *s = (stroke *)calloc(1, sizeof *s);
    if (!s) return false;
    s->brush = *b;
    s->brush.size = b->size >= 1.0f ? (b->size > 4096.0f ? 4096.0f : b->size) : 1.0f;
    s->brush.hardness = clamp01(b->hardness);
    s->brush.opacity = clamp01(b->opacity);
    ie_brush *const br = &s->brush;
    /* Smudge and heal stay as they are. */
    if (b->mode == IE_BRUSH_SMUDGE || heal) {
        br->tip = br->texture = NULL;
        br->spacing = br->roundness = br->scatter = 0;
        br->size_jitter = br->angle_jitter = br->opacity_jitter = 0;
        br->follow = false;
    }
    br->spacing = br->spacing > 0 ? (br->spacing < 0.01f ? 0.01f : br->spacing > 10 ? 10 : br->spacing) : 0.05f;
    br->roundness = br->roundness > 0 && br->roundness < 1 ? (br->roundness < 0.05f ? 0.05f : br->roundness) : 1;
    br->angle = fabsf(br->angle) <= 3600 ? br->angle : 0;
    br->scatter = br->scatter > 0 ? (br->scatter > 10 ? 10 : br->scatter) : 0;
    br->size_jitter = clamp01(br->size_jitter);
    br->angle_jitter = clamp01(br->angle_jitter);
    br->opacity_jitter = clamp01(br->opacity_jitter);
    br->texture_depth = clamp01(br->texture_depth);
    if (!(br->texture_depth > 0)) br->texture = NULL;
    br->texture_scale = br->texture_scale > 0 ? (br->texture_scale < 0.05f ? 0.05f
                                                 : br->texture_scale > 64  ? 64
                                                                           : br->texture_scale)
                                              : 1;
    br->smoothing = br->smoothing > 0 ? (br->smoothing > 4096 ? 4096 : br->smoothing) : 0;
    s->mode = b->mode;
    s->opacity = s->brush.opacity;
    s->bx0 = s->by0 = INFINITY;
    s->bx1 = s->by1 = -INFINITY;
    if (b->mode) s->brush.erase = false;
    if (b->mode && !heal) s->brush.clone = false;
    if (heal) { /* a copy or a mark, until the stroke ends */
        s->brush.mode = IE_BRUSH_PAINT;
        if (!b->clone) s->brush.opacity = 0.45f;
    }
    if (b->mode == IE_BRUSH_SMUDGE) {
        if (s->brush.size > SMUDGE_MAX_SIZE) s->brush.size = SMUDGE_MAX_SIZE;
        if (!(s->finger = smudge_new(s->brush.size, s->brush.opacity))) {
            free(s);
            return false;
        }
    }
    if (s->brush.erase) s->brush.clone = false;
    s->mask = what == IE_TARGET_MASK;
    if (d->space)
        s->space = space_paint_new(d, px, s->brush.clone || heal || s->finger);
    else
        s->tiles = (touched *)calloc((size_t)d->nx * (size_t)d->ny, sizeof(touched));
    bool ok = (s->tiles || s->space) && add_target(d, s, d->list.active, px->store, b->rgb);
    if (s->space && s->finger) space_paint_works(s->space);
    for (int i = 0; ok && i < also && !s->mode && !s->mask && !d->space; i++) {
        const int l = d->also[i].layer;
        if (l >= 0 && l < d->list.count && d->list.items[l].kind == IE_LAYER_RASTER)
            ok = add_target(d, s, l, d->list.items[l].px->store, d->also[i].rgb);
    }
    if (!ok) {
        br->tip = br->texture = NULL; /* not held yet */
        free_stroke(d, s);
        return false;
    }
    set_limits(d, s, x, y);
    d->stroke = s;
    (void)ie_tip_ref((ie_tip *)(uintptr_t)br->tip);
    (void)ie_tip_ref((ie_tip *)(uintptr_t)br->texture);
    static const char *const NAMES[] = { NULL, "Dodge", "Burn", "Smudge", "Heal" };
    ie_undo_begin(d->undo, s->mode          ? NAMES[s->mode]
                           : s->mask        ? "Paint mask"
                           : label          ? label
                           : b->erase       ? "Erase"
                           : s->brush.clone ? "Clone"
                                            : "Brush stroke");
    return true;
}

void ie_doc_stroke_also(ie_doc *d, const ie_stroke_target *t, int count) {
    if (count < 0) count = 0;
    if (count > IE_CH_COUNT) count = IE_CH_COUNT;
    if (count) memcpy(d->also, t, (size_t)count * sizeof *t);
    d->nalso = count;
}

bool ie_doc_stroke_begin(ie_doc *d, const ie_brush *b, double x, double y, float pressure) {
    if (!open_stroke(d, b, x, y, NULL)) return false;
    stroke *s = d->stroke;
    s->prev = s->mid = s->last_dab = s->aim = limit(s, x, y, pressure);
    s->points = 1;
    uint64_t at[2];
    memcpy(&at[0], &s->prev.x, sizeof at[0]);
    memcpy(&at[1], &s->prev.y, sizeof at[1]);
    s->seed = at[0] * 0x9e3779b97f4a7c15u ^ at[1];
    s->waiting = s->brush.follow;
    if (!s->waiting) stamp(d, s, s->prev);
    resolve(d, s);
    return true;
}

bool ie_doc_cover_begin(ie_doc *d, const ie_brush *b, const char *label) {
    if (doc_unfit(d) || b->clone || b->mode || !open_stroke(d, b, 0, 0, label)) return false;
    d->stroke->covered = true;
    return true;
}

void ie_doc_cover_span(ie_doc *d, int x, int y, int n, const uint16_t *cover) {
    stroke *s = d->stroke;
    if (!s || !s->covered || y < 0 || y >= d->h) return;
    if (x < 0) {
        cover -= x;
        n += x;
        x = 0;
    }
    if (n > d->w - x) n = d->w - x;
    while (n > 0) {
        const int tx = x / IE_TILE_SIZE, ty = y / IE_TILE_SIZE, lx = x % IE_TILE_SIZE, ly = y % IE_TILE_SIZE;
        const int run = n < IE_TILE_SIZE - lx ? n : IE_TILE_SIZE - lx;
        touched *t = &s->tiles[(size_t)ty * (size_t)d->nx + (size_t)tx];
        if (t->cover || (t->cover = ie_tile_new(IE_FMT_A16))) {
            uint16_t *row = (uint16_t *)(uintptr_t)ie_tile_data(t->cover) + (size_t)ly * IE_TILE_SIZE + (size_t)lx;
            for (int i = 0; i < run; i++)
                if (cover[i] > row[i]) row[i] = cover[i];
            grow(t, lx, ly, lx + run, ly + 1);
        }
        x += run;
        cover += run;
        n -= run;
    }
}

void ie_doc_cover_flush(ie_doc *d) {
    if (d->stroke && d->stroke->covered) resolve(d, d->stroke);
}

void ie_doc_stroke_to(ie_doc *d, double x, double y, float pressure) {
    ie_doc_stroke_add(d, x, y, pressure);
    ie_doc_stroke_flush(d);
}

void ie_doc_stroke_flush(ie_doc *d) {
    if (d->stroke && !d->stroke->covered) resolve(d, d->stroke);
}

void ie_doc_stroke_add(ie_doc *d, double x, double y, float pressure) {
    stroke *s = d->stroke;
    if (!s || s->covered) return;
    pt c = limit(s, x, y, pressure);
    if (s->brush.smoothing > 0) { /* pulled along on a string */
        const double dx = c.x - s->prev.x, dy = c.y - s->prev.y, len = hypot(dx, dy);
        s->aim = c;
        s->trailing = len > 0;
        if (len <= s->brush.smoothing) return;
        const double f = (len - s->brush.smoothing) / len;
        c.x = s->prev.x + dx * f;
        c.y = s->prev.y + dy * f;
    }
    if (c.x == s->prev.x && c.y == s->prev.y) return;
    const pt m = { (s->prev.x + c.x) * 0.5, (s->prev.y + c.y) * 0.5, (s->prev.p + c.p) * 0.5f };
    curve(d, s, s->mid, s->prev, m);
    s->mid = m;
    s->prev = c;
    s->points++;
}

bool doc_stroke_changes(const ie_doc *d, const layer_px *p) {
    for (int l = 0; p && d->stroke && l < d->stroke->count; l++)
        if (d->stroke->on[l].store == p->store) return true;
    return false;
}

void doc_stroke_free(ie_doc *d) {
    if (d->stroke) free_stroke(d, d->stroke);
    d->stroke = NULL;
}

/* The stroke says where; now replace what it covers. */
static bool heal(ie_doc *d, stroke *s) {
    paint_ref r = { d, s };
    if (!(s->bx0 < s->bx1)) return true;
    if (s->space) space_paint_works(s->space);
    const retouch_host h = host_for(&r);
    if (!heal_area(&h, (int)floor(s->bx0), (int)floor(s->by0), (int)ceil(s->bx1), (int)ceil(s->by1), s->brush.size,
                   s->brush.clone, s->brush.clone_dx, s->brush.clone_dy))
        return false;
    s->brush.mode = IE_BRUSH_HEAL;
    s->brush.opacity = s->opacity;
    for (size_t i = 0; !s->space && i < (size_t)d->nx * (size_t)d->ny; i++) {
        touched *t = &s->tiles[i];
        if (!t->cover) continue;
        if (!work_tile(&r, (int64_t)i % d->nx, (int64_t)i / d->nx)) return false;
        grow(t, 0, 0, IE_TILE_SIZE, IE_TILE_SIZE);
    }
    resolve(d, s);
    return true;
}

bool ie_doc_stroke_end(ie_doc *d) {
    stroke *s = d->stroke;
    if (!s) return true;
    if (s->covered) resolve(d, s);
    if (s->trailing) { /* catch up with the pointer */
        const float string = s->brush.smoothing;
        s->brush.smoothing = 0;
        const pt aim = s->aim;
        ie_doc_stroke_add(d, aim.x - s->sx, aim.y - s->sy, aim.p);
        s->brush.smoothing = string;
    }
    if (s->points > 1) {
        walk(d, s, s->mid, s->prev);
        s->waiting = false;
        stamp(d, s, s->prev);
        resolve(d, s);
    } else if (s->waiting) { /* a click: there was no direction */
        stamp(d, s, s->prev);
        resolve(d, s);
    }
    if (s->mode == IE_BRUSH_HEAL && !heal(d, s)) {
        ie_doc_stroke_cancel(d);
        return false;
    }
    doc_stroke_free(d);
    doc_filters_stroke_done(d);
    ie_undo_end(d->undo);
    return true;
}

void ie_doc_stroke_cancel(ie_doc *d) {
    if (!d->stroke) return;
    doc_stroke_free(d);
    ie_undo_cancel(d->undo);
    doc_filters_stroke_done(d);
}

/* ---- flood fill ---- */

typedef struct span {
    int x0, x1, y;
} span; /* [x0, x1) */
typedef struct span_stack {
    span *v;
    size_t n, cap;
    bool failed;
} span_stack;

static void push(span_stack *st, int x0, int x1, int y) {
    if (st->n == st->cap) {
        size_t cap = st->cap ? st->cap * 2 : 1024;
        span *v = (span *)realloc(st->v, cap * sizeof *v);
        if (!v) {
            st->failed = true;
            return;
        }
        st->v = v;
        st->cap = cap;
    }
    st->v[st->n++] = (span){ x0, x1, y };
}

bool doc_similar(const uint8_t *a, const uint8_t *b, int tol) {
    if (a[3] == 0 && b[3] == 0) return true; /* colour of clear pixels is meaningless */
    for (int c = 0; c < 4; c++)
        if (abs((int)a[c] - (int)b[c]) > tol) return false;
    return true;
}

bool doc_flood(int w, int h, const uint8_t *img, int x, int y, int tolerance, bool wrap, uint8_t *hit) {
    const size_t W = (size_t)w;
    span_stack st;
    memset(&st, 0, sizeof st);
    uint8_t seed[4];
    memcpy(seed, img + ((size_t)y * W + (size_t)x) * 4, 4);
#define OPEN(px, py)                                                                                                   \
    (!hit[(size_t)(py) * W + (size_t)(px)] && doc_similar(img + ((size_t)(py) * W + (size_t)(px)) * 4, seed, tolerance))
    /* Scanline fill: each popped range is searched for unfilled runs, each
     * run is extended both ways and its neighbours above and below queued. */
    push(&st, x, x + 1, y);
    while (st.n && !st.failed) {
        const span s = st.v[--st.n];
        for (int i = s.x0; i < s.x1;) {
            if (!OPEN(i, s.y)) {
                i++;
                continue;
            }
            int a = i, b = i + 1;
            while (a > 0 && OPEN(a - 1, s.y)) a--;
            while (b < w && OPEN(b, s.y)) b++;
            memset(hit + (size_t)s.y * W + (size_t)a, 1, (size_t)(b - a));
            if (s.y > 0)
                push(&st, a, b, s.y - 1);
            else if (wrap)
                push(&st, a, b, h - 1);
            if (s.y + 1 < h)
                push(&st, a, b, s.y + 1);
            else if (wrap)
                push(&st, a, b, 0);
            if (wrap && a == 0) push(&st, w - 1, w, s.y);
            if (wrap && b == w) push(&st, 0, 1, s.y);
            i = b;
        }
    }
#undef OPEN
    free(st.v);
    return !st.failed;
}

/* ---- painting an area ---- */

bool doc_paint(ie_doc *d, const char *label, const uint8_t *cover, doc_shade_fn shade, void *user) {
    if (doc_unfit(d)) return false;
    ie_doc_commit_preview(d, NULL);
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    if (!px) return false;
    const size_t bpp = ie_format_bpp(ie_tile_store_format(px->store));
    const ie_format fmt = target == IE_TARGET_MASK ? IE_FMT_RGBA8 : d->fmt; /* of the colours */
    const size_t cb = ie_format_bpp(fmt);
    const ie_channel ch = ie_doc_layer_channel(d, d->list.active);
    bool ok = true;
    ie_undo_begin(d->undo, label);
    for (int ty = 0; ok && ty < d->ny; ty++) {
        for (int tx = 0; ok && tx < d->nx; tx++) {
            const uint8_t *sel = d->sel ? doc_sel_tile(d, tx, ty) : NULL;
            if (d->sel && !sel) continue;
            const int ox = tx * IE_TILE_SIZE, oy = ty * IE_TILE_SIZE;
            const int w = d->w - ox < IE_TILE_SIZE ? d->w - ox : IE_TILE_SIZE;
            const int h = d->h - oy < IE_TILE_SIZE ? d->h - oy : IE_TILE_SIZE;
            float line_f[IE_TILE_SIZE * 4]; /* any format fits */
            uint8_t *out = NULL, *const line = (uint8_t *)line_f;
            for (int y = 0; ok && y < h; y++) {
                const uint8_t *cv = cover ? cover + (size_t)(oy + y) * (size_t)d->w + (size_t)ox : NULL;
                const uint8_t *sl = sel ? sel + (size_t)y * IE_TILE_SIZE : NULL;
                int a = 0, b = w;
                while (a < b && ((cv && !cv[a]) || (sl && !sl[a]))) a++;
                while (b > a && ((cv && !cv[b - 1]) || (sl && !sl[b - 1]))) b--;
                if (a == b) continue;
                if (!out && !(out = (uint8_t *)ie_undo_write_tile(d->undo, px->store, ie_key(0, tx, ty)))) {
                    ok = false;
                    break;
                }
                shade(user, ox + a, oy + y, b - a, fmt, line);
                for (int x = a; x < b; x++) {
                    const uint8_t *c = line + (size_t)(x - a) * cb;
                    const float k = (cv ? (float)cv[x] / 255.0f : 1.0f) * (sl ? (float)sl[x] / 255.0f : 1.0f);
                    uint8_t *o = out + ((size_t)y * IE_TILE_SIZE + (size_t)x) * bpp;
                    if (k <= 0.0f || !px_filled(c, cb)) continue;
                    if (target == IE_TARGET_MASK)
                        *o = (uint8_t)lrintf((float)*o + (hides(c) - (float)*o) * k * (float)c[3] / 255.0f);
                    else if (k >= 1.0f && px_opaque(c, cb))
                        memcpy(o, c, cb);
                    else {
                        float dst[4], src[4];
                        ie_channel_load(ch, fmt, dst, o, 1);
                        ie_channel_load(ch, fmt, src, c, 1);
                        ie_composite_span(dst, src, 1, IE_BLEND_NORMAL, k);
                        ie_channel_store(ch, fmt, o, dst, 1);
                    }
                }
            }
            if (out) doc_invalidate_tile(d, tx, ty);
        }
    }
    if (ok)
        ie_undo_end(d->undo);
    else
        ie_undo_cancel(d->undo);
    return ok;
}

/* The same on an infinite canvas, for the rectangle that cover[] describes;
 * NULL means all of it. */
static bool paint_rect(ie_doc *d, const char *label, int x0, int y0, int w, int h, const uint8_t *cover,
                       doc_shade_fn shade, void *user) {
    layer_px *px = doc_target_px(d, NULL);
    space_paint *p = px ? space_paint_new(d, px, false) : NULL;
    bool ok = p != NULL;
    for (int64_t ty = ie_floordiv(y0, IE_TILE_SIZE); ok && ty * IE_TILE_SIZE < (int64_t)y0 + h; ty++) {
        for (int64_t tx = ie_floordiv(x0, IE_TILE_SIZE); ok && tx * IE_TILE_SIZE < (int64_t)x0 + w; tx++) {
            const int ox = (int)tx * IE_TILE_SIZE, oy = (int)ty * IE_TILE_SIZE;
            const int ax = x0 > ox ? x0 - ox : 0, ay = y0 > oy ? y0 - oy : 0;
            const int bx = x0 + w - ox < IE_TILE_SIZE ? x0 + w - ox : IE_TILE_SIZE;
            const int by = y0 + h - oy < IE_TILE_SIZE ? y0 + h - oy : IE_TILE_SIZE;
            uint16_t *cov = space_paint_cover(p, tx, ty, ax, ay, bx, by);
            if (!cov) {
                ok = false;
                break;
            }
            for (int r = ay; r < by; r++)
                for (int c = ax; c < bx; c++)
                    if (!cover || cover[(size_t)(oy + r - y0) * (size_t)w + (size_t)(ox + c - x0)])
                        cov[r * IE_TILE_SIZE + c] = 65535;
        }
    }
    if (ok) {
        ie_brush b;
        memset(&b, 0, sizeof b);
        b.opacity = 1.0f;
        space_paint_shade(p, shade, user);
        ie_undo_begin(d->undo, label);
        space_paint_resolve(p, &b);
        ie_undo_end(d->undo);
    }
    space_paint_free(p);
    return ok;
}

/* A colour as the active layer or mask takes it. */
static void colour_in(const ie_doc *d, ie_target target, uint8_t out[4], const uint8_t rgba[4]) {
    memcpy(out, rgba, 4);
    if (target != IE_TARGET_MASK) doc_rgb_in(d, ie_doc_layer_channel(d, d->list.active), out, rgba);
}

static void shade_solid(void *user, int x, int y, int n, ie_format fmt, void *out) {
    (void)x;
    (void)y;
    const size_t bpp = ie_format_bpp(fmt);
    uint8_t one[PX_MOST];
    ie_rgba_convert(fmt, one, IE_FMT_RGBA8, user, 1);
    for (int i = 0; i < n; i++) memcpy((uint8_t *)out + (size_t)i * bpp, one, bpp);
}

/* Infinite canvas: the area may never end, so only its visible part is filled. */
static bool fill_view(ie_doc *d, int x, int y, uint8_t rgba[4], int tolerance) {
    int x0, y0, w, h;
    if (!space_view_rect(d, &x0, &y0, &w, &h) || x < x0 || y < y0 || x >= x0 + w || y >= y0 + h) return false;
    ie_target target;
    const layer_px *px = doc_target_px(d, &target);
    const size_t n = (size_t)w * (size_t)h;
    uint8_t *img = (uint8_t *)malloc(n * 4), *hit = (uint8_t *)calloc(n, 1);
    bool ok = img && hit &&
              space_read(d, px, d->cam.node, x0, y0, w, h, target == IE_TARGET_MASK ? IE_FMT_A8 : IE_FMT_RGBA8, img);
    if (ok && target == IE_TARGET_MASK)
        for (size_t i = n; i-- > 0;) {
            const uint8_t v = img[i];
            img[i * 4] = img[i * 4 + 1] = img[i * 4 + 2] = v;
            img[i * 4 + 3] = 255;
        }
    ok = ok && doc_flood(w, h, img, x - x0, y - y0, tolerance, false, hit) &&
         paint_rect(d, "Fill", x0, y0, w, h, hit, shade_solid, rgba);
    free(img);
    free(hit);
    return ok;
}

bool ie_doc_fill(ie_doc *d, int x, int y, const uint8_t rgba[4], int tolerance) {
    if (doc_busy(d)) return false;
    if (d->wrap) {
        x = (int)ie_floormod(x, d->w);
        y = (int)ie_floormod(y, d->h);
    }
    if (!d->space && (x < 0 || y < 0 || x >= d->w || y >= d->h)) return false;
    ie_doc_commit_preview(d, NULL);
    ie_target target;
    layer_px *px = doc_target_px(d, &target);
    if (!px) return false;
    if (rgba[3] == 0) return true;
    if (d->space) {
        uint8_t c[4];
        colour_in(d, target, c, rgba);
        return fill_view(d, x, y, c, tolerance);
    }
    const size_t W = (size_t)d->w, H = (size_t)d->h;
    uint8_t *img = (uint8_t *)malloc(W * H * 4);
    uint8_t *hit = (uint8_t *)calloc(W, H);
    if (!img || !hit) {
        free(img);
        free(hit);
        return false;
    }
    if (target == IE_TARGET_PIXELS) {
        for (int ty = 0; ty < d->ny; ty++)
            for (int tx = 0; tx < d->nx; tx++)
                doc_copy_tile_out(d, ie_tile_store_get(px->store, ie_key(0, tx, ty)), tx, ty, IE_FMT_RGBA8, img);
    } else {
        for (int py = 0; py < d->h; py++)
            for (int qx = 0; qx < d->w; qx += IE_TILE_SIZE) {
                const ie_tile *t = ie_tile_store_get(px->store, ie_key(0, qx / IE_TILE_SIZE, py / IE_TILE_SIZE));
                const uint8_t *m = t ? (const uint8_t *)ie_tile_data(t) + (size_t)(py % IE_TILE_SIZE) * IE_TILE_SIZE
                                     : NULL;
                for (int i = 0; i < IE_TILE_SIZE && qx + i < d->w; i++) {
                    uint8_t *o = img + ((size_t)py * W + (size_t)(qx + i)) * 4;
                    o[0] = o[1] = o[2] = m ? m[i] : 0;
                    o[3] = 255;
                }
            }
    }
    bool ok = doc_flood(d->w, d->h, img, x, y, tolerance, d->wrap, hit);
    free(img);
    for (size_t i = 0; ok && i < W * H; i++)
        if (hit[i]) hit[i] = 255;
    uint8_t c[4];
    colour_in(d, target, c, rgba);
    ok = ok && doc_paint(d, "Fill", hit, shade_solid, c);
    free(hit);
    return ok;
}

/* ---- gradient ---- */

typedef struct grad {
    ie_gradient g;
    double dx, dy, inv;
} grad;

static void shade_gradient(void *user, int x, int y, int n, ie_format fmt, void *out) {
    const grad *q = (const grad *)user;
    const ie_gradient *g = &q->g;
    /* Colours mix premultiplied, so fading to clear does not turn grey. They
     * mix as sRGB values because equal steps there look even. */
    const bool real = fmt == IE_FMT_RGBA32F, deep = fmt == IE_FMT_RGBA16;
    const float unit = real ? 1.0f / 255.0f : deep ? 257.0f : 1.0f, most = 255.0f * unit;
    const float af = (float)g->from[3] * g->opacity, at = (float)g->to[3] * g->opacity;
    for (int i = 0; i < n; i++) {
        const double px = x + i + 0.5 - g->x0, py = y + 0.5 - g->y0;
        double t = g->shape == IE_GRADIENT_RADIAL ? sqrt((px * px + py * py) * q->inv)
                                                  : (px * q->dx + py * q->dy) * q->inv;
        if (g->shape == IE_GRADIENT_MIRROR) t = fabs(t);
        const float k = clamp01((float)t), a = af + (at - af) * k;
        /* Less than one step of noise hides the bands of 8-bit colour. */
        const float noise = real ? 0.0f : ie_noise(x + i, y);
        float p[4];
        for (int c = 0; c < 3; c++) {
            const float v = a > 0 ? (g->from[c] * af * (1 - k) + g->to[c] * at * k) / a : 0;
            p[c] = fminf(v * unit + noise, most);
        }
        p[3] = fminf(a * unit + noise, most);
        for (int c = 0; c < 4; c++) {
            if (real)
                ((float *)out)[i * 4 + c] = p[c];
            else if (deep)
                ((uint16_t *)out)[i * 4 + c] = (uint16_t)p[c];
            else
                ((uint8_t *)out)[i * 4 + c] = (uint8_t)p[c];
        }
    }
}

bool ie_doc_gradient(ie_doc *d, const ie_gradient *g) {
    grad q;
    q.g = *g;
    q.g.opacity = clamp01(g->opacity);
    ie_target target;
    if (!doc_target_px(d, &target)) return false;
    colour_in(d, target, q.g.from, g->from);
    colour_in(d, target, q.g.to, g->to);
    q.dx = g->x1 - g->x0;
    q.dy = g->y1 - g->y0;
    const double len2 = q.dx * q.dx + q.dy * q.dy;
    if (!(len2 >= 1e-6 && len2 < 1e18)) return false;
    q.inv = 1.0 / len2;
    if (!d->space) return doc_paint(d, "Gradient", NULL, shade_gradient, &q);
    /* All of the selection if it is not huge, or else what is in view. */
    if (doc_busy(d)) return false;
    ie_doc_commit_preview(d, NULL);
    int x, y, w, h, b[4];
    if (d->sel && ie_doc_selection_bounds(d, &b[0], &b[1], &b[2], &b[3]) && ie_doc_size_ok(b[2] - b[0], b[3] - b[1]) &&
        (int64_t)(b[2] - b[0]) * (b[3] - b[1]) <= 32 * 1024 * 1024) {
        x = b[0];
        y = b[1];
        w = b[2] - b[0];
        h = b[3] - b[1];
    } else if (!space_view_rect(d, &x, &y, &w, &h))
        return false;
    return paint_rect(d, "Gradient", x, y, w, h, NULL, shade_gradient, &q);
}
