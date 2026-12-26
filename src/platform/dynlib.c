/* SPDX-License-Identifier: MIT */
#include "ie/ie_platform.h"

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <stdint.h>

static char g_err[256];

ie_dynlib *ie_dynlib_open(const char *path) {
    wchar_t wide[1024];
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 1024);
    for (int i = 0; i < n; i++)
        if (wide[i] == L'/') wide[i] = L'\\'; /* LoadLibrary insists */
    HMODULE h = n > 0 ? LoadLibraryW(wide) : NULL;
    if (!h) {
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, GetLastError(), 0, g_err,
                       (DWORD)sizeof g_err, NULL);
    }
    return (ie_dynlib *)h;
}
void *ie_dynlib_symbol(ie_dynlib *lib, const char *name) {
    return (void *)(uintptr_t)GetProcAddress((HMODULE)lib, name);
}
void ie_dynlib_close(ie_dynlib *lib) {
    if (lib) FreeLibrary((HMODULE)lib);
}
const char *ie_dynlib_error(void) { return g_err; }

#else
#  include <dlfcn.h>

ie_dynlib *ie_dynlib_open(const char *path) { return (ie_dynlib *)dlopen(path, RTLD_NOW | RTLD_LOCAL); }
void *ie_dynlib_symbol(ie_dynlib *lib, const char *name) { return dlsym((void *)lib, name); }
void ie_dynlib_close(ie_dynlib *lib) {
    if (lib) dlclose((void *)lib);
}
const char *ie_dynlib_error(void) {
    const char *e = dlerror();
    return e ? e : "";
}
#endif
