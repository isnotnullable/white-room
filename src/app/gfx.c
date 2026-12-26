/* SPDX-License-Identifier: MIT */
/* Sources: the SDL3 documentation and the Vulkan specification. */
#include "gfx.h"
#include "ai_settings.h"

#include <SDL3/SDL_vulkan.h>

#if defined(_WIN32)
#  define VK_CALL __stdcall
#else
#  define VK_CALL
#endif
#define PROVEN_AFTER 3 /* pictures */

/* The file holds a state, a choice ("auto" or a driver) and, for auto, the
 * driver found to work when the preferred one did not:
 *   new vulkan      picked in the menu, not used yet
 *   trying vulkan   being used for the first time; still there at the next
 *                   start when that went wrong
 *   ok vulkan  /  ok auto  /  ok auto opengl */
enum { NONE, NEW, TRYING, OK };
static const char *const STATES[] = { "", "new", "trying", "ok" };

static struct {
    char choice[32]; /* "" = automatic */
    char found[32];  /* what automatic came to, "" = the preferred one */
    char note[200];
    const char *names[16];
    int count;
    int state; /* of the file, once read */
    bool read;
    int unproven; /* pictures to go, 0 = nothing to prove */
} g;

/* Automatic order. SDL's own comes after it. */
static const char *preferred(void) {
#if defined(SDL_PLATFORM_APPLE)
    return "metal";
#elif defined(SDL_PLATFORM_WINDOWS) || defined(SDL_PLATFORM_ANDROID)
    return NULL; /* SDL starts with Direct3D 11 or OpenGL ES */
#else
    return "vulkan";
#endif
}

const char *gfx_name(const char *d) {
    static const char *const NAMES[][2] = { { "", "Automatic" },
                                            { "vulkan", "Vulkan" },
                                            { "metal", "Metal" },
                                            { "direct3d11", "Direct3D 11" },
                                            { "direct3d12", "Direct3D 12" },
                                            { "direct3d", "Direct3D 9" },
                                            { "opengl", "OpenGL" },
                                            { "opengles2", "OpenGL ES" },
                                            { "software", "No graphics card (slow)" } };
    for (size_t i = 0; i < SDL_arraysize(NAMES); i++)
        if (!SDL_strcmp(d, NAMES[i][0])) return NAMES[i][1];
    return d;
}

static void list(void) {
    if (g.count) return;
    g.names[g.count++] = "";
    for (int i = 0, n = SDL_GetNumRenderDrivers(); i < n && g.count < (int)SDL_arraysize(g.names); i++) {
        const char *d = SDL_GetRenderDriver(i);
        if (d && SDL_strcmp(d, "gpu") != 0) g.names[g.count++] = d; /* that one is Vulkan, Metal or Direct3D again */
    }
}

static bool known(const char *d) {
    list();
    for (int i = 0; i < g.count; i++)
        if (!SDL_strcmp(d, g.names[i])) return true;
    return false;
}

int gfx_count(void) {
    list();
    return g.count;
}
const char *gfx_driver(int i) { return g.names[i]; }
const char *gfx_choice(void) { return g.choice; }
const char *gfx_note(void) { return g.note[0] ? g.note : NULL; }

/* ---- the file ---- */

static bool file_path(char *out, size_t cap) {
    char folder[1024];
    ai_settings_folder(folder, sizeof folder);
    SDL_snprintf(out, cap, "%sgraphics.txt", folder);
    return folder[0] != 0;
}

static bool write_file(int state) {
    char path[1200], text[100];
    if (!file_path(path, sizeof path)) return false;
    const bool found = !g.choice[0] && g.found[0];
    SDL_snprintf(text, sizeof text, "%s %s%s%s\n", STATES[state], g.choice[0] ? g.choice : "auto", found ? " " : "",
                 found ? g.found : "");
    return SDL_SaveFile(path, text, SDL_strlen(text));
}

static int read_file(void) {
    char path[1200], state[32] = "", choice[32] = "", found[32] = "";
    char *t = file_path(path, sizeof path) ? (char *)SDL_LoadFile(path, NULL) : NULL;
    if (!t) return NONE;
    SDL_sscanf(t, "%31s %31s %31s", state, choice, found);
    SDL_free(t);
    int s = OK;
    while (s > NONE && SDL_strcmp(state, STATES[s]) != 0) s--;
    if (s == NONE) return NONE;
    if (known(choice))
        SDL_strlcpy(g.choice, choice, sizeof g.choice); /* "auto" is not */
    else if (found[0] && known(found))
        SDL_strlcpy(g.found, found, sizeof g.found);
    return s;
}

static int read_once(void) {
    if (!g.read) {
        g.read = true;
        g.state = read_file();
    }
    return g.state;
}

bool gfx_is_automatic(void) {
    read_once();
    return !g.choice[0];
}

bool gfx_choose(const char *driver) {
    if (!known(driver)) return false;
    SDL_strlcpy(g.choice, driver, sizeof g.choice);
    g.found[0] = 0;
    g.unproven = 0;
    return write_file(NEW);
}

void gfx_shown(void) {
    if (g.unproven && --g.unproven == 0) write_file(OK);
}

/* ---- opening ---- */

/* Vulkan may be there only as a program that imitates a graphics card, while
 * OpenGL has a real one. */
static bool vulkan_is_slow(SDL_Renderer *r) {
    const SDL_PropertiesID p = SDL_GetRendererProperties(r);
    void *instance = SDL_GetPointerProperty(p, SDL_PROP_RENDERER_VULKAN_INSTANCE_POINTER, NULL);
    void *device = SDL_GetPointerProperty(p, SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, NULL);
    typedef void(VK_CALL * properties_fn)(void *device, void *out);
    typedef SDL_FunctionPointer(VK_CALL * address_fn)(void *instance, const char *name);
    const address_fn address = (address_fn)SDL_Vulkan_GetVkGetInstanceProcAddr();
    const properties_fn get = instance && device && address
                                  ? (properties_fn)address(instance, "vkGetPhysicalDeviceProperties")
                                  : NULL;
    if (!get) return false;
    /* VkPhysicalDeviceProperties is under 1 KB: apiVersion, driverVersion,
     * vendorID, deviceID, deviceType, ... */
    union {
        uint32_t word[1024];
        uint64_t align;
    } out;
    SDL_zero(out);
    get(device, &out);
    return out.word[4] == 4; /* VK_PHYSICAL_DEVICE_TYPE_CPU */
}

static SDL_Renderer *open_one(SDL_Window *win, const char *driver) {
    SDL_Renderer *r = SDL_CreateRenderer(win, driver);
    if (!r) SDL_Log("Graphics: %s: %s", driver, SDL_GetError());
    return r;
}

/* What SDL would take, without the driver that did not work. */
static SDL_Renderer *open_other(SDL_Window *win, const char *not_this) {
    for (int i = 1; i < g.count; i++) {
        if (!SDL_strcmp(g.names[i], not_this) || !SDL_strcmp(g.names[i], "software")) continue;
        SDL_Renderer *r = open_one(win, g.names[i]);
        if (r) return r;
    }
    return open_one(win, "software");
}

SDL_Renderer *gfx_open(SDL_Window *win, const char *wanted) {
    const int state = read_once();
    list();
    if (wanted && !known(wanted)) {
        SDL_Log("Graphics: there is no driver \"%s\" here.", wanted);
        wanted = NULL;
    }
    const bool once = wanted && wanted[0], automatic = !once && !g.choice[0];
    if (!once) wanted = !automatic ? g.choice : g.found[0] ? g.found : preferred();
    SDL_Renderer *r = NULL;
    if (!wanted || !known(wanted)) {
        r = SDL_CreateRenderer(win, NULL);
        return r ? r : open_one(win, "software");
    }
    const char *const name = gfx_name(wanted);
    if (!once && state == TRYING) { /* it took the program down last time */
        SDL_snprintf(g.note, sizeof g.note, "%s did not work at the last start.", name);
    } else {
        /* Metal is a part of the system. The others get a trial. */
        if (!once && state != OK && SDL_strcmp(wanted, "metal") != 0) {
            write_file(TRYING);
            g.unproven = PROVEN_AFTER;
        }
        r = open_one(win, wanted);
        if (r && automatic && !SDL_strcmp(wanted, "vulkan") && vulkan_is_slow(r)) {
            SDL_Log("Graphics: Vulkan has no graphics card here.");
            SDL_DestroyRenderer(r);
            r = NULL;
        }
        if (r) {
            /* The 3D view follows, where there is a choice. */
            if (!SDL_strcmp(wanted, "vulkan")) SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
            return r;
        }
        if (!automatic) SDL_snprintf(g.note, sizeof g.note, "%s is not available here.", name);
    }
    r = open_other(win, wanted);
    if (r && !once && (automatic || state == TRYING)) { /* go straight there from now on */
        g.choice[0] = 0;
        g.unproven = 0;
        SDL_strlcpy(g.found, SDL_GetRendererName(r), sizeof g.found);
        write_file(OK);
    }
    return r;
}
