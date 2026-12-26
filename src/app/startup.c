/* SPDX-License-Identifier: MIT */
#include "startup.h"

#include <SDL3/SDL.h>
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#define MAX_STEPS 24

static struct {
    double at[MAX_STEPS], total;
    const char *name[MAX_STEPS];
    int count, done; /* done: how many steps are part of the total */
    Uint64 origin;
    double before; /* spent by the system before the first step */
    char text[MAX_STEPS * 64];
} g;

/* The time between the creation of the process and now. */
static double process_age(void) {
#if defined(_WIN32)
    FILETIME made, ended, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user)) return 0;
    GetSystemTimePreciseAsFileTime(&now);
    const Uint64 a = ((Uint64)made.dwHighDateTime << 32) | made.dwLowDateTime,
                 b = ((Uint64)now.dwHighDateTime << 32) | now.dwLowDateTime;
    return b > a ? (double)(b - a) / 1e4 : 0;
#else
    return 0;
#endif
}

void startup_step(const char *name) {
    if (g.count == MAX_STEPS) return;
    const Uint64 now = SDL_GetPerformanceCounter();
    if (!g.origin) {
        g.origin = now;
        g.before = process_age();
    }
    g.at[g.count] = g.before + (double)(now - g.origin) * 1000.0 / (double)SDL_GetPerformanceFrequency();
    g.name[g.count++] = name;
}

void startup_done(void) {
    if (!g.count || g.total > 0) return;
    g.total = SDL_max(g.at[g.count - 1], 0.001);
    g.done = g.count;
}

double startup_total(void) { return g.total; }

const char *startup_report(void) {
    size_t n = 0;
    g.text[0] = 0;
    for (int i = 0; i < g.count && n < sizeof g.text; i++) {
        n += (size_t)SDL_snprintf(g.text + n, sizeof g.text - n, "%7.1f ms  %s\n", g.at[i] - (i ? g.at[i - 1] : 0),
                                  g.name[i]);
        if (i + 1 == g.done && n < sizeof g.text)
            n += (size_t)SDL_snprintf(g.text + n, sizeof g.text - n, "%7.1f ms  in all\n", g.total);
    }
    return g.text;
}
