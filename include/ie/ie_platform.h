/* SPDX-License-Identifier: MIT */
#ifndef IE_PLATFORM_H
#define IE_PLATFORM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdbool.h>

typedef struct ie_dynlib ie_dynlib;

ie_dynlib *ie_dynlib_open(const char *path);
void *ie_dynlib_symbol(ie_dynlib *lib, const char *name);
void ie_dynlib_close(ie_dynlib *lib);
const char *ie_dynlib_error(void);

/* The entry point of a provider that is part of the program, for a path like
 * "static:ie_builtin", as a pointer to an ie_plugin_entry_fn. Phone builds only. */
const void *ie_static_plugin(const char *path);

/* A file that one process at a time can hold. The system lets go of it when the
 * process ends, however that happens. The file is created if needed. */
typedef struct ie_lock ie_lock;
ie_lock *ie_lock_take(const char *path);    /* NULL: someone else holds it */
void ie_lock_drop(ie_lock *l, bool remove); /* NULL-safe */

/* Calls work(user, i) for every i below count, on several threads at once, and
 * returns when all are done. The calls must not depend on each other. */
typedef void (*ie_parallel_fn)(void *user, int i);
void ie_parallel(int count, ie_parallel_fn work, void *user);
/* From now on the calling thread does its ie_parallel work by itself and leaves
 * the other processors free. For work in the background that must not slow the
 * window down. */
void ie_parallel_alone(void);

void ie_sleep_ms(unsigned ms);
/* UTF-8 path of the running program. */
bool ie_exe_path(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
