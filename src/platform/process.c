/* SPDX-License-Identifier: MIT */
#if defined(__linux__)
#  define _GNU_SOURCE
#elif !defined(_WIN32) && !defined(__APPLE__)
#  define _POSIX_C_SOURCE 200809L
#endif
#include "ie/ie_platform.h"

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>

void ie_sleep_ms(unsigned ms) { Sleep(ms); }

bool ie_exe_path(char *out, size_t cap) {
    wchar_t wide[2048];
    const DWORD n = GetModuleFileNameW(NULL, wide, 2048);
    return n > 0 && n < 2048 && WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL) > 0;
}

#else
#  include <time.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>
#    include <stdint.h>
#  endif

void ie_sleep_ms(unsigned ms) {
    struct timespec t;
    t.tv_sec = (time_t)(ms / 1000);
    t.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&t, NULL);
}

bool ie_exe_path(char *out, size_t cap) {
#  if defined(__APPLE__)
    uint32_t n = (uint32_t)cap;
    return _NSGetExecutablePath(out, &n) == 0;
#  else
    const ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n <= 0 || (size_t)n >= cap - 1) return false;
    out[n] = 0;
    return true;
#  endif
}
#endif
