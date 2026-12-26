/* SPDX-License-Identifier: MIT */
/* The colour wheel's maths. */
#include "ie/ie_wheel.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)

static bool near(float a, float b, float tol) { return fabsf(a - b) <= tol; }
static bool rgb_is(const float c[3], float r, float g, float b) {
    return near(c[0], r, 0.002f) && near(c[1], g, 0.002f) && near(c[2], b, 0.002f);
}
static ie_wheel wheel_of(float r, float g, float b) {
    ie_wheel w = { { -1, -1, -1 }, 0, 0 };
    const float c[3] = { r, g, b };
    ie_wheel_sync(&w, c);
    return w;
}

static void test_known_colours(void) {
    ie_wheel w = wheel_of(1, 0.5f, 0);
    CHECK(near(w.hue, 30, 0.01f) && near(w.sat, 1, 0.001f) && near(ie_wheel_light(&w), 0.5f, 0.001f));
    w = wheel_of(0.25f, 0.5f, 0.75f);
    CHECK(near(w.hue, 210, 0.01f) && near(w.sat, 0.5f, 0.001f) && near(ie_wheel_light(&w), 0.5f, 0.001f));
    w = wheel_of(1, 0, 0.5f);
    CHECK(near(w.hue, 330, 0.01f));
    ie_wheel_set_hsl(&w, 120, 1, 0.25f);
    CHECK(rgb_is(w.rgb, 0, 0.5f, 0));
    ie_wheel_set_hsl(&w, 360, 1, 0.5f);
    CHECK(rgb_is(w.rgb, 1, 0, 0) && w.hue == 360);
    ie_wheel_set_hsl(&w, NAN, NAN, NAN);
    CHECK(rgb_is(w.rgb, 0, 0, 0) && w.hue == 0);
}

/* Colour to place and back, for a grid over all colours. */
static void test_round_trip(void) {
    float worst = 0;
    for (int i = 0; i < 18 * 18 * 18; i++) {
        const float c[3] = { (float)(i % 18) / 17, (float)(i / 18 % 18) / 17, (float)(i / 324) / 17 };
        ie_wheel w = wheel_of(c[0], c[1], c[2]);
        const float lo = fminf(c[0], fminf(c[1], c[2])), hi = fmaxf(c[0], fmaxf(c[1], c[2]));
        float x, y, pure, white, hx, hy;
        ie_wheel_tone_pos(hi - lo, lo, &x, &y);
        CHECK(x * x + y * y <= 1.0001f && y <= 0.5001f);
        ie_wheel_tone_at(x, y, &pure, &white);
        ie_wheel_hue_pos(w.hue, &hx, &hy);
        ie_wheel_set_hue(&w, ie_wheel_hue_at(hx, hy));
        ie_wheel_set_tone(&w, pure, white);
        for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(w.rgb[k] - c[k]));
        ie_wheel_set_hsl(&w, w.hue, w.sat, ie_wheel_light(&w));
        for (int k = 0; k < 3; k++) worst = fmaxf(worst, fabsf(w.rgb[k] - c[k]));
    }
    CHECK(worst < 0.001f);
}

static void test_places(void) {
    float p, q, x, y;
    ie_wheel_tone_at(0, -5, &p, &q);
    CHECK(p == 1 && q == 0);
    ie_wheel_tone_at(-5, 3, &p, &q);
    CHECK(p == 0 && q == 1);
    ie_wheel_tone_at(5, 3, &p, &q);
    CHECK(p == 0 && q == 0);
    ie_wheel_tone_at(0, 9, &p, &q); /* below the middle of the grey edge */
    CHECK(near(p, 0, 1e-5f) && near(q, 0.5f, 1e-5f));
    ie_wheel_tone_at(0, 0, &p, &q);
    CHECK(near(p, 1.0f / 3, 1e-5f) && near(q, 1.0f / 3, 1e-5f));
    CHECK(near(ie_wheel_hue_at(0, -2), 0, 1e-3f) && near(ie_wheel_hue_at(2, 0), 90, 1e-3f) &&
          near(ie_wheel_hue_at(-2, 0), 270, 1e-3f));
    ie_wheel_hue_pos(180, &x, &y);
    CHECK(near(x, 0, 1e-5f) && near(y, 1, 1e-5f));
}

/* Hue and saturation survive a trip through grey, black and white. */
static void test_memory(void) {
    ie_wheel w = wheel_of(0.25f, 0.5f, 0.75f);
    ie_wheel_set_hsl(&w, w.hue, w.sat, 0);
    CHECK(rgb_is(w.rgb, 0, 0, 0) && near(w.hue, 210, 0.01f) && near(w.sat, 0.5f, 0.001f));
    const float black[3] = { 0, 0, 0 }, grey[3] = { 0.5f, 0.5f, 0.5f };
    ie_wheel_sync(&w, black);
    ie_wheel_set_hsl(&w, w.hue, w.sat, 0.5f);
    CHECK(rgb_is(w.rgb, 0.25f, 0.5f, 0.75f));
    ie_wheel_sync(&w, grey);
    CHECK(near(w.hue, 210, 0.01f) && w.sat == 0);
    ie_wheel_set_tone(&w, 1, 0);
    CHECK(rgb_is(w.rgb, 0, 0.5f, 1));
    /* The same colour rounded to 8 bits, as the text tool keeps it. */
    ie_wheel_set_hsl(&w, 200.3f, 0.02f, 0.031f);
    const ie_wheel before = w;
    float rounded[3];
    for (int i = 0; i < 3; i++) rounded[i] = floorf(w.rgb[i] * 255 + 0.5f) / 255;
    ie_wheel_sync(&w, rounded);
    CHECK(!memcmp(&w, &before, sizeof w));
}

static void test_hex(void) {
    float c[3] = { 0.1f, 0.2f, 0.3f };
    char out[7];
    CHECK(ie_colour_from_hex(" #3366cC ", c) && rgb_is(c, 0.2f, 0.4f, 0.8f));
    ie_colour_to_hex(c, out);
    CHECK(!strcmp(out, "3366CC"));
    CHECK(ie_colour_from_hex("f0a", c) && rgb_is(c, 1, 0, 0.667f));
    static const char *const BAD[] = { "", "#", "12", "1234", "12345", "1234567", "12345g", "##123", "1 2 3", "red" };
    for (int i = 0; i < (int)(sizeof BAD / sizeof *BAD); i++) CHECK(!ie_colour_from_hex(BAD[i], c));
    CHECK(rgb_is(c, 1, 0, 0.667f));
}

int main(void) {
    test_known_colours();
    test_round_trip();
    test_places();
    test_memory();
    test_hex();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
