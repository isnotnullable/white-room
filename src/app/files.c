/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#  define _XOPEN_SOURCE 700 /* realpath */
#  include <stdlib.h>
#  include <sys/stat.h>
#endif
#include "files.h"

#include <SDL3/SDL.h>

const char *app_basename(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/') b = p + 1;
#if defined(_WIN32)
        if (*p == '\\') b = p + 1;
#endif
    }
    return b;
}

bool app_is_absolute(const char *path) {
#if defined(_WIN32)
    if (path[0] == '\\' || (path[0] && path[1] == ':')) return true;
#endif
    return path[0] == '/';
}

bool app_file_exists(const char *path) { return SDL_GetPathInfo(path, NULL); }

void *app_read_file(const char *path, size_t *n, char *err, size_t errlen) {
    SDL_PathInfo info;
    if (SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY) {
        SDL_snprintf(err, errlen, "\"%s\" is a folder.", app_basename(path));
        return NULL;
    }
    /* Turn away huge files that cannot be images before reading them. */
    char head[2] = { 0, 0 };
    SDL_IOStream *f = SDL_IOFromFile(path, "rb");
    if (f) {
        const Sint64 size = SDL_GetIOSize(f);
        SDL_ReadIO(f, head, 2);
        SDL_CloseIO(f);
        const bool zip = head[0] == 'P' && head[1] == 'K';
        if (size > (zip ? 0xFFFFFFFFll : 1100000000ll)) {
            SDL_snprintf(err, errlen, "\"%s\" is too large to be an image the editor can open.", app_basename(path));
            return NULL;
        }
    }
    void *data = SDL_LoadFile(path, n);
    if (!data) SDL_snprintf(err, errlen, "Could not read \"%s\": %s", app_basename(path), SDL_GetError());
    return data;
}

static void name_without_ext(const char *path, char *out, size_t cap) {
    SDL_strlcpy(out, app_basename(path), cap);
    char *dot = SDL_strrchr(out, '.');
    if (dot && dot != out) *dot = 0;
}

ie_doc *app_load(const char *path, bool *simplified, char *err, size_t errlen) {
    size_t n = 0;
    char name[IE_LAYER_NAME_MAX];
    void *data = app_read_file(path, &n, err, errlen);
    if (!data) return NULL;
    name_without_ext(path, name, sizeof name);
    ie_doc *d = ie_io_decode((const uint8_t *)data, n, name, simplified, err, errlen);
    SDL_free(data);
    return d;
}

bool app_import_layer(ie_doc *d, const char *path, char *err, size_t errlen) {
    size_t n = 0;
    char name[IE_LAYER_NAME_MAX];
    void *data = app_read_file(path, &n, err, errlen);
    if (!data) return false;
    name_without_ext(path, name, sizeof name);
    const bool ok = ie_io_import_layer(d, (const uint8_t *)data, n, name, err, errlen);
    SDL_free(data);
    return ok;
}

bool app_write_file(const char *path, const void *data, size_t len, char *err, size_t errlen) {
    char *tmp = NULL;
#if !defined(_WIN32)
    /* Follow a link instead of replacing it, and keep the file's mode. */
    struct stat st;
    char *real = realpath(path, NULL);
    if (real) path = real;
    const bool had = stat(path, &st) == 0;
#endif
    bool ok = false;
    /* A name of our own, so that no existing file is overwritten. */
    if (SDL_asprintf(&tmp, "%s.%08x.tmp", path, (unsigned)SDL_rand_bits()) >= 0 && tmp) {
        SDL_IOStream *f = SDL_IOFromFile(tmp, "wb");
        if (f) {
            ok = SDL_WriteIO(f, data, len) == len;
            ok = SDL_FlushIO(f) && ok;
            ok = SDL_CloseIO(f) && ok;
#if !defined(_WIN32)
            if (ok && had) (void)!chmod(tmp, st.st_mode & 0777);
#endif
            if (ok) ok = SDL_RenamePath(tmp, path);
            if (!ok) {
                SDL_snprintf(err, errlen, "Could not save \"%s\": %s", app_basename(path), SDL_GetError());
                SDL_RemovePath(tmp);
            }
        } else
            SDL_snprintf(err, errlen, "Could not save \"%s\": %s", app_basename(path), SDL_GetError());
    } else
        SDL_snprintf(err, errlen, "Out of memory.");
    SDL_free(tmp);
#if !defined(_WIN32)
    free(real);
#endif
    return ok;
}

bool app_save(ie_doc *d, const char *path, ie_file_kind kind, bool *complete, char *err, size_t errlen) {
    ie_buf out;
    SDL_zero(out);
    const bool ok = ie_io_encode(d, kind, &out, complete, err, errlen) &&
                    app_write_file(path, out.data, out.len, err, errlen);
    ie_buf_free(&out);
    return ok;
}
