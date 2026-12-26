/* SPDX-License-Identifier: MIT */
#ifndef R3D_SHADER_LIBRARY_H
#define R3D_SHADER_LIBRARY_H
#ifdef __cplusplus
extern "C" {
#endif
/* The files in shaders/, built into the program. */
extern const char *const shader_before, *const shader_after;
typedef struct shader_example {
    const char *name, *text;
} shader_example;
extern const shader_example shader_library[];
extern const int shader_library_count;
#ifdef __cplusplus
}
#endif
#endif
