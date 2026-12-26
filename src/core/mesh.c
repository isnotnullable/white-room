/* SPDX-License-Identifier: MIT */
/* Mesh building, tangents, simple shapes and the ray-casting tree. */
#include "mesh_internal.h"
#include "mikktspace/mikktspace.h"

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ie_mesh_free(ie_mesh *m) {
    if (!m) return;
    free(m->verts);
    free(m->indices);
    free(m->parts);
    free(m);
}

/* ---- building ---- */

ie_vertex *builder_corners(mesh_builder *b, size_t n) {
    if (b->failed) return NULL;
    if (n > (size_t)IE_MESH_MAX_TRIANGLES * 3 - b->count) {
        b->failed = true;
        return NULL;
    }
    if (b->count + n > b->cap || !b->corners) {
        size_t cap = b->cap ? b->cap * 2 : 3072;
        if (cap < b->count + n) cap = b->count + n;
        ie_vertex *v = (ie_vertex *)realloc(b->corners, cap * sizeof *v);
        if (!v) {
            b->failed = true;
            return NULL;
        }
        b->corners = v;
        b->cap = cap;
    }
    ie_vertex *at = b->corners + b->count;
    memset(at, 0, n * sizeof *at);
    b->count += n;
    return at;
}

bool builder_part(mesh_builder *b, const char *name) {
    if (b->failed) return false;
    if (b->part_count == b->part_cap) {
        const size_t cap = b->part_cap ? b->part_cap * 2 : 8;
        ie_mesh_part *p = (ie_mesh_part *)realloc(b->parts, cap * sizeof *p);
        if (!p) {
            b->failed = true;
            return false;
        }
        b->parts = p;
        b->part_cap = cap;
    }
    ie_mesh_part *p = &b->parts[b->part_count++];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%.63s", name && name[0] ? name : "Material");
    p->first = (uint32_t)b->count;
    return true;
}

static int mk_faces(const SMikkTSpaceContext *c) { return (int)(((mesh_builder *)c->m_pUserData)->count / 3); }
static int mk_three(const SMikkTSpaceContext *c, const int f) {
    (void)c;
    (void)f;
    return 3;
}
static ie_vertex *mk_at(const SMikkTSpaceContext *c, int f, int v) {
    return &((mesh_builder *)c->m_pUserData)->corners[(size_t)f * 3 + (size_t)v];
}
static void mk_pos(const SMikkTSpaceContext *c, float o[], const int f, const int v) {
    memcpy(o, mk_at(c, f, v)->pos, 12);
}
static void mk_norm(const SMikkTSpaceContext *c, float o[], const int f, const int v) {
    memcpy(o, mk_at(c, f, v)->normal, 12);
}
/* The bitangent has to point up in the image, so V counts from the bottom here. */
static void mk_uv(const SMikkTSpaceContext *c, float o[], const int f, const int v) {
    o[0] = mk_at(c, f, v)->uv[0];
    o[1] = 1.0f - mk_at(c, f, v)->uv[1];
}
static void mk_set(const SMikkTSpaceContext *c, const float t[], const float sign, const int f, const int v) {
    float *o = mk_at(c, f, v)->tangent;
    memcpy(o, t, 12);
    o[3] = sign;
}

static uint32_t hash_vertex(const ie_vertex *v) {
    uint32_t w[sizeof *v / 4], h = 2166136261u;
    memcpy(w, v, sizeof w);
    for (size_t i = 0; i < sizeof w / 4; i++) {
        h ^= w[i];
        h *= 16777619u;
        h ^= h >> 15;
    }
    return h;
}

ie_mesh *builder_finish(mesh_builder *b) {
    ie_mesh *m = NULL;
    uint32_t *table = NULL;
    size_t kept = 0, slots = 1024;
    if (b->failed || b->count == 0 || b->count % 3) goto done;
    if (b->missing_normals) {
        for (size_t i = 0; i < b->count; i += 3) {
            ie_vertex *v = b->corners + i;
            const vec3 n = v3norm(v3cross(v3sub(v3p(v[1].pos), v3p(v[0].pos)), v3sub(v3p(v[2].pos), v3p(v[0].pos))),
                                  v3(0, 1, 0));
            for (int k = 0; k < 3; k++)
                if (v3dot(v3p(v[k].normal), v3p(v[k].normal)) < 1e-12f) v3put(v[k].normal, n);
        }
    }
    if (b->any_uv && b->missing_tangents) {
        SMikkTSpaceInterface f;
        memset(&f, 0, sizeof f);
        f.m_getNumFaces = mk_faces;
        f.m_getNumVerticesOfFace = mk_three;
        f.m_getPosition = mk_pos;
        f.m_getNormal = mk_norm;
        f.m_getTexCoord = mk_uv;
        f.m_setTSpaceBasic = mk_set;
        SMikkTSpaceContext c = { &f, b };
        if (!genTangSpaceDefault(&c)) goto done;
    }
    m = (ie_mesh *)calloc(1, sizeof *m);
    if (!m) goto done;
    while (slots < b->count * 2) slots *= 2;
    table = (uint32_t *)calloc(slots, sizeof *table);
    m->indices = (uint32_t *)malloc(b->count * sizeof(uint32_t));
    if (!table || !m->indices) {
        ie_mesh_free(m);
        m = NULL;
        goto done;
    }
    for (int k = 0; k < 3; k++) {
        m->lo[k] = FLT_MAX;
        m->hi[k] = -FLT_MAX;
    }
    for (size_t i = 0; i < b->count; i++) {
        ie_vertex v = b->corners[i];
        float *f = (float *)&v;
        for (size_t k = 0; k < sizeof v / sizeof(float); k++) {
            if (!isfinite(f[k])) f[k] = 0.0f;
            f[k] += 0.0f; /* -0 and 0 are one vertex */
        }
        if (v3dot(v3p(v.tangent), v3p(v.tangent)) < 0.25f) {
            v3put(v.tangent, v3side(v3p(v.normal))); /* no usable texture coordinates here */
            v.tangent[3] = 1.0f;
        }
        size_t h = hash_vertex(&v) & (slots - 1);
        while (table[h] && memcmp(&b->corners[table[h] - 1], &v, sizeof v) != 0) h = (h + 1) & (slots - 1);
        if (!table[h]) {
            for (int k = 0; k < 3; k++) {
                if (v.pos[k] < m->lo[k]) m->lo[k] = v.pos[k];
                if (v.pos[k] > m->hi[k]) m->hi[k] = v.pos[k];
            }
            b->corners[kept++] = v; /* never ahead of i */
            table[h] = (uint32_t)kept;
        }
        m->indices[i] = table[h] - 1;
    }
    m->verts = b->corners;
    b->corners = NULL;
    m->vert_count = (uint32_t)kept;
    m->index_count = (uint32_t)b->count;
    m->has_uv = b->any_uv;
    if (b->part_count == 0 && !builder_part(b, NULL)) {
        ie_mesh_free(m);
        m = NULL;
        goto done;
    }
    b->parts[0].first = 0;
    for (size_t i = 0; i < b->part_count; i++) {
        const uint32_t next = i + 1 < b->part_count ? b->parts[i + 1].first : (uint32_t)b->count;
        if (next == b->parts[i].first) continue;
        b->parts[i].count = next - b->parts[i].first;
        b->parts[m->part_count++] = b->parts[i];
    }
    m->parts = b->parts;
    b->parts = NULL;
done:
    free(table);
    free(b->corners);
    free(b->parts);
    memset(b, 0, sizeof *b);
    return m;
}

/* ---- shapes ---- */

static const char *const SHAPES[IE_SHAPE_COUNT] = { "Sphere", "Cube", "Plane", "Cylinder", "Torus" };
const char *ie_shape_name(ie_shape s) { return (int)s >= 0 && s < IE_SHAPE_COUNT ? SHAPES[s] : ""; }

#define PI 3.14159265358979f

static ie_vertex surface_at(ie_shape s, float u, float v) {
    ie_vertex o;
    memset(&o, 0, sizeof o);
    const float a = u * 2.0f * PI;
    if (s == IE_SHAPE_SPHERE) {
        const float b = v * PI;
        v3put(o.normal, v3(-sinf(a) * sinf(b), cosf(b), -cosf(a) * sinf(b)));
        v3put(o.pos, v3p(o.normal));
    } else if (s == IE_SHAPE_CYLINDER) {
        v3put(o.normal, v3(-sinf(a), 0, -cosf(a)));
        v3put(o.pos, v3(o.normal[0] * 0.7f, 1.0f - 2.0f * v, o.normal[2] * 0.7f));
    } else {
        const float b = PI - v * 2.0f * PI; /* v = 0.5 is the outer rim */
        v3put(o.normal, v3(-sinf(a) * cosf(b), sinf(b), -cosf(a) * cosf(b)));
        v3put(o.pos, v3(-sinf(a) * (0.7f + 0.3f * cosf(b)), 0.3f * sinf(b), -cosf(a) * (0.7f + 0.3f * cosf(b))));
    }
    o.uv[0] = u;
    o.uv[1] = v;
    return o;
}

static void quad(mesh_builder *b, ie_vertex tl, ie_vertex tr, ie_vertex bl, ie_vertex br) {
    const ie_vertex t[6] = { tl, bl, br, tl, br, tr };
    for (int k = 0; k < 6; k += 3) {
        const vec3 p = v3p(t[k].pos), n = v3cross(v3sub(v3p(t[k + 1].pos), p), v3sub(v3p(t[k + 2].pos), p));
        if (v3dot(n, n) < 1e-14f) continue; /* at a pole */
        ie_vertex *c = builder_corners(b, 3);
        if (c) memcpy(c, t + k, 3 * sizeof *c);
    }
}

/* A flat square: centre, right and up directions, and its place in the texture. */
static void face(mesh_builder *b, vec3 c, vec3 r, vec3 up, float u0, float v0, float u1, float v1, int n) {
    const vec3 nrm = v3norm(v3cross(r, up), v3(0, 1, 0));
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            ie_vertex q[4];
            memset(q, 0, sizeof q);
            for (int k = 0; k < 4; k++) {
                const float s = (float)(x + (k & 1)) / (float)n, t = (float)(y + (k >> 1)) / (float)n;
                v3put(q[k].pos, v3add(c, v3add(v3mul(r, 2 * s - 1), v3mul(up, 1 - 2 * t))));
                v3put(q[k].normal, nrm);
                q[k].uv[0] = u0 + (u1 - u0) * s;
                q[k].uv[1] = v0 + (v1 - v0) * t;
            }
            quad(b, q[0], q[1], q[2], q[3]);
        }
    }
}

ie_mesh *ie_mesh_shape(ie_shape s) {
    mesh_builder b;
    memset(&b, 0, sizeof b);
    b.any_uv = b.missing_tangents = true;
    builder_part(&b, ie_shape_name(s));
    if (s == IE_SHAPE_PLANE)
        face(&b, v3(0, 0, 0), v3(1, 0, 0), v3(0, 0, -1), 0, 0, 1, 1, 32);
    else if (s == IE_SHAPE_CUBE) {
        const float k = 0.8f;
        /* Every side shows the whole picture. */
        face(&b, v3(0, 0, k), v3(k, 0, 0), v3(0, k, 0), 0, 0, 1, 1, 8);
        face(&b, v3(0, 0, -k), v3(-k, 0, 0), v3(0, k, 0), 0, 0, 1, 1, 8);
        face(&b, v3(k, 0, 0), v3(0, 0, -k), v3(0, k, 0), 0, 0, 1, 1, 8);
        face(&b, v3(-k, 0, 0), v3(0, 0, k), v3(0, k, 0), 0, 0, 1, 1, 8);
        face(&b, v3(0, k, 0), v3(k, 0, 0), v3(0, 0, -k), 0, 0, 1, 1, 8);
        face(&b, v3(0, -k, 0), v3(k, 0, 0), v3(0, 0, k), 0, 0, 1, 1, 8);
    } else {
        const int nu = 96, nv = s == IE_SHAPE_CYLINDER ? 16 : 48;
        for (int y = 0; y < nv; y++)
            for (int x = 0; x < nu; x++) {
                const float u0 = (float)x / (float)nu, u1 = (float)(x + 1) / (float)nu;
                const float v0 = (float)y / (float)nv, v1 = (float)(y + 1) / (float)nv;
                quad(&b, surface_at(s, u0, v0), surface_at(s, u1, v0), surface_at(s, u0, v1), surface_at(s, u1, v1));
            }
    }
    return builder_finish(&b);
}

/* ---- ray-casting tree: median splits on the widest axis ---- */

#define LEAF      4
#define MAX_STACK 64

typedef struct node {
    float lo[3], hi[3];
    uint32_t first; /* leaf: first entry in order[]; inner: second child */
    uint32_t count; /* 0 = inner; the first child follows its parent */
} node;

struct ie_bvh {
    const ie_mesh *m;
    node *nodes;
    uint32_t *order; /* triangle indices */
    uint32_t node_count;
};

typedef struct build {
    ie_bvh *b;
    float *centre;
} build;

static void corners(const ie_mesh *m, uint32_t tri, vec3 p[3]) {
    for (int k = 0; k < 3; k++) p[k] = v3p(m->verts[m->indices[(size_t)tri * 3 + (size_t)k]].pos);
}

/* Quickselect: the `k` smallest centres on an axis come first. */
static void split_at(uint32_t *a, uint32_t n, uint32_t k, const float *centre, int axis) {
    uint32_t lo = 0, hi = n - 1;
    while (lo < hi) {
        const float pivot = centre[(size_t)a[lo + (hi - lo) / 2] * 3 + (size_t)axis];
        uint32_t i = lo, j = hi;
        for (;;) {
            while (centre[(size_t)a[i] * 3 + (size_t)axis] < pivot) i++;
            while (centre[(size_t)a[j] * 3 + (size_t)axis] > pivot) j--;
            if (i >= j) break;
            const uint32_t t = a[i];
            a[i] = a[j];
            a[j] = t;
            i++;
            j--;
        }
        if (k <= j)
            hi = j;
        else
            lo = j + 1;
    }
}

static void build_node(build *q, uint32_t first, uint32_t count) {
    node *n = &q->b->nodes[q->b->node_count++];
    float clo[3], chi[3];
    for (int k = 0; k < 3; k++) {
        n->lo[k] = clo[k] = FLT_MAX;
        n->hi[k] = chi[k] = -FLT_MAX;
    }
    for (uint32_t i = first; i < first + count; i++) {
        const uint32_t t = q->b->order[i];
        vec3 p[3];
        corners(q->b->m, t, p);
        for (int c = 0; c < 3; c++) {
            const float f[3] = { p[c].x, p[c].y, p[c].z };
            for (int k = 0; k < 3; k++) {
                n->lo[k] = fminf(n->lo[k], f[k]);
                n->hi[k] = fmaxf(n->hi[k], f[k]);
            }
        }
        for (int k = 0; k < 3; k++) {
            clo[k] = fminf(clo[k], q->centre[(size_t)t * 3 + (size_t)k]);
            chi[k] = fmaxf(chi[k], q->centre[(size_t)t * 3 + (size_t)k]);
        }
    }
    if (count <= LEAF) {
        n->first = first;
        n->count = count;
        return;
    }
    int axis = 0;
    for (int k = 1; k < 3; k++)
        if (chi[k] - clo[k] > chi[axis] - clo[axis]) axis = k;
    const uint32_t half = count / 2;
    split_at(q->b->order + first, count, half, q->centre, axis);
    n->count = 0;
    build_node(q, first, half);
    n->first = q->b->node_count;
    build_node(q, first + half, count - half);
}

ie_bvh *ie_bvh_new(const ie_mesh *m) {
    const uint32_t n = m->index_count / 3;
    ie_bvh *b = (ie_bvh *)calloc(1, sizeof *b);
    build q = { b, (float *)malloc(((size_t)n * 3 + 1) * sizeof(float)) };
    if (b) {
        b->m = m;
        b->nodes = (node *)malloc(((size_t)n * 2 + 1) * sizeof(node));
        b->order = (uint32_t *)malloc(((size_t)n + 1) * sizeof(uint32_t));
    }
    if (!b || !q.centre || !b->nodes || !b->order || n == 0) {
        free(q.centre);
        ie_bvh_free(b);
        return NULL;
    }
    for (uint32_t t = 0; t < n; t++) {
        vec3 p[3];
        corners(m, t, p);
        v3put(q.centre + (size_t)t * 3, v3mul(v3add(p[0], v3add(p[1], p[2])), 1.0f / 3.0f));
        b->order[t] = t;
    }
    build_node(&q, 0, n);
    free(q.centre);
    return b;
}

void ie_bvh_free(ie_bvh *b) {
    if (!b) return;
    free(b->nodes);
    free(b->order);
    free(b);
}

static bool box_hit(const node *n, const float o[3], const float inv[3], float tmin, float tmax, float *at) {
    for (int k = 0; k < 3; k++) {
        float a = (n->lo[k] - o[k]) * inv[k], b = (n->hi[k] - o[k]) * inv[k];
        if (a > b) {
            const float t = a;
            a = b;
            b = t;
        }
        b *= 1.0000004f; /* rounding must not lose edges */
        if (a > tmin) tmin = a;
        if (b < tmax) tmax = b;
    }
    *at = tmin;
    return tmin <= tmax;
}

bool ie_bvh_ray(const ie_bvh *b, const float org[3], const float dir[3], float tmin, float tmax, ie_hit *hit) {
    const vec3 o = v3p(org), d = v3p(dir);
    float inv[3];
    for (int k = 0; k < 3; k++) inv[k] = 1.0f / (fabsf(dir[k]) > 1e-20f ? dir[k] : (dir[k] < 0 ? -1e-20f : 1e-20f));
    uint32_t stack[MAX_STACK];
    int sp = 0;
    bool found = false;
    float at;
    if (!box_hit(&b->nodes[0], org, inv, tmin, tmax, &at)) return false;
    stack[sp++] = 0;
    while (sp) {
        const uint32_t i = stack[--sp];
        const node *n = &b->nodes[i];
        if (n->count == 0) {
            float ta, tb;
            const uint32_t c0 = i + 1, c1 = n->first;
            const bool a = box_hit(&b->nodes[c0], org, inv, tmin, tmax, &ta);
            const bool c = box_hit(&b->nodes[c1], org, inv, tmin, tmax, &tb);
            if (a && c) {
                stack[sp++] = ta < tb ? c1 : c0;
                stack[sp++] = ta < tb ? c0 : c1;
            } else if (a)
                stack[sp++] = c0;
            else if (c)
                stack[sp++] = c1;
            continue;
        }
        for (uint32_t k = n->first; k < n->first + n->count; k++) {
            /* Moller and Trumbore, "Fast, Minimum Storage Ray/Triangle Intersection". */
            vec3 p[3];
            corners(b->m, b->order[k], p);
            const vec3 e1 = v3sub(p[1], p[0]), e2 = v3sub(p[2], p[0]), pv = v3cross(d, e2);
            const float det = v3dot(e1, pv);
            if (det == 0.0f) continue;
            const float id = 1.0f / det;
            const vec3 s = v3sub(o, p[0]);
            const float u = v3dot(s, pv) * id;
            if (!(u >= -1e-6f && u <= 1.000001f)) continue;
            const vec3 qv = v3cross(s, e1);
            const float v = v3dot(d, qv) * id;
            if (!(v >= -1e-6f && u + v <= 1.000001f)) continue;
            const float t = v3dot(e2, qv) * id;
            if (!(t > tmin && t < tmax)) continue;
            tmax = t;
            hit->t = t;
            hit->tri = b->order[k];
            hit->u = u;
            hit->v = v;
            found = true;
        }
    }
    return found;
}

void ie_bvh_sphere(const ie_bvh *b, const float c[3], float r, void (*fn)(void *, uint32_t), void *user) {
    uint32_t stack[MAX_STACK];
    int sp = 0;
    stack[sp++] = 0;
    while (sp) {
        const uint32_t i = stack[--sp];
        const node *n = &b->nodes[i];
        float q = 0;
        for (int k = 0; k < 3; k++) {
            const float e = c[k] < n->lo[k] ? n->lo[k] - c[k] : c[k] > n->hi[k] ? c[k] - n->hi[k] : 0.0f;
            q += e * e;
        }
        if (q > r * r) continue;
        if (n->count == 0) {
            stack[sp++] = n->first;
            stack[sp++] = i + 1;
            continue;
        }
        for (uint32_t k = n->first; k < n->first + n->count; k++) fn(user, b->order[k]);
    }
}
