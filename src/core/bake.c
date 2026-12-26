/* SPDX-License-Identifier: MIT */
/* Reference bakers on the CPU. The height filter is the Sobel operator. AO
 * uses cosine-weighted rays over the hemisphere (standard Monte Carlo). */
#include "ie/ie_bake.h"
#include "vec.h"

#include <stdlib.h>
#include <string.h>

#define MAX_REPEAT 4 /* textures across one triangle */
#define PADDING    8

static float unit(float v, float top) {
    v = v * 0.5f + 0.5f;
    return (v > 0 ? (v < 1 ? v : 1) : 0) * top + 0.5f;
}
static uint8_t unit_byte(float v) { return (uint8_t)unit(v, 255.0f); }

static float height_at(ie_format fmt, const void *px, int w, int h, int x, int y, bool wrap) {
    if (wrap) {
        x = (x + w) % w;
        y = (y + h) % h;
    } else {
        x = x < 0 ? 0 : x >= w ? w - 1 : x;
        y = y < 0 ? 0 : y >= h ? h - 1 : y;
    }
    const size_t at = ((size_t)y * (size_t)w + (size_t)x) * 4;
    if (fmt == IE_FMT_RGBA32F) {
        const float *p = (const float *)px + at;
        return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
    }
    if (fmt == IE_FMT_RGBA16) {
        const uint16_t *p = (const uint16_t *)px + at;
        return (0.2126f * (float)p[0] + 0.7152f * (float)p[1] + 0.0722f * (float)p[2]) / 65535.0f;
    }
    const uint8_t *p = (const uint8_t *)px + at;
    return (0.2126f * (float)p[0] + 0.7152f * (float)p[1] + 0.0722f * (float)p[2]) / 255.0f; /* Rec. 709 */
}

void ie_bake_normal_from_height(const uint8_t *px, int w, int h, float strength, bool wrap, uint8_t *out) {
    ie_bake_normal_from_height_px(IE_FMT_RGBA8, px, w, h, strength, wrap, out);
}

void ie_bake_normal_from_height_px(ie_format fmt, const void *px, int w, int h, float strength, bool wrap, void *out) {
    uint8_t *o8 = (uint8_t *)out;
    uint16_t *o16 = (uint16_t *)out;
    float *of = (float *)out;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++, o8 += 4, o16 += 4, of += 4) {
            float q[9];
            for (int k = 0; k < 9; k++) q[k] = height_at(fmt, px, w, h, x + k % 3 - 1, y + k / 3 - 1, wrap);
            const float dx = (q[2] + 2 * q[5] + q[8] - q[0] - 2 * q[3] - q[6]) / 8.0f * strength;
            const float dy = (q[6] + 2 * q[7] + q[8] - q[0] - 2 * q[1] - q[2]) / 8.0f * strength;
            const vec3 n = v3norm(v3(-dx, dy, 1), v3(0, 0, 1)); /* y counts down in images */
            const float v[3] = { n.x, n.y, n.z };
            if (fmt == IE_FMT_RGBA32F) {
                /* 128 of 255 is flat, as in the other formats. */
                for (int c = 0; c < 3; c++) of[c] = c < 2 ? v[c] * 0.5f + 128.0f / 255.0f : v[c] * 0.5f + 0.5f;
                of[3] = 1.0f;
            } else if (fmt == IE_FMT_RGBA16) {
                for (int c = 0; c < 3; c++) o16[c] = (uint16_t)unit(v[c], 65535.0f);
                o16[3] = 65535;
            } else {
                for (int c = 0; c < 3; c++) o8[c] = unit_byte(v[c]);
                o8[3] = 255;
            }
        }
    }
}

/* ---- model bakes ---- */

struct ie_bake {
    ie_bake_desc d;
    uint32_t *tri; /* triangle + 1 that owns each pixel, 0 = none */
    uint8_t *px;
    float *curve; /* per vertex of the surface that is measured */
    float size;   /* diagonal of the model */
};

typedef struct surf {
    vec3 p, n;
} surf;

static surf at_surface(const ie_mesh *m, uint32_t tri, const float w[3]) {
    surf s = { { 0, 0, 0 }, { 0, 0, 0 } };
    for (int k = 0; k < 3; k++) {
        const ie_vertex *v = &m->verts[m->indices[(size_t)tri * 3 + (size_t)k]];
        s.p = v3add(s.p, v3mul(v3p(v->pos), w[k]));
        s.n = v3add(s.n, v3mul(v3p(v->normal), w[k]));
    }
    s.n = v3norm(s.n, v3(0, 1, 0));
    return s;
}

static bool uv_weights(const ie_mesh *m, uint32_t tri, float u, float v, float w[3]) {
    const float *a = m->verts[m->indices[(size_t)tri * 3]].uv, *b = m->verts[m->indices[(size_t)tri * 3 + 1]].uv;
    const float *c = m->verts[m->indices[(size_t)tri * 3 + 2]].uv;
    const float area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
    if (fabsf(area) < 1e-20f) return false;
    w[1] = ((u - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (v - a[1])) / area;
    w[2] = ((b[0] - a[0]) * (v - a[1]) - (u - a[0]) * (b[1] - a[1])) / area;
    w[0] = 1 - w[1] - w[2];
    return true;
}

/* Mean curvature estimate per vertex: how much the normal turns along each
 * edge. Vertices at the same place count as one. */
static float *curvature(const ie_mesh *m) {
    const size_t n = m->vert_count;
    size_t slots = 1024;
    while (slots < n * 2) slots *= 2;
    uint32_t *table = (uint32_t *)calloc(slots, 4), *same = (uint32_t *)malloc((n + 1) * 4);
    float *sum = (float *)calloc(n + 1, sizeof(float)), *cnt = (float *)calloc(n + 1, sizeof(float));
    vec3 *nrm = (vec3 *)calloc(n + 1, sizeof(vec3));
    if (table && same && sum && cnt && nrm) {
        for (size_t i = 0; i < n; i++) {
            uint32_t k[3];
            memcpy(k, m->verts[i].pos, 12);
            size_t h = (k[0] * 73856093u ^ k[1] * 19349663u ^ k[2] * 83492791u);
            h = (h ^ h >> 13) & (slots - 1);
            while (table[h] && memcmp(m->verts[table[h] - 1].pos, m->verts[i].pos, 12) != 0) h = (h + 1) & (slots - 1);
            if (!table[h]) table[h] = (uint32_t)i + 1;
            same[i] = table[h] - 1;
            nrm[same[i]] = v3add(nrm[same[i]], v3p(m->verts[i].normal));
        }
        for (size_t i = 0; i < n; i++) nrm[i] = v3norm(nrm[i], v3(0, 0, 0));
        for (uint32_t i = 0; i < m->index_count; i++) {
            const uint32_t next = i % 3 == 2 ? i - 2 : i + 1;
            const uint32_t a = same[m->indices[i]], b = same[m->indices[next]];
            const vec3 e = v3sub(v3p(m->verts[a].pos), v3p(m->verts[b].pos));
            const float l2 = v3dot(e, e);
            if (l2 < 1e-20f) continue;
            const float c = v3dot(v3sub(nrm[a], nrm[b]), e) / l2;
            sum[a] += c;
            sum[b] += c;
            cnt[a] += 1;
            cnt[b] += 1;
        }
        for (size_t i = 0; i < n; i++)
            if (cnt[i] > 0) sum[i] /= cnt[i];
        for (size_t i = 0; i < n; i++) sum[i] = sum[same[i]]; /* the first one comes first */
    } else {
        free(sum);
        sum = NULL;
    }
    free(table);
    free(same);
    free(cnt);
    free(nrm);
    return sum;
}

ie_bake *ie_bake_new(const ie_bake_desc *desc) {
    const int w = desc->width, h = desc->height;
    if (!desc->low || !desc->low->has_uv || !ie_doc_size_ok(w, h)) return NULL;
    if (desc->high && !desc->high_bvh) return NULL;
    if (desc->kind == IE_BAKE_NORMAL && !desc->high) return NULL;
    if (desc->kind == IE_BAKE_AO && !desc->high && !desc->low_bvh) return NULL;
    ie_bake *b = (ie_bake *)calloc(1, sizeof *b);
    if (!b) return NULL;
    b->d = *desc;
    b->tri = (uint32_t *)calloc((size_t)w * (size_t)h, 4);
    b->px = (uint8_t *)calloc((size_t)w * (size_t)h, 4);
    const ie_mesh *surface = desc->high ? desc->high : desc->low, *m = desc->low;
    if (desc->kind == IE_BAKE_CURVATURE) b->curve = curvature(surface);
    if (!b->tri || !b->px || (desc->kind == IE_BAKE_CURVATURE && !b->curve)) {
        ie_bake_free(b);
        return NULL;
    }
    b->size = v3len(v3sub(v3p(m->hi), v3p(m->lo)));
    for (uint32_t t = 0; t < m->index_count / 3; t++) {
        float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
        for (int k = 0; k < 3; k++) {
            const float *uv = m->verts[m->indices[(size_t)t * 3 + (size_t)k]].uv;
            for (int c = 0; c < 2; c++) {
                lo[c] = fminf(lo[c], uv[c]);
                hi[c] = fmaxf(hi[c], uv[c]);
            }
        }
        /* Textures repeat, so what lies outside the 0..1 square lands in it
         * too, but only where nothing else is: it is often a copy. */
        if (!(fabsf(lo[0]) < 1000 && fabsf(lo[1]) < 1000 && hi[0] - lo[0] < MAX_REPEAT && hi[1] - lo[1] < MAX_REPEAT))
            continue;
        const bool inside = lo[0] >= 0 && lo[1] >= 0 && hi[0] <= 1 && hi[1] <= 1;
        const int x0 = (int)floorf(lo[0] * (float)w), x1 = (int)ceilf(hi[0] * (float)w);
        const int y0 = (int)floorf(lo[1] * (float)h), y1 = (int)ceilf(hi[1] * (float)h);
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                float q[3];
                if (!uv_weights(m, t, ((float)x + 0.5f) / (float)w, ((float)y + 0.5f) / (float)h, q)) break;
                if (q[0] < 0 || q[1] < 0 || q[2] < 0) continue;
                uint32_t *at = &b->tri[(size_t)ie_floormod(y, h) * (size_t)w + (size_t)ie_floormod(x, w)];
                if (inside || !*at) *at = t + 1;
            }
    }
    return b;
}

static float radical(uint32_t i) { /* van der Corput sequence */
    i = i << 16 | i >> 16;
    i = (i & 0x55555555u) << 1 | (i & 0xAAAAAAAAu) >> 1;
    i = (i & 0x33333333u) << 2 | (i & 0xCCCCCCCCu) >> 2;
    i = (i & 0x0F0F0F0Fu) << 4 | (i & 0xF0F0F0F0u) >> 4;
    i = (i & 0x00FF00FFu) << 8 | (i & 0xFF00FF00u) >> 8;
    return (float)i * 2.3283064e-10f;
}

static float occlusion(const ie_bake *b, const ie_bvh *bvh, surf s, uint32_t seed) {
    const vec3 t = v3side(s.n), u = v3cross(s.n, t);
    seed = (seed ^ seed >> 15) * 0x2C1B3C6Du;
    seed = (seed ^ seed >> 12) * 0x297A2D39u;
    seed ^= seed >> 15;
    const float spin = (float)(seed & 0xFFFF) / 65536.0f, lift = (float)(seed >> 16) / 65536.0f;
    const float eps = b->size * 1e-4f, org[3] = { s.p.x + s.n.x * eps, s.p.y + s.n.y * eps, s.p.z + s.n.z * eps };
    int open = 0;
    const int n = b->d.samples > 0 ? b->d.samples : 64;
    for (int i = 0; i < n; i++) {
        float e = radical((uint32_t)i) + lift;
        e -= floorf(e);
        const float phi = 6.2831853f * (((float)i + 0.5f) / (float)n + spin), r = sqrtf(e), z = sqrtf(1 - e);
        const vec3 d = v3add(v3mul(t, r * cosf(phi)), v3add(v3mul(u, r * sinf(phi)), v3mul(s.n, z)));
        const float dir[3] = { d.x, d.y, d.z };
        ie_hit hit;
        if (!ie_bvh_ray(bvh, org, dir, 0, b->size * b->d.reach, &hit)) open++;
    }
    return (float)open / (float)n;
}

/* The weights at (u, v), in whichever repeat of the texture the triangle is. */
static bool find_weights(const ie_mesh *m, uint32_t t, float u, float v, float q[3]) {
    float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f };
    for (int k = 0; k < 3; k++) {
        const float *uv = m->verts[m->indices[(size_t)t * 3 + (size_t)k]].uv;
        for (int c = 0; c < 2; c++) {
            lo[c] = fminf(lo[c], uv[c]);
            hi[c] = fmaxf(hi[c], uv[c]);
        }
    }
    float best = -1e30f, r[3];
    for (float oy = floorf(lo[1]); oy <= hi[1]; oy++)
        for (float ox = floorf(lo[0]); ox <= hi[0]; ox++) {
            if (!uv_weights(m, t, u + ox, v + oy, r)) return false;
            const float least = fminf(r[0], fminf(r[1], r[2]));
            if (least > best) {
                best = least;
                memcpy(q, r, sizeof r);
            }
            if (least >= 0) return true;
        }
    return best > -1e-3f; /* rounding at the rim */
}

void ie_bake_rows(ie_bake *b, int y0, int y1) {
    const ie_mesh *low = b->d.low, *high = b->d.high;
    const int w = b->d.width, h = b->d.height;
    for (int y = y0; y < y1; y++) {
        for (int x = 0; x < w; x++) {
            const size_t i = (size_t)y * (size_t)w + (size_t)x;
            float q[3];
            if (!b->tri[i]) continue;
            const uint32_t tri = b->tri[i] - 1;
            if (!find_weights(low, tri, ((float)x + 0.5f) / (float)w, ((float)y + 0.5f) / (float)h, q)) continue;
            const float r[3] = { q[0], q[1], q[2] };
            const surf base = at_surface(low, tri, q);
            surf s = base;
            const ie_mesh *m = low;
            uint32_t hit_tri = tri;
            uint8_t *out = b->px + i * 4;
            if (high) {
                /* From outside inwards, so that the outermost detail wins. */
                const float reach = b->size * b->d.distance;
                const vec3 o = v3add(base.p, v3mul(base.n, reach));
                const float org[3] = { o.x, o.y, o.z }, dir[3] = { -base.n.x, -base.n.y, -base.n.z };
                ie_hit hit;
                if (!ie_bvh_ray(b->d.high_bvh, org, dir, 0, reach * 2, &hit)) {
                    if (b->d.kind != IE_BAKE_NORMAL) continue;
                    out[0] = out[1] = 128;
                    out[2] = out[3] = 255; /* the detailed model is not here */
                    continue;
                }
                q[0] = 1 - hit.u - hit.v;
                q[1] = hit.u;
                q[2] = hit.v;
                m = high;
                hit_tri = hit.tri;
                s = at_surface(high, hit.tri, q);
            }
            out[3] = 255;
            if (b->d.kind == IE_BAKE_NORMAL) {
                vec3 t = v3(0, 0, 0);
                for (int k = 0; k < 3; k++)
                    t = v3add(t, v3mul(v3p(low->verts[low->indices[(size_t)tri * 3 + (size_t)k]].tangent), r[k]));
                const float sign = low->verts[low->indices[(size_t)tri * 3]].tangent[3];
                /* The same basis as the shader: not orthogonalised, bitangent from the cross product. */
                const vec3 bt = v3mul(v3cross(base.n, t), sign);
                const vec3 c0 = v3cross(bt, base.n), c1 = v3cross(base.n, t), c2 = v3cross(t, bt);
                const float det = v3dot(t, c0);
                const vec3 n = fabsf(det) < 1e-12f ? v3(0, 0, 1)
                                                   : v3norm(v3mul(v3(v3dot(s.n, c0), v3dot(s.n, c1), v3dot(s.n, c2)),
                                                                  det > 0 ? 1.0f : -1.0f),
                                                            v3(0, 0, 1));
                out[0] = unit_byte(n.x);
                out[1] = unit_byte(n.y);
                out[2] = unit_byte(n.z);
            } else if (b->d.kind == IE_BAKE_AO) {
                const float a = occlusion(b, high ? b->d.high_bvh : b->d.low_bvh, s, (uint32_t)i * 2654435761u);
                out[0] = out[1] = out[2] = (uint8_t)(a * 255.0f + 0.5f);
            } else {
                float c = 0;
                for (int k = 0; k < 3; k++) c += b->curve[m->indices[(size_t)hit_tri * 3 + (size_t)k]] * q[k];
                c *= b->size * 0.05f;
                out[0] = out[1] = out[2] = unit_byte(c / (1.0f + fabsf(c)));
            }
        }
    }
    (void)h;
}

const uint8_t *ie_bake_finish(ie_bake *b) {
    const int w = b->d.width, h = b->d.height;
    /* Each pass grows the islands by one pixel. The owner map marks what is
     * new, so that a pass does not feed on itself. */
    for (int pass = 0; pass < PADDING; pass++) {
        const uint32_t mark = 0xFFFFFFFFu - (uint32_t)pass;
        bool any = false;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const size_t i = (size_t)y * (size_t)w + (size_t)x;
                if (b->px[i * 4 + 3]) continue;
                unsigned sum[3] = { 0, 0, 0 }, n = 0;
                for (int k = 0; k < 9; k++) {
                    const int sx = x + k % 3 - 1, sy = y + k / 3 - 1;
                    if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
                    const size_t j = (size_t)sy * (size_t)w + (size_t)sx;
                    if (!b->px[j * 4 + 3] || b->tri[j] == mark) continue;
                    for (int c = 0; c < 3; c++) sum[c] += b->px[j * 4 + (size_t)c];
                    n++;
                }
                if (!n) continue;
                for (int c = 0; c < 3; c++) b->px[i * 4 + (size_t)c] = (uint8_t)((sum[c] + n / 2) / n);
                b->px[i * 4 + 3] = 255;
                b->tri[i] = mark;
                any = true;
            }
        }
        if (!any) break;
    }
    return b->px;
}

void ie_bake_free(ie_bake *b) {
    if (!b) return;
    free(b->tri);
    free(b->px);
    free(b->curve);
    free(b);
}
