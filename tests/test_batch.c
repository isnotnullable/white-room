/* SPDX-License-Identifier: MIT */
/* A batch run over real files: originals change only when that was chosen. */
#include <SDL3/SDL.h>

#include "batch_job.h"
#include "files.h"
#include "ie/ie_export.h"

static int failures, checks;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            failures++;                                                                                                \
            SDL_Log("FAIL %s:%d: %s", __FILE__, __LINE__, #c);                                                         \
        }                                                                                                              \
    } while (0)

static const char *const TURN = "[action]\nformat = 1\n[step 1]\ndo = turn-image\nway = right\n";

static void write_picture(const char *path, int w, int h) {
    uint8_t *px = (uint8_t *)SDL_malloc((size_t)w * (size_t)h * 4);
    SDL_memset(px, 180, (size_t)w * (size_t)h * 4);
    ie_buf out;
    SDL_zero(out);
    char err[200];
    CHECK(ie_write_png(px, w, h, &out) && app_write_file(path, out.data, out.len, err, sizeof err));
    ie_buf_free(&out);
    SDL_free(px);
}

static bool size_is(const char *path, int w, int h) {
    char err[200];
    bool simplified;
    ie_doc *d = app_load(path, &simplified, err, sizeof err);
    const bool ok = d && ie_doc_width(d) == w && ie_doc_height(d) == h;
    ie_doc_free(d);
    return ok;
}

static batch_state run(batch_desc *d) {
    char err[200] = "";
    batch_job *j = batch_job_start(d, err, sizeof err);
    batch_state s;
    SDL_zero(s);
    CHECK(j != NULL);
    if (!j) return s;
    while ((s = batch_job_state(j)).running) SDL_Delay(5);
    batch_job_free(j);
    return s;
}

int main(void) {
    char *base = SDL_GetCurrentDirectory();
    char dir[1000], a[1100], b[1100], out[1200], bad[1100];
    SDL_snprintf(dir, sizeof dir, "%sbatch_test_%08x", base, (unsigned)SDL_rand_bits());
    SDL_free(base);
    CHECK(SDL_CreateDirectory(dir));
    SDL_snprintf(a, sizeof a, "%s/a.png", dir);
    SDL_snprintf(b, sizeof b, "%s/b.png", dir);
    SDL_snprintf(bad, sizeof bad, "%s/bad.png", dir);
    write_picture(a, 40, 20);
    write_picture(b, 300, 100);
    char err[200];
    CHECK(app_write_file(bad, "no picture", 10, err, sizeof err));

    const char *files[] = { a, b, bad };
    batch_desc d;
    SDL_zero(d);
    d.files = files;
    d.count = 3;
    d.action = TURN;
    batch_state s = run(&d);
    CHECK(s.written == 2 && s.failed == 1 && s.skipped == 0);
    CHECK(size_is(a, 40, 20) && size_is(b, 300, 100));
    SDL_snprintf(out, sizeof out, "%s/%s/a.png", dir, BATCH_SUBFOLDER);
    CHECK(size_is(out, 20, 40));

    /* Again: the results stay too, and new ones get a number, or are skipped. */
    s = run(&d);
    SDL_snprintf(out, sizeof out, "%s/%s/a (2).png", dir, BATCH_SUBFOLDER);
    CHECK(s.written == 2 && size_is(out, 20, 40));
    d.skip = true;
    s = run(&d);
    CHECK(s.written == 0 && s.skipped == 2);

    /* Results into the folder of the originals do not land on them. */
    d.skip = false;
    d.folder = dir;
    d.longest = 100;
    d.count = 2;
    s = run(&d);
    CHECK(s.written == 2 && size_is(a, 40, 20) && size_is(b, 300, 100));
    SDL_snprintf(out, sizeof out, "%s/b (2).png", dir);
    CHECK(size_is(out, 33, 100));

    /* Another format. */
    d.folder = NULL;
    d.longest = 0;
    d.ext = ".bmp";
    d.action = NULL;
    s = run(&d);
    SDL_snprintf(out, sizeof out, "%s/%s/b.bmp", dir, BATCH_SUBFOLDER);
    CHECK(s.written == 2 && size_is(out, 300, 100));

    /* Only when asked for. */
    d.overwrite = true;
    d.action = TURN;
    s = run(&d);
    CHECK(s.written == 2 && size_is(a, 20, 40) && size_is(b, 100, 300));

    /* A step that fails writes nothing. */
    d.action = "[action]\nformat = 1\n[step 1]\ndo = turn-image\nway = right\n[step 2]\ndo = invert-mask\n";
    s = run(&d);
    CHECK(s.failed == 2 && size_is(a, 20, 40));

    int n = 0;
    char **found = SDL_GlobDirectory(dir, NULL, 0, &n);
    for (int pass = 0; pass < 2; pass++) /* files first, then the folders */
        for (int i = 0; found && i < n; i++) {
            SDL_snprintf(out, sizeof out, "%s/%s", dir, found[i]);
            SDL_RemovePath(out);
        }
    SDL_free(found);
    SDL_RemovePath(dir);
    SDL_Log("%d checks, %d failures", checks, failures);
    return failures ? 1 : 0;
}
