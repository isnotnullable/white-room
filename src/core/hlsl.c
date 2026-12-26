/* SPDX-License-Identifier: MIT */
/* Tokens and written-out colours in HLSL text, for the shader editor. */
#include "ie/ie_hlsl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool digit(char c) { return c >= '0' && c <= '9'; }

/* Bytes of UTF-8 sequences count as letters, so that they stay together. */
static bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (unsigned char)c >= 0x80;
}

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/* ---- the style ---- */

/* The word lists, in the order in which a word found in two of them counts. */
enum { KEYWORDS, TYPES, SIZED, BUILTINS, LISTS };

#define STYLE_MAX (64 * 1024)

struct ie_hlsl_style {
    char *words[LISTS]; /* each " one two three " */
    uint32_t colour[IE_HLSL_KINDS];
    bool set[IE_HLSL_KINDS];
};

static const struct {
    const char *name;
    ie_hlsl_kind kind;
} COLOURS[] = { { "text", IE_HLSL_NAME },        { "comment", IE_HLSL_COMMENT },   { "directive", IE_HLSL_DIRECTIVE },
                { "keyword", IE_HLSL_KEYWORD },  { "type", IE_HLSL_TYPE },         { "number", IE_HLSL_NUMBER },
                { "string", IE_HLSL_STRING },    { "function", IE_HLSL_FUNCTION }, { "builtin", IE_HLSL_BUILTIN },
                { "punctuation", IE_HLSL_PUNCT } };

/* #RRGGBB or #RRGGBBAA. */
static bool hex_colour(const char *s, size_t n, uint32_t *out) {
    if ((n != 7 && n != 9) || s[0] != '#') return false;
    uint32_t v = 0;
    for (size_t i = 1; i < n; i++) {
        const char c = s[i];
        const int d = digit(c)               ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
        if (d < 0) return false;
        v = v << 4 | (uint32_t)d;
    }
    *out = n == 7 ? v << 8 | 0xff : v;
    return true;
}

/* Sections of the file: the lists, then these. */
enum { PLAIN = LISTS, COLOUR_SECTION, COLOR_SECTION, SECTIONS, NONE, UNKNOWN };

static const char *const SECTION_NAMES[SECTIONS] = { "keywords", "types",   "sized-types", "builtins",
                                                     "plain",    "colours", "colors" };

/* Take a word out of a list, if it is there. */
static void drop_word(char *list, const char *w, size_t n) {
    for (char *p = list; p && (p = strchr(p, ' ')) != NULL;) {
        p++;
        if (!strncmp(p, w, n) && p[n] == ' ') {
            memmove(p, p + n + 1, strlen(p + n + 1) + 1);
            p--;
        }
    }
}

/* A word belongs to one list: the one it was written in last, or none. */
static bool put_word(ie_hlsl_style *s, int to, const char *w, size_t n) {
    for (int i = 0; i < LISTS; i++) drop_word(s->words[i], w, n);
    if (to == PLAIN) return true;
    const size_t had = s->words[to] ? strlen(s->words[to]) : 1;
    char *t = (char *)realloc(s->words[to], had + n + 2);
    if (!t) return false;
    if (!s->words[to]) t[0] = ' ';
    memcpy(t + had, w, n);
    t[had + n] = ' ';
    t[had + n + 1] = 0;
    s->words[to] = t;
    return true;
}

/* The words of one line. NULL, or what is wrong with it. */
static const char *put_words(ie_hlsl_style *s, int to, const char *p, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!letter(p[i]) && !digit(p[i]) && !blank(p[i]))
            return "words are letters, digits and _, with blanks between them";
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && !blank(p[e])) e++;
        if (e > i && !put_word(s, to, p + i, e - i)) return "out of memory";
        i = e + 1;
    }
    return NULL;
}

/* "comment = #RRGGBB". NULL, or what is wrong with it. */
static const char *put_colour(ie_hlsl_style *s, const char *p, size_t n) {
    const char *eq = (const char *)memchr(p, '=', n);
    if (!eq) return "there is no \"=\"";
    size_t key = (size_t)(eq - p);
    while (key && blank(p[key - 1])) key--;
    const char *v = eq + 1;
    size_t m = (size_t)(p + n - v);
    while (m && blank(*v)) v++, m--;
    for (size_t i = 0; i < sizeof COLOURS / sizeof *COLOURS; i++) {
        if (key != strlen(COLOURS[i].name) || memcmp(p, COLOURS[i].name, key)) continue;
        uint32_t c;
        if (!hex_colour(v, m, &c)) return "a colour is written as #RRGGBB or #RRGGBBAA";
        s->colour[COLOURS[i].kind] = c;
        s->set[COLOURS[i].kind] = true;
        return NULL;
    }
    return "there is no colour of this name";
}

bool ie_hlsl_style_read(ie_hlsl_style *s, const char *text, size_t len, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    if (len > STYLE_MAX || memchr(text, 0, len)) {
        if (err && errlen) snprintf(err, errlen, "this is not a text file of a sensible size");
        return false;
    }
    bool good = true;
    int section = NONE;
    /* Some editors start a file with a byte order mark. */
    size_t at = len >= 3 && !memcmp(text, "\xef\xbb\xbf", 3) ? 3 : 0;
    for (int line = 1; at < len; line++) {
        const char *nl = (const char *)memchr(text + at, '\n', len - at);
        const size_t end = nl ? (size_t)(nl - text) : len;
        size_t a = at, b = end;
        at = end + 1;
        const char *comment = (const char *)memchr(text + a, ';', b - a);
        if (comment) b = (size_t)(comment - text);
        while (a < b && blank(text[a])) a++;
        while (b > a && blank(text[b - 1])) b--;
        if (a == b) continue;
        const char *why = NULL;
        if (text[a] == '[') {
            section = UNKNOWN;
            for (int i = 0; i < SECTIONS; i++) {
                const size_t n = strlen(SECTION_NAMES[i]);
                if (b - a == n + 2 && text[b - 1] == ']' && !memcmp(text + a + 1, SECTION_NAMES[i], n)) section = i;
            }
            if (section == UNKNOWN) why = "there is no section of this name";
        } else if (section == NONE)
            why = "this comes before the first [section]";
        else if (section == COLOUR_SECTION || section == COLOR_SECTION)
            why = put_colour(s, text + a, b - a);
        else if (section != UNKNOWN) /* its heading has been reported */
            why = put_words(s, section, text + a, b - a);
        if (why && good) {
            good = false;
            if (err && errlen) snprintf(err, errlen, "line %d: %s", line, why);
        }
    }
    return good;
}

ie_hlsl_style *ie_hlsl_style_new(void) {
    ie_hlsl_style *s = (ie_hlsl_style *)calloc(1, sizeof *s);
    if (s) ie_hlsl_style_read(s, ie_hlsl_style_default, strlen(ie_hlsl_style_default), NULL, 0);
    return s;
}

void ie_hlsl_style_free(ie_hlsl_style *s) {
    if (!s) return;
    for (int i = 0; i < LISTS; i++) free(s->words[i]);
    free(s);
}

bool ie_hlsl_style_colour(const ie_hlsl_style *s, ie_hlsl_kind k, uint32_t *rgba) {
    if (!s || (unsigned)k >= IE_HLSL_KINDS || !s->set[k]) return false;
    *rgba = s->colour[k];
    return true;
}

/* ---- tokens ---- */

/* True when the word is one of a list written as " one two three ". */
static bool listed(const char *list, const char *w, size_t n) {
    for (const char *p = list; p && (p = strchr(p, ' ')) != NULL;) {
        p++;
        if (!strncmp(p, w, n) && p[n] == ' ') return true;
    }
    return false;
}

/* A word of the list, alone or with a size after it. */
static bool sized(const char *list, const char *w, size_t n) {
    if (listed(list, w, n)) return true;
    if (n > 1 && w[n - 1] >= '1' && w[n - 1] <= '4') {
        if (listed(list, w, n - 1)) return true;
        if (n > 3 && w[n - 2] == 'x' && w[n - 3] >= '1' && w[n - 3] <= '4') return listed(list, w, n - 3);
    }
    return false;
}

static ie_hlsl_kind word_kind(const ie_hlsl_style *s, const char *w, size_t n, bool call) {
    if (s) {
        if (listed(s->words[KEYWORDS], w, n)) return IE_HLSL_KEYWORD;
        if (listed(s->words[TYPES], w, n) || sized(s->words[SIZED], w, n)) return IE_HLSL_TYPE;
        if (listed(s->words[BUILTINS], w, n)) return IE_HLSL_BUILTIN;
    }
    return call ? IE_HLSL_FUNCTION : IE_HLSL_NAME;
}

/* Only blanks between the start of its line and i. */
static bool starts_line(const char *s, size_t i) {
    while (i > 0 && (s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '\r')) i--;
    return i == 0 || s[i - 1] == '\n';
}

static bool comment_at(const char *s, size_t len, size_t i) {
    return i + 1 < len && s[i] == '/' && (s[i + 1] == '/' || s[i + 1] == '*');
}

bool ie_hlsl_next(const ie_hlsl_style *style, const char *s, size_t len, size_t *pos, ie_hlsl_token *t) {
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
        kind = word_kind(style, s + a, n, k < len && s[k] == '(');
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
    while (ie_hlsl_next(NULL, s, len, pos, t))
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
    if (t->kind == IE_HLSL_STRING || t->kind == IE_HLSL_DIRECTIVE) return 0;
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
