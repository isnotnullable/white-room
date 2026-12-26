/* SPDX-License-Identifier: MIT */
/* Files on a phone. Documents live in the app's own folder, because an app
 * there sees no others. The system's picker brings files in, and exporting
 * hands a copy out. */
#ifndef APP_PHONE_FILES_H
#define APP_PHONE_FILES_H
#include <SDL3/SDL.h>

void phone_files_init(SDL_Window *win);

/* Both answer with `event`, like a system file dialog: code = 0, data1 = path
 * (SDL_free it), or NULL when cancelled. */
void phone_files_open(Uint32 event);
/* `name` is the suggested file name. The extensions go with the filters. */
void phone_files_save(Uint32 event, const char *name, const SDL_DialogFileFilter *types, const char *const *ext,
                      int count);

/* Build the windows. Call every frame. */
void phone_files_frame(void);

/* The path a document belongs to: its own when that is in our folder, else a
 * new name there, for a file that was brought in. `taken` tells names that are
 * promised to another open document. */
void phone_files_home(const char *path, bool (*taken)(void *user, const char *path), void *user, char *out, size_t cap);

/* True when this path was chosen for exporting: hand the file over with
 * phone_files_export once it is written. */
bool phone_files_is_export(const char *path);
bool phone_files_export(const char *path);
#endif
