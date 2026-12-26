/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#  define _DEFAULT_SOURCE /* flock */
#  define _DARWIN_C_SOURCE
#endif
#include "ie/ie_platform.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>

struct ie_lock {
    HANDLE h;
    wchar_t path[1024];
};

ie_lock *ie_lock_take(const char *path) {
    ie_lock *l = (ie_lock *)calloc(1, sizeof *l);
    if (!l) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, l->path, 1024) <= 0) {
        free(l);
        return NULL;
    }
    l->h = CreateFileW(l->path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (l->h == INVALID_HANDLE_VALUE) {
        free(l);
        return NULL;
    }
    return l;
}

void ie_lock_drop(ie_lock *l, bool remove) {
    if (!l) return;
    CloseHandle(l->h);
    if (remove) DeleteFileW(l->path);
    free(l);
}

#else
#  include <errno.h>
#  include <fcntl.h>
#  include <sys/file.h>
#  include <sys/stat.h>
#  include <unistd.h>

struct ie_lock {
    int fd;
    char *path;
};

ie_lock *ie_lock_take(const char *path) {
    ie_lock *l = (ie_lock *)calloc(1, sizeof *l);
    if (!l || !(l->path = (char *)malloc(strlen(path) + 1))) {
        free(l);
        return NULL;
    }
    strcpy(l->path, path);
    l->fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    struct stat held, there;
    /* Some network folders have no locks. Go on without one there. The file may
     * also have been removed by its last holder since it was opened. */
    if (l->fd < 0 || (flock(l->fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) || fstat(l->fd, &held) != 0 ||
        stat(path, &there) != 0 || held.st_ino != there.st_ino) {
        if (l->fd >= 0) close(l->fd);
        free(l->path);
        free(l);
        return NULL;
    }
    return l;
}

void ie_lock_drop(ie_lock *l, bool remove) {
    if (!l) return;
    if (remove) unlink(l->path);
    close(l->fd);
    free(l->path);
    free(l);
}
#endif
