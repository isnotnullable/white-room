/* SPDX-License-Identifier: MIT */
/* Perspective and warp resampling.
 *
 * The new shape is drawn as triangles that carry their old positions. A
 * perspective needs only two, with perspective-correct interpolation (the
 * square-to-quadrilateral mapping of Heckbert, "Fundamentals of Texture Mapping
 * and Image Warping", 1989); a Bezier patch is cut into a fine grid. Each tile
 * is rasterized with 16 coverage samples per pixel, so seams close exactly and
 * the outline is smooth, and then sampled bicubically. Where the picture
 * shrinks, pixels come from a halved copy and several samples are averaged.
 * All of it runs on premultiplied linear light, like the affine filters. */
#include "doc_internal.h"
#include "ie/ie_platform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { LEVELS = 8, MOST_SAMPLES = 8, GRID_LEAST = 16, GRID_MOST = 256, AT_ONCE = 8 };

/* ---- the mapping ---- */

/* The unit square onto the four corners: x = (a u + b v + c) / (g u + h v + 1),
 * y the same with d, e, f. */
static bool square_to_quad(const double p[][2], double m[8]) {
    const double dx1 = p[1][0] - p[2][0], dx2 = p[3][0] - p[2][0], sx = p[0][0] - p[1][0] + p[2][0] - p[3][0];
    const double dy1 = p[1][1] - p[2][1], dy2 = p[3][1] - p[2][1], sy = p[0][1] - p[1][1] + p[2][1] - p[3][1];
    const double det = dx1 * dy2 - dx2 * dy1;
    if (!(fabs(det) > 1e-9)) return false;
    const double g = (sx * dy2 - dx2 * sy) / det, h = (dx1 * sy - sx * dy1) / det;
    m[0] = p[1][0] - p[0][0] + g * p[1][0];
    m[1] = p[3][0] - p[0][0] + h * p[3][0];
    m[2] = p[0][0];
    m[3] = p[1][1] - p[0][1] + g * p[1][1];
    m[4] = p[3][1] - p[0][1] + h * p[3][1];
    m[5] = p[0][1];
    m[6] = g;
    m[7] = h;
    return true;
}

static void bernstein(double t, double b[4]) {
    const double s = 1 - t;
    b[0] = s * s * s;
    b[1] = 3 * s * s * t;
    b[2] = 3 * s * t * t;
    b[3] = t * t * t;
}

bool ie_warp_valid(const ie_warp *w) {
    for (int i = 0; i < 4; i++)
        if (!(fabs(w->box[i]) < 1e9)) return false;
    if (!(w->box[2] - w->box[0] > 1e-9 && w->box[3] - w->box[1] > 1e-9)) return false;
    for (int i = 0; i < (w->curved ? 16 : 4); i++)
        if (!(fabs(w->p[i][0]) < 1e9 && fabs(w->p[i][1]) < 1e9)) return false;
    if (w->curved) return true;
    int turn = 0;
    for (int i = 0; i < 4; i++) {
        const double *a = w->p[i], *b = w->p[(i + 1) % 4], *c = w->p[(i + 2) % 4];
        const double z = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]);
        if (!(fabs(z) > 1e-6)) return false;
        const int s = z > 0 ? 1 : -1;
        if (turn && s != turn) return false;
        turn = s;
    }
    /* The far side may not be a thousand times smaller than the near one. */
    double m[8];
    if (!square_to_quad(w->p, m)) return false;
    const double q[4] = { 1, 1 + m[6], 1 + m[6] + m[7], 1 + m[7] };
    double lo = q[0], hi = q[0];
    for (int i = 1; i < 4; i++) {
        lo = fmin(lo, q[i]);
        hi = fmax(hi, q[i]);
    }
    return lo > 0 && hi < 1000 * lo;
}

void ie_warp_point(const ie_warp *w, double u, double v, double *x, double *y) {
    if (w->curved) {
        double bu[4], bv[4];
        bernstein(u, bu);
        bernstein(v, bv);
        *x = *y = 0;
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++) {
                *x += bu[i] * bv[j] * w->p[j * 4 + i][0];
                *y += bu[i] * bv[j] * w->p[j * 4 + i][1];
            }
        return;
    }
    double m[8];
    if (!square_to_quad(w->p, m)) {
        *x = w->p[0][0];
        *y = w->p[0][1];
        return;
    }
    const double q = m[6] * u + m[7] * v + 1;
    *x = (m[0] * u + m[1] * v + m[2]) / q;
    *y = (m[3] * u + m[4] * v + m[5]) / q;
}

/* ---- triangles ---- */

typedef struct vert {
    double x, y;    /* new position */
    double u, v, q; /* old position times q, and q = 1 / depth */
} vert;

typedef struct mesh {
    vert *v;
    int n;            /* cells along each side */
    double (*row)[4]; /* bounds of each row of cells */
    double x0, y0, x1, y1;
} mesh;

static bool mesh_make(mesh *g, const ie_warp *w) {
    const double bw = w->box[2] - w->box[0], bh = w->box[3] - w->box[1];
    g->n = 1;
    double m[8] = { 0 };
    if (w->curved) {
        double longest = 0;
        for (int i = 0; i < 4; i++) {
            double a = 0, b = 0;
            for (int k = 0; k < 3; k++) {
                const double *p = w->p[i * 4 + k], *q = w->p[i * 4 + k + 1], *r = w->p[k * 4 + i],
                             *s = w->p[(k + 1) * 4 + i];
                a += hypot(q[0] - p[0], q[1] - p[1]);
                b += hypot(s[0] - r[0], s[1] - r[1]);
            }
            longest = fmax(longest, fmax(a, b));
        }
        const double n = ceil(longest / 8);
        g->n = n < GRID_LEAST ? GRID_LEAST : n > GRID_MOST ? GRID_MOST : (int)n;
    } else if (!square_to_quad(w->p, m))
        return false;
    const int side = g->n + 1;
    g->v = (vert *)malloc((size_t)side * (size_t)side * sizeof *g->v);
    g->row = (double(*)[4])malloc((size_t)g->n * sizeof *g->row);
    if (!g->v || !g->row) return false;
    g->x0 = g->y0 = 1e30;
    g->x1 = g->y1 = -1e30;
    for (int j = 0; j < side; j++)
        for (int i = 0; i < side; i++) {
            vert *o = &g->v[j * side + i];
            const double u = (double)i / g->n, v = (double)j / g->n;
            ie_warp_point(w, u, v, &o->x, &o->y);
            o->q = w->curved ? 1 : 1 / (m[6] * u + m[7] * v + 1);
            o->u = (w->box[0] + u * bw) * o->q;
            o->v = (w->box[1] + v * bh) * o->q;
            g->x0 = fmin(g->x0, o->x);
            g->y0 = fmin(g->y0, o->y);
            g->x1 = fmax(g->x1, o->x);
            g->y1 = fmax(g->y1, o->y);
        }
    for (int j = 0; j < g->n; j++) {
        double *r = g->row[j];
        r[0] = r[1] = 1e30;
        r[2] = r[3] = -1e30;
        for (int k = j * side; k < (j + 2) * side; k++) {
            r[0] = fmin(r[0], g->v[k].x);
            r[1] = fmin(r[1], g->v[k].y);
            r[2] = fmax(r[2], g->v[k].x);
            r[3] = fmax(r[3], g->v[k].y);
        }
    }
    return true;
}

/* What is known about each pixel of the tile being made. */
typedef struct spot_px {
    float u, v;           /* old position of the centre */
    float ux, uy, vx, vy; /* its change per new pixel */
    uint16_t cover;       /* a bit per sample */
    uint8_t centred;      /* a triangle holds the centre */
} spot_px;

static void raster(spot_px *t, double ox, double oy, const vert *a, const vert *b, const vert *c) {
    const double area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (!(fabs(area) > 1e-9)) return;
    const vert *p[3] = { a, b, c };
    double e[3][3]; /* barycentric weight i = e0 x + e1 y + e2, in tile pixels */
    double gu[3] = { 0, 0, 0 }, gv[3] = { 0, 0, 0 }, gq[3] = { 0, 0, 0 };
    for (int i = 0; i < 3; i++) {
        const vert *s = p[(i + 1) % 3], *r = p[(i + 2) % 3];
        e[i][0] = (s->y - r->y) / area;
        e[i][1] = (r->x - s->x) / area;
        e[i][2] = ((s->x - ox) * (r->y - oy) - (s->y - oy) * (r->x - ox)) / area;
        for (int k = 0; k < 3; k++) {
            gu[k] += e[i][k] * p[i]->u;
            gv[k] += e[i][k] * p[i]->v;
            gq[k] += e[i][k] * p[i]->q;
        }
    }
    const double lx = fmin(a->x, fmin(b->x, c->x)) - ox, hx = fmax(a->x, fmax(b->x, c->x)) - ox;
    const double ly = fmin(a->y, fmin(b->y, c->y)) - oy, hy = fmax(a->y, fmax(b->y, c->y)) - oy;
    if (hx <= 0 || hy <= 0 || lx >= IE_TILE_SIZE || ly >= IE_TILE_SIZE) return;
    const int x0 = lx > 0 ? (int)lx : 0, x1 = hx < IE_TILE_SIZE ? (int)ceil(hx) : IE_TILE_SIZE;
    const int y0 = ly > 0 ? (int)ly : 0, y1 = hy < IE_TILE_SIZE ? (int)ceil(hy) : IE_TILE_SIZE;
    double reach[3]; /* how much a weight changes from the centre to a corner */
    for (int i = 0; i < 3; i++) reach[i] = 0.5 * (fabs(e[i][0]) + fabs(e[i][1]));
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            const double cx = x + 0.5, cy = y + 0.5;
            double w[3];
            bool inside = true, within = true, outside = false;
            for (int i = 0; i < 3; i++) {
                w[i] = e[i][0] * cx + e[i][1] * cy + e[i][2];
                inside = inside && w[i] >= -1e-9;
                within = within && w[i] >= reach[i];
                outside = outside || w[i] < -reach[i];
            }
            if (outside) continue;
            unsigned bits = 0xffff;
            if (!within) {
                bits = 0;
                for (int s = 0; s < 16; s++) {
                    const double dx = ((s & 3) - 1.5) / 4, dy = ((s >> 2) - 1.5) / 4;
                    if (w[0] + e[0][0] * dx + e[0][1] * dy >= -1e-9 && w[1] + e[1][0] * dx + e[1][1] * dy >= -1e-9 &&
                        w[2] + e[2][0] * dx + e[2][1] * dy >= -1e-9)
                        bits |= 1u << s;
                }
                if (!bits && !inside) continue;
            }
            spot_px *o = &t[y * IE_TILE_SIZE + x];
            const bool first = !o->cover && !o->centred;
            o->cover |= (uint16_t)bits;
            if (!inside && !first) continue;
            const double q = gq[0] * cx + gq[1] * cy + gq[2];
            if (!(q > 1e-12)) continue;
            const double u = (gu[0] * cx + gu[1] * cy + gu[2]) / q, v = (gv[0] * cx + gv[1] * cy + gv[2]) / q;
            o->u = (float)u;
            o->v = (float)v;
            o->ux = (float)((gu[0] - u * gq[0]) / q);
            o->uy = (float)((gu[1] - u * gq[1]) / q);
            o->vx = (float)((gv[0] - v * gq[0]) / q);
            o->vy = (float)((gv[1] - v * gq[1]) / q);
            o->centred = inside;
        }
}

/* ---- halved copies ---- */

typedef struct level {
    layer_px *px;
    doc_rect box;
    double fx, tx, fy, ty; /* level position = old position * f + t */
    bool made;
} level;

static bool level_make(level *l, const layer_px *src, const doc_rect *box, int n) {
    if (l->made) return true;
    const double w = (double)(box->x1 - box->x0), h = (double)(box->y1 - box->y0);
    const double wn = fmax(1, ceil(w / (1 << n))), hn = fmax(1, ceil(h / (1 << n)));
    l->fx = wn / w;
    l->fy = hn / h;
    l->tx = -(double)box->x0 * l->fx;
    l->ty = -(double)box->y0 * l->fy;
    l->box = (doc_rect){ 0, 0, (int64_t)wn, (int64_t)hn };
    l->px = doc_px_scale(src, box, l->fx, l->tx, l->fy, l->ty, IE_FILTER_SMOOTH);
    l->made = l->px != NULL;
    return l->made;
}

/* ---- sampling ---- */

static float cubic(float x) { /* Catmull-Rom */
    x = fabsf(x);
    if (x < 1) return (1.5f * x - 2.5f) * x * x + 1;
    if (x < 2) return ((-0.5f * x + 2.5f) * x - 4) * x + 2;
    return 0;
}

/* The level a pixel reads and how many samples along each of its sides. */
static int footprint(const spot_px *o, int *sx, int *sy) {
    const double a = hypot(o->ux, o->vx), b = hypot(o->uy, o->vy);
    const double det = fabs((double)o->ux * o->vy - (double)o->uy * o->vx);
    const double sum = (a * a + b * b) / 2;
    const double large = sqrt(sum + sqrt(fmax(sum * sum - det * det, 0)));
    const double small = large > 0 ? det / large : 0;
    int n = 0;
    while (n < LEVELS - 1 && (small >= (2 << n) || large >= (double)(MOST_SAMPLES << n))) n++;
    const double la = ceil(a / (1 << n) - 0.01), lb = ceil(b / (1 << n) - 0.01);
    *sx = la > MOST_SAMPLES ? MOST_SAMPLES : la > 1 ? (int)la : 1;
    *sy = lb > MOST_SAMPLES ? MOST_SAMPLES : lb > 1 ? (int)lb : 1;
    return n;
}

typedef struct buffer {
    float *v;
    size_t cap;
} buffer;

/* Fill the pixels of this tile that read level n. */
static bool sample_level(const spot_px *t, const uint8_t *which, int n, const level *l, const layer_px *src,
                         const doc_rect *box, int ch, buffer *in, float *acc) {
    const layer_px *from = n ? l->px : src;
    const doc_rect *lb = n ? &l->box : box;
    const double fx = n ? l->fx : 1, fy = n ? l->fy : 1, tx = n ? l->tx : 0, ty = n ? l->ty : 0;
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        if (which[i] != n) continue;
        const spot_px *o = &t[i];
        const double rx = (fabs(o->ux) + fabs(o->uy)) / 2, ry = (fabs(o->vx) + fabs(o->vy)) / 2;
        x0 = fmin(x0, (o->u - rx) * fx + tx);
        x1 = fmax(x1, (o->u + rx) * fx + tx);
        y0 = fmin(y0, (o->v - ry) * fy + ty);
        y1 = fmax(y1, (o->v + ry) * fy + ty);
    }
    /* Past the box every row and column repeats its edge. */
    x0 = fmin(fmax(x0, (double)lb->x0), (double)lb->x1);
    y0 = fmin(fmax(y0, (double)lb->y0), (double)lb->y1);
    x1 = fmax(fmin(x1, (double)lb->x1), x0);
    y1 = fmax(fmin(y1, (double)lb->y1), y0);
    const int64_t rx = (int64_t)floor(x0) - 3, ry = (int64_t)floor(y0) - 3;
    const int rw = (int)((int64_t)ceil(x1) + 3 - rx), rh = (int)((int64_t)ceil(y1) + 3 - ry);
    const size_t need = (size_t)rw * (size_t)rh * (size_t)ch;
    if (need > in->cap) {
        free(in->v);
        in->cap = need;
        in->v = (float *)malloc(need * sizeof *in->v);
        if (!in->v) {
            in->cap = 0;
            return false;
        }
    }
    for (int y = 0; y < rh; y++)
        doc_px_fetch(from->store, lb, rx, ry + y, rw, in->v + (size_t)y * (size_t)rw * (size_t)ch);
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        if (which[i] != n) continue;
        const spot_px *o = &t[i];
        int sx, sy;
        footprint(o, &sx, &sy);
        float sum[4] = { 0, 0, 0, 0 };
        for (int s = 0; s < sx * sy; s++) {
            const double dx = (s % sx + 0.5) / sx - 0.5, dy = (s / sx + 0.5) / sy - 0.5;
            const double u = (o->u + o->ux * dx + o->uy * dy) * fx + tx;
            const double v = (o->v + o->vx * dx + o->vy * dy) * fy + ty;
            const double bx = floor(u - 0.5), by = floor(v - 0.5);
            const float ax = (float)(u - 0.5 - bx), ay = (float)(v - 0.5 - by);
            int px = (int)((int64_t)bx - 1 - rx), py = (int)((int64_t)by - 1 - ry);
            px = px < 0 ? 0 : px > rw - 4 ? rw - 4 : px;
            py = py < 0 ? 0 : py > rh - 4 ? rh - 4 : py;
            const float wx[4] = { cubic(1 + ax), cubic(ax), cubic(1 - ax), cubic(2 - ax) };
            const float wy[4] = { cubic(1 + ay), cubic(ay), cubic(1 - ay), cubic(2 - ay) };
            for (int c = 0; c < ch; c++) {
                float value = 0;
                for (int j = 0; j < 4; j++) {
                    const float *p = in->v + ((size_t)(py + j) * (size_t)rw + (size_t)px) * (size_t)ch + c;
                    value += wy[j] * (wx[0] * p[0] + wx[1] * p[ch] + wx[2] * p[ch * 2] + wx[3] * p[ch * 3]);
                }
                sum[c] += value;
            }
        }
        for (int c = 0; c < ch; c++) acc[i * ch + c] = sum[c] / (float)(sx * sy);
    }
    return true;
}

/* The one pixel at the centre's old position. */
static void sample_nearest(const spot_px *t, const layer_px *src, const doc_rect *box, int ch, float *acc) {
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        if (!t[i].cover) continue;
        doc_px_fetch(src->store, box, (int64_t)floor(t[i].u), (int64_t)floor(t[i].v), 1, acc + i * ch);
    }
}

/* One tile in the making. Its two steps run on several threads; the halved
 * copies it needs are made in between, on one. */
typedef struct job {
    int64_t tx, ty;
    spot_px *t;
    uint8_t *which;
    float *acc, *cover;
    buffer in;
    bool any, used[LEVELS], ok;
    ie_tile *made;
} job;

typedef struct run {
    const layer_px *src;
    const doc_rect *box;
    const mesh *g;
    const level *levels;
    ie_filter filter;
    int ch;
    job jobs[AT_ONCE];
} run;

static void job_raster(void *user, int k) {
    run *r = (run *)user;
    job *o = &r->jobs[k];
    const mesh *g = r->g;
    const double ox = (double)o->tx * IE_TILE_SIZE, oy = (double)o->ty * IE_TILE_SIZE;
    spot_px *t = o->t;
    memset(t, 0, (size_t)IE_TILE_PIXELS * sizeof *t);
    for (int j = 0; j < g->n; j++) {
        const double *row = g->row[j];
        if (row[0] >= ox + IE_TILE_SIZE || row[2] <= ox || row[1] >= oy + IE_TILE_SIZE || row[3] <= oy) continue;
        for (int i = 0; i < g->n; i++) {
            const vert *a = &g->v[j * (g->n + 1) + i], *b = a + 1, *c = a + g->n + 2, *d = a + g->n + 1;
            raster(t, ox, oy, a, b, c);
            raster(t, ox, oy, a, c, d);
        }
    }
    o->any = false;
    memset(o->used, 0, sizeof o->used);
    for (int i = 0; i < IE_TILE_PIXELS; i++) {
        o->which[i] = 255;
        o->cover[i] = 0;
        if (!t[i].cover) continue;
        if (r->filter == IE_FILTER_NEAREST) {
            if (!t[i].centred) {
                t[i].cover = 0;
                continue;
            }
            o->cover[i] = 1;
        } else {
            int bits = 0, sx, sy;
            for (unsigned b = t[i].cover; b; b &= b - 1) bits++;
            o->cover[i] = (float)bits / 16.0f;
            o->which[i] = (uint8_t)footprint(&t[i], &sx, &sy);
            o->used[o->which[i]] = true;
        }
        o->any = true;
    }
}

static void job_sample(void *user, int k) {
    run *r = (run *)user;
    job *o = &r->jobs[k];
    o->made = NULL;
    o->ok = true;
    if (!o->any) return;
    memset(o->acc, 0, (size_t)IE_TILE_PIXELS * (size_t)r->ch * sizeof *o->acc);
    if (r->filter == IE_FILTER_NEAREST) sample_nearest(o->t, r->src, r->box, r->ch, o->acc);
    for (int n = 0; o->ok && n < LEVELS; n++)
        if (o->used[n]) o->ok = sample_level(o->t, o->which, n, &r->levels[n], r->src, r->box, r->ch, &o->in, o->acc);
    if (o->ok) o->made = doc_px_tile(ie_tile_store_format(r->src->store), o->acc, o->cover, &o->ok);
}

/* The conversion tables are filled on first use, which is not for threads. */
static void warm_tables(ie_format fmt) {
    float f[4] = { 0.5f, 0.5f, 0.5f, 1 };
    uint8_t px[PX_MOST];
    (void)ie_srgb8_to_linear_table();
    if (fmt == IE_FMT_A8) return;
    ie_channel_store(IE_CH_COLOUR, fmt, px, f, 1);
    ie_channel_load(IE_CH_COLOUR, fmt, f, px, 1);
}

layer_px *doc_px_warp(const layer_px *src, const ie_warp *w, ie_filter filter) {
    const ie_format fmt = ie_tile_store_format(src->store);
    const int ch = fmt == IE_FMT_A8 ? 1 : 4;
    const doc_rect box = { (int64_t)floor(w->box[0]), (int64_t)floor(w->box[1]), (int64_t)ceil(w->box[2]),
                           (int64_t)ceil(w->box[3]) };
    layer_px *out = doc_px_new(fmt);
    if (!out || !ie_tile_store_count(src->store)) return out;
    mesh g = { 0 };
    level levels[LEVELS] = { { 0 } };
    run r = { src, &box, &g, levels, filter, ch, { { 0 } } };
    bool ok = mesh_make(&g, w);
    for (int k = 0; ok && k < AT_ONCE; k++) {
        job *o = &r.jobs[k];
        o->t = (spot_px *)malloc((size_t)IE_TILE_PIXELS * sizeof *o->t);
        o->which = (uint8_t *)malloc(IE_TILE_PIXELS);
        o->acc = (float *)malloc((size_t)IE_TILE_PIXELS * (size_t)ch * sizeof *o->acc);
        o->cover = (float *)malloc((size_t)IE_TILE_PIXELS * sizeof *o->cover);
        ok = o->t && o->which && o->acc && o->cover;
    }
    if (ok) warm_tables(fmt);
    const int64_t tx0 = ok ? (int64_t)floor(g.x0 / IE_TILE_SIZE) : 0, tx1 = ok ? (int64_t)ceil(g.x1 / IE_TILE_SIZE) : 0;
    const int64_t ty0 = ok ? (int64_t)floor(g.y0 / IE_TILE_SIZE) : 0, ty1 = ok ? (int64_t)ceil(g.y1 / IE_TILE_SIZE) : 0;
    const int64_t across = tx1 - tx0, total = across * (ty1 - ty0);
    for (int64_t at = 0; ok && at < total; at += AT_ONCE) {
        const int n = total - at < AT_ONCE ? (int)(total - at) : AT_ONCE;
        for (int k = 0; k < n; k++) {
            r.jobs[k].tx = tx0 + (at + k) % across;
            r.jobs[k].ty = ty0 + (at + k) / across;
        }
        ie_parallel(n, job_raster, &r);
        for (int k = 0; ok && k < n; k++)
            for (int l = 1; ok && l < LEVELS; l++)
                if (r.jobs[k].any && r.jobs[k].used[l]) ok = level_make(&levels[l], src, &box, l);
        if (!ok) break;
        ie_parallel(n, job_sample, &r);
        for (int k = 0; k < n; k++) {
            const job *o = &r.jobs[k];
            ok = ok && o->ok;
            if (ok)
                ok = doc_px_place(out, o->tx, o->ty, o->made);
            else if (o->made)
                ie_tile_unref(o->made);
        }
    }
    for (int n = 0; n < LEVELS; n++) doc_px_unref(levels[n].px);
    for (int k = 0; k < AT_ONCE; k++) {
        job *o = &r.jobs[k];
        free(o->t);
        free(o->which);
        free(o->acc);
        free(o->cover);
        free(o->in.v);
    }
    free(g.v);
    free(g.row);
    if (ok) return out;
    doc_px_unref(out);
    return NULL;
}
