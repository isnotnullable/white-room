/* SPDX-License-Identifier: MIT */
#ifndef IE_PLATFORM_H
#define IE_PLATFORM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdbool.h>

typedef struct ie_dynlib ie_dynlib;

ie_dynlib  *ie_dynlib_open(const char *path);
void       *ie_dynlib_symbol(ie_dynlib *lib, const char *name);
void        ie_dynlib_close(ie_dynlib *lib);
const char *ie_dynlib_error(void);

/* The entry point of a provider that is part of the program, for a path like
 * "static:ie_builtin", as a pointer to an ie_plugin_entry_fn. Phone builds only. */
const void *ie_static_plugin(const char *path);

/* A file that one process at a time can hold. The system lets go of it when the
 * process ends, however that happens. The file is created if needed. */
typedef struct ie_lock ie_lock;
ie_lock    *ie_lock_take(const char *path);        /* NULL: someone else holds it */
void        ie_lock_drop(ie_lock *l, bool remove); /* NULL-safe */

void        ie_sleep_ms(unsigned ms);
/* UTF-8 path of the running program. */
bool        ie_exe_path(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
