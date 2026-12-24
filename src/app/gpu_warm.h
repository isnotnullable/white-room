/* SPDX-License-Identifier: MIT */
/* Loading the graphics driver is most of the start on Windows: 0.2 of 0.36
 * seconds with a GeForce GTX 1080 Ti. So load it on a second thread, and let
 * the program draw without the graphics card until then. */
#ifndef GPU_WARM_H
#define GPU_WARM_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Call before SDL_Init. False if there is nothing to wait for: other systems
 * load their driver faster than this would save. */
bool gpu_warm_start(void);
/* The driver is loaded, or cannot be. Once this is true, SDL is woken up. */
bool gpu_warm_ready(void);
/* The renderer exists. */
void gpu_warm_end(void);

#ifdef __cplusplus
}
#endif
#endif
