/* SPDX-License-Identifier: MIT */
#include "brush_presets.h"

#include <SDL3/SDL.h>

#include "files.h"
#include "ie/ie_io.h"
#include "yyjson/yyjson.h"

/* name, tip, texture, size, hardness, opacity, spacing, roundness, angle, scatter,
 * size, angle and opacity variation, texture scale and depth, smoothing,
 * follow, pressure for size and for opacity */
static const brush_preset BUILTIN[] = {
    { "Round", "", "", 24, 0.8f, 1, 0.05f, 1, 0, 0, 0, 0, 0, 1, 0, 0, false, true, false },
    { "Soft round", "", "", 80, 0, 1, 0.05f, 1, 0, 0, 0, 0, 0, 1, 0, 0, false, true, false },
    { "Airbrush", "", "", 150, 0, 0.35f, 0.05f, 1, 0, 0, 0, 0, 0, 1, 0, 0, false, false, true },
    { "Ink pen", "", "", 8, 1, 1, 0.03f, 1, 0, 0, 0, 0, 0, 1, 0, 0.4f, false, true, false },
    { "Pencil", "", "Paper", 5, 0.7f, 0.9f, 0.08f, 1, 0, 0, 0, 0, 0, 1, 0.65f, 0, false, false, true },
    { "Calligraphy", "", "", 40, 0.9f, 1, 0.02f, 0.18f, -45, 0, 0, 0, 0, 1, 0, 0.25f, false, true, false },
    { "Marker", "Square", "", 36, 1, 0.6f, 0.04f, 0.45f, 60, 0, 0, 0, 0, 1, 0, 0, false, false, false },
    { "Chalk", "Chalk", "Paper", 48, 1, 1, 0.12f, 1, 0, 0, 0, 0.5f, 0, 2, 0.6f, 0, false, true, false },
    { "Charcoal", "Charcoal", "Grain", 64, 1, 0.85f, 0.1f, 0.6f, 30, 0, 0, 0.1f, 0, 1.5f, 0.5f, 0, false, true, true },
    { "Dry bristles", "Bristles", "Canvas", 56, 1, 1, 0.04f, 0.5f, 90, 0, 0, 0, 0, 2, 0.35f, 0, true, true, false },
    { "Spray", "Spray", "", 90, 1, 0.8f, 0.15f, 1, 0, 0.15f, 0, 1, 0, 1, 0, 0, false, false, true },
    { "Spatter", "Spatter", "", 60, 1, 1, 0.45f, 1, 0, 0.6f, 0.6f, 1, 0.3f, 1, 0, 0, false, true, false },
    { "Sponge", "Sponge", "", 80, 1, 0.8f, 0.3f, 1, 0, 0.1f, 0.15f, 1, 0.3f, 1, 0, 0, false, true, false },
    { "Stars", "Star", "", 32, 1, 1, 1.4f, 1, 0, 0.8f, 0.6f, 0.3f, 0.3f, 1, 0, 0, false, true, false },
};
#define BUILTINS ((int)SDL_arraysize(BUILTIN))

/* The numbers of a preset, with their names in the file and what they may be.
 * Do not change existing names. */
static const struct {
    const char *key;
    size_t at;
    float usual, lo, hi;
} NUMBERS[] = {
#define AT(f) offsetof(brush_preset, f)
    { "size", AT(size), 24, 1, 1000 },
    { "hardness", AT(hardness), 0.8f, 0, 1 },
    { "opacity", AT(opacity), 1, 0, 1 },
    { "spacing", AT(spacing), 0.05f, 0.01f, 5 },
    { "roundness", AT(roundness), 1, 0.05f, 1 },
    { "angle", AT(angle), 0, -180, 180 },
    { "scatter", AT(scatter), 0, 0, 3 },
    { "size_jitter", AT(size_jitter), 0, 0, 1 },
    { "angle_jitter", AT(angle_jitter), 0, 0, 1 },
    { "opacity_jitter", AT(opacity_jitter), 0, 0, 1 },
    { "texture_scale", AT(texture_scale), 1, 0.1f, 16 },
    { "texture_depth", AT(texture_depth), 0, 0, 1 },
    { "smoothing", AT(smoothing), 0, 0, 1 },
#undef AT
};
static const struct {
    const char *key;
    size_t at;
    bool usual;
} SWITCHES[] = {
    { "follow", offsetof(brush_preset, follow), false },
    { "pressure_size", offsetof(brush_preset, pressure_size), true },
    { "pressure_opacity", offsetof(brush_preset, pressure_opacity), false },
};

typedef struct image {
    char name[BRUSH_NAME_MAX];
    char file[BRUSH_NAME_MAX + 8]; /* "" = built in */
    ie_tip *tip;                   /* loaded on first use */
} image;

static struct {
    char folder[1024];
    brush_preset own[BRUSH_PRESETS_MAX];
    int owned;
    image images[2][BRUSH_IMAGES_MAX];
    int count[2];
} g;

static const char *sub_folder(bool texture) { return texture ? "brush_textures" : "brush_tips"; }

static float *number(brush_preset *p, size_t i) { return (float *)((char *)p + NUMBERS[i].at); }
static bool *on_off(brush_preset *p, size_t i) { return (bool *)((char *)p + SWITCHES[i].at); }

/* Text cut to fit, but never inside a UTF-8 character. */
static void copy_name(char *out, size_t cap, const char *s) { SDL_utf8strlcpy(out, s ? s : "", cap); }

static void read_presets(void) {
    char path[1200];
    SDL_snprintf(path, sizeof path, "%sbrushes.json", g.folder);
    size_t n = 0;
    char *text = (char *)SDL_LoadFile(path, &n);
    yyjson_doc *d = text ? yyjson_read(text, n, 0) : NULL;
    SDL_free(text);
    yyjson_val *list = yyjson_obj_get(yyjson_doc_get_root(d), "presets"), *v;
    size_t i, max;
    yyjson_arr_foreach(list, i, max, v) {
        const char *name = yyjson_get_str(yyjson_obj_get(v, "name"));
        if (!name || !name[0] || g.owned >= BRUSH_PRESETS_MAX) continue;
        brush_preset *p = &g.own[g.owned++];
        SDL_zerop(p);
        copy_name(p->name, sizeof p->name, name);
        copy_name(p->tip, sizeof p->tip, yyjson_get_str(yyjson_obj_get(v, "tip")));
        copy_name(p->texture, sizeof p->texture, yyjson_get_str(yyjson_obj_get(v, "texture")));
        for (size_t k = 0; k < SDL_arraysize(NUMBERS); k++) {
            yyjson_val *x = yyjson_obj_get(v, NUMBERS[k].key);
            const float f = yyjson_is_num(x) ? (float)yyjson_get_num(x) : NUMBERS[k].usual;
            *number(p, k) = SDL_clamp(f, NUMBERS[k].lo, NUMBERS[k].hi);
        }
        for (size_t k = 0; k < SDL_arraysize(SWITCHES); k++) {
            yyjson_val *x = yyjson_obj_get(v, SWITCHES[k].key);
            *on_off(p, k) = yyjson_is_bool(x) ? yyjson_get_bool(x) : SWITCHES[k].usual;
        }
    }
    yyjson_doc_free(d);
}

static bool write_presets(void) {
    if (!g.folder[0]) return false;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    if (!d) return false;
    yyjson_mut_val *root = yyjson_mut_obj(d), *list = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "presets", list);
    for (int i = 0; i < g.owned; i++) {
        brush_preset *p = &g.own[i];
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, list);
        yyjson_mut_obj_add_str(d, o, "name", p->name);
        yyjson_mut_obj_add_str(d, o, "tip", p->tip);
        yyjson_mut_obj_add_str(d, o, "texture", p->texture);
        for (size_t k = 0; k < SDL_arraysize(NUMBERS); k++)
            yyjson_mut_obj_add_real(d, o, NUMBERS[k].key, (double)*number(p, k));
        for (size_t k = 0; k < SDL_arraysize(SWITCHES); k++)
            yyjson_mut_obj_add_bool(d, o, SWITCHES[k].key, *on_off(p, k));
    }
    size_t n = 0;
    char *text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &n);
    yyjson_mut_doc_free(d);
    char path[1200], err[256];
    SDL_snprintf(path, sizeof path, "%sbrushes.json", g.folder);
    const bool ok = text && app_write_file(path, text, n, err, sizeof err);
    free(text);
    return ok;
}

static int image_at(bool texture, const char *name) {
    for (int i = 0; i < g.count[texture]; i++)
        if (!SDL_strcasecmp(g.images[texture][i].name, name)) return i;
    return -1;
}

static void add_entry(bool texture, const char *name, const char *file) {
    if (g.count[texture] >= BRUSH_IMAGES_MAX) return;
    image *m = &g.images[texture][g.count[texture]++];
    SDL_zerop(m);
    copy_name(m->name, sizeof m->name, name);
    SDL_strlcpy(m->file, file, sizeof m->file);
}

static int SDLCALL by_name(const void *a, const void *b) {
    return SDL_strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

void brushes_open(const char *folder) {
    brushes_close();
    SDL_strlcpy(g.folder, folder, sizeof g.folder);
    for (int t = 0; t < 2; t++) {
        const int n = t ? ie_texture_builtin_count() : ie_tip_builtin_count();
        for (int i = 0; i < n; i++) add_entry(t, t ? ie_texture_builtin_name(i) : ie_tip_builtin_name(i), "");
        char path[1200];
        SDL_snprintf(path, sizeof path, "%s%s", g.folder, sub_folder(t));
        int found = 0;
        char **file = g.folder[0] ? SDL_GlobDirectory(path, NULL, 0, &found) : NULL;
        if (file) SDL_qsort(file, (size_t)found, sizeof *file, by_name);
        for (int i = 0; file && i < found; i++) {
            char name[BRUSH_NAME_MAX];
            copy_name(name, sizeof name, file[i]);
            char *dot = SDL_strrchr(name, '.');
            if (dot) *dot = 0;
            if (name[0] && image_at(t, name) < 0 && SDL_strlen(file[i]) < sizeof g.images[0][0].file)
                add_entry(t, name, file[i]);
        }
        SDL_free(file);
    }
    read_presets();
}

void brushes_close(void) {
    for (int t = 0; t < 2; t++)
        for (int i = 0; i < g.count[t]; i++) ie_tip_unref(g.images[t][i].tip);
    SDL_zero(g);
}

int brushes_builtin_count(void) { return BUILTINS; }
int brushes_count(void) { return BUILTINS + g.owned; }

const brush_preset *brushes_at(int i) {
    if (i < 0 || i >= brushes_count()) return NULL;
    return i < BUILTINS ? &BUILTIN[i] : &g.own[i - BUILTINS];
}

int brushes_save(const brush_preset *p, char *err, size_t errlen) {
    brush_preset kept = *p;
    kept.name[sizeof kept.name - 1] = 0;
    const char *s = kept.name;
    while (*s == ' ') s++;
    if (!*s) {
        SDL_snprintf(err, errlen, "Give the brush a name.");
        return -1;
    }
    for (int i = 0; i < BUILTINS; i++) {
        if (!SDL_strcasecmp(BUILTIN[i].name, kept.name)) {
            SDL_snprintf(err, errlen, "\"%s\" comes with White Room. Choose another name.", kept.name);
            return -1;
        }
    }
    int at = 0;
    while (at < g.owned && SDL_strcasecmp(g.own[at].name, kept.name)) at++;
    if (at == BRUSH_PRESETS_MAX) {
        SDL_snprintf(err, errlen, "There is no room for more brushes. Remove one first.");
        return -1;
    }
    const brush_preset was = g.own[at];
    const int count = g.owned;
    g.own[at] = kept;
    if (at == g.owned) g.owned++;
    if (!write_presets()) {
        g.own[at] = was;
        g.owned = count;
        SDL_snprintf(err, errlen, "The brush could not be written to disk.");
        return -1;
    }
    return BUILTINS + at;
}

bool brushes_remove(int i) {
    const int at = i - BUILTINS;
    if (at < 0 || at >= g.owned) return false;
    SDL_memmove(&g.own[at], &g.own[at + 1], (size_t)(g.owned - at - 1) * sizeof g.own[0]);
    g.owned--;
    return write_presets();
}

int brushes_image_count(bool texture) { return g.count[texture]; }
const char *brushes_image_name(bool texture, int i) {
    return i >= 0 && i < g.count[texture] ? g.images[texture][i].name : NULL;
}
bool brushes_image_builtin(bool texture, int i) {
    return i >= 0 && i < g.count[texture] && !g.images[texture][i].file[0];
}

/* The picture as amounts, or NULL with a reason. */
static ie_tip *decode(bool texture, const void *data, size_t len, char *err, size_t errlen) {
    ie_doc *d = ie_io_decode((const uint8_t *)data, len, "Brush", NULL, err, errlen);
    if (!d) return NULL;
    const int w = ie_doc_width(d), h = ie_doc_height(d);
    uint8_t *rgba = w > 0 && h > 0 ? (uint8_t *)SDL_malloc((size_t)w * (size_t)h * 4) : NULL;
    ie_tip *t = rgba && ie_doc_flatten(d, rgba) ? ie_tip_from_rgba(w, h, rgba, texture) : NULL;
    SDL_free(rgba);
    ie_doc_free(d);
    if (!t) SDL_snprintf(err, errlen, "Out of memory.");
    return t;
}

ie_tip *brushes_image(bool texture, const char *name) {
    const int i = name && name[0] ? image_at(texture, name) : -1;
    if (i < 0) return NULL;
    image *m = &g.images[texture][i];
    if (m->tip) return m->tip;
    if (!m->file[0]) { /* built-ins come first, in the core's order */
        m->tip = texture ? ie_texture_builtin(i) : ie_tip_builtin(i);
    } else {
        char path[1400], err[256];
        SDL_snprintf(path, sizeof path, "%s%s/%s", g.folder, sub_folder(texture), m->file);
        size_t n = 0;
        void *data = SDL_LoadFile(path, &n);
        if (data) m->tip = decode(texture, data, n, err, sizeof err);
        SDL_free(data);
    }
    return m->tip;
}

bool brushes_add_image(bool texture, const char *file_name, const void *data, size_t len, char *name_out,
                       size_t name_cap, char *err, size_t errlen) {
    if (!g.folder[0]) {
        SDL_snprintf(err, errlen, "There is no folder to keep it in.");
        return false;
    }
    if (g.count[texture] >= BRUSH_IMAGES_MAX) {
        SDL_snprintf(err, errlen, "There is no room for more. Remove one first.");
        return false;
    }
    /* The name of the file without its folder and extension. */
    char base[BRUSH_NAME_MAX - 8], ext[8] = "";
    copy_name(base, sizeof base, app_basename(file_name));
    const char *dot = SDL_strrchr(app_basename(file_name), '.');
    if (dot && SDL_strlen(dot) < sizeof ext) SDL_strlcpy(ext, dot, sizeof ext);
    char *cut = SDL_strrchr(base, '.');
    if (cut) *cut = 0;
    if (!base[0]) SDL_strlcpy(base, texture ? "Texture" : "Tip", sizeof base);
    char name[BRUSH_NAME_MAX];
    SDL_strlcpy(name, base, sizeof name);
    for (int k = 2; image_at(texture, name) >= 0; k++) SDL_snprintf(name, sizeof name, "%s %d", base, k);

    ie_tip *t = decode(texture, data, len, err, errlen);
    if (!t) return false;
    char path[1400], file[BRUSH_NAME_MAX + 8];
    SDL_snprintf(path, sizeof path, "%s%s", g.folder, sub_folder(texture));
    SDL_CreateDirectory(path);
    SDL_snprintf(file, sizeof file, "%s%s", name, ext);
    SDL_snprintf(path, sizeof path, "%s%s/%s", g.folder, sub_folder(texture), file);
    if (!app_write_file(path, data, len, err, errlen)) {
        ie_tip_unref(t);
        return false;
    }
    add_entry(texture, name, file);
    g.images[texture][g.count[texture] - 1].tip = t;
    SDL_strlcpy(name_out, name, name_cap);
    return true;
}

bool brushes_remove_image(bool texture, const char *name) {
    const int i = image_at(texture, name);
    if (i < 0 || !g.images[texture][i].file[0]) return false;
    char path[1400];
    SDL_snprintf(path, sizeof path, "%s%s/%s", g.folder, sub_folder(texture), g.images[texture][i].file);
    if (!SDL_RemovePath(path)) return false;
    ie_tip_unref(g.images[texture][i].tip);
    SDL_memmove(&g.images[texture][i], &g.images[texture][i + 1],
                (size_t)(g.count[texture] - i - 1) * sizeof g.images[0][0]);
    g.count[texture]--;
    return true;
}

void brushes_apply(const brush_preset *p, ie_brush *b, float *smoothing) {
    b->size = p->size;
    b->hardness = p->hardness;
    b->opacity = p->opacity;
    b->spacing = p->spacing;
    b->roundness = p->roundness;
    b->angle = p->angle;
    b->scatter = p->scatter;
    b->size_jitter = p->size_jitter;
    b->angle_jitter = p->angle_jitter;
    b->opacity_jitter = p->opacity_jitter;
    b->texture_scale = p->texture_scale;
    b->texture_depth = p->texture_depth;
    b->follow = p->follow;
    b->pressure_size = p->pressure_size;
    b->pressure_opacity = p->pressure_opacity;
    b->tip = brushes_image(false, p->tip);
    b->texture = brushes_image(true, p->texture);
    *smoothing = p->smoothing;
}

static void name_of(bool texture, const ie_tip *t, char *out) {
    out[0] = 0;
    for (int i = 0; t && i < g.count[texture]; i++)
        if (g.images[texture][i].tip == t) SDL_strlcpy(out, g.images[texture][i].name, BRUSH_NAME_MAX);
}

void brushes_capture(const ie_brush *b, float smoothing, brush_preset *p) {
    p->size = b->size;
    p->hardness = b->hardness;
    p->opacity = b->opacity;
    p->spacing = b->spacing > 0 ? b->spacing : 0.05f;
    p->roundness = b->roundness > 0 ? b->roundness : 1;
    p->angle = b->angle;
    p->scatter = b->scatter;
    p->size_jitter = b->size_jitter;
    p->angle_jitter = b->angle_jitter;
    p->opacity_jitter = b->opacity_jitter;
    p->texture_scale = b->texture_scale > 0 ? b->texture_scale : 1;
    p->texture_depth = b->texture_depth;
    p->follow = b->follow;
    p->pressure_size = b->pressure_size;
    p->pressure_opacity = b->pressure_opacity;
    name_of(false, b->tip, p->tip);
    name_of(true, b->texture, p->texture);
    p->smoothing = smoothing;
}
