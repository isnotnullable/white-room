/* SPDX-License-Identifier: MIT */
/* Phase 0 app stub: opens a window, claims a GPU device through the SDL3 GPU
 * API (Vulkan, D3D12 or Metal underneath) and clears the swapchain each frame.
 * The tile viewport, panels and tools are built on top of this loop. */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "ie/ie_tile.h"
#include "ie/ie_undo.h"

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("Imageeditor", 1280, 800,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!win) { SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError()); SDL_Quit(); return 1; }

    SDL_GPUDevice *gpu = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL,
        true, NULL);
    if (!gpu || !SDL_ClaimWindowForGPUDevice(gpu, win)) {
        SDL_Log("GPU device unavailable: %s", SDL_GetError());
        if (gpu) SDL_DestroyGPUDevice(gpu);
        SDL_DestroyWindow(win); SDL_Quit();
        return 1;
    }
    SDL_Log("GPU driver: %s", SDL_GetGPUDeviceDriver(gpu));

    /* One empty document layer and its history, to be drawn by the viewport. */
    ie_tile_store *layer = ie_tile_store_new(IE_FMT_RGBA8);
    ie_undo *history = ie_undo_new(200);

    bool running = true;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_KEY_DOWN:
                if (ev.key.key == SDLK_Z && (ev.key.mod & SDL_KMOD_CTRL)) {
                    if (ev.key.mod & SDL_KMOD_SHIFT) ie_undo_redo(history);
                    else ie_undo_undo(history);
                }
                break;
            /* Pen input arrives as SDL_EVENT_PEN_* with pressure and tilt;
             * the tool layer consumes those in phase 1. */
            default: break;
            }
        }
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu);
        if (!cmd) continue;
        SDL_GPUTexture *swap = NULL;
        if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, win, &swap, NULL, NULL) && swap) {
            SDL_GPUColorTargetInfo target;
            SDL_zero(target);
            target.texture = swap;
            target.clear_color = (SDL_FColor){ 0.16f, 0.16f, 0.17f, 1.0f };
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &target, 1, NULL);
            /* Phase 0: draw visible tiles from the texture cache here. */
            SDL_EndGPURenderPass(pass);
        }
        SDL_SubmitGPUCommandBuffer(cmd);
    }

    ie_undo_free(history);
    ie_tile_store_free(layer);
    SDL_ReleaseWindowFromGPUDevice(gpu, win);
    SDL_DestroyGPUDevice(gpu);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
