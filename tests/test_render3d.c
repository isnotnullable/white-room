/* SPDX-License-Identifier: MIT */
/* Compiles every built-in shader and draws with it. Exits with 77 (skipped)
 * where there is no graphics device or shader compiler. With a folder as
 * argument it also writes the pictures there. */
#include "render3d.h"
#include "shader_library.h"
#include "ie/ie_examples.h"
#include "ie/ie_io.h"

#include <SDL3/SDL_main.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failed = 0, g_checks = 0;
static const char *g_dir;
#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                   \
        }                                                                                                              \
    } while (0)

enum { W = 320, H = 240, T = 256 };
static uint8_t g_px[W * H * 4], g_tex[T * T * 4], g_out[T * T * 4];

static void dump(const char *name, const uint8_t *px, int w, int h) {
    if (!g_dir) return;
    ie_doc *d = ie_doc_new(w, h);
    ie_layer_props p;
    memset(&p, 0, sizeof p);
    p.opacity = 1;
    p.visible = true;
    p.name[0] = 'x';
    ie_buf b;
    memset(&b, 0, sizeof b);
    char path[512], err[100];
    if (d && ie_doc_load_layer(d, &p, 0, 0, w, h, px) && ie_io_encode(d, IE_FILE_PNG, &b, NULL, err, sizeof err)) {
        snprintf(path, sizeof path, "%s/%s.png", g_dir, name);
        SDL_SaveFile(path, b.data, b.len);
    }
    ie_buf_free(&b);
    ie_doc_free(d);
}

static r3d_program *build(r3d *r, const char *text, ie_shader **out) {
    char msg[4096] = "";
    int line = 0;
    ie_shader *s = ie_shader_parse(text, shader_before, shader_after, msg, sizeof msg, &line);
    if (!s) {
        fprintf(stderr, "line %d: %s\n", line, msg);
        return NULL;
    }
    r3d_code *c = r3d_compile(r, s, msg, sizeof msg);
    if (msg[0]) fprintf(stderr, "%s\n", msg);
    r3d_program *p = c ? r3d_program_new(r, c) : NULL;
    r3d_code_free(c);
    if (out)
        *out = s;
    else
        ie_shader_free(s);
    return p;
}

static const uint8_t *at(int x, int y) { return g_px + (y * W + x) * 4; }
static int covered(const uint8_t *bg) {
    int n = 0;
    for (int i = 0; i < W * H; i++)
        if (memcmp(g_px + i * 4, bg, 3) != 0) n++;
    return n;
}
static void fill(int r, int g, int b) {
    for (int i = 0; i < T * T; i++) {
        g_tex[i * 4] = (uint8_t)r;
        g_tex[i * 4 + 1] = (uint8_t)g;
        g_tex[i * 4 + 2] = (uint8_t)b;
        g_tex[i * 4 + 3] = 255;
    }
}

/* Every example material finds its shader, and its normal map makes a difference. */
static void test_examples(r3d *r) {
    static uint8_t flat[W * H * 4];
    static const uint8_t bg[3] = { 0, 0, 0 };
    const int big = g_dir ? 3 : 1; /* pictures to look at are larger */
    uint8_t *px = (uint8_t *)malloc((size_t)(W * big) * (size_t)(H * big) * 4);
    for (int i = 0; px && i < ie_example_count(); i++) {
        const ie_example *e = ie_example_at(i);
        const char *text = NULL;
        for (int k = 0; k < shader_library_count; k++)
            if (!strcmp(shader_library[k].name, e->shader)) text = shader_library[k].text;
        CHECK(text != NULL);
        ie_shader *sh = NULL;
        r3d_program *p = text ? build(r, text, &sh) : NULL;
        ie_doc *d = ie_example_new(i);
        ie_material *m = d ? ie_material_new(d, 4096) : NULL;
        ie_mesh *mesh = ie_mesh_shape(e->shape);
        CHECK(p && sh && m && mesh);
        /* Image shaders work on the layer; the library test below runs them. */
        if (p && sh && m && mesh && sh->kind == IE_SHADER_SURFACE) {
            while (ie_material_update(m, d, 1000)) {}
            CHECK(r3d_set_mesh(r, mesh));
            for (int c = 0; c < IE_CH_COUNT; c++)
                CHECK(r3d_set_channel(r, (ie_channel)c, ie_material_pixels(m, (ie_channel)c), ie_material_width(m),
                                      ie_material_height(m), NULL));
            /* The camera and light that the workspace starts with. */
            r3d_scene s;
            memset(&s, 0, sizeof s);
            s.width = W;
            s.height = H;
            s.fov = 0.7f;
            s.near_z = 0.05f;
            s.far_z = 30;
            s.repeat = 1;
            s.exposure = 1;
            float size = 0;
            for (int k = 0; k < 3; k++) size += (mesh->hi[k] - mesh->lo[k]) * (mesh->hi[k] - mesh->lo[k]);
            const float far = sqrtf(size) * 1.25f;
            const float pitch = e->shape == IE_SHAPE_PLANE ? 0.8f : 0.35f;
            s.eye[0] = sinf(0.6f) * cosf(pitch) * far;
            s.eye[1] = sinf(pitch) * far;
            s.eye[2] = cosf(0.6f) * cosf(pitch) * far;
            s.light[0] = sinf(0.9f) * cosf(0.8f);
            s.light[1] = sinf(0.8f);
            s.light[2] = cosf(0.9f) * cosf(0.8f);
            s.light_strength = 1.6f;
            s.environment = 0.8f;
            s.time = 1.3f;
            s.light_colour[0] = 1;
            s.light_colour[1] = 0.97f;
            s.light_colour[2] = 0.92f;
            if (e->values) ie_shader_read_values(sh, e->values, strlen(e->values));
            ie_shader_constants(sh, s.constants);
            CHECK(r3d_draw(r, p, &s, g_px) && covered(bg) > 4000);
            if (g_dir) {
                char name[80];
                snprintf(name, sizeof name, "material %s", e->name);
                s.width = W * big;
                s.height = H * big;
                CHECK(r3d_draw(r, p, &s, px));
                dump(name, px, s.width, s.height);
                s.width = W;
                s.height = H;
            }
            if (!e->group) {
                memcpy(flat, g_px, sizeof flat);
                CHECK(r3d_set_channel(r, IE_CH_NORMAL, NULL, 0, 0, NULL) && r3d_draw(r, p, &s, g_px));
                int differ = 0;
                for (int k = 0; k < W * H; k++) differ += abs(flat[k * 4 + 1] - g_px[k * 4 + 1]) > 6;
                CHECK(differ > 1000);
            }
        }
        for (int c = 0; c < IE_CH_COUNT; c++) r3d_set_channel(r, (ie_channel)c, NULL, 0, 0, NULL);
        ie_material_free(m);
        ie_mesh_free(mesh);
        ie_doc_free(d);
        ie_shader_free(sh);
        r3d_program_free(r, p);
    }
    free(px);
}

int main(int argc, char **argv) {
    char err[300] = "";
    if (argc > 1) g_dir = argv[1];
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER,
                SDL_GetHint(SDL_HINT_VIDEO_DRIVER) ? SDL_GetHint(SDL_HINT_VIDEO_DRIVER) : "offscreen,windows,x11");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "skipped: %s\n", SDL_GetError());
        return 77;
    }
    r3d *r = r3d_new(err, sizeof err);
    if (!r) {
        fprintf(stderr, "skipped: %s\n", err);
        SDL_Quit();
        return 77;
    }
    printf("driver %s\n", r3d_driver(r));

    r3d_scene s;
    memset(&s, 0, sizeof s);
    s.width = W;
    s.height = H;
    s.eye[2] = 4;
    s.fov = 0.7f;
    s.near_z = 0.1f;
    s.far_z = 20;
    s.light[1] = 1;
    s.light[2] = 0.3f;
    s.light_strength = 2;
    s.environment = 1;
    s.exposure = 1;
    s.repeat = 1;
    for (int i = 0; i < 3; i++) s.light_colour[i] = 1;
    static const uint8_t bg[3] = { 0, 0, 0 };

    ie_mesh *ball = ie_mesh_shape(IE_SHAPE_SPHERE), *plane = ie_mesh_shape(IE_SHAPE_PLANE),
            *cube = ie_mesh_shape(IE_SHAPE_CUBE);
    ie_bvh *bvh = ie_bvh_new(ball);
    CHECK(r3d_set_mesh(r, ball));
    ie_shader *sh = NULL;
    r3d_program *std = build(r, shader_library[0].text, &sh);
    CHECK(std && sh);
    if (!std) return 1;
    ie_shader_constants(sh, s.constants);

    /* The picture and the picking rays agree on where the model is. */
    CHECK(r3d_draw(r, std, &s, g_px));
    dump("ball", g_px, W, H);
    int differ = 0;
    for (int y = 0; y < H; y += 3)
        for (int x = 0; x < W; x += 3) {
            float o[3], d[3];
            ie_hit h;
            r3d_ray(&s, (float)x + 0.5f, (float)y + 0.5f, o, d);
            if (ie_bvh_ray(bvh, o, d, 0, 100, &h) != (memcmp(at(x, y), bg, 3) != 0)) differ++;
        }
    CHECK(differ < 60);
    CHECK(at(W / 2, H / 2 - 50)[1] > at(W / 2, H / 2 + 50)[1] + 20); /* lit from above */

    /* A red and blue texture lands left and right as the UVs say. */
    for (int i = 0; i < T * T; i++) {
        g_tex[i * 4] = i % T < T / 2 ? 255 : 0;
        g_tex[i * 4 + 1] = 0;
        g_tex[i * 4 + 2] = i % T < T / 2 ? 0 : 255;
        g_tex[i * 4 + 3] = 255;
    }
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, g_tex, T, T, NULL));
    s.view = R3D_VIEW_COLOUR;
    CHECK(r3d_draw(r, std, &s, g_px));
    CHECK(at(W / 2 - 40, H / 2)[0] == 255 && at(W / 2 + 40, H / 2)[2] == 255);
    ie_mat_rect q = { 0, 0, T, T / 2 };
    fill(0, 128, 0);
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, g_tex, T, T, &q) && r3d_draw(r, std, &s, g_px));
    CHECK(abs(at(W / 2 + 40, H / 2 - 20)[1] - 128) <= 1 && at(W / 2 + 40, H / 2 + 20)[2] == 255); /* sRGB survives */
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, NULL, 0, 0, NULL));

    /* Green in a normal map leans towards the top of the image. */
    s.view = R3D_VIEW_WORLD_NORMAL;
    CHECK(r3d_draw(r, std, &s, g_px));
    const int before = at(W / 2, H / 2)[1];
    fill(128, 220, 200);
    CHECK(r3d_set_channel(r, IE_CH_NORMAL, g_tex, T, T, NULL) && r3d_draw(r, std, &s, g_px));
    CHECK(abs(before - 128) < 6 && at(W / 2, H / 2)[1] > 200);
    CHECK(r3d_set_channel(r, IE_CH_NORMAL, NULL, 0, 0, NULL));
    /* So does height that falls towards the top. */
    for (int i = 0; i < T * T; i++) memset(g_tex + i * 4, i / T, 3);
    s.height_strength = 200;
    CHECK(r3d_set_channel(r, IE_CH_HEIGHT, g_tex, T, T, NULL) && r3d_draw(r, std, &s, g_px));
    CHECK(at(W / 2, H / 2)[1] > 190);
    s.height_strength = 0;

    /* A texture much larger than the picture is read from its small copies, also after a stroke. */
    const int lw = 1920, lh = 1080;
    uint8_t *large = (uint8_t *)malloc((size_t)lw * (size_t)lh * 4);
    for (int i = 0; i < lw * lh; i++) {
        large[i * 4] = 255;
        large[i * 4 + 1] = 128;
        large[i * 4 + 2] = 0;
        large[i * 4 + 3] = 255;
    }
    s.view = R3D_VIEW_COLOUR;
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, large, lw, lh, NULL) && r3d_draw(r, std, &s, g_px));
    dump("large", g_px, W, H);
    CHECK(at(W / 2, H / 2)[0] == 255 && abs(at(W / 2, H / 2)[1] - 128) <= 1 && at(W / 2, H / 2)[2] == 0);
    const ie_mat_rect stroke = { lw / 2 - 200, lh / 2 - 200, 400, 400 };
    for (int y = stroke.y; y < stroke.y + stroke.h; y++)
        for (int x = stroke.x; x < stroke.x + stroke.w; x++) {
            uint8_t *p = large + (y * lw + x) * 4;
            p[0] = 0;
            p[1] = 0;
            p[2] = 255;
        }
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, large, lw, lh, &stroke) && r3d_draw(r, std, &s, g_px));
    dump("stroke", g_px, W, H);
    CHECK(at(W / 2, H / 2)[0] == 0 && at(W / 2, H / 2)[2] == 255);
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, NULL, 0, 0, NULL));
    free(large);
    s.view = R3D_VIEW_SHADED;

    s.wireframe = true;
    CHECK(r3d_draw(r, std, &s, g_px) && covered(bg) > 1000);
    dump("wire", g_px, W, H);
    s.wireframe = false;
    s.hidden_parts = 1;
    CHECK(r3d_draw(r, std, &s, g_px) && covered(bg) == 0);
    s.hidden_parts = 0;

    /* Every example compiles and shows something. */
    CHECK(r3d_set_mesh(r, cube));
    s.eye[0] = 2;
    s.eye[1] = 1.6f;
    s.eye[2] = 3;
    fill(190, 140, 90);
    for (int i = 0; i < T * T; i++)
        if ((i % T / 32 + i / T / 32) & 1) memset(g_tex + i * 4, 60, 3);
    CHECK(r3d_set_channel(r, IE_CH_COLOUR, g_tex, T, T, NULL) && r3d_set_channel(r, IE_CH_HEIGHT, g_tex, T, T, NULL));
    float none[IE_SHADER_MAX_PARAMS][4];
    for (int i = 0; i < shader_library_count; i++) {
        ie_shader *e = NULL;
        r3d_program *p = build(r, shader_library[i].text, &e);
        CHECK(p != NULL);
        if (!p) {
            fprintf(stderr, "in %s\n", shader_library[i].name);
            ie_shader_free(e);
            continue;
        }
        s.time = 1.3f;
        if (e->kind == IE_SHADER_SURFACE) {
            ie_shader_constants(e, s.constants);
            CHECK(r3d_draw(r, p, &s, g_px) && covered(bg) > 4000);
            dump(shader_library[i].name, g_px, W, H);
            CHECK(!r3d_run_image(r, p, g_tex, T, T, true, 0, s.constants, g_out));
        } else {
            ie_shader_constants(e, none);
            CHECK(r3d_run_image(r, p, g_tex, T, T, true, 0, none, g_out));
            dump(shader_library[i].name, g_out, T, T);
            if (strstr(shader_library[i].name, "adjust")) { /* neutral settings change nothing */
                int off = 0;
                for (int k = 0; k < T * T * 4; k++)
                    if (abs(g_out[k] - g_tex[k]) > 1) off++;
                CHECK(off == 0);
            }
        }
        r3d_program_free(r, p);
        ie_shader_free(e);
    }

    test_examples(r);

    /* Larger than one piece, not square: every pixel is in its place. */
    const int bw = 1500, bh = 1100;
    uint8_t *big = (uint8_t *)malloc((size_t)bw * (size_t)bh * 4),
            *res = (uint8_t *)malloc((size_t)bw * (size_t)bh * 4);
    for (int y = 0; y < bh; y++)
        for (int x = 0; x < bw; x++) {
            uint8_t *p = big + (y * bw + x) * 4;
            p[0] = (uint8_t)x;
            p[1] = (uint8_t)y;
            p[2] = (uint8_t)(x / 256 * 16 + y / 256);
            p[3] = (uint8_t)(255 - (x + y) % 200);
        }
    r3d_program *same = build(r, "float4 image(float2 uv, float4 colour) { return colour; }", NULL);
    CHECK(same && r3d_run_image(r, same, big, bw, bh, false, 0, none, res) &&
          !memcmp(big, res, (size_t)bw * (size_t)bh * 4));
    r3d_program_free(r, same);
    free(big);
    free(res);

    /* Mistakes give a message with the right line. */
    char msg[2048];
    int line;
    ie_shader *bad = ie_shader_parse("uniform float A = 1;\n\nfloat4 surface(Surface s) {\n  return nonsense;\n}\n",
                                     shader_before, shader_after, msg, sizeof msg, &line);
    CHECK(bad && !r3d_compile(r, bad, msg, sizeof msg));
    printf("%s", msg);
    CHECK(strstr(msg, "shader:4:") || strstr(msg, "shader(4,"));
    ie_shader_free(bad);

    r3d_program_free(r, std);
    ie_shader_free(sh);
    ie_bvh_free(bvh);
    ie_mesh_free(ball);
    ie_mesh_free(plane);
    ie_mesh_free(cube);
    r3d_free(r);
    SDL_Quit();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
