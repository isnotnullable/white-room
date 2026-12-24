/* SPDX-License-Identifier: MIT */
/* Loading the graphics driver is most of the start on Windows. Do it on a
 * second thread while the window is being made. Does nothing elsewhere. */
#ifndef GPU_WARM_H
#define GPU_WARM_H
#ifdef __cplusplus
extern "C" {
#endif

/* Call before SDL_Init. */
void gpu_warm_start(void);
/* The renderer exists, or none is coming. */
void gpu_warm_end(void);

#ifdef __cplusplus
}
#endif
#endif
