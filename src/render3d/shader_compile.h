/* SPDX-License-Identifier: MIT */
#ifndef R3D_SHADER_COMPILE_H
#define R3D_SHADER_COMPILE_H
#include <SDL3/SDL.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Compiles HLSL at run time with whatever the system offers:
 *  - Windows: d3dcompiler_47.dll, a part of Windows, to DXBC for Direct3D 12;
 *  - elsewhere, and as a fallback: Microsoft's dxcompiler library, if it is
 *    next to the program or installed, to SPIR-V for Vulkan. */
typedef struct sc_blob { void *data; size_t size; } sc_blob;     /* SDL_malloc */

/* The formats that can be made here, 0 when there is no compiler. */
SDL_GPUShaderFormat sc_formats(void);
/* One stage; the entry point is `main`. Safe to call from any thread, one at
 * a time. `messages` gets errors or warnings, may stay empty. */
bool sc_compile(const char *hlsl, bool vertex, SDL_GPUShaderFormat format, sc_blob *out,
                char *messages, size_t messages_len);
void sc_blob_free(sc_blob *b);

#ifdef __cplusplus
}
#endif
#endif
