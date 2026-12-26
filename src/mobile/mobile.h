/* SPDX-License-Identifier: MIT */
/* What the app asks of a phone's system. Android answers in mobile_android.c
 * and WhiteRoomActivity.java, iPhone and iPad in mobile_ios.m, and
 * mobile_preview.c stands in for both when a desktop build previews the phone
 * version. */
#ifndef IE_MOBILE_H
#define IE_MOBILE_H
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Once, after SDL_Init. Connects ie_http.h to the system's network code. */
void mobile_init(void);

/* Folder that holds ai_models.json, without a slash at the end. */
const char *mobile_data_dir(void);

/* The system's file picker. The chosen file is copied to a private folder
 * under its own name. Pushes `event` when done: data1 = path (SDL_free it) or
 * NULL when cancelled, data2 = not NULL when it failed. */
void mobile_pick(SDL_Window *win, Uint32 event);

/* Offer a finished file to the system, which asks where it should go. */
bool mobile_export(SDL_Window *win, const char *path, const char *mime);

/* Leave the app without ending it, like the home button. */
void mobile_leave(SDL_Window *win);

/* Unsaved work is being put away: ask the system for time in the background. */
void mobile_keeping(void);
/* It is safe: the system may end the app now. */
void mobile_kept(void);

/* Small secrets, encrypted by the system. iPhone uses the keychain through
 * secrets.c instead. */
bool mobile_secret_save(const char *name, const char *value);      /* value NULL deletes */
bool mobile_secret_load(const char *name, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
