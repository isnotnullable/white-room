/* SPDX-License-Identifier: MIT */
/* Stand-in for a phone's system, for trying the phone version on a desktop. */
#include "mobile.h"

void mobile_init(void) {}

const char *mobile_data_dir(void) {
    static char dir[1024];
    SDL_strlcpy(dir, SDL_GetBasePath() ? SDL_GetBasePath() : "", sizeof dir);
    const size_t n = SDL_strlen(dir);
    if (n > 1) dir[n - 1] = 0;
    return dir;
}

static void SDLCALL picked(void *user, const char *const *files, int filter) {
    (void)filter;
    SDL_Event e;
    SDL_zero(e);
    e.type = (Uint32)(uintptr_t)user;
    e.user.data1 = files && files[0] ? SDL_strdup(files[0]) : NULL;
    e.user.data2 = files ? NULL : user;
    SDL_PushEvent(&e);
}

void mobile_pick(SDL_Window *win, Uint32 event) {
    SDL_ShowOpenFileDialog(picked, (void *)(uintptr_t)event, win, NULL, 0, NULL, false);
}
bool mobile_export(SDL_Window *win, const char *path, const char *mime) {
    (void)win;
    SDL_Log("export %s as %s", path, mime);
    return true;
}
void mobile_keeping(void) {}
void mobile_kept(void) {}
void mobile_leave(SDL_Window *win) { SDL_MinimizeWindow(win); }
bool mobile_secret_save(const char *name, const char *value) {
    (void)name;
    (void)value;
    return false;
}
bool mobile_secret_load(const char *name, char *out, size_t cap) {
    (void)name;
    (void)out;
    (void)cap;
    return false;
}
