/* SPDX-License-Identifier: MIT */
/* The textures of the example materials. Everything is worked out from noise
 * that repeats: value noise, its sum over several sizes, and cellular noise
 * (S. Worley, "A Cellular Texture Basis Function", 1996). */
#include "ie/ie_examples.h"
#include "ie/ie_canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265f

/* One point of a material. Colours are sRGB, everything runs from 0 to 1. */
typedef struct texel {
    float height;
    float colour[3], roughness, metallic, emissive[3];
    float second;        /* another height: ripples or grain, for a normal map of its own */
    float flow[2], foam; /* to the right and down, -1..1 */
} texel;

/* ---- noise ---- */

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float mixf(float a, float b, float t) { return a + (b - a) * t; }
static float smooth(float a, float b, float x) {
    x = clamp01((x - a) / (b - a));
    return x * x * (3 - 2 * x);
}
static int wrap(int a, int n) {
    a %= n;
    return a < 0 ? a + n : a;
}

static uint32_t hash(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x8DA6B343u ^ (uint32_t)y * 0xD8163841u ^ seed * 0xCB1AB31Fu;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    return h ^ h >> 15;
}
static float rnd(int x, int y, uint32_t seed) { return (float)(hash(x, y, seed) >> 8) / 16777215.0f; }

/* u and v run from 0 to 1 over the texture, which holds nx x ny cells. */
static float value(float u, float v, int nx, int ny, uint32_t seed) {
    const float x = u * (float)nx, y = v * (float)ny, fx = floorf(x), fy = floorf(y);
    const int x0 = wrap((int)fx, nx), y0 = wrap((int)fy, ny), x1 = (x0 + 1) % nx, y1 = (y0 + 1) % ny;
    const float s = smooth(0, 1, x - fx), t = smooth(0, 1, y - fy);
    return mixf(mixf(rnd(x0, y0, seed), rnd(x1, y0, seed), s), mixf(rnd(x0, y1, seed), rnd(x1, y1, seed), s), t);
}

static float fbm(float u, float v, int nx, int ny, int octaves, uint32_t seed) {
    float sum = 0, a = 0.5f, all = 0;
    for (int i = 0; i < octaves; i++, nx *= 2, ny *= 2, a *= 0.5f) {
        sum += a * value(u, v, nx, ny, seed + (uint32_t)i);
        all += a;
    }
    return sum / all;
}

/* Distance to the nearest point and the one after it, in cells. */
typedef struct cells {
    float one, two;
    int x, y;
} cells;
static cells cellular(float u, float v, int nx, int ny, float jitter, uint32_t seed) {
    const float x = u * (float)nx, y = v * (float)ny;
    const int cx = (int)floorf(x), cy = (int)floorf(y);
    cells c = { 9, 9, 0, 0 };
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            const int kx = wrap(cx + i, nx), ky = wrap(cy + j, ny);
            const float dx = (float)(cx + i) + 0.5f + (rnd(kx, ky, seed) - 0.5f) * jitter - x;
            const float dy = (float)(cy + j) + 0.5f + (rnd(kx, ky, seed + 77) - 0.5f) * jitter - y;
            const float d = sqrtf(dx * dx + dy * dy);
            if (d < c.one) {
                c.two = c.one;
                c.one = d;
                c.x = kx;
                c.y = ky;
            } else if (d < c.two)
                c.two = d;
        }
    return c;
}

static void rgb(float out[3], float r, float g, float b) {
    out[0] = r;
    out[1] = g;
    out[2] = b;
}
static void blend(float c[3], float r, float g, float b, float t) {
    c[0] = mixf(c[0], r, t);
    c[1] = mixf(c[1], g, t);
    c[2] = mixf(c[2], b, t);
}
static void scale(float c[3], float k) {
    for (int i = 0; i < 3; i++) c[i] = clamp01(c[i] * k);
}

/* Distance into a box with round corners around (0, 0), negative inside. */
static float box(float x, float y, float hx, float hy, float r) {
    const float qx = fabsf(x) - hx + r, qy = fabsf(y) - hy + r;
    const float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

/* ---- materials ---- */

static void bricks(float u, float v, texel *t) {
    enum { COLS = 4, ROWS = 8 };
    const float rough = fbm(u, v, 16, 16, 5, 1), grain = fbm(u, v, 96, 96, 3, 9);
    const float wu = u + (fbm(u, v, 24, 24, 3, 20) - 0.5f) * 0.008f,
                wv = v + (fbm(u, v, 24, 24, 3, 30) - 0.5f) * 0.008f;
    const float y = wv * ROWS, row = floorf(y), x = wu * COLS + 0.5f * (float)(wrap((int)row, 2)), col = floorf(x);
    const int cx = wrap((int)col, COLS), cy = wrap((int)row, ROWS);
    const float d = -box((x - col - 0.5f) / COLS, (y - row - 0.5f) / ROWS, 0.5f / COLS - 0.007f, 0.5f / ROWS - 0.007f,
                         0.012f);
    const float face = smooth(0, 0.012f, d), one = rnd(cx, cy, 5), two = rnd(cx, cy, 6);
    const float pits = smooth(0.62f, 0.8f, fbm(u, v, 40, 40, 3, 50)) * face;
    t->height = mixf(0.2f + grain * 0.12f, 0.68f + one * 0.16f + (rough - 0.5f) * 0.3f, face) - pits * 0.12f +
                (grain - 0.5f) * 0.06f;
    float c[3];
    rgb(c, 0.60f, 0.29f, 0.21f);
    blend(c, 0.45f, 0.20f, 0.17f, one);
    blend(c, 0.72f, 0.45f, 0.30f, two * two * 0.7f);
    scale(c, 0.78f + rough * 0.45f - pits * 0.25f);
    const float m = 0.62f + grain * 0.2f;
    blend(c, m, m * 0.96f, m * 0.88f, 1 - face);
    memcpy(t->colour, c, sizeof c);
    t->roughness = mixf(0.95f, 0.72f + rough * 0.2f, face);
}

static void cobbles(float u, float v, texel *t) {
    const float wu = u + (fbm(u, v, 12, 12, 2, 3) - 0.5f) * 0.03f, wv = v + (fbm(u, v, 12, 12, 2, 4) - 0.5f) * 0.03f;
    const cells c = cellular(wu, wv, 7, 7, 0.75f, 11);
    const float d = c.two - c.one, stone = smooth(0.06f, 0.2f, d), dome = smooth(0.0f, 0.75f, d);
    const float n = fbm(u, v, 20, 20, 5, 40), grit = fbm(u, v, 90, 90, 3, 60), tint = rnd(c.x, c.y, 8),
                up = rnd(c.x, c.y, 9);
    t->height = mixf(0.2f + (fbm(u, v, 5, 5, 3, 70) - 0.5f) * 0.3f + grit * 0.08f,
                     0.45f + dome * 0.32f + up * 0.13f + (n - 0.5f) * 0.18f, stone);
    t->height -= smooth(0.45f, 0.68f, fbm(u, v, 3, 3, 2, 21)) * 0.42f; /* where the ground has sunk */
    t->height = clamp01(t->height);
    rgb(t->colour, 0.47f, 0.46f, 0.45f);
    blend(t->colour, 0.38f, 0.42f, 0.47f, tint);
    blend(t->colour, 0.56f, 0.47f, 0.39f, up * up * 0.8f);
    scale(t->colour, 0.65f + n * 0.7f);
    blend(t->colour, 0.27f + grit * 0.14f, 0.24f + grit * 0.12f, 0.18f + grit * 0.1f, 1 - stone);
    blend(t->colour, 0.26f, 0.33f, 0.13f,
          (1 - smooth(0.1f, 0.35f, d)) * smooth(0.5f, 0.65f, fbm(u, v, 6, 6, 4, 90)) * 0.8f);
    t->roughness = mixf(0.95f, 0.55f + n * 0.3f, stone);
}

static void rock(float u, float v, texel *t) {
    const float wu = u + (fbm(u, v, 8, 4, 4, 1) - 0.5f) * 0.09f, wv = v + (fbm(u, v, 8, 4, 4, 2) - 0.5f) * 0.18f;
    const cells big = cellular(wu, wv, 8, 4, 1, 3), small = cellular(wu, wv, 22, 11, 1, 4);
    const float ridge = 1 - fabsf(fbm(wu, wv, 10, 5, 6, 5) * 2 - 1), n = fbm(u, v, 32, 16, 5, 6);
    const float facet = 1 - big.one * 0.7f, crack = smooth(0, 0.09f, big.two - big.one);
    t->height = clamp01(0.1f + facet * 0.4f + ridge * 0.22f + (1 - small.one) * 0.14f + (n - 0.5f) * 0.22f -
                        (1 - crack) * 0.2f);
    rgb(t->colour, 0.42f, 0.39f, 0.36f);
    blend(t->colour, 0.53f, 0.46f, 0.38f, smooth(0.4f, 0.7f, fbm(u, v, 6, 3, 4, 7)));
    scale(t->colour, 0.5f + n * 0.5f + t->height * 0.5f);
    t->roughness = 0.7f + n * 0.25f;
}

static void painted_metal(float u, float v, texel *t) {
    const float n = fbm(u, v, 8, 8, 6, 1), fine = fbm(u, v, 64, 64, 3, 2);
    const float brushed = value(u, v, 6, 380, 3) * 0.6f + value(u, v, 14, 512, 4) * 0.4f;
    /* Two plates, with a gap between them and rivets along the edges. */
    const float py = v * 2 - floorf(v * 2), edge = -box(u - 0.5f, (py - 0.5f) * 0.5f, 0.496f, 0.246f, 0.02f);
    const float plate = smooth(0, 0.008f, edge);
    const float rx = u * 8 - floorf(u * 8) - 0.5f, ry = (0.5f - fabsf(py - 0.5f)) * 0.5f - 0.035f;
    const float r = sqrtf(rx * rx / 64 + ry * ry), rivet = r < 0.013f ? sqrtf(1 - r * r / (0.013f * 0.013f)) : 0,
                ring = smooth(0.02f, 0.013f, r);
    /* Paint comes off at edges, on rivets and where the noise says so. */
    const float wear = n * 0.85f + fine * 0.25f + smooth(0.035f, 0, edge) * 0.16f + rivet * 0.07f + ring * 0.05f;
    const float bare = smooth(0.66f, 0.675f, wear),
                rust = smooth(0.61f, 0.66f, wear) * (1 - smooth(0.70f, 0.76f, wear + fine * 0.05f));
    t->height = 0.15f + plate * 0.45f + rivet * 0.33f - bare * 0.045f + rust * fine * 0.05f + (n - 0.5f) * 0.04f +
                (1 - bare) * (fine - 0.5f) * 0.012f;
    const float stripe = (u + v) * 8;
    const bool band = py > 0.36f && py < 0.64f && v > 0.5f;
    if (band && stripe - floorf(stripe) < 0.5f)
        rgb(t->colour, 0.12f, 0.12f, 0.13f);
    else if (band)
        rgb(t->colour, 0.93f, 0.68f, 0.10f);
    else
        rgb(t->colour, 0.16f, 0.42f, 0.45f);
    scale(t->colour, 0.82f + n * 0.35f);
    const float steel = 0.66f + brushed * 0.16f;
    blend(t->colour, steel, steel * 0.985f, steel * 0.96f, bare);
    blend(t->colour, 0.40f + fine * 0.2f, 0.19f + fine * 0.12f, 0.09f, rust);
    blend(t->colour, 0.10f, 0.09f, 0.08f, (1 - plate) * 0.85f);
    t->metallic = bare * (1 - rust) * plate;
    t->roughness = mixf(mixf(0.36f + fine * 0.14f, 0.24f + brushed * 0.22f, bare), 0.92f,
                        rust > 1 - plate ? rust : 1 - plate);
}

static void sci_fi(float u, float v, texel *t) {
    const float n = fbm(u, v, 10, 10, 5, 1), fine = fbm(u, v, 128, 128, 2, 2);
    const float x = u - 0.5f, y = v - 0.5f, ax = fabsf(x), ay = fabsf(y);
    const float outer = -box(x, y, 0.492f, 0.492f, 0.05f), inner = box(x, y, 0.27f, 0.27f, 0.09f),
                core = box(x, y, 0.17f, 0.17f, 0.05f);
    float h = 0.2f + 0.4f * smooth(0, 0.012f, outer);
    h += 0.16f * smooth(0.0f, 0.012f, inner);             /* the frame stands out */
    h -= 0.22f * smooth(0.004f, 0, fabsf(inner - 0.03f)); /* a groove around it */
    h += 0.24f * smooth(0.0f, -0.02f, core);
    /* Cuts from the frame to the corners, and vents beside the middle. */
    if (inner > 0.035f) h -= 0.2f * smooth(0.004f, 0.001f, fabsf(ax - ay) * 0.7071f);
    const float vent = ay * 34 - floorf(ay * 34);
    const bool vents = ax > 0.335f && ax < 0.45f && ay < 0.147f;
    if (vents) h -= 0.3f * smooth(0.25f, 0.4f, vent) * smooth(0.95f, 0.8f, vent);
    /* Bolts in the corners. */
    const float bx = ax - 0.425f, by = ay - 0.425f, bolt = sqrtf(bx * bx + by * by);
    h += 0.14f * smooth(0.024f, 0.019f, bolt) - 0.2f * smooth(0.012f, 0.009f,
                                                              fabsf(bx) * 0.866f + fabsf(by) * 0.5f > fabsf(by)
                                                                  ? fabsf(bx) * 0.866f + fabsf(by) * 0.5f
                                                                  : fabsf(by));
    /* Light: a ring in the recess, and bars at the top and bottom. */
    const float ring = smooth(0.012f, 0.007f, fabsf(core - 0.05f));
    const float bar = smooth(0.0f, -0.004f, box(x, ay - 0.39f, 0.13f, 0.012f, 0.012f));
    const float light = ring > bar ? ring : bar;
    h -= 0.1f * bar;
    t->height = clamp01(h + (fine - 0.5f) * 0.008f);
    const bool dark = inner < 0 && core > 0;
    rgb(t->colour, 0.44f, 0.47f, 0.52f);
    if (dark) rgb(t->colour, 0.17f, 0.18f, 0.21f);
    if (core < -0.012f) rgb(t->colour, 0.80f, 0.42f, 0.13f);
    scale(t->colour, 0.75f + n * 0.5f);
    blend(t->colour, 0.02f, 0.05f, 0.06f, light);
    const float scratch = smooth(0.70f, 0.78f, value(u, v, 220, 9, 7) * 0.6f + n * 0.5f);
    blend(t->colour, 0.75f, 0.76f, 0.78f, scratch * 0.5f * (1 - light));
    t->metallic = light > 0.5f ? 0 : core < -0.012f ? scratch * 0.5f : 0.9f;
    t->roughness = clamp01(0.28f + n * 0.3f - scratch * 0.1f);
    rgb(t->emissive, 0.12f * light, 0.85f * light, 1.0f * light);
}

static void lava(float u, float v, texel *t) {
    const float wu = u + (fbm(u, v, 12, 6, 4, 1) - 0.5f) * 0.05f, wv = v + (fbm(u, v, 12, 6, 4, 2) - 0.5f) * 0.10f;
    const cells c = cellular(wu, wv, 12, 6, 0.95f, 3), s = cellular(wu, wv, 30, 15, 1, 4);
    const float d = c.two - c.one, n = fbm(u, v, 32, 16, 5, 5),
                wide = 0.05f + 0.16f * smooth(0.35f, 0.7f, fbm(u, v, 6, 3, 3, 6));
    const float crust = smooth(wide * 0.6f, wide + 0.12f, d),
                thin = smooth(0.05f, 0.0f, s.two - s.one) * smooth(0.6f, 0.3f, d);
    t->height = clamp01(mixf(0.12f + n * 0.05f, 0.5f + smooth(0, 0.7f, d) * 0.22f + (n - 0.5f) * 0.45f, crust) -
                        thin * 0.12f);
    const float k = 0.10f + n * 0.13f;
    rgb(t->colour, k * 1.08f, k, k * 0.97f);
    t->roughness = mixf(0.5f, 0.78f + n * 0.2f, crust);
    const float melt = clamp01((1 - crust) + thin * 0.45f), core = smooth(wide, 0, d);
    rgb(t->emissive, melt, melt * (0.36f + core * 0.38f), melt * core * 0.03f);
}

static void leather(float u, float v, texel *t) {
    const float wu = u + (fbm(u, v, 20, 10, 3, 1) - 0.5f) * 0.02f, wv = v + (fbm(u, v, 20, 10, 3, 2) - 0.5f) * 0.04f;
    const cells c = cellular(wu, wv, 84, 42, 0.95f, 3);
    const float d = c.two - c.one, pad = smooth(0, 0.4f, d), n = fbm(u, v, 12, 6, 5, 5);
    const float fold = smooth(0.035f, 0, fabsf(fbm(u, v, 5, 3, 3, 6) - 0.5f)); /* long creases */
    t->height = clamp01(0.3f + pad * 0.4f + rnd(c.x, c.y, 4) * 0.08f + (n - 0.5f) * 0.3f - fold * 0.25f);
    rgb(t->colour, 0.40f, 0.23f, 0.14f);
    blend(t->colour, 0.29f, 0.14f, 0.08f, clamp01((1 - pad) * 0.8f + fold * 0.6f));
    blend(t->colour, 0.52f, 0.33f, 0.21f, smooth(0.5f, 0.75f, n) * pad * 0.7f);
    t->roughness = 0.42f + (1 - pad) * 0.25f + (n - 0.5f) * 0.25f;
    /* The grain: pores and fine wrinkles, small enough to repeat many times. */
    const cells g = cellular(u, v, 28, 14, 1, 8);
    t->second = smooth(0, 0.35f, g.two - g.one) * 0.6f + fbm(u, v, 40, 20, 3, 9) * 0.4f;
}

static void cloth(float u, float v, texel *t) {
    enum { NX = 120, NY = 60 }; /* threads, two over and two under */
    const float x = u * NX + 0.5f, y = v * NY + 0.5f, fx = x - floorf(x) - 0.5f, fy = y - floorf(y) - 0.5f;
    const int ix = (int)floorf(x), iy = (int)floorf(y);
    const bool over = wrap(ix + iy, 4) < 2;
    const float across = over ? fx : fy;
    /* Where along the float of two threads this is, for the way it curves. */
    const int step = wrap(ix + iy, 4) % 2;
    const float along = over ? ((float)(step) + fy + 0.5f) / 2 : ((float)(step) + fx + 0.5f) / 2;
    const float round = sqrtf(clamp01(1 - across * across * 4.2f)), arch = sinf(clamp01(along) * PI);
    const float twist = 0.5f + 0.5f * sinf(((over ? fy : fx) * 2.0f + across * 1.6f) * 2 * PI),
                n = fbm(u, v, 24, 12, 4, 3), fuzz = value(u, v, 700, 350, 4);
    t->height = clamp01(0.12f + round * (0.35f + 0.35f * arch) + twist * round * 0.08f + (n - 0.5f) * 0.12f +
                        (fuzz - 0.5f) * 0.05f);
    /* A checked pattern of its own, worked out for each thread. */
    const int k = wrap((over ? ix : iy) + 3, 20);
    if (k < 7)
        rgb(t->colour, 0.50f, 0.12f, 0.17f);
    else if (k < 9)
        rgb(t->colour, 0.86f, 0.78f, 0.62f);
    else if (k < 16)
        rgb(t->colour, 0.13f, 0.19f, 0.30f);
    else if (k < 17)
        rgb(t->colour, 0.86f, 0.62f, 0.22f);
    else
        rgb(t->colour, 0.13f, 0.19f, 0.30f);
    scale(t->colour, 0.72f + n * 0.3f + round * 0.15f + fuzz * 0.1f);
    t->roughness = 0.85f + n * 0.1f;
}

static void stream(float u, float v, texel *t) {
    static const float ROCK[4][3] = {
        { 0.20f, 0.52f, 0.050f }, { 0.52f, 0.36f, 0.040f }, { 0.74f, 0.56f, 0.058f }, { 0.93f, 0.44f, 0.030f }
    };
    const float mid = 0.5f + 0.09f * sinf(u * 2 * PI), lean = 0.09f * 2 * PI * cosf(u * 2 * PI);
    const float n = fbm(u, v, 8, 8, 5, 1), bank = fabsf(v - mid) / 0.36f + (n - 0.5f) * 0.25f;
    /* The river follows its bed and parts around the rocks, like flow around a cylinder. */
    float fx = 1, fy = lean, foam = 0, stone = 0;
    for (int i = 0; i < 4; i++) {
        float dx = u - ROCK[i][0], dy = v - ROCK[i][1];
        dx -= floorf(dx + 0.5f);
        const float r2 = dx * dx + dy * dy + 1e-5f, a2 = ROCK[i][2] * ROCK[i][2], r = sqrtf(r2);
        const float k = a2 / (r2 > a2 ? r2 : a2) / r2;
        fx -= k * (dx * dx - dy * dy);
        fy -= k * 2 * dx * dy;
        const float rim = r + (fbm(u, v, 18, 18, 3, 60) - 0.5f) * ROCK[i][2] * 1.3f;
        const float s = smooth(ROCK[i][2] * 1.1f, ROCK[i][2] * 0.3f, rim);
        if (s > stone) stone = s;
        const float ring = smooth(ROCK[i][2] * 1.5f, ROCK[i][2] * 0.9f, rim) * (dx < 0 ? 0.75f : 0.5f);
        const float tail = dx > 0 ? smooth(ROCK[i][2] * 1.1f, 0, fabsf(dy - lean * dx)) * smooth(ROCK[i][2] * 6, 0, dx)
                                  : 0;
        foam = fmaxf(foam, fmaxf(ring, tail * 0.62f));
    }
    const float slow = smooth(1.0f, 0.55f, bank), len = fmaxf(sqrtf(fx * fx + fy * fy), 1.0f);
    t->flow[0] = fx / len * slow * 0.9f;
    t->flow[1] = fy / len * slow * 0.9f;
    t->foam = clamp01(foam + smooth(0.75f, 0.95f, bank) * 0.55f);
    /* Gravel below, grass on the banks. */
    const cells c = cellular(u, v, 30, 30, 0.9f, 4);
    const float pebble = smooth(0, 0.5f, c.two - c.one), tint = rnd(c.x, c.y, 5), grass = smooth(1.02f, 1.2f, bank),
                blade = fbm(u, v, 90, 90, 3, 7);
    float bed = 0.12f + 0.62f * smooth(0.2f, 1.1f, bank) + pebble * 0.08f + n * 0.05f;
    bed = mixf(bed, 0.86f + blade * 0.14f, grass);
    t->height = clamp01(mixf(bed, 0.98f, stone) - stone * (1 - n) * 0.12f);
    rgb(t->colour, 0.50f, 0.45f, 0.37f);
    blend(t->colour, 0.36f, 0.35f, 0.34f, tint);
    scale(t->colour, 0.6f + pebble * 0.55f);
    blend(t->colour, 0.20f + blade * 0.24f, 0.32f + blade * 0.26f, 0.10f + blade * 0.10f, grass);
    const float g = 0.34f + n * 0.3f;
    blend(t->colour, g, g * 0.98f, g * 0.94f, smooth(0, 0.3f, stone));
    t->roughness = 0.85f;
    const float w1 = fbm(u, v, 7, 7, 4, 80), w2 = fbm(u + 0.31f, v, 5, 13, 4, 90);
    t->second = 0.5f * (1 - fabsf(w1 * 2 - 1)) + 0.5f * (1 - fabsf(w2 * 2 - 1));
}

static void hex_tiles(float u, float v, texel *t) {
    enum { NX = 7, NY = 8 }; /* so close to regular that nobody sees it */
    const float sy = 0.8660254f, x = u * NX, y = v * NY * sy;
    float best = 9, bx = 0, by = 0;
    int kx = 0, ky = 0;
    const int row = (int)floorf(y / sy);
    for (int j = row - 1; j <= row + 1; j++) {
        const float shift = wrap(j, 2) ? 0.5f : 0, cx = floorf(x - shift) + 0.5f + shift,
                    dy = y - ((float)j + 0.5f) * sy, dx = x - cx;
        const float d = dx * dx + dy * dy;
        if (d < best) {
            best = d;
            bx = dx;
            by = dy;
            kx = wrap((int)floorf(x - shift), NX);
            ky = wrap(j, NY);
        }
    }
    const float side = fmaxf(fabsf(bx), fabsf(bx) * 0.5f + fabsf(by) * 0.8660254f), d = 0.5f - side; /* to the edge */
    const float n = fbm(u, v, 9, 9, 5, 1), fine = fbm(u, v, 100, 100, 2, 2), pick = rnd(kx, ky, 3),
                level = rnd(kx, ky, 4);
    const float tile = smooth(0.035f, 0.075f, d);
    const bool gold = pick > 0.78f;
    const float inlay = smooth(0.012f, 0.0f, fabsf(d - 0.19f) - 0.018f);
    t->height = clamp01(mixf(0.08f + fine * 0.05f, 0.55f + level * 0.35f, tile) - inlay * 0.09f +
                        (n - 0.5f) * 0.03f * tile);
    if (pick < 0.4f)
        rgb(t->colour, 0.10f, 0.31f, 0.36f);
    else if (pick < 0.78f)
        rgb(t->colour, 0.82f, 0.80f, 0.74f);
    else
        rgb(t->colour, 0.13f, 0.14f, 0.18f);
    scale(t->colour, 0.8f + n * 0.4f);
    blend(t->colour, 0.95f, 0.74f, 0.38f, inlay * (gold ? 1 : 0));
    if (!gold) scale(t->colour, 1 - inlay * 0.35f);
    blend(t->colour, 0.33f + fine * 0.1f, 0.31f + fine * 0.1f, 0.28f + fine * 0.1f, 1 - tile);
    t->metallic = gold ? inlay * tile : 0;
    t->roughness = mixf(0.92f, 0.12f + n * 0.2f, tile);
}

/* Nothing to show but the shader: black, as image shaders draw over it. */
static void nothing(float u, float v, texel *t) { (void)u, (void)v, (void)t; }

/* ---- documents ---- */

#define BIT(c) (1u << (c))
#define USUAL  (BIT(IE_CH_COLOUR) | BIT(IE_CH_NORMAL) | BIT(IE_CH_ROUGHNESS) | BIT(IE_CH_AO) | BIT(IE_CH_HEIGHT))

static const struct {
    ie_example info;
    void (*at)(float u, float v, texel *t);
    unsigned channels;
    float relief; /* height of white over black, as part of the texture's height */
    float second; /* the same for the second height */
} LIST[] = {
    { { "Brick wall",
        "What a normal map does: the left part of each side is the bare model. Move \"Without the map up to\" in the Shader tab.",
        IE_SHAPE_CUBE, "normal map", "Compare 0.5\n", IE_CH_NORMAL, 1024, 1024, NULL },
      bricks,
      USUAL,
      0.020f,
      0 },
    { { "Rainy cobblestones",
        "Water fills the low places of the height channel. Paint the height darker to make a puddle.", IE_SHAPE_PLANE,
        "wet surface", NULL, IE_CH_COLOUR, 1024, 1024, NULL },
      cobbles,
      USUAL,
      0.045f,
      0 },
    { { "Snowy rock",
        "Snow lies where the normals point up. Turn the bumps, the amount and the colour into moss or sand.",
        IE_SHAPE_SPHERE, "snow cover", NULL, IE_CH_COLOUR, 1536, 768, NULL },
      rock,
      USUAL,
      0.110f,
      0 },
    { { "Painted metal", "Roughness and metallic tell paint, rust and bare steel apart, with the standard shader.",
        IE_SHAPE_CUBE, "standard", NULL, IE_CH_COLOUR, 1024, 1024, NULL },
      painted_metal,
      USUAL | BIT(IE_CH_METALLIC),
      0.022f,
      0 },
    { { "Sci-fi panel", "The emissive channel glows, and the shader sends pulses through it.", IE_SHAPE_CUBE,
        "glow pulse", NULL, IE_CH_COLOUR, 1024, 1024, NULL },
      sci_fi,
      USUAL | BIT(IE_CH_METALLIC) | BIT(IE_CH_EMISSIVE),
      0.024f,
      0 },
    { { "Lava", "Cracks in the emissive channel that heat up and cool down.", IE_SHAPE_SPHERE, "lava", NULL,
        IE_CH_EMISSIVE, 1536, 768, NULL },
      lava,
      USUAL | BIT(IE_CH_EMISSIVE),
      0.060f,
      0 },
    { { "Leather",
        "Two normal maps: large creases, and a fine grain in Texture 1 that repeats and stays sharp up close.",
        IE_SHAPE_SPHERE, "detail normal", NULL, IE_CH_COLOUR, 1536, 768, NULL },
      leather,
      USUAL | BIT(IE_CH_TEXTURE1),
      0.014f,
      0.012f },
    { { "Woven cloth", "Soft light around the edges instead of a highlight.", IE_SHAPE_SPHERE, "cloth", NULL,
        IE_CH_COLOUR, 1536, 768, NULL },
      cloth,
      USUAL,
      0.012f,
      0 },
    { { "Stream", "The normal map holds ripples. The colours of Texture 1 say where they flow, and its blue is foam.",
        IE_SHAPE_PLANE, "flow water", NULL, IE_CH_TEXTURE1, 1024, 1024, NULL },
      stream,
      BIT(IE_CH_COLOUR) | BIT(IE_CH_NORMAL) | BIT(IE_CH_HEIGHT) | BIT(IE_CH_TEXTURE1),
      0,
      0.050f },
    { { "Raised tiles", "Parallax: the height channel gives a flat square real depth. Turn it to see the tiles move.",
        IE_SHAPE_PLANE, "parallax", NULL, IE_CH_HEIGHT, 1024, 1024, NULL },
      hex_tiles,
      USUAL | BIT(IE_CH_METALLIC),
      0.030f,
      0 },
    { { "Black hole", "Light bends around it. Move Tilt to see the far side of the disc come into view.",
        IE_SHAPE_PLANE, "black hole", NULL, IE_CH_COLOUR, 1280, 720, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Starfield", "Twinkling stars at four depths, with a band of the milky way.", IE_SHAPE_PLANE, "starfield", NULL,
        IE_CH_COLOUR, 1280, 720, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Nebula", "Clouds of glowing gas. Change Seed for another one.", IE_SHAPE_PLANE, "nebula", NULL, IE_CH_COLOUR,
        1280, 720, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Spiral galaxy", "Set the number of arms, how tightly they wind and the slant.", IE_SHAPE_PLANE,
        "spiral galaxy", NULL, IE_CH_COLOUR, 1280, 720, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Comet", "A straight tail of gas and a curved one of dust.", IE_SHAPE_PLANE, "comet", NULL, IE_CH_COLOUR, 1280,
        720, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Hyperspace", "Stars stretched into streaks that rush past.", IE_SHAPE_PLANE, "hyperspace", NULL, IE_CH_COLOUR,
        1280, 720, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Star", "A boiling surface with dark spots and a glowing edge.", IE_SHAPE_SPHERE, "star", NULL, IE_CH_COLOUR,
        1024, 512, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Gas giant", "Bands of cloud that swirl, and one great storm.", IE_SHAPE_SPHERE, "gas giant", NULL,
        IE_CH_COLOUR, 1024, 512, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Living planet", "Seas, land and clouds. Turn to the night side to see the city lights.", IE_SHAPE_SPHERE,
        "living planet", NULL, IE_CH_COLOUR, 1024, 512, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Cratered moon", "Craters worked out by the shader. Drag with Shift held to move the light.", IE_SHAPE_SPHERE,
        "cratered moon", NULL, IE_CH_COLOUR, 1024, 512, "Space shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Aurora", "Curtains of light above dark hills.", IE_SHAPE_PLANE, "aurora", NULL, IE_CH_COLOUR, 1280, 720,
        "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Ocean sunset", "A low sun and its glitter on moving water.", IE_SHAPE_PLANE, "ocean sunset", NULL,
        IE_CH_COLOUR, 1280, 720, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Fireworks", "Rockets climb, burst and fall.", IE_SHAPE_PLANE, "fireworks", NULL, IE_CH_COLOUR, 1280, 720,
        "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Lightning storm", "Forked strikes that light up the clouds.", IE_SHAPE_PLANE, "lightning storm", NULL,
        IE_CH_COLOUR, 1280, 720, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Campfire", "Flames, sparks and crossed logs.", IE_SHAPE_PLANE, "campfire", NULL, IE_CH_COLOUR, 1280, 720,
        "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Snowfall", "Turn off Own night sky to let the snow fall over your own picture.", IE_SHAPE_PLANE, "snowfall",
        NULL, IE_CH_COLOUR, 1280, 720, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Rainy window", "Turn off Own city lights to look at your own picture through the wet glass.", IE_SHAPE_PLANE,
        "rainy window", NULL, IE_CH_COLOUR, 1280, 720, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Underwater", "Shafts of light, bubbles and nets of light on the sand.", IE_SHAPE_PLANE, "underwater", NULL,
        IE_CH_COLOUR, 1280, 720, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Plasma orb", "Threads of electricity wandering inside a glass ball.", IE_SHAPE_SPHERE, "plasma orb", NULL,
        IE_CH_COLOUR, 1024, 512, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Hologram", "A see-through projection with scan lines. Try it on your own model.", IE_SHAPE_SPHERE, "hologram",
        NULL, IE_CH_COLOUR, 1024, 512, "Nature and effects shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Laser beam", "A hot core, running rings and a burst where it lands.", IE_SHAPE_PLANE, "laser beam", NULL,
        IE_CH_COLOUR, 1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Lightning gun", "Arcs from the muzzle to the target. Add arcs or make them more jagged.", IE_SHAPE_PLANE,
        "lightning gun", NULL, IE_CH_COLOUR, 1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Plasma bolt", "A ball of charged gas with a torn tail.", IE_SHAPE_PLANE, "plasma bolt", NULL, IE_CH_COLOUR,
        1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Rail gun", "A line and a spiral that drift apart and fade.", IE_SHAPE_PLANE, "rail gun", NULL, IE_CH_COLOUR,
        1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Energy blade", "A sword of light swung in an arc.", IE_SHAPE_PLANE, "energy blade", NULL, IE_CH_COLOUR, 1280,
        720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Muzzle flash", "A new star of fire, sparks and smoke at every shot.", IE_SHAPE_PLANE, "muzzle flash", NULL,
        IE_CH_COLOUR, 1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Explosion", "A fireball that cools into smoke and throws out burning pieces.", IE_SHAPE_PLANE, "explosion",
        NULL, IE_CH_COLOUR, 1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Shockwave", "Rings of force that race over the ground.", IE_SHAPE_PLANE, "shockwave", NULL, IE_CH_COLOUR, 1280,
        720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Flamethrower", "A jet of burning fuel.", IE_SHAPE_PLANE, "flamethrower", NULL, IE_CH_COLOUR, 1280, 720,
        "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Ice blast", "A cone of frost that bursts into crystals.", IE_SHAPE_PLANE, "ice blast", NULL, IE_CH_COLOUR,
        1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Homing missiles", "A volley that curves in on one target.", IE_SHAPE_PLANE, "homing missiles", NULL,
        IE_CH_COLOUR, 1280, 720, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
    { { "Energy shield", "A bubble of hexagons that ripples where it is hit.", IE_SHAPE_SPHERE, "energy shield", NULL,
        IE_CH_COLOUR, 1024, 512, "Weapon effect shaders" },
      nothing,
      BIT(IE_CH_COLOUR),
      0,
      0 },
};

int ie_example_count(void) { return (int)(sizeof LIST / sizeof LIST[0]); }
const ie_example *ie_example_at(int i) { return i >= 0 && i < ie_example_count() ? &LIST[i].info : NULL; }

static uint8_t to_byte(float v) { return (uint8_t)(clamp01(v) * 255.0f + 0.5f); }
/* As the shaders read it: 128 is zero. */
static uint8_t to_signed(float v) { return (uint8_t)(128.0f + (v < -1 ? -1 : v > 1 ? 1 : v) * 127.0f + 0.5f); }

/* From the exact heights and not from the 8-bit layer, which has steps. */
static void normals(const float *f, int w, int h, float px, uint8_t *out) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++, out += 4) {
            const float *row = f + (size_t)y * (size_t)w, *up = f + (size_t)((y + h - 1) % h) * (size_t)w,
                        *down = f + (size_t)((y + 1) % h) * (size_t)w;
            const float dx = (row[(x + 1) % w] - row[(x + w - 1) % w]) * 0.5f * px, dy = (down[x] - up[x]) * 0.5f * px;
            const float k = 1.0f / sqrtf(dx * dx + dy * dy + 1);
            out[0] = to_signed(-dx * k);
            out[1] = to_signed(dy * k);
            out[2] = to_signed(k);
            out[3] = 255; /* green up */
        }
}

/* The mean of 2r+1 values along one line that repeats. */
static void blur_line(const float *in, float *out, int n, size_t step, int r) {
    float sum = 0;
    for (int i = -r; i <= r; i++) sum += in[(size_t)wrap(i, n) * step];
    for (int i = 0; i < n; i++) {
        out[(size_t)i * step] = sum / (float)(2 * r + 1);
        sum += in[(size_t)wrap(i + r + 1, n) * step] - in[(size_t)wrap(i - r, n) * step];
    }
}

/* Places lower than what is around them get less light. */
static bool occlusion(const float *f, int w, int h, uint8_t *out) {
    const size_t n = (size_t)w * (size_t)h;
    float *a = (float *)malloc(n * sizeof *a), *b = (float *)malloc(n * sizeof *b);
    const bool ok = a && b;
    if (ok) {
        memset(out, 255, n * 4);
        for (int r = h / 128; r <= h / 32; r *= 4) {
            for (int y = 0; y < h; y++) blur_line(f + (size_t)y * (size_t)w, a + (size_t)y * (size_t)w, w, 1, r);
            for (int x = 0; x < w; x++) blur_line(a + x, b + x, h, (size_t)w, r);
            for (size_t i = 0; i < n; i++) {
                const float low = b[i] - f[i], v = (float)out[i * 4] / 255.0f * (1 - clamp01(low * 1.7f) * 0.75f);
                out[i * 4] = out[i * 4 + 1] = out[i * 4 + 2] = to_byte(v);
            }
        }
    }
    free(a);
    free(b);
    return ok;
}

ie_doc *ie_example_new(int which) {
    const ie_example *e = ie_example_at(which);
    if (!e) return NULL;
    const int w = e->width, h = e->height;
    const size_t n = (size_t)w * (size_t)h;
    const unsigned has = LIST[which].channels;
    float *height = (float *)malloc(n * sizeof *height), *second = (float *)malloc(n * sizeof *second);
    uint8_t *px[IE_CH_COUNT] = { NULL };
    ie_doc *d = ie_doc_new(w, h);
    bool ok = d && height && second && ie_doc_set_wrap(d, !e->group); /* a scene has edges */
    for (int c = 0; c < IE_CH_COUNT; c++)
        if (has & BIT(c)) {
            px[c] = (uint8_t *)malloc(n * 4);
            ok = ok && px[c];
        }
    for (int y = 0; ok && y < h; y++)
        for (int x = 0; x < w; x++) {
            const size_t i = (size_t)y * (size_t)w + (size_t)x;
            texel t;
            memset(&t, 0, sizeof t);
            LIST[which].at(((float)x + 0.5f) / (float)w, ((float)y + 0.5f) / (float)h, &t);
            height[i] = t.height;
            second[i] = t.second;
            const float grey[IE_CH_COUNT] = {
                [IE_CH_ROUGHNESS] = t.roughness, [IE_CH_METALLIC] = t.metallic, [IE_CH_HEIGHT] = t.height
            };
            for (int c = 0; c < IE_CH_COUNT; c++) {
                if (!px[c]) continue;
                const float *v = c == IE_CH_COLOUR ? t.colour : c == IE_CH_EMISSIVE ? t.emissive : NULL;
                for (int k = 0; k < 3; k++) px[c][i * 4 + (size_t)k] = to_byte(v ? v[k] : grey[c]);
                px[c][i * 4 + 3] = 255;
            }
            if (px[IE_CH_TEXTURE1] && !LIST[which].relief) { /* a flow map; it counts green upwards */
                uint8_t *p = px[IE_CH_TEXTURE1] + i * 4;
                p[0] = to_byte(t.flow[0] * 0.5f + 0.5f);
                p[1] = to_byte(0.5f - t.flow[1] * 0.5f);
                p[2] = to_byte(t.foam);
            }
        }
    if (ok) {
        const float big = LIST[which].relief * (float)h, small = LIST[which].second * (float)h;
        if (big > 0) normals(height, w, h, big, px[IE_CH_NORMAL]);
        if (small > 0) normals(second, w, h, small, px[big > 0 ? IE_CH_TEXTURE1 : IE_CH_NORMAL]);
        if (px[IE_CH_AO]) ok = occlusion(height, w, h, px[IE_CH_AO]);
    }
    /* Colour on top, as it is what people look for first. */
    int show = 0, count = 0;
    for (int c = IE_CH_COUNT - 1; ok && c >= 0; c--) {
        if (!px[c]) continue;
        ie_layer_props p;
        memset(&p, 0, sizeof p);
        p.opacity = 1;
        p.visible = true;
        ie_channel_layer_name(p.name, sizeof p.name, (ie_channel)c, e->name);
        ok = ie_doc_load_layer(d, &p, 0, 0, w, h, px[c]);
        if (c == (int)e->show) show = count;
        count++;
    }
    for (int c = 0; c < IE_CH_COUNT; c++) free(px[c]);
    free(height);
    free(second);
    if (!ok) {
        ie_doc_free(d);
        return NULL;
    }
    ie_doc_set_active(d, show);
    return d;
}
