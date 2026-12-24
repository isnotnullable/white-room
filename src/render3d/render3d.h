/* SPDX-License-Identifier: MIT */
#ifndef RENDER3D_H
#define RENDER3D_H
#include <SDL3/SDL.h>
#include "ie/ie_mesh.h"
#include "ie/ie_shader.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Draws a model with a user shader into memory, on its own GPU device. The
 * 2D editor keeps its own renderer, so a computer or driver that cannot do
 * this, and a shader that takes the device down, do not affect the image. */
typedef struct r3d r3d;

/* NULL with a message for the user when 3D is not possible here. */
r3d        *r3d_new(char *err, size_t errlen);
void        r3d_free(r3d *r);
const char *r3d_driver(const r3d *r);
/* The device stopped answering. Free it and make a new one. */
bool        r3d_lost(const r3d *r);

bool        r3d_set_mesh(r3d *r, const ie_mesh *m);
/* px NULL: use the channel's default value. `dirty` NULL: all of it. */
bool        r3d_set_channel(r3d *r, ie_channel ch, const uint8_t *px, int w, int h, const ie_mat_rect *dirty);

/* ---- shaders ---- */

typedef struct r3d_code r3d_code;          /* compiled, not yet on the GPU */
/* Slow, and safe on another thread. NULL on errors; `messages` has the text
 * of the compiler, also for warnings. */
r3d_code   *r3d_compile(const r3d *r, const ie_shader *s, char *messages, size_t len);
void        r3d_code_free(r3d_code *c);

typedef struct r3d_program r3d_program;
r3d_program *r3d_program_new(r3d *r, const r3d_code *c);
void         r3d_program_free(r3d *r, r3d_program *p);

/* ---- drawing ---- */

enum { R3D_VIEW_SHADED = 0, R3D_VIEW_COLOUR, R3D_VIEW_NORMAL, R3D_VIEW_WORLD_NORMAL, R3D_VIEW_ROUGHNESS,
       R3D_VIEW_METALLIC, R3D_VIEW_OCCLUSION, R3D_VIEW_HEIGHT, R3D_VIEW_EMISSIVE, R3D_VIEW_UV, R3D_VIEW_CLAY, R3D_VIEW_COUNT };

typedef struct r3d_scene {
    int      width, height;
    float    eye[3], target[3];
    float    fov;                    /* vertical, radians */
    float    near_z, far_z;
    float    time;
    float    light[3];               /* direction towards the light */
    float    light_strength, light_colour[3];
    float    environment, environment_turn;
    float    exposure, repeat;
    float    height_strength;        /* normals from the height channel, 0 = off */
    bool     cutout, wireframe;
    int      view;                   /* R3D_VIEW_... */
    float    background[3];          /* sRGB */
    uint64_t hidden_parts;           /* bit per mesh part, for the first 64 */
    float    constants[IE_SHADER_MAX_PARAMS][4];
} r3d_scene;

/* Draws and waits for the picture: width x height RGBA8. */
bool r3d_draw(r3d *r, const r3d_program *p, r3d_scene *s, uint8_t *rgba);
/* The view ray through a pixel, for picking. */
void r3d_ray(const r3d_scene *s, float x, float y, float org[3], float dir[3]);

/* Runs an image shader over a w x h picture. `colour` tells whether it holds
 * sRGB colour or plain numbers. */
bool r3d_run_image(r3d *r, const r3d_program *p, const uint8_t *src, int w, int h, bool colour, float time,
                   float constants[IE_SHADER_MAX_PARAMS][4], uint8_t *out);

#ifdef __cplusplus
}
#endif
#endif
