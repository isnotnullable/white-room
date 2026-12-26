/* SPDX-License-Identifier: MIT */
/* Translates every built-in shader to Metal's language and checks what SDL
 * expects of the result: entry point, and numbers of buffers, textures and
 * vertex attributes. Runs on every system; only a Mac can also compile and
 * draw with it, which test_render3d does there. With a folder as argument it
 * writes the texts there. */
#include "shader_compile.h"
#include "shader_library.h"
#include "spirv_msl.h"
#include "ie/ie_shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s (%s)\n", __FILE__, __LINE__, #cond, g_name);                      \
        }                                                                                                              \
    } while (0)
static const char *g_name = "", *g_dir;

static char *translate(const ie_shader *s, bool vertex) {
    char msg[4096] = "";
    sc_blob b;
    if (!sc_compile(s->code, vertex, SDL_GPU_SHADERFORMAT_SPIRV, &b, msg, sizeof msg)) {
        fprintf(stderr, "%s\n", msg);
        return NULL;
    }
    char *t = spirv_to_msl((const uint32_t *)b.data, b.size / 4, msg, sizeof msg);
    if (!t) fprintf(stderr, "%s\n", msg);
    if (t && g_dir) {
        char path[600];
        snprintf(path, sizeof path, "%s/%s.%s.metal", g_dir, g_name, vertex ? "vert" : "frag");
        SDL_SaveFile(path, t, strlen(t));
    }
    sc_blob_free(&b);
    return t;
}

/* The declaration that ends in `mark`, such as " [[texture(3)]]", names `what`. */
static bool names(const char *t, const char *mark, const char *what) {
    const char *at = strstr(t, mark);
    const size_t n = strlen(what);
    return at && (size_t)(at - t) >= n && !strncmp(at - n, what, n);
}

int main(int argc, char **argv) {
    static const char *const CH[] = { "Colour",   "Normal",   "Roughness", "Metallic", "Occlusion", "Height",
                                      "Emissive", "Texture1", "Texture2",  "Texture3", "Texture4" };
    if (argc > 1) g_dir = argv[1];
    for (int i = 0; i < shader_library_count; i++) {
        char err[1000];
        int line;
        g_name = shader_library[i].name;
        ie_shader *s = ie_shader_parse(shader_library[i].text, shader_before, shader_after, err, sizeof err, &line);
        CHECK(s != NULL);
        if (!s) continue;
        char *v = translate(s, true), *f = translate(s, false);
        CHECK(v && f);
        if (v && f) {
            CHECK(strstr(v, "vertex ") && strstr(v, " " SPIRV_MSL_ENTRY "("));
            CHECK(strstr(f, "fragment ") && strstr(f, " " SPIRV_MSL_ENTRY "("));
            CHECK(strstr(v, "constant IeFrame&") && strstr(v, "[[buffer(0)]]"));
            CHECK(!strstr(f, "constant IeFrame&") || strstr(f, "[[buffer(0)]]"));
            const char *p = strstr(f, " " SPIRV_MSL_ENTRY "(");
            p = p ? strstr(p, "constant IeParams&") : NULL;
            if (p) {
                const char *n = strstr(p, "[[buffer(");
                CHECK(n && !strncmp(n, "[[buffer(1)]]", 13));
            }
            for (int c = 0; c < (int)SDL_arraysize(CH); c++) {
                char mark[40], what[40];
                snprintf(what, sizeof what, "%sTexture", CH[c]);
                snprintf(mark, sizeof mark, " [[texture(%d)]]", c);
                CHECK(!strstr(f, what) || names(f, mark, what));
                snprintf(what, sizeof what, "%sSampler", CH[c]);
                snprintf(mark, sizeof mark, " [[sampler(%d)]]", c);
                CHECK(!strstr(f, what) || names(f, mark, what));
            }
            if (s->kind == IE_SHADER_SURFACE)
                CHECK(strstr(v, "position [[attribute(0)]]") && strstr(v, "normal [[attribute(1)]]") &&
                      strstr(v, "tangent [[attribute(2)]]") && strstr(v, "uv [[attribute(3)]]"));
            CHECK(strstr(v, "[[user(locn3)]]") &&
                  strstr(f, "[[user(locn3)]]")); /* uv leaves and arrives in the same place */
        }
        free(v);
        free(f);
        ie_shader_free(s);
    }
    /* Something else than SPIR-V is refused, not a crash. */
    static const uint32_t junk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    char err[300];
    g_name = "junk";
    char *t = spirv_to_msl(junk, 8, err, sizeof err);
    CHECK(!t && err[0]);
    free(t);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
