/* SPDX-License-Identifier: MIT */
#include "settings.h"

#include <SDL3/SDL.h>
#include <stddef.h>
#include <stdlib.h>

#include "yyjson/yyjson.h"

typedef enum { BOOL, INT, TEXT } kind;

/* Names in the file. Do not change existing ones. */
static const struct {
    const char *key;
    kind type;
    size_t at;
    int usual, lo, hi; /* TEXT: hi = size of the field */
} ROWS[] = {
#define AT(f) offsetof(app_settings, f)
    { "autosave", BOOL, AT(autosave), 1, 0, 1 },
    { "autosave.minutes", INT, AT(autosave_minutes), 2, 1, 60 },
    { "autosave.file", BOOL, AT(autosave_file), 0, 0, 1 },
    { "autosave.keep_days", INT, AT(autosave_keep_days), 30, 0, 3650 },
    { "autosave.folder", TEXT, AT(autosave_folder), 0, 0, sizeof(((app_settings *)0)->autosave_folder) },
    { "clipboard.other_programs", BOOL, AT(clipboard_share), 1, 0, 1 },
    { "new.bits", INT, AT(new_bits), 8, 8, 32 },
    { "screen.profile", BOOL, AT(screen_profile), 0, 0, 1 },
    { "view.rulers", BOOL, AT(show_rulers), 0, 0, 1 },
    { "view.grid", BOOL, AT(show_grid), 0, 0, 1 },
    { "view.guides", BOOL, AT(show_guides), 1, 0, 1 },
    { "view.guides.locked", BOOL, AT(lock_guides), 0, 0, 1 },
    { "view.grid.size", INT, AT(grid_size), 64, 2, 4096 },
    { "view.grid.parts", INT, AT(grid_parts), 4, 1, 32 },
    { "snap", BOOL, AT(snap), 1, 0, 1 },
    { "snap.guides", BOOL, AT(snap_guides), 1, 0, 1 },
    { "snap.grid", BOOL, AT(snap_grid), 1, 0, 1 },
    { "snap.canvas", BOOL, AT(snap_canvas), 1, 0, 1 },
    { "snap.layers", BOOL, AT(snap_layers), 1, 0, 1 },
#undef AT
};

static struct {
    app_settings now;
    char path[1200];
} g;

app_settings *settings(void) { return &g.now; }

static void *field(size_t i) { return (char *)&g.now + ROWS[i].at; }

void settings_reset(void) {
    SDL_zero(g.now);
    for (size_t i = 0; i < SDL_arraysize(ROWS); i++) {
        if (ROWS[i].type == BOOL)
            *(bool *)field(i) = ROWS[i].usual != 0;
        else if (ROWS[i].type == INT)
            *(int *)field(i) = ROWS[i].usual;
    }
}

static yyjson_doc *read_file(void) {
    size_t n = 0;
    char *text = g.path[0] ? (char *)SDL_LoadFile(g.path, &n) : NULL;
    yyjson_doc *d = text ? yyjson_read(text, n, YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS) : NULL;
    SDL_free(text);
    return d;
}

void settings_open(const char *folder) {
    settings_reset();
    SDL_snprintf(g.path, sizeof g.path, "%ssettings.json", folder);
    yyjson_doc *d = read_file();
    yyjson_val *root = yyjson_doc_get_root(d);
    for (size_t i = 0; i < SDL_arraysize(ROWS); i++) {
        yyjson_val *v = yyjson_obj_get(root, ROWS[i].key);
        if (ROWS[i].type == BOOL && yyjson_is_bool(v)) *(bool *)field(i) = yyjson_get_bool(v);
        if (ROWS[i].type == INT && yyjson_is_num(v))
            *(int *)field(i) = (int)SDL_clamp(yyjson_get_num(v), (double)ROWS[i].lo, (double)ROWS[i].hi);
        if (ROWS[i].type == TEXT && yyjson_is_str(v) && yyjson_get_len(v) < (size_t)ROWS[i].hi)
            SDL_strlcpy((char *)field(i), yyjson_get_str(v), (size_t)ROWS[i].hi);
    }
    yyjson_doc_free(d);
}

bool settings_save(void) {
    if (!g.path[0]) return false;
    yyjson_doc *old = read_file();
    yyjson_mut_doc *d = old && yyjson_is_obj(yyjson_doc_get_root(old)) ? yyjson_doc_mut_copy(old, NULL)
                                                                       : yyjson_mut_doc_new(NULL);
    yyjson_doc_free(old);
    if (!d) return false;
    yyjson_mut_val *root = yyjson_mut_doc_get_root(d);
    if (!root) yyjson_mut_doc_set_root(d, root = yyjson_mut_obj(d));
    for (size_t i = 0; i < SDL_arraysize(ROWS); i++) {
        yyjson_mut_val *v = ROWS[i].type == BOOL  ? yyjson_mut_bool(d, *(bool *)field(i))
                            : ROWS[i].type == INT ? yyjson_mut_int(d, *(int *)field(i))
                                                  : yyjson_mut_str(d, (const char *)field(i));
        yyjson_mut_obj_put(root, yyjson_mut_str(d, ROWS[i].key), v);
    }
    size_t n = 0;
    char *text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY | YYJSON_WRITE_ALLOW_INVALID_UNICODE, &n);
    yyjson_mut_doc_free(d);
    char part[1220];
    SDL_snprintf(part, sizeof part, "%s.part", g.path);
    const bool ok = text && SDL_SaveFile(part, text, n) && SDL_RenamePath(part, g.path);
    free(text);
    return ok;
}
