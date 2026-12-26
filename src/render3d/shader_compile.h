/* SPDX-License-Identifier: MIT */
#ifndef R3D_SHADER_COMPILE_H
#define R3D_SHADER_COMPILE_H
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Compiles HLSL at run time, on every system the same way: glslang makes
 * SPIR-V for Vulkan, and SPIRV-Cross turns that into Metal's language on
 * Apple systems. Both are part of the program. Direct3D 12 needs
 * d3dcompiler_47.dll, a part of Windows. */
typedef struct sc_blob {
    void *data;
    size_t size;
} sc_blob; /* SDL_malloc */

/* The formats that can be made here. */
SDL_GPUShaderFormat sc_formats(void);
/* What the entry point is called in the compiled code. */
const char *sc_entry(SDL_GPUShaderFormat format);
/* One stage; the entry point is `main` in the text. Safe to call from any thread, one at
 * a time. `messages` gets errors or warnings, may stay empty. */
bool sc_compile(const char *hlsl, bool vertex, SDL_GPUShaderFormat format, sc_blob *out, char *messages,
                size_t messages_len);
void sc_blob_free(sc_blob *b);

#ifdef __cplusplus
}
#endif
#endif
