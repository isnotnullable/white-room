/* SPDX-License-Identifier: MIT */
/* Names come from the "name" table as the OpenType specification describes it. */
#include "fonts.h"

#include <SDL3/SDL.h>

typedef struct font {
    char *name, *path;
    int index;
} font;
static font *g_fonts;
static int g_count, g_cap;
static bool g_ready;
typedef struct slot {
    uint8_t *data;
    size_t len;
    const char *path;
} slot;
static slot g_used, g_seen;

static unsigned r16(const uint8_t *p) { return (unsigned)(p[0] << 8 | p[1]); }
static uint32_t r32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool read_at(SDL_IOStream *f, uint32_t at, void *out, size_t n) {
    return SDL_SeekIO(f, at, SDL_IO_SEEK_SET) == (Sint64)at && SDL_ReadIO(f, out, n) == n;
}

/* The full English name (id 4) of the font at `at`, as malloc'd UTF-8. */
static char *full_name(SDL_IOStream *f, uint32_t at) {
    uint8_t head[12], rec[16];
    if (!read_at(f, at, head, 12)) return NULL;
    for (unsigned i = 0, n = r16(head + 4); i < n; i++) {
        if (!read_at(f, at + 12 + i * 16, rec, 16)) return NULL;
        if (SDL_memcmp(rec, "name", 4) != 0) continue;
        const uint32_t from = r32(rec + 8), len = r32(rec + 12);
        if (len < 6 || len > 1 << 20) return NULL;
        uint8_t *t = (uint8_t *)SDL_malloc(len);
        char *name = NULL;
        if (t && read_at(f, from, t, len)) {
            const unsigned count = r16(t + 2), text = r16(t + 4);
            for (unsigned k = 0; k < count && 6 + (k + 1) * 12 <= len; k++) {
                const uint8_t *q = t + 6 + k * 12;
                const unsigned platform = r16(q), lang = r16(q + 4), nl = r16(q + 8), off = text + r16(q + 10);
                if (r16(q + 6) != 4 || off + nl > len) continue;
                if (platform == 3 && (lang == 0x409 || !name)) {
                    char *s = SDL_iconv_string("UTF-8", "UTF-16BE", (const char *)t + off, nl);
                    if (s) {
                        SDL_free(name);
                        name = s;
                    }
                    if (lang == 0x409) break;
                } else if (platform == 1 && !name) {
                    name = SDL_iconv_string("UTF-8", "LATIN1", (const char *)t + off, nl);
                }
            }
        }
        SDL_free(t);
        return name;
    }
    return NULL;
}

static void add(const char *path) {
    SDL_IOStream *f = SDL_IOFromFile(path, "rb");
    uint8_t head[12];
    uint32_t at[32] = { 0 };
    int n = 1;
    if (!f) return;
    if (!read_at(f, 0, head, 12)) {
        SDL_CloseIO(f);
        return;
    }
    if (!SDL_memcmp(head, "ttcf", 4)) { /* several fonts in one file */
        n = (int)SDL_min(r32(head + 8), 32u);
        for (int i = 0; i < n; i++) {
            uint8_t o[4];
            if (!read_at(f, 12 + (uint32_t)i * 4, o, 4)) {
                n = i;
                break;
            }
            at[i] = r32(o);
        }
    }
    for (int i = 0; i < n; i++) {
        char *name = full_name(f, at[i]);
        if (!name || !name[0]) {
            SDL_free(name);
            continue;
        }
        if (g_count == g_cap) {
            const int cap = g_cap ? g_cap * 2 : 256;
            font *p = (font *)SDL_realloc(g_fonts, (size_t)cap * sizeof *p);
            if (!p) {
                SDL_free(name);
                break;
            }
            g_fonts = p;
            g_cap = cap;
        }
        font e = { name, SDL_strdup(path), i };
        if (!e.path) {
            SDL_free(name);
            break;
        }
        g_fonts[g_count++] = e;
    }
    SDL_CloseIO(f);
}

static void scan(const char *base, const char *sub) {
    char dir[1024], path[2048];
    if (!base) return;
    SDL_snprintf(dir, sizeof dir, "%s%s", base, sub);
    int n = 0;
    char **list = SDL_GlobDirectory(dir, NULL, 0, &n);
    for (int i = 0; list && i < n; i++) {
        const char *dot = SDL_strrchr(list[i], '.');
        if (!dot || (SDL_strcasecmp(dot, ".ttf") && SDL_strcasecmp(dot, ".otf") && SDL_strcasecmp(dot, ".ttc")))
            continue;
        SDL_snprintf(path, sizeof path, "%s/%s", dir, list[i]);
        add(path);
    }
    SDL_free(list);
}

static int SDLCALL by_name(const void *a, const void *b) {
    return SDL_strcasecmp(((const font *)a)->name, ((const font *)b)->name);
}

static void prepare(void) {
    if (g_ready) return;
    g_ready = true;
#if defined(SDL_PLATFORM_WINDOWS)
    /* Names are compared with their case here, and Windows writes this one in
     * more than one way. */
    static const char *const ROOTS[] = { "SystemRoot", "windir", "WINDIR", "SYSTEMROOT" };
    const char *root = NULL;
    for (int i = 0; !root && i < (int)SDL_arraysize(ROOTS); i++) root = SDL_getenv(ROOTS[i]);
    scan(root ? root : "C:/Windows", "/Fonts");
    scan(SDL_getenv("LOCALAPPDATA"), "/Microsoft/Windows/Fonts");
#elif defined(SDL_PLATFORM_APPLE)
    scan("/System/Library/Fonts", "");
    scan("/Library/Fonts", "");
    scan(SDL_getenv("HOME"), "/Library/Fonts");
#elif defined(SDL_PLATFORM_ANDROID)
    scan("/system/fonts", "");
#else
    scan("/usr/share/fonts", "");
    scan("/usr/local/share/fonts", "");
    scan(SDL_getenv("HOME"), "/.local/share/fonts");
    scan(SDL_getenv("HOME"), "/.fonts");
#endif
    if (!g_count) return;
    SDL_qsort(g_fonts, (size_t)g_count, sizeof *g_fonts, by_name);
    int k = 1; /* the same font in two places */
    for (int i = 1; i < g_count; i++) {
        if (SDL_strcasecmp(g_fonts[i].name, g_fonts[k - 1].name)) {
            g_fonts[k++] = g_fonts[i];
            continue;
        }
        SDL_free(g_fonts[i].name);
        SDL_free(g_fonts[i].path);
    }
    g_count = k;
}

int fonts_count(void) {
    prepare();
    return g_count;
}
const char *fonts_name(int i) { return i >= 0 && i < fonts_count() ? g_fonts[i].name : ""; }

/* A name without what differs between the ways of writing it: spaces, hyphens,
 * capitals and the "Regular", "PS" and "MT" of PostScript names, which PSD files
 * use ("TimesNewRomanPSMT" is "Times New Roman"). */
static void plain_name(const char *name, char *out, size_t cap) {
    size_t n = 0;
    for (const char *c = name; *c && n + 1 < cap; c++)
        if (*c != ' ' && *c != '-') out[n++] = (char)SDL_tolower((unsigned char)*c);
    out[n] = 0;
    static const char *const TAIL[] = { "regular", "mt", "ps" };
    for (int i = 0; i < (int)SDL_arraysize(TAIL); i++) {
        const size_t k = SDL_strlen(TAIL[i]);
        if (n > k && !SDL_strcmp(out + n - k, TAIL[i])) out[n -= k] = 0;
    }
}

int fonts_find(const char *name) {
    prepare();
    for (int i = 0; i < g_count; i++)
        if (!SDL_strcasecmp(g_fonts[i].name, name)) return i;
    char want[256], have[256];
    plain_name(name, want, sizeof want);
    for (int i = 0; want[0] && i < g_count; i++) {
        plain_name(g_fonts[i].name, have, sizeof have);
        if (!SDL_strcmp(want, have)) return i;
    }
    return -1;
}

int fonts_default(void) {
    static const char *const COMMON[] = { "Arial",           "Helvetica", "Segoe UI",          "DejaVu Sans",
                                          "Liberation Sans", "Noto Sans", "Noto Sans Regular", "Roboto",
                                          "Roboto Regular" };
    for (int i = 0; i < (int)SDL_arraysize(COMMON); i++)
        if (fonts_find(COMMON[i]) >= 0) return fonts_find(COMMON[i]);
    return -1;
}

static void drop(slot *s) {
    SDL_free(s->data);
    SDL_zerop(s);
}

/* Fonts of one collection share the file, so go by its path. */
static const uint8_t *load(slot *s, int i, size_t *len, int *index) {
    if (i < 0 || i >= fonts_count()) return NULL;
    if (!s->data || SDL_strcmp(s->path, g_fonts[i].path)) {
        drop(s);
        s->data = (uint8_t *)SDL_LoadFile(g_fonts[i].path, &s->len);
        if (!s->data) return NULL;
        s->path = g_fonts[i].path;
    }
    *len = s->len;
    *index = g_fonts[i].index;
    return s->data;
}

const uint8_t *fonts_load(int i, size_t *len, int *index) { return load(&g_used, i, len, index); }
const uint8_t *fonts_peek(int i, size_t *len, int *index) { return load(&g_seen, i, len, index); }
void fonts_peek_done(void) { drop(&g_seen); }

void fonts_quit(void) {
    for (int i = 0; i < g_count; i++) {
        SDL_free(g_fonts[i].name);
        SDL_free(g_fonts[i].path);
    }
    SDL_free(g_fonts);
    drop(&g_used);
    drop(&g_seen);
    g_fonts = NULL;
    g_count = g_cap = 0;
    g_ready = false;
}
