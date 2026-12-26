/* SPDX-License-Identifier: MIT */
/* Settings, recovery copies, and a second program that is really killed. */
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "autosave.h"
#include "files.h"
#include "ie/ie_edit.h"
#include "ie/ie_io.h"
#include "settings.h"

#include <stdio.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)

static char g_dir[1024]; /* ends with a separator */

static const char *in_dir(const char *name) {
    static char p[4][1200];
    static int k;
    k = (k + 1) % 4;
    SDL_snprintf(p[k], sizeof p[k], "%s%s", g_dir, name);
    return p[k];
}

static int count(const char *folder, const char *pattern) {
    int n = 0;
    SDL_free(SDL_GlobDirectory(folder, pattern, 0, &n));
    return n;
}

static void clear(const char *folder) {
    int n = 0;
    char **f = SDL_GlobDirectory(folder, NULL, 0, &n), p[1400];
    for (int i = n - 1; f && i >= 0; i--) {
        SDL_snprintf(p, sizeof p, "%s%s", folder, f[i]);
        SDL_RemovePath(p);
    }
    SDL_free(f);
}

static ie_doc *picture(void) {
    static const uint8_t white[4] = { 255, 255, 255, 255 };
    ie_doc *d = ie_doc_new(300, 200);
    CHECK(d && ie_doc_load_solid_layer(d, "Background", white));
    ie_doc_mark_saved(d);
    return d;
}

static void paint(ie_doc *d, uint8_t red) {
    const uint8_t c[4] = { red, 0, 0, 255 };
    CHECK(ie_doc_fill(d, 5, 5, c, 255));
}

static bool shows(ie_doc *d, uint8_t red) {
    uint8_t c[4];
    return d && ie_doc_pick(d, 5, 5, c) && c[0] == red && c[1] == 0;
}

/* One whole autosave. Returns the last text for the status bar. */
static const char *run(ie_doc *d, const char *path, bool whole) {
    static char said[600];
    said[0] = 0;
    autosave_hurry();
    for (int i = 0; i < 2000; i++) {
        const char *t = autosave_tick(d, path, whole, false);
        if (t) SDL_strlcpy(said, t, sizeof said);
        if (!autosave_busy()) break;
        SDL_Delay(5);
    }
    CHECK(!autosave_busy());
    return said;
}

static void test_settings(void) {
    settings_open(g_dir);
    CHECK(settings()->autosave && settings()->autosave_minutes == 2 && !settings()->autosave_file);
    static const char text[] =
        "{ \"autosave\": false, \"autosave.minutes\": 5000, \"autosave.keep_days\": \"x\", \"later\": [1, 2] }";
    CHECK(SDL_SaveFile(in_dir("settings.json"), text, sizeof text - 1));
    settings_open(g_dir);
    CHECK(!settings()->autosave && settings()->autosave_minutes == 60 && settings()->autosave_keep_days == 30);
    SDL_strlcpy(settings()->autosave_folder, "/some/where", sizeof settings()->autosave_folder);
    CHECK(settings_save());
    char *now = (char *)SDL_LoadFile(in_dir("settings.json"), NULL);
    CHECK(now && SDL_strstr(now, "\"later\"")); /* from a newer version */
    SDL_free(now);
    settings_reset();
    settings_open(g_dir);
    CHECK(!settings()->autosave && !SDL_strcmp(settings()->autosave_folder, "/some/where"));
    settings_reset();
    CHECK(settings_save()); /* for the second program */
}

static void test_copies(void) {
    char err[300] = "";
    const char *rec = in_dir("recovery/");
    char folder[1200];
    SDL_strlcpy(folder, rec, sizeof folder);
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 0);
    ie_doc *d = picture();
    run(d, NULL, false);
    CHECK(count(folder, "*") == 0); /* nothing to lose */
    paint(d, 200);
    CHECK(run(d, NULL, false)[0] == 0);
    CHECK(count(folder, "whiteroom-*.ora") == 1 && count(folder, "whiteroom-*.json") == 1 &&
          count(folder, "*.tmp") == 0);
    CHECK(ie_doc_modified(d)); /* a copy is not a save */
    CHECK(ie_doc_undo(d));
    run(d, NULL, false);
    CHECK(count(folder, "*") == 0); /* back at the start */
    paint(d, 201);
    run(d, NULL, false);
    autosave_forget();
    CHECK(count(folder, "*") == 0);

    /* Another folder, chosen while a copy exists. */
    run(d, NULL, false);
    SDL_strlcpy(settings()->autosave_folder, in_dir("else"), sizeof settings()->autosave_folder);
    paint(d, 202);
    run(d, NULL, false);
    CHECK(count(folder, "*.ora") == 0 && count(in_dir("else"), "*.ora") == 1);
    /* One that cannot exist: a file is in the way. */
    CHECK(SDL_SaveFile(in_dir("file"), "x", 1));
    autosave_forget();
    SDL_strlcpy(settings()->autosave_folder, in_dir("file"), sizeof settings()->autosave_folder);
    CHECK(SDL_strstr(run(d, NULL, false), "cannot be used") != NULL);
    CHECK(count(folder, "*.ora") == 1); /* the usual one instead */
    settings_reset();

    /* Left behind, as after a crash; the user's own files are not ours. */
    ie_doc_free(d);
    autosave_end();
    CHECK(SDL_SaveFile(in_dir("recovery/holiday.ora"), "x", 1));
    CHECK(SDL_SaveFile(in_dir("recovery/whiteroom-0123456789abcdef.ora.1.tmp"), "x", 1));
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 1 && !SDL_strcmp(autosave_found_at(0)->name, "Untitled"));
    CHECK(count(folder, "*.tmp") == 0 && count(folder, "holiday.ora") == 1);
    d = autosave_load(0, err, sizeof err);
    CHECK(shows(d, 202));
    if (d) {
        ie_doc_mark_unsaved(d);
        autosave_adopt(0, d);
        CHECK(autosave_found_count() == 0 && count(folder, "whiteroom-*.ora") == 1);
        paint(d, 203);
        run(d, NULL, false);
        CHECK(count(folder, "whiteroom-*.ora") == 1); /* the same one, newer */
        ie_doc_free(d);
    }
    autosave_end();
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 1 && autosave_delete(0) && count(folder, "whiteroom-*") == 0);
    autosave_end();
}

static void test_own_file(void) {
    char path[1200], err[300];
    bool whole = false;
    SDL_strlcpy(path, in_dir("own.ora"), sizeof path);
    settings()->autosave_file = true;
    autosave_start(g_dir);
    ie_doc *d = picture();
    CHECK(app_save(d, path, IE_FILE_ORA, &whole, err, sizeof err) && whole);
    autosave_file_is(path);
    paint(d, 90);
    CHECK(SDL_strstr(run(d, path, true), "Autosaved own.ora") != NULL && !ie_doc_modified(d));
    ie_doc *r = app_load(path, NULL, err, sizeof err);
    CHECK(shows(r, 90));
    ie_doc_free(r);
    /* A state between the snapshot and now is not lost. */
    paint(d, 91);
    autosave_hurry();
    autosave_tick(d, path, true, false);
    paint(d, 92);
    while (autosave_busy()) {
        autosave_tick(d, path, true, false);
        SDL_Delay(5);
    }
    CHECK(ie_doc_modified(d));
    /* Another program changes the file. */
    CHECK(SDL_SaveFile(path, "theirs", 6));
    SDL_PathInfo info;
    CHECK(SDL_GetPathInfo(path, &info));
    paint(d, 93);
    autosave_file_is(NULL);
    autosave_file_is(path);
    SDL_Delay(1100); /* some file systems count in seconds */
    CHECK(SDL_SaveFile(path, "theirs", 6));
    CHECK(SDL_strstr(run(d, path, true), "another program") != NULL);
    size_t n = 0;
    void *data = SDL_LoadFile(path, &n);
    CHECK(data && n == 6);
    SDL_free(data);
    CHECK(count(in_dir("recovery/"), "whiteroom-*.ora") == 1); /* safe in a copy */
    autosave_forget();
    ie_doc_free(d);
    autosave_end();
    settings_reset();
}

/* The other program: paint, make a copy, say so, wait to be killed. */
static int child(const char *dir) {
    SDL_strlcpy(g_dir, dir, sizeof g_dir);
    settings_open(g_dir);
    autosave_start(g_dir);
    ie_doc *d = picture();
    paint(d, 77);
    run(d, "/pictures/cat.png", false);
    CHECK(SDL_SaveFile(in_dir("ready"), "x", 1));
    SDL_Delay(60000);
    return 0;
}

static void test_killed(const char *self) {
    const char *args[] = { self, "--child", g_dir, NULL };
    char err[300];
    SDL_Process *p = SDL_CreateProcess(args, false);
    CHECK(p != NULL);
    for (int i = 0; i < 4000 && !SDL_GetPathInfo(in_dir("ready"), NULL); i++) SDL_Delay(5);
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 0); /* it is still running */
    CHECK(count(in_dir("recovery/"), "whiteroom-*.ora") == 1);
    autosave_end();
    if (p) {
        SDL_KillProcess(p, true);
        SDL_WaitProcess(p, true, NULL);
        SDL_DestroyProcess(p);
    }
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 1);
    if (autosave_found_count() == 1) {
        CHECK(!SDL_strcmp(autosave_found_at(0)->name, "cat.png") &&
              !SDL_strcmp(autosave_found_at(0)->path, "/pictures/cat.png"));
        ie_doc *d = autosave_load(0, err, sizeof err);
        CHECK(shows(d, 77));
        ie_doc_free(d);
        CHECK(autosave_delete(0));
    }
    autosave_end();
}

/* A phone puts the app away while an ordinary copy is still being made. */
static void test_hurry(void) {
    char err[300] = "";
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 0);
    ie_doc *d = picture();
    paint(d, 60);
    settings()->autosave_minutes = 0;
    autosave_tick(d, NULL, false, false);
    CHECK(autosave_busy());
    paint(d, 61);
    run(d, NULL, false);
    settings_reset();
    ie_doc_free(d);
    autosave_end();
    CHECK(count(in_dir("recovery/"), "whiteroom-*.ora") == 1);
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 1);
    d = autosave_load(0, err, sizeof err);
    CHECK(shows(d, 61));
    ie_doc_free(d);
    CHECK(autosave_delete(0));
    autosave_end();
}

/* Several documents at a time, each with a copy of its own. */
static void test_several(void) {
    enum { N = 3 };
    char err[300] = "", path[1200], folder[1200];
    bool whole = false;
    autosave_doc *rec[N];
    ie_doc *d[N];
    SDL_strlcpy(folder, in_dir("recovery/"), sizeof folder);
    SDL_strlcpy(path, in_dir("several.ora"), sizeof path);
    autosave_start(g_dir);
    for (int i = 0; i < N; i++) {
        rec[i] = autosave_new();
        d[i] = picture();
        paint(d[i], (uint8_t)(100 + i));
    }
    /* All want one at once. They take turns, and nobody is forgotten. */
    for (int i = 0; i < N; i++) {
        autosave_use(rec[i]);
        autosave_hurry();
        CHECK(autosave_wanted());
    }
    bool more = true;
    for (int k = 0; more && k < 2000; k++) {
        int busy = 0;
        more = false;
        for (int i = 0; i < N; i++) {
            autosave_use(rec[i]);
            autosave_tick(d[i], NULL, false, false);
            busy += autosave_busy();
            more = autosave_wanted() || more;
        }
        CHECK(busy <= 1);
        SDL_Delay(2);
    }
    CHECK(!more && count(folder, "whiteroom-*.ora") == N);
    /* Saving one leaves the copies of the others alone, */
    autosave_use(rec[0]);
    CHECK(app_save(d[0], path, IE_FILE_ORA, &whole, err, sizeof err) && whole);
    ie_doc_mark_saved(d[0]);
    autosave_forget();
    autosave_file_is(path);
    CHECK(count(folder, "whiteroom-*.ora") == N - 1);
    /* and only the one with a file is written to it. */
    settings()->autosave_file = true;
    paint(d[0], 110);
    paint(d[1], 111);
    CHECK(SDL_strstr(run(d[0], path, true), "Autosaved several.ora") != NULL && !ie_doc_modified(d[0]));
    autosave_use(rec[1]);
    CHECK(run(d[1], NULL, false)[0] == 0 && ie_doc_modified(d[1]));
    settings_reset();
    /* Closing one while its copy is being made: no copy, and no waiting. */
    paint(d[1], 112);
    autosave_hurry();
    autosave_tick(d[1], NULL, false, false);
    CHECK(autosave_busy());
    autosave_free(rec[1]);
    ie_doc_free(d[1]);
    CHECK(count(folder, "whiteroom-*.ora") == 1);
    autosave_use(rec[2]);
    paint(d[2], 113);
    run(d[2], NULL, false);
    ie_doc_free(d[0]);
    ie_doc_free(d[2]);
    autosave_end();
    autosave_start(g_dir);
    CHECK(autosave_found_count() == 1);
    ie_doc *r = autosave_load(0, err, sizeof err);
    CHECK(shows(r, 113));
    ie_doc_free(r);
    CHECK(autosave_delete(0));
    autosave_end();
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--child")) return child(argv[2]);
    char *here = SDL_GetCurrentDirectory();
    SDL_snprintf(g_dir, sizeof g_dir, "%sautosave_test/", here ? here : "");
    SDL_free(here);
    SDL_CreateDirectory(g_dir);
    clear(g_dir);
    test_settings();
    test_copies();
    test_own_file();
    test_hurry();
    test_several();
    test_killed(argv[0]);
    clear(g_dir);
    CHECK(ie_tile_live_count() == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    SDL_Quit();
    return g_failed ? 1 : 0;
}
