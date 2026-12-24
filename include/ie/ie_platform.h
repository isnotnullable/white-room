/* SPDX-License-Identifier: MIT */
#ifndef IE_PLATFORM_H
#define IE_PLATFORM_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ie_dynlib ie_dynlib;

ie_dynlib  *ie_dynlib_open(const char *path);
void       *ie_dynlib_symbol(ie_dynlib *lib, const char *name);
void        ie_dynlib_close(ie_dynlib *lib);
const char *ie_dynlib_error(void);

#ifdef __cplusplus
}
#endif
#endif
