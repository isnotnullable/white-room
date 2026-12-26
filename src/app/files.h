/* SPDX-License-Identifier: MIT */
#ifndef APP_FILES_H
#define APP_FILES_H
#include <stdbool.h>
#include <stddef.h>
#include "ie/ie_io.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Paths are UTF-8 everywhere. Error texts are ready to show to the user. */
ie_doc *app_load(const char *path, bool *simplified, char *err, size_t errlen);
bool    app_import_layer(ie_doc *d, const char *path, char *err, size_t errlen);
/* Writes a temporary file next to the target, then renames it into place, so
 * a failed save never damages the existing file. */
bool    app_save(ie_doc *d, const char *path, ie_file_kind kind, bool *complete, char *err, size_t errlen);
/* The same for any data. */
bool    app_write_file(const char *path, const void *data, size_t len, char *err, size_t errlen);
void   *app_read_file(const char *path, size_t *n, char *err, size_t errlen);     /* SDL_free */
bool    app_file_exists(const char *path);
bool    app_is_absolute(const char *path);
const char *app_basename(const char *path);

#ifdef __cplusplus
}
#endif
#endif
