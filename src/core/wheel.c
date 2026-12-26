/* SPDX-License-Identifier: MIT */
/* Colour maths for the hue ring and triangle, from the definitions of hue,
 * saturation and lightness in CSS Color Module Level 4. */
#include "ie/ie_wheel.h"

#include <math.h>

static float clamp01(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; } /* NaN becomes 0 */
static float min3(const float c[3]) { return fminf(c[0], fminf(c[1], c[2])); }
static float max3(const float c[3]) { return fmaxf(c[0], fmaxf(c[1], c[2])); }
static int byte_of(float v) { return (int)(clamp01(v) * 255.0f + 0.5f); }

/* Differences below this are rounding, not colour. */
#define TINY 1e-4f

void ie_wheel_mix(float hue, float pure, float white, float rgb[3]) {
    const float h = hue / 60.0f;
    for (int i = 0; i < 3; i++) {
        /* Distance around the ring from this channel's own hue, in sixths. */
        float d = fabsf(fmodf(h - (float)(i * 2), 6.0f));
        if (d > 3.0f) d = 6.0f - d;
        rgb[i] = clamp01(white + pure * clamp01(2.0f - d));
    }
}

float ie_wheel_light(const ie_wheel *w) { return (min3(w->rgb) + max3(w->rgb)) * 0.5f; }

static void update_sat(ie_wheel *w) {
    const float lo = min3(w->rgb), hi = max3(w->rgb), room = 1.0f - fabsf(hi + lo - 1.0f);
    if (room > TINY) w->sat = clamp01((hi - lo) / room);
}

void ie_wheel_sync(ie_wheel *w, const float rgb[3]) {
    if (byte_of(rgb[0]) == byte_of(w->rgb[0]) && byte_of(rgb[1]) == byte_of(w->rgb[1]) &&
        byte_of(rgb[2]) == byte_of(w->rgb[2]))
        return;
    for (int i = 0; i < 3; i++) w->rgb[i] = clamp01(rgb[i]);
    const float *c = w->rgb, hi = max3(c), d = hi - min3(c);
    if (d > TINY) {
        float h = hi == c[0] ? (c[1] - c[2]) / d : hi == c[1] ? (c[2] - c[0]) / d + 2.0f : (c[0] - c[1]) / d + 4.0f;
        if (h < 0.0f) h += 6.0f;
        w->hue = h * 60.0f;
    }
    update_sat(w);
}

void ie_wheel_set_hue(ie_wheel *w, float degrees) {
    const float lo = min3(w->rgb), hi = max3(w->rgb);
    w->hue = clamp01(degrees / 360.0f) * 360.0f;
    ie_wheel_mix(w->hue, hi - lo, lo, w->rgb);
}

void ie_wheel_set_tone(ie_wheel *w, float pure, float white) {
    pure = clamp01(pure);
    white = fminf(clamp01(white), 1.0f - pure);
    ie_wheel_mix(w->hue, pure, white, w->rgb);
    update_sat(w);
}

void ie_wheel_set_hsl(ie_wheel *w, float hue, float sat, float light) {
    w->hue = clamp01(hue / 360.0f) * 360.0f;
    w->sat = clamp01(sat);
    light = clamp01(light);
    const float pure = w->sat * (1.0f - fabsf(2.0f * light - 1.0f));
    ie_wheel_mix(w->hue, pure, light - pure * 0.5f, w->rgb);
}

void ie_wheel_tone_pos(float pure, float white, float *x, float *y) {
    const float black = 1.0f - pure - white;
    *x = (black - white) * IE_WHEEL_COS30;
    *y = 0.5f - 1.5f * pure;
}

void ie_wheel_tone_at(float x, float y, float *pure, float *white) {
    static const float P[3][2] = { { 0, -1 }, { -IE_WHEEL_COS30, 0.5f }, { IE_WHEEL_COS30, 0.5f } };
    float part[3];
    part[0] = (0.5f - y) / 1.5f;
    part[1] = (1.0f - part[0] - x / IE_WHEEL_COS30) * 0.5f;
    part[2] = 1.0f - part[0] - part[1];
    if (part[0] < 0 || part[1] < 0 || part[2] < 0) { /* outside: the nearest point of the three edges */
        float best = INFINITY;
        for (int i = 0; i < 3; i++) {
            const int j = (i + 1) % 3;
            const float ex = P[j][0] - P[i][0], ey = P[j][1] - P[i][1];
            const float t = clamp01(((x - P[i][0]) * ex + (y - P[i][1]) * ey) / (ex * ex + ey * ey));
            const float dx = P[i][0] + ex * t - x, dy = P[i][1] + ey * t - y, dist = dx * dx + dy * dy;
            if (dist < best) {
                best = dist;
                part[i] = 1.0f - t;
                part[j] = t;
                part[(i + 2) % 3] = 0.0f;
            }
        }
    }
    *pure = clamp01(part[0]);
    *white = clamp01(part[1]);
}

float ie_wheel_hue_at(float x, float y) {
    const float a = atan2f(x, -y) * 57.2957795f;
    return a < 0.0f ? a + 360.0f : a;
}

void ie_wheel_hue_pos(float hue, float *x, float *y) {
    const float a = hue / 57.2957795f;
    *x = sinf(a);
    *y = -cosf(a);
}

static int hex_digit(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

bool ie_colour_from_hex(const char *s, float rgb[3]) {
    int d[6], n = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '#') s++;
    for (; n < 6 && hex_digit(*s) >= 0; s++) d[n++] = hex_digit(*s);
    while (*s == ' ' || *s == '\t') s++;
    if (*s || (n != 3 && n != 6)) return false;
    for (int i = 0; i < 3; i++) rgb[i] = (float)(n == 3 ? d[i] * 17 : d[i * 2] * 16 + d[i * 2 + 1]) / 255.0f;
    return true;
}

void ie_colour_to_hex(const float rgb[3], char out[7]) {
    static const char H[] = "0123456789ABCDEF";
    for (int i = 0; i < 3; i++) {
        const int v = byte_of(rgb[i]);
        out[i * 2] = H[v >> 4];
        out[i * 2 + 1] = H[v & 15];
    }
    out[6] = 0;
}
