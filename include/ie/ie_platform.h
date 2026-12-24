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

void        ie_sleep_ms(unsigned ms);
/* UTF-8 path of the running program. */
bool        ie_exe_path(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
