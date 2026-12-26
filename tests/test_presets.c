/* SPDX-License-Identifier: MIT */
/* Brush presets and the user's own tips, on disk. */
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "brush_presets.h"
#include "ie/ie_io.h"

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

static void remove_all(const char *folder) {
    int n = 0;
    char **f = SDL_GlobDirectory(folder, NULL, 0, &n), p[1400];
    for (int i = n - 1; f && i >= 0; i--) {
        SDL_snprintf(p, sizeof p, "%s%s", folder, f[i]);
        SDL_RemovePath(p);
    }
    SDL_free(f);
    SDL_RemovePath(folder);
}

/* A 4 x 4 PNG, black on the left and white on the right. */
static void picture(ie_buf *out) {
    uint8_t px[4 * 4 * 4];
    for (int i = 0; i < 16; i++) {
        const uint8_t v = i % 4 < 2 ? 0 : 255;
        px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = v;
        px[i * 4 + 3] = 255;
    }
    char err[256];
    ie_doc *d = ie_doc_new(4, 4);
    CHECK(d && ie_doc_load_layer(d, &(ie_layer_props){ .name = "a", .opacity = 1, .visible = true }, 0, 0, 4, 4, px));
    CHECK(ie_io_encode(d, IE_FILE_PNG, out, NULL, err, sizeof err));
    ie_doc_free(d);
}

int main(void) {
    char folder[1024], err[256];
    char *base = SDL_GetCurrentDirectory();
    SDL_snprintf(folder, sizeof folder, "%spreset_test/", base ? base : "");
    SDL_free(base);
    remove_all(folder);
    CHECK(SDL_CreateDirectory(folder));

    brushes_open(folder);
    const int built = brushes_builtin_count();
    CHECK(built > 5 && brushes_count() == built);
    CHECK(!brushes_at(-1) && !brushes_at(built));
    /* Every built-in preset finds its tip and texture. */
    for (int i = 0; i < built; i++) {
        const brush_preset *p = brushes_at(i);
        ie_brush b;
        float smoothing = -1;
        memset(&b, 0, sizeof b);
        brushes_apply(p, &b, &smoothing);
        CHECK(!p->tip[0] == !b.tip && !p->texture[0] == !b.texture);
        CHECK(smoothing == p->smoothing && b.size == p->size);
        brush_preset back = *p;
        brushes_capture(&b, smoothing, &back);
        CHECK(!memcmp(&back, p, sizeof back));
    }

    ie_buf png = { 0 };
    picture(&png);
    char name[BRUSH_NAME_MAX], again[BRUSH_NAME_MAX];
    CHECK(brushes_add_image(false, "/some/where/My tip.png", png.data, png.len, name, sizeof name, err, sizeof err));
    CHECK(!strcmp(name, "My tip"));
    CHECK(brushes_add_image(false, "My tip.png", png.data, png.len, again, sizeof again, err, sizeof err));
    CHECK(!strcmp(again, "My tip 2"));
    CHECK(!brushes_add_image(true, "x.png", "not a picture", 13, again, sizeof again, err, sizeof err) && err[0]);
    ie_buf_free(&png);

    brush_preset p = *brushes_at(0);
    SDL_strlcpy(p.name, "Round", sizeof p.name);
    CHECK(brushes_save(&p, err, sizeof err) < 0); /* a built-in name */
    p.name[0] = 0;
    CHECK(brushes_save(&p, err, sizeof err) < 0);
    SDL_strlcpy(p.name, "Mine \xC3\xA9", sizeof p.name);
    SDL_strlcpy(p.tip, "My tip", sizeof p.tip);
    p.size = 77;
    p.spacing = 0.33f;
    p.follow = true;
    CHECK(brushes_save(&p, err, sizeof err) == built);
    p.size = 78;
    CHECK(brushes_save(&p, err, sizeof err) == built && brushes_count() == built + 1);

    brushes_close();
    brushes_open(folder);
    CHECK(brushes_count() == built + 1);
    const brush_preset *q = brushes_at(built);
    CHECK(q && !strcmp(q->name, p.name) && !strcmp(q->tip, "My tip") && q->size == 78 && q->follow);
    CHECK(q && SDL_fabsf(q->spacing - 0.33f) < 1e-6f);
    ie_tip *t = brushes_image(false, "My tip");
    CHECK(t && ie_tip_width(t) == 4 && ie_tip_amounts(t)[0] == 255 && ie_tip_amounts(t)[3] == 0);
    CHECK(!brushes_remove_image(false, "Chalk")); /* built in */
    CHECK(brushes_remove_image(false, "My tip") && !brushes_image(false, "My tip"));
    CHECK(!brushes_remove(0) && brushes_remove(built) && brushes_count() == built);
    brushes_close();

    char tips[1100];
    SDL_snprintf(tips, sizeof tips, "%sbrush_tips/", folder);
    remove_all(tips);
    remove_all(folder);
    fprintf(stderr, "%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
