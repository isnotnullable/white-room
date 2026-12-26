/* SPDX-License-Identifier: MIT */
/* Painting on a model: a dab is a ball around the point that was hit, and
 * every texture pixel whose place on the surface lies inside it is painted. */
#include "ie/ie_mesh.h"
#include "vec.h"

#include <stdlib.h>
#include <string.h>

#define BLEED 3.0f /* pixels painted past the border of a UV island */

typedef struct flat {
    float x[3], y[3], area2;
} flat; /* a triangle in texture pixels */

static bool to_pixels(const ie_mesh *m, uint32_t tri, int w, int h, flat *f) {
    for (int k = 0; k < 3; k++) {
        const float *uv = m->verts[m->indices[(size_t)tri * 3 + (size_t)k]].uv;
        f->x[k] = uv[0] * (float)w;
        f->y[k] = uv[1] * (float)h;
        if (!(fabsf(f->x[k]) < 1e7f && fabsf(f->y[k]) < 1e7f)) return false;
    }
    f->area2 = (f->x[1] - f->x[0]) * (f->y[2] - f->y[0]) - (f->x[2] - f->x[0]) * (f->y[1] - f->y[0]);
    return fabsf(f->area2) > 1e-9f;
}

static void weights(const flat *f, float px, float py, float b[3]) {
    b[1] = ((px - f->x[0]) * (f->y[2] - f->y[0]) - (f->x[2] - f->x[0]) * (py - f->y[0])) / f->area2;
    b[2] = ((f->x[1] - f->x[0]) * (py - f->y[0]) - (px - f->x[0]) * (f->y[1] - f->y[0])) / f->area2;
    b[0] = 1.0f - b[1] - b[2];
}

/* The nearest point of the triangle's border; returns the squared distance. */
static float nearest(const flat *f, float px, float py, float b[3]) {
    float best = 1e30f;
    for (int i = 0; i < 3; i++) {
        const int j = (i + 1) % 3;
        const float ex = f->x[j] - f->x[i], ey = f->y[j] - f->y[i], l2 = ex * ex + ey * ey;
        float t = l2 > 0 ? ((px - f->x[i]) * ex + (py - f->y[i]) * ey) / l2 : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        const float dx = f->x[i] + ex * t - px, dy = f->y[i] + ey * t - py, q = dx * dx + dy * dy;
        if (q < best) {
            best = q;
            b[0] = b[1] = b[2] = 0;
            b[i] = 1 - t;
            b[j] = t;
        }
    }
    return best;
}

static int wrap(int v, int n) {
    v %= n;
    return v < 0 ? v + n : v;
}
static float min3(const float *v) { return fminf(v[0], fminf(v[1], v[2])); }
static float max3(const float *v) { return fmaxf(v[0], fmaxf(v[1], v[2])); }

/* ---- used pixels ---- */

struct ie_uvmap {
    int w, h;
    uint8_t *bits;
};

bool ie_uvmap_used(const ie_uvmap *u, int x, int y) {
    const size_t i = (size_t)wrap(y, u->h) * (size_t)u->w + (size_t)wrap(x, u->w);
    return u->bits[i >> 3] >> (i & 7) & 1;
}

ie_uvmap *ie_uvmap_new(const ie_mesh *m, int w, int h) {
    ie_uvmap *u = (ie_uvmap *)calloc(1, sizeof *u);
    if (!u) return NULL;
    u->w = w;
    u->h = h;
    u->bits = (uint8_t *)calloc((size_t)w * (size_t)h / 8 + 1, 1);
    if (!u->bits) {
        free(u);
        return NULL;
    }
    for (uint32_t t = 0; m->has_uv && t < m->index_count / 3; t++) {
        flat f;
        if (!to_pixels(m, t, w, h, &f)) continue;
        int x0 = (int)floorf(min3(f.x)), x1 = (int)ceilf(max3(f.x));
        int y0 = (int)floorf(min3(f.y)), y1 = (int)ceilf(max3(f.y));
        /* A texture that repeats across one triangle uses every pixel. */
        if (x1 - x0 > 2 * w || y1 - y0 > 2 * h) {
            memset(u->bits, 255, (size_t)w * (size_t)h / 8 + 1);
            break;
        }
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                float b[3];
                weights(&f, (float)x + 0.5f, (float)y + 0.5f, b);
                if (b[0] < 0 || b[1] < 0 || b[2] < 0) continue;
                const size_t i = (size_t)wrap(y, h) * (size_t)w + (size_t)wrap(x, w);
                u->bits[i >> 3] |= (uint8_t)(1 << (i & 7));
            }
    }
    return u;
}

void ie_uvmap_free(ie_uvmap *u) {
    if (u) {
        free(u->bits);
        free(u);
    }
}

/* ---- dabs ---- */

static void triangle(const ie_mesh *m, uint32_t tri, vec3 p[3]) {
    for (int k = 0; k < 3; k++) p[k] = v3p(m->verts[m->indices[(size_t)tri * 3 + (size_t)k]].pos);
}

float ie_mesh_pixel_size(const ie_mesh *m, uint32_t tri, int w, int h) {
    flat f;
    vec3 p[3];
    if (!m->has_uv || !to_pixels(m, tri, w, h, &f)) return 0;
    triangle(m, tri, p);
    return sqrtf(v3len(v3cross(v3sub(p[1], p[0]), v3sub(p[2], p[0]))) / fabsf(f.area2));
}

typedef struct dab {
    ie_doc *d;
    const ie_mesh *m;
    const ie_uvmap *u;
    vec3 c, n;
    float r, hard, strength;
    int w, h;
    uint16_t *row;
} dab;

static void dab_triangle(void *user, uint32_t tri) {
    dab *q = (dab *)user;
    flat f;
    vec3 p[3];
    if (!to_pixels(q->m, tri, q->w, q->h, &f)) return;
    triangle(q->m, tri, p);
    const vec3 e1 = v3sub(p[1], p[0]), e2 = v3sub(p[2], p[0]), cr = v3cross(e1, e2);
    const float a2 = v3dot(cr, cr);
    if (a2 < 1e-30f) return;
    const vec3 n = v3mul(cr, 1.0f / sqrtf(a2));
    if (v3dot(n, q->n) < -0.1f) return; /* the far side of a thin wall */
    const float off = v3dot(v3sub(q->c, p[0]), n);
    if (fabsf(off) >= q->r) return;

    /* Where the ball can reach on this triangle's plane, in pixels. Weights
     * change along the plane by g1 and g2 per world unit. */
    const vec3 g1 = v3mul(v3cross(e2, n), 1.0f / v3dot(e1, v3cross(e2, n)));
    const vec3 g2 = v3mul(v3cross(n, e1), 1.0f / v3dot(e2, v3cross(n, e1)));
    const vec3 rel = v3sub(q->c, p[0]);
    const float b1 = v3dot(rel, g1), b2 = v3dot(rel, g2);
    const float x1 = f.x[1] - f.x[0], x2 = f.x[2] - f.x[0], y1 = f.y[1] - f.y[0], y2 = f.y[2] - f.y[0];
    const float cx = f.x[0] + b1 * x1 + b2 * x2, cy = f.y[0] + b1 * y1 + b2 * y2;
    const float ex = q->r * v3len(v3add(v3mul(g1, x1), v3mul(g2, x2))),
                ey = q->r * v3len(v3add(v3mul(g1, y1), v3mul(g2, y2)));
    const int ix0 = (int)floorf(fmaxf(min3(f.x), cx - ex) - BLEED), ix1 = (int)ceilf(fminf(max3(f.x), cx + ex) + BLEED);
    const int iy0 = (int)floorf(fmaxf(min3(f.y), cy - ey) - BLEED), iy1 = (int)ceilf(fminf(max3(f.y), cy + ey) + BLEED);
    if (ix0 >= ix1 || iy0 >= iy1 || ix1 - ix0 > 4 * q->w || iy1 - iy0 > 4 * q->h) return;

    const float soft = sqrtf(sqrtf(a2) / fabsf(f.area2)); /* one pixel, for a smooth edge */
    const float outer = q->r;
    float inner = q->r * q->hard;
    if (inner > outer - soft) inner = outer - soft;
    for (int y = iy0; y < iy1; y++) {
        int first = -1, last = -1;
        for (int x = ix0; x < ix1;) {
            /* One wrapped run at a time. */
            const int wx = wrap(x, q->w), run = ix1 - x < q->w - wx ? ix1 - x : q->w - wx;
            first = last = -1;
            for (int i = 0; i < run; i++) {
                const float px = (float)(x + i) + 0.5f, py = (float)y + 0.5f;
                float b[3];
                q->row[i] = 0;
                weights(&f, px, py, b);
                if (b[0] < 0 || b[1] < 0 || b[2] < 0) {
                    if (nearest(&f, px, py, b) > BLEED * BLEED || ie_uvmap_used(q->u, wx + i, y)) continue;
                }
                const vec3 at = v3add(v3mul(p[0], b[0]), v3add(v3mul(p[1], b[1]), v3mul(p[2], b[2])));
                const float dist = v3len(v3sub(at, q->c));
                if (dist >= outer) continue;
                float k = 1.0f;
                if (dist > inner) {
                    k = (outer - dist) / (outer - inner);
                    k = k * k * (3.0f - 2.0f * k);
                }
                q->row[i] = (uint16_t)(k * q->strength * 65535.0f + 0.5f);
                if (first < 0) first = i;
                last = i;
            }
            if (first >= 0) ie_doc_cover_span(q->d, wx + first, wrap(y, q->h), last - first + 1, q->row + first);
            x += run;
        }
    }
}

void ie_mesh_dab(ie_doc *d, const ie_mesh *m, const ie_bvh *b, const ie_uvmap *u, const ie_hit *hit, float radius,
                 float hardness, float strength) {
    vec3 p[3];
    if (!m->has_uv || !(radius > 0)) return;
    triangle(m, hit->tri, p);
    dab q;
    memset(&q, 0, sizeof q);
    q.d = d;
    q.m = m;
    q.u = u;
    q.c = v3add(v3mul(p[0], 1 - hit->u - hit->v), v3add(v3mul(p[1], hit->u), v3mul(p[2], hit->v)));
    q.n = v3norm(v3cross(v3sub(p[1], p[0]), v3sub(p[2], p[0])), v3(0, 1, 0));
    q.r = radius;
    q.hard = hardness < 0 ? 0 : hardness > 1 ? 1 : hardness;
    q.strength = strength < 0 ? 0 : strength > 1 ? 1 : strength;
    q.w = ie_doc_width(d);
    q.h = ie_doc_height(d);
    if (u->w != q.w || u->h != q.h) return;
    q.row = (uint16_t *)malloc((size_t)q.w * sizeof(uint16_t));
    if (!q.row) return;
    const float c[3] = { q.c.x, q.c.y, q.c.z };
    ie_bvh_sphere(b, c, radius, dab_triangle, &q);
    free(q.row);
}
