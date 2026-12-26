/* SPDX-License-Identifier: MIT */
/* Shared by the bundled providers: turns one "run this request" function into
 * the full provider interface. Not part of the interface itself. */
#ifndef IP_PROVIDER_H
#define IP_PROVIDER_H

#include "ie/ie_image.h"
#include "ie/ie_plugin_api.h"

enum { IP_MAX_OUT = 8 };

typedef struct ip_output {
    ie_image image[IP_MAX_OUT];
    uint32_t channel[IP_MAX_OUT];
    uint32_t count;
} ip_output;

typedef struct ip_plugin {
    const char *name;
    bool (*configure)(char *err, size_t errlen); /* may be NULL */
    uint32_t (*model_count)(void);
    bool (*model_info)(uint32_t i, ie_model_info *out);         /* struct_size is set already */
    void *(*open)(const char *model, char *err, size_t errlen); /* may be NULL */
    void (*close)(void *state);
    bool (*estimate)(const char *model, const ie_infer_request *q, ie_cost_estimate *out); /* NULL = free */
    bool (*run)(const char *model, void *state, const ie_infer_request *q, ip_output *out, char *err, size_t errlen);
    /* For long jobs that report how far they are; may be NULL. When run()
     * succeeds without giving an image, this is called until it returns other
     * than 1: 0 = the images are in `out`, -1 = failed. */
    int (*step)(void *state, ip_output *out, float *progress, char *err, size_t errlen);
} ip_plugin;

bool ip_entry(const ip_plugin *desc, uint32_t host_api_version, ie_provider *out);
/* A setting from the host, or def. */
const char *ip_setting(const char *key, const char *def);
const char *ip_param(const ie_infer_request *q, const char *key, const char *def);
float ip_param_f(const ie_infer_request *q, const char *key, float def); /* "1.5", in any locale */
float ip_number(const char *text, float def);
/* The request's pixels as an image that shares them. Do not free it. */
ie_image ip_input(const ie_infer_request *q);

/* Phones have no plugin files: there each provider is part of the program,
 * under a name of its own, and src/platform/static_plugins.c finds it. */
#ifdef IE_STATIC_PLUGIN
#  define IP_JOIN2(a, b)  a##b
#  define IP_JOIN(a, b)   IP_JOIN2(a, b)
#  define ie_plugin_entry IP_JOIN(ie_plugin_entry_, IE_STATIC_PLUGIN)
#endif

#define IP_DEFINE_PLUGIN(desc)                                                                                         \
    IE_PLUGIN_EXPORT bool ie_plugin_entry(uint32_t host_api_version, ie_provider *out);                                \
    IE_PLUGIN_EXPORT bool ie_plugin_entry(uint32_t host_api_version, ie_provider *out) {                               \
        return ip_entry(&(desc), host_api_version, out);                                                               \
    }

#endif
