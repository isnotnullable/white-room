/* SPDX-License-Identifier: MIT */
/* Three-component vectors for the mesh code. */
#ifndef IE_VEC_H
#define IE_VEC_H
#include <math.h>

typedef struct vec3 { float x, y, z; } vec3;
static inline vec3  v3(float x, float y, float z) { vec3 v = { x, y, z }; return v; }
static inline vec3  v3p(const float *p)           { return v3(p[0], p[1], p[2]); }
static inline void  v3put(float *p, vec3 v)       { p[0] = v.x; p[1] = v.y; p[2] = v.z; }
static inline vec3  v3add(vec3 a, vec3 b)         { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec3  v3sub(vec3 a, vec3 b)         { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec3  v3mul(vec3 a, float k)        { return v3(a.x * k, a.y * k, a.z * k); }
static inline float v3dot(vec3 a, vec3 b)         { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec3  v3cross(vec3 a, vec3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline float v3len(vec3 a)                 { return sqrtf(v3dot(a, a)); }
static inline vec3  v3norm(vec3 a, vec3 fallback) {
    const float l = v3len(a);
    return l > 1e-20f ? v3mul(a, 1.0f / l) : fallback;
}
/* Any unit vector at a right angle to n. */
static inline vec3  v3side(vec3 n) {
    return v3norm(fabsf(n.x) < 0.7f ? v3cross(n, v3(1, 0, 0)) : v3cross(n, v3(0, 1, 0)), v3(1, 0, 0));
}
#endif
