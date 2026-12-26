/* SPDX-License-Identifier: MIT */
/* Tokens and written-out colours in HLSL text, for the shader editor. */
#include "ie/ie_hlsl.h"

#include <string.h>

static bool digit(char c) { return c >= '0' && c <= '9'; }

/* Bytes of UTF-8 sequences count as letters, so that they stay together. */
static bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char)c >= 0x80;
}

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static const char KEYWORDS[] =
    " break case cbuffer centroid class const continue default discard do else export extern false for groupshared if "
    "in inline inout interface linear namespace nointerpolation noperspective out packoffset precise register return "
    "row_major column_major sample shared snorm static struct switch tbuffer true typedef uniform unorm volatile "
    "while ";

/* Also with a size, as in float3 or float4x4. */
static const char *const SIZED[] = { "bool",     "int",       "uint",       "dword",    "half",
                                     "float",    "double",    "min10float", "min12int", "min16float",
                                     "min16int", "min16uint", "int16_t",    "uint16_t", "float16_t" };

static const char TYPES[] =
    " void string vector matrix sampler SamplerState SamplerComparisonState Texture1D Texture2D Texture3D TextureCube "
    "Texture2DArray RWTexture2D Buffer StructuredBuffer RWStructuredBuffer Surface ";

static const char BUILTINS[] =
    /* HLSL's own functions */
    " abs acos all any asin atan atan2 ceil clamp clip cos cosh cross ddx ddy degrees determinant distance dot exp "
    "exp2 faceforward floor fmod frac frexp fwidth isinf isnan ldexp length lerp lit log log10 log2 mad max min modf "
    "mul normalize pow radians rcp reflect refract round rsqrt saturate sign sin sincos sinh smoothstep sqrt step tan "
    "tanh transpose trunc "
    /* what the fixed parts of every shader provide */
    "shade lightOne lightEnvironment resample colourAt normalAt roughnessAt metallicAt occlusionAt heightAt emissiveAt "
    "texture1At texture2At texture3At texture4At environment noise fbm hash21 luminance srgbToLinear linearToSrgb Time "
    "CameraPosition LightDirection LightStrength LightColour EnvironmentStrength TextureSize PI ";

/* True when the word is one of a list written as " one two three ". */
static bool listed(const char *list, const char *w, size_t n) {
    for (const char *p = list; (p = strchr(p, ' ')) != NULL;) {
        p++;
        if (!strncmp(p, w, n) && p[n] == ' ') return true;
    }
    return false;
}

static bool type_name(const char *w, size_t n) {
    if (listed(TYPES, w, n)) return true;
    for (size_t i = 0; i < sizeof SIZED / sizeof *SIZED; i++) {
        const size_t k = strlen(SIZED[i]);
        if (n < k || memcmp(w, SIZED[i], k)) continue;
        const char *s = w + k;
        const size_t m = n - k;
        if (!m || (m == 1 && s[0] >= '1' && s[0] <= '4')) return true;
        if (m == 3 && s[0] >= '1' && s[0] <= '4' && s[1] == 'x' && s[2] >= '1' && s[2] <= '4') return true;
    }
    return false;
}

/* Only blanks between the start of its line and i. */
static bool starts_line(const char *s, size_t i) {
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '\r')) i--;
    return i == 0 || s[i - 1] == '\n';
}

static bool comment_at(const char *s, size_t len, size_t i) {
    return i + 1 < len && s[i] == '/' && (s[i + 1] == '/' || s[i + 1] == '*');
}

bool ie_hlsl_next(const char *s, size_t len, size_t *pos, ie_hlsl_token *t) {
    size_t i = *pos;
    while (i < len && blank(s[i])) i++;
    if (i >= len) {
        *pos = len;
        return false;
    }
    const size_t a = i;
    ie_hlsl_kind kind = IE_HLSL_PUNCT;
    if (comment_at(s, len, i)) {
        kind = IE_HLSL_COMMENT;
        if (s[i + 1] == '/')
            while (i < len && s[i] != '\n') i++;
        else {
            for (i += 2; i < len; i++)
                if (i + 1 < len && s[i] == '*' && s[i + 1] == '/') break;
            i = i < len ? i + 2 : len;
        }
    } else if (s[i] == '#' && starts_line(s, i)) {
        kind = IE_HLSL_DIRECTIVE;
        while (i < len && s[i] != '\n' && !comment_at(s, len, i)) i++;
    } else if (s[i] == '"') {
        kind = IE_HLSL_STRING;
        for (i++; i < len && s[i] != '"' && s[i] != '\n'; i++)
            if (s[i] == '\\' && i + 1 < len && s[i + 1] != '\n') i++;
        if (i < len && s[i] == '"') i++;
    } else if (digit(s[i]) || (s[i] == '.' && i + 1 < len && digit(s[i + 1]))) {
        kind = IE_HLSL_NUMBER;
        const bool hex = s[i] == '0' && i + 1 < len && (s[i + 1] == 'x' || s[i + 1] == 'X');
        bool point = false;
        for (; i < len; i++) {
            if (s[i] == '.') {
                if (point) break; /* 0.5.xxx */
                point = true;
            } else if ((s[i] == '-' || s[i] == '+') && !hex && (s[i - 1] == 'e' || s[i - 1] == 'E'))
                continue;
            else if (!digit(s[i]) && !letter(s[i]))
                break;
        }
    } else if (letter(s[i])) {
        while (i < len && (letter(s[i]) || digit(s[i]))) i++;
        const size_t n = i - a;
        size_t k = i;
        while (k < len && blank(s[k])) k++;
        kind = listed(KEYWORDS, s + a, n)   ? IE_HLSL_KEYWORD
               : type_name(s + a, n)        ? IE_HLSL_TYPE
               : listed(BUILTINS, s + a, n) ? IE_HLSL_BUILTIN
               : k < len && s[k] == '('     ? IE_HLSL_FUNCTION
                                            : IE_HLSL_NAME;
    } else
        i++;
    t->start = a;
    t->len = i - a;
    t->kind = kind;
    *pos = i;
    return true;
}

/* ---- colours ---- */

/* The next token that is not a comment. */
static bool code(const char *s, size_t len, size_t *pos, ie_hlsl_token *t) {
    while (ie_hlsl_next(s, len, pos, t))
        if (t->kind != IE_HLSL_COMMENT) return true;
    return false;
}

static bool is(const char *s, const ie_hlsl_token *t, const char *w) {
    return t->len == strlen(w) && !memcmp(s + t->start, w, t->len);
}

/* A decimal number, whatever the locale says. */
static bool number(const char *s, size_t n, float *out) {
    double v = 0, scale = 1;
    size_t i = 0;
    int digits = 0, exp = 0;
    for (; i < n && digit(s[i]); i++, digits++) v = v * 10 + (s[i] - '0');
    if (i < n && s[i] == '.')
        for (i++; i < n && digit(s[i]); i++, digits++) {
            scale /= 10;
            v += (s[i] - '0') * scale;
        }
    if (!digits) return false;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        int sign = 1;
        i++;
        if (i < n && (s[i] == '-' || s[i] == '+')) sign = s[i++] == '-' ? -1 : 1;
        for (; i < n && digit(s[i]); i++)
            if (exp < 40) exp = exp * 10 + (s[i] - '0');
        for (int k = 0; k < exp; k++) v = sign < 0 ? v / 10 : v * 10;
    }
    if (i < n && strchr("fFhHlLuU", s[i]) && s[i]) i++;
    *out = v > 1e30 ? 1e30f : (float)v;
    return i == n;
}

/* Numbers with commas between them, then `close`. Returns how many, or 0. */
static int numbers(const char *s, size_t len, size_t *pos, const char *close, float v[4]) {
    ie_hlsl_token t;
    for (int n = 0; n < 4;) {
        if (!code(s, len, pos, &t)) return 0;
        if (t.kind != IE_HLSL_NUMBER || !number(s + t.start, t.len, &v[n])) return 0;
        n++;
        if (!code(s, len, pos, &t)) return 0;
        if (is(s, &t, close)) return n;
        if (!is(s, &t, ",")) return 0;
    }
    return 0;
}

/* 3 or 4 for float3, half4 and the like, else 0. */
static int vector_size(const char *s, const ie_hlsl_token *t) {
    static const char *const BASE[] = { "float", "half", "min16float" };
    if (t->kind != IE_HLSL_TYPE) return 0;
    for (size_t i = 0; i < sizeof BASE / sizeof *BASE; i++) {
        const size_t k = strlen(BASE[i]);
        if (t->len == k + 1 && !memcmp(s + t->start, BASE[i], k)) {
            const char d = s[t->start + k];
            return d == '3' || d == '4' ? d - '0' : 0;
        }
    }
    return 0;
}

static void found(ie_hlsl_colour *c, size_t start, size_t end, const float *v, int n, int size, bool srgb,
                  bool setting) {
    c->start = start;
    c->len = end - start;
    for (int i = 0; i < 3; i++) c->rgba[i] = v[n == 1 ? 0 : i];
    c->has_alpha = size == 4;
    c->rgba[3] = size == 4 ? v[3] : 1.0f;
    c->srgb = srgb;
    c->setting = setting;
}

bool ie_hlsl_next_colour(const char *s, size_t len, size_t *pos, ie_hlsl_colour *c) {
    ie_hlsl_token t, before1 = { 0, 0, IE_HLSL_PUNCT }, before2 = before1;
    /* The scan starts after a whole colour or at the very start, so a
     * declaration "uniform float3 Name < ... > = { ... }" is seen from its
     * first word. */
    bool uniform = false, colour_type = false, notes = false; /* notes: between < and > */
    while (code(s, len, pos, &t)) {
        const int size = vector_size(s, &t);
        if (size) {
            size_t p = *pos;
            ie_hlsl_token open;
            float v[4];
            if (code(s, len, &p, &open) && is(s, &open, "(")) {
                const int n = numbers(s, len, &p, ")", v);
                if (n == size || (n == 1 && size == 3)) {
                    found(c, t.start, p, v, n, size, is(s, &before1, "(") && is(s, &before2, "srgbToLinear"),
                          colour_type);
                    *pos = p;
                    return true;
                }
            }
        }
        if (is(s, &t, "uniform")) {
            uniform = true;
            colour_type = notes = false;
        } else if (notes) {
            if (t.kind == IE_HLSL_STRING && (is(s, &t, "\"color\"") || is(s, &t, "\"colour\"")))
                colour_type = true;
            else if (is(s, &t, ">"))
                notes = false;
        } else if (uniform && is(s, &t, "<"))
            notes = true;
        else if (is(s, &t, ";"))
            uniform = colour_type = false;
        else if (is(s, &t, "{")) {
            size_t p = *pos;
            float v[4];
            if (colour_type && is(s, &before1, "=") && numbers(s, len, &p, "}", v) == 3) {
                found(c, t.start, p, v, 3, 3, false, true);
                *pos = p;
                return true;
            }
            uniform = colour_type = false;
        }
        before2 = before1;
        before1 = t;
    }
    return false;
}

int ie_hlsl_error_line(const char *m) {
    for (const char *p = m; (p = strstr(p, "shader")) != NULL;) {
        p += 6;
        if (*p != '(' && *p != ':') continue;
        int line = 0;
        for (const char *d = p + 1; digit(*d) && line < 10000000; d++) line = line * 10 + (*d - '0');
        if (line) return line;
    }
    return 0;
}
