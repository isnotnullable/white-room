/* SPDX-License-Identifier: MIT */
#ifndef R3D_SPIRV_MSL_H
#define R3D_SPIRV_MSL_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* The entry point's name in the result; `main` is taken in Metal. */
#define SPIRV_MSL_ENTRY "main0"

/* Translates one SPIR-V shader to Metal's language, with resources numbered
 * the way SDL_GPUShaderCreateInfo describes. Returns malloc'd text, or NULL
 * with a message. */
char *spirv_to_msl(const uint32_t *words, size_t count, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif
#endif
