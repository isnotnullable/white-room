/* SPDX-License-Identifier: MIT */
/* Sources: Direct3D 11, DXGI and high DPI documentation on Microsoft Learn. */
#include "gpu_warm.h"

#if defined(_WIN32)
#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <SDL3/SDL.h>

typedef HRESULT (WINAPI *factory_fn)(REFIID, void **);
typedef BOOL (WINAPI *dpi_fn)(HANDLE);

static SDL_Semaphore *over;

/* Make the device that SDL's renderer is about to make, from the same first
 * adapter, and hold it until then. The driver stays loaded in between, so SDL
 * finds it ready. If any of this fails, SDL finds out for itself. */
static int SDLCALL warm(void *user) {
    (void)user;
    static const IID FACTORY1 = { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
    static const D3D_FEATURE_LEVEL LEVELS[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    IDXGIFactory1 *factory = NULL;
    IDXGIAdapter *adapter = NULL;
    ID3D11Device *device = NULL;
    /* Never unloaded: SDL is using both by then. */
    const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const HMODULE d3d = LoadLibraryExW(L"d3d11.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const factory_fn make_factory = dxgi ? (factory_fn)(void (*)(void))GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
    const PFN_D3D11_CREATE_DEVICE make_device = d3d ? (PFN_D3D11_CREATE_DEVICE)(void (*)(void))GetProcAddress(d3d, "D3D11CreateDevice") : NULL;
    if (make_factory && make_device && SUCCEEDED(make_factory(&FACTORY1, (void **)&factory)) &&
        SUCCEEDED(IDXGIFactory1_EnumAdapters(factory, 0, &adapter)))
        make_device(adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, LEVELS, SDL_arraysize(LEVELS),
                    D3D11_SDK_VERSION, &device, NULL, NULL);
    SDL_WaitSemaphore(over);
    if (device) ID3D11Device_Release(device);
    if (adapter) IDXGIAdapter_Release(adapter);
    if (factory) IDXGIFactory1_Release(factory);
    return 0;
}

void gpu_warm_start(void) {
    /* A driver may ask for the size of the screen, and the first to ask settles
     * how Windows scales this program. So choose first, as SDL_Init would. */
    const HMODULE user = GetModuleHandleW(L"user32.dll");
    const dpi_fn set_dpi = user ? (dpi_fn)(void (*)(void))GetProcAddress(user, "SetProcessDpiAwarenessContext") : NULL;
    if (!set_dpi || !set_dpi((HANDLE)(LONG_PTR)-4)) return;       /* per monitor, version 2: Windows 10 1703 */
    over = SDL_CreateSemaphore(0);
    if (over) SDL_DetachThread(SDL_CreateThread(warm, "gpu", NULL));
}

void gpu_warm_end(void) { if (over) SDL_SignalSemaphore(over); }

#else
void gpu_warm_start(void) { }
void gpu_warm_end(void) { }
#endif
