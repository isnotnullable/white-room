/* SPDX-License-Identifier: MIT */
/* Finds the settings in a user shader and builds the text for the compiler. */
#include "ie/ie_shader.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct lexer {
    const char *p, *end;
    int line;
    char word[64];
    bool text; /* the token was a quoted string */
} lexer;

static bool is_name(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/* Skip blanks and comments. */
static void skip(lexer *l) {
    while (l->p < l->end) {
        if (*l->p == '\n') {
            l->line++;
            l->p++;
        } else if (*l->p == ' ' || *l->p == '\t' || *l->p == '\r')
            l->p++;
        else if (l->end - l->p >= 2 && l->p[0] == '/' && l->p[1] == '/')
            while (l->p < l->end && *l->p != '\n') l->p++;
        else if (l->end - l->p >= 2 && l->p[0] == '/' && l->p[1] == '*') {
            l->p += 2;
            while (l->p < l->end && !(l->p[0] == '*' && l->end - l->p >= 2 && l->p[1] == '/')) {
                if (*l->p == '\n') l->line++;
                l->p++;
            }
            l->p = l->end - l->p >= 2 ? l->p + 2 : l->end;
        } else
            break;
    }
}

/* Next token: a name, a number, a quoted text or one character. */
static bool next(lexer *l) {
    skip(l);
    l->text = false;
    l->word[0] = 0;
    if (l->p >= l->end) return false;
    const char *s = l->p;
    size_t n;
    if (*s == '"') {
        l->text = true;
        s = ++l->p;
        while (l->p < l->end && *l->p != '"' && *l->p != '\n') l->p++;
        n = (size_t)(l->p - s);
        if (l->p < l->end && *l->p == '"') l->p++;
    } else {
        /* A sign belongs to the number after it. */
        const bool sign = (*s == '-' || *s == '+') && l->end - s > 1 && ((s[1] >= '0' && s[1] <= '9') || s[1] == '.');
        const bool number = sign || (*s >= '0' && *s <= '9') ||
                            (*s == '.' && l->end - s > 1 && s[1] >= '0' && s[1] <= '9');
        if (sign) l->p++;
        if (number)
            while (l->p < l->end && (is_name(*l->p) || *l->p == '.' ||
                                     ((*l->p == '-' || *l->p == '+') && (l->p[-1] == 'e' || l->p[-1] == 'E'))))
                l->p++;
        else if (is_name(*s))
            while (l->p < l->end && is_name(*l->p)) l->p++;
        else
            l->p++;
        n = (size_t)(l->p - s);
    }
    if (n >= sizeof l->word) n = sizeof l->word - 1;
    memcpy(l->word, s, n);
    l->word[n] = 0;
    return true;
}

static bool is(const lexer *l, const char *w) { return !l->text && !strcmp(l->word, w); }

/* Ignores the locale, which strtof does not. */
static bool number(const char *s, float *out) {
    double v = 0, sign = 1, scale = 1;
    int digits = 0, exp = 0;
    if (*s == '-') {
        sign = -1;
        s++;
    } else if (*s == '+')
        s++;
    for (; *s >= '0' && *s <= '9'; s++, digits++) v = v * 10 + (*s - '0');
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++, digits++) {
            scale /= 10;
            v += (*s - '0') * scale;
        }
    if (!digits) return false;
    if (*s == 'e' || *s == 'E') {
        int es = 1;
        s++;
        if (*s == '-') {
            es = -1;
            s++;
        } else if (*s == '+')
            s++;
        for (; *s >= '0' && *s <= '9' && exp < 100; s++) exp = exp * 10 + (*s - '0');
        exp *= es;
    }
    if (*s == 'f' || *s == 'F' || *s == 'h' || *s == 'H') s++;
    v *= sign * pow(10.0, exp);
    *out = v > 3e38 ? 3e38f : v < -3e38 ? -3e38f : (float)v;
    return *s == 0;
}

static void fail(char *err, size_t n, const char *fmt, ...) {
    va_list ap;
    if (!err || !n) return;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

static const struct {
    const char *name;
    ie_param_type type;
    int n;
} TYPES[] = { { "float", IE_PARAM_FLOAT, 1 },   { "float1", IE_PARAM_FLOAT, 1 },  { "float2", IE_PARAM_FLOAT2, 2 },
              { "float3", IE_PARAM_FLOAT3, 3 }, { "float4", IE_PARAM_FLOAT4, 4 }, { "int", IE_PARAM_INT, 1 },
              { "bool", IE_PARAM_BOOL, 1 } };

static int width(ie_param_type t) {
    return t == IE_PARAM_FLOAT2 ? 2 : t == IE_PARAM_FLOAT3 || t == IE_PARAM_COLOUR ? 3 : t == IE_PARAM_FLOAT4 ? 4 : 1;
}

/* Everything after the word `uniform`, up to and with the semicolon. */
static bool parse_uniform(lexer *l, ie_shader *s, char *err, size_t errlen) {
    if (s->param_count == IE_SHADER_MAX_PARAMS) {
        fail(err, errlen, "A shader can have at most %d settings.", IE_SHADER_MAX_PARAMS);
        return false;
    }
    ie_shader_param *p = &s->params[s->param_count];
    memset(p, 0, sizeof *p);
    int t = -1;
    if (next(l))
        for (int i = 0; i < (int)(sizeof TYPES / sizeof *TYPES); i++)
            if (is(l, TYPES[i].name)) t = i;
    if (t < 0) {
        fail(err, errlen, "\"%s\" cannot be a setting. Use float, float2, float3, float4, int or bool.", l->word);
        return false;
    }
    p->type = TYPES[t].type;
    if (!next(l) || l->text || !is_name(l->word[0]) || (l->word[0] >= '0' && l->word[0] <= '9')) {
        fail(err, errlen, "The setting needs a name.");
        return false;
    }
    if (strlen(l->word) >= sizeof p->name) {
        fail(err, errlen, "The name of this setting is too long.");
        return false;
    }
    memcpy(p->name, l->word, strlen(l->word) + 1);
    memcpy(p->label, p->name, strlen(p->name) + 1);
    for (int i = 0; i < s->param_count; i++)
        if (!strcmp(s->params[i].name, p->name)) {
            fail(err, errlen, "There are two settings called \"%s\".", p->name);
            return false;
        }
    if (!next(l)) goto open;
    if (is(l, "<")) {
        for (;;) {
            char key[64];
            if (!next(l)) goto open;
            if (is(l, ">")) break;
            if (is(l, ";")) continue;
            memcpy(key, l->word, sizeof key);
            if (!next(l) || !is(l, "=")) {
                fail(err, errlen, "Expected \"=\" after \"%s\".", key);
                return false;
            }
            if (!next(l)) goto open;
            float v = 0;
            if (!strcmp(key, "label") && l->text)
                snprintf(p->label, sizeof p->label, "%s", l->word);
            else if (!strcmp(key, "min") && number(l->word, &v))
                p->lo = v;
            else if (!strcmp(key, "max") && number(l->word, &v))
                p->hi = v;
            else if (!strcmp(key, "type") && l->text && p->type == IE_PARAM_FLOAT3 &&
                     (!strcmp(l->word, "color") || !strcmp(l->word, "colour")))
                p->type = IE_PARAM_COLOUR;
            else {
                fail(err, errlen,
                     "\"%s = %s\" is not understood. Use label, min, max, or type = \"color\" for a float3.", key,
                     l->word);
                return false;
            }
        }
        if (!next(l)) goto open;
    }
    if (is(l, "=")) {
        /* 3, -0.5, true, { 1, 2 } or float3(1, 2, 3). One number fills all. */
        int got = 0;
        bool list = false;
        for (;;) {
            float v = 0;
            if (!next(l)) goto open;
            if (is(l, ";")) break;
            if (is(l, "{") || is(l, "}") || is(l, "(") || is(l, ")") || is(l, ",") || !strncmp(l->word, "float", 5)) {
                list = true;
                continue;
            }
            if (is(l, "true"))
                v = 1;
            else if (is(l, "false"))
                v = 0;
            else if (!number(l->word, &v)) {
                fail(err, errlen, "The first value of \"%s\" must be plain numbers.", p->name);
                return false;
            }
            if (got == width(p->type)) {
                fail(err, errlen, "\"%s\" has too many values.", p->name);
                return false;
            }
            p->initial[got++] = v;
        }
        if (got == 1)
            for (int i = 1; i < width(p->type); i++) p->initial[i] = p->initial[0];
        else if (got != width(p->type)) {
            fail(err, errlen, "\"%s\" needs %d values.", p->name, width(p->type));
            return false;
        }
        (void)list;
    } else if (!is(l, ";")) {
        fail(err, errlen, "Expected \";\" after \"%s\".", p->name);
        return false;
    }
    memcpy(p->value, p->initial, sizeof p->value);
    s->param_count++;
    return true;
open:
    fail(err, errlen, "This setting does not end. Is a \";\" missing?");
    return false;
}

ie_shader *ie_shader_parse(const char *source, const char *before, const char *after, char *err, size_t errlen,
                           int *line) {
    const size_t n = strlen(source);
    ie_shader *s = (ie_shader *)calloc(1, sizeof *s);
    char *body = (char *)malloc(n + 1), *head = NULL;
    lexer l = { source, source + n, 1, "", false };
    bool surface = false, image = false;
    int depth = 0;
    *line = 0;
    if (!s || !body) {
        fail(err, errlen, "Out of memory.");
        goto bad;
    }
    memcpy(body, source, n + 1);
    for (;;) {
        skip(&l);
        const char *from = l.p;
        *line = l.line;
        if (!next(&l)) break;
        if (is(&l, "{"))
            depth++;
        else if (is(&l, "}"))
            depth--;
        else if (depth == 0 && is(&l, "uniform")) {
            if (!parse_uniform(&l, s, err, errlen)) goto bad;
            /* Blank it out, but keep the lines so that messages point to the right one. */
            for (char *c = body + (from - source); c < body + (l.p - source); c++)
                if (*c != '\n') *c = ' ';
        } else if (depth == 0 && (is(&l, "surface") || is(&l, "image") || is(&l, "vertex"))) {
            const char which = l.word[0];
            skip(&l);
            if (l.p < l.end && *l.p == '(') {
                if (which == 's')
                    surface = true;
                else if (which == 'i')
                    image = true;
                else
                    s->has_vertex = true;
            }
        }
    }
    *line = 0;
    if (surface == image) {
        fail(
            err, errlen,
            surface
                ? "A shader has either a surface or an image function, not both."
                : "The shader needs a function: float4 surface(Surface s) for models, or float4 image(float2 uv, float4 colour) for layers.");
        goto bad;
    }
    s->kind = image ? IE_SHADER_IMAGE : IE_SHADER_SURFACE;

    const size_t head_cap = 512 + (size_t)s->param_count * 256;
    head = (char *)malloc(head_cap);
    if (!head) {
        fail(err, errlen, "Out of memory.");
        goto bad;
    }
    size_t h = (size_t)snprintf(head, head_cap, "\n#define IE_KIND_%s 1\n%s", image ? "IMAGE" : "SURFACE",
                                s->has_vertex ? "#define IE_HAS_VERTEX 1\n" : "");
    if (s->param_count) {
        h += (size_t)snprintf(head + h, head_cap - h, "cbuffer IeParams : register(b1, IE_UNIFORM_SPACE) {\n");
        for (int i = 0; i < s->param_count; i++) {
            static const char *const T[] = { "float ",  "float2 ",     "float3 ",    "float4 ",
                                             "float3 ", "float ie_p_", "float ie_p_" };
            h += (size_t)snprintf(head + h, head_cap - h, "  %s%s : packoffset(c%d);\n", T[s->params[i].type],
                                  s->params[i].name, i);
        }
        h += (size_t)snprintf(head + h, head_cap - h, "};\n");
        for (int i = 0; i < s->param_count; i++) {
            const char *name = s->params[i].name;
            if (s->params[i].type == IE_PARAM_INT)
                h += (size_t)snprintf(head + h, head_cap - h, "static const int %s = (int)round(ie_p_%s);\n", name,
                                      name);
            if (s->params[i].type == IE_PARAM_BOOL)
                h += (size_t)snprintf(head + h, head_cap - h, "static const bool %s = ie_p_%s > 0.5;\n", name, name);
        }
    }
    static const char MARK[] = "#line 1 \"shader\"\n", MARK2[] = "\n#line 1 \"editor\"\n";
    const size_t total = strlen(before) + h + sizeof MARK + n + sizeof MARK2 + strlen(after) + 1;
    s->code = (char *)malloc(total);
    if (!s->code) {
        fail(err, errlen, "Out of memory.");
        goto bad;
    }
    snprintf(s->code, total, "%s%s%s%s%s%s", before, head, MARK, body, MARK2, after);
    free(head);
    free(body);
    return s;
bad:
    free(head);
    free(body);
    ie_shader_free(s);
    return NULL;
}

void ie_shader_free(ie_shader *s) {
    if (s) {
        free(s->code);
        free(s);
    }
}

void ie_shader_copy_values(ie_shader *to, const ie_shader *from) {
    for (int i = 0; i < to->param_count; i++)
        for (int k = 0; k < from->param_count; k++)
            if (!strcmp(to->params[i].name, from->params[k].name) && to->params[i].type == from->params[k].type)
                /* An untouched value follows a new default in the text. */
                if (memcmp(from->params[k].value, from->params[k].initial, sizeof from->params[k].value) != 0)
                    memcpy(to->params[i].value, from->params[k].value, sizeof to->params[i].value);
}

void ie_shader_constants(const ie_shader *s, float out[IE_SHADER_MAX_PARAMS][4]) {
    memset(out, 0, IE_SHADER_MAX_PARAMS * sizeof *out);
    for (int i = 0; i < s->param_count; i++) memcpy(out[i], s->params[i].value, sizeof *out);
}

char *ie_shader_write_values(const ie_shader *s) {
    const size_t cap = 1 + (size_t)s->param_count * 160;
    char *t = (char *)malloc(cap);
    if (!t) return NULL;
    size_t n = 0;
    t[0] = 0;
    for (int i = 0; i < s->param_count; i++) {
        const ie_shader_param *p = &s->params[i];
        n += (size_t)snprintf(t + n, cap - n, "%s", p->name);
        for (int k = 0; k < width(p->type); k++) {
            char v[32];
            snprintf(v, sizeof v, " %.9g", (double)p->value[k]);
            for (char *c = v; *c; c++)
                if (*c == ',') *c = '.';
            n += (size_t)snprintf(t + n, cap - n, "%s", v);
        }
        n += (size_t)snprintf(t + n, cap - n, "\n");
    }
    return t;
}

void ie_shader_read_values(ie_shader *s, const char *text, size_t len) {
    lexer l = { text, text + len, 1, "", false };
    int at = -1, got = 0;
    float v[4] = { 0, 0, 0, 0 };
    for (;;) {
        const bool more = next(&l);
        float f;
        if (more && at >= 0 && got < 4 && number(l.word, &f)) {
            v[got++] = f;
            if (got == width(s->params[at].type)) {
                memcpy(s->params[at].value, v, (size_t)got * sizeof(float));
                at = -1;
            }
            continue;
        }
        if (!more) break;
        at = -1;
        got = 0;
        for (int i = 0; i < s->param_count; i++)
            if (!strcmp(s->params[i].name, l.word)) at = i;
    }
}
