/* SPDX-License-Identifier: MIT */
/* The providers that are linked into a phone build, by the name their file
 * would have. ie_dynlib_open asks here first. */
#include <string.h>

#include "ie/ie_platform.h"
#include "ie/ie_plugin_api.h"

#define IE_STATIC_PLUGINS(X)                                                                                           \
    X(builtin) X(onnx_local) X(sdapi) X(ie_http) X(comfyui) X(openai_images) X(google_images) X(stability_images)

#define DECLARE(name) bool ie_plugin_entry_##name(uint32_t host_api_version, ie_provider *out);
IE_STATIC_PLUGINS(DECLARE)

static const struct {
    const char *name;
    ie_plugin_entry_fn entry;
} LIST[] = {
#define ROW(name) { "ie_" #name, ie_plugin_entry_##name },
    IE_STATIC_PLUGINS(ROW)
};

/* "static:ie_builtin" */
const void *ie_static_plugin(const char *path) {
    if (strncmp(path, "static:", 7) != 0) return NULL;
    for (size_t i = 0; i < sizeof LIST / sizeof LIST[0]; i++)
        if (strcmp(LIST[i].name, path + 7) == 0) return &LIST[i].entry;
    return NULL;
}
