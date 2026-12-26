/* SPDX-License-Identifier: MIT */
/* Inference provider ABI.
 *
 * A provider is a shared library that exports one C function,
 * `ie_plugin_entry`. Providers run inside the inference host process, never
 * in the editor process, so a crash or out-of-memory in a model cannot lose
 * the user's document. One ABI fronts all three provider kinds:
 *   - local open-weight models (e.g. ONNX Runtime in the host process),
 *   - hosted open-weight models (a server the user chooses, over HTTP),
 *   - hosted closed models (a vendor's API, one adapter plugin per vendor),
 * and the editor treats them identically. Differences are declared, not
 * hidden: each model reports its kind, capabilities, and whether pixels leave
 * the machine, and the host fills capability gaps (tiling, seamless wrap,
 * mask re-compositing) around providers that lack them.
 *
 * Rules for ABI stability:
 *  - every struct starts with `struct_size`; fields are only ever appended;
 *  - callers zero-initialise structs and set struct_size = sizeof(...);
 *  - strings are UTF-8 and owned by whoever allocated them;
 *  - output buffers stay valid until `release` is called for that job. */
#ifndef IE_PLUGIN_API_H
#define IE_PLUGIN_API_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IE_PLUGIN_API_VERSION  1u
#define IE_PLUGIN_ENTRY_SYMBOL "ie_plugin_entry"

#if defined(_WIN32)
#  define IE_PLUGIN_EXPORT __declspec(dllexport)
#else
#  define IE_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

typedef enum ie_task {
    IE_TASK_INPAINT = 1u << 0,
    IE_TASK_OUTPAINT = 1u << 1,
    IE_TASK_UPSCALE = 1u << 2,
    IE_TASK_SEAMLESS = 1u << 3, /* make an image tile without seams    */
    IE_TASK_PBR_MAPS = 1u << 4, /* height/normal/roughness/AO/metallic */
    IE_TASK_BG_REMOVE = 1u << 5,
    IE_TASK_DEPTH = 1u << 6,
    IE_TASK_TEXT_TO_IMAGE = 1u << 7,
    IE_TASK_FILTER = 1u << 8, /* generic image-to-image             */
    /* The object at the points in the parameter "points" ("x,y,in;..." with x
     * and y from 0 to 1 and in 1 or 0) and in "box" ("x0,y0,x1,y1"). The result
     * is grey: white is the object. */
    IE_TASK_SELECT = 1u << 9,
    IE_TASK_RESTORE = 1u << 10,  /* remove noise, blur, JPEG blocks    */
    IE_TASK_COLOURISE = 1u << 11 /* colour a black and white photo     */
} ie_task;

/* What a provider returns, so that the host can put the result back in place:
 *   upscale              the input size times native_scale (or times `scale`)
 *   restore              the input size; large pictures are sent in overlapping parts
 *   text to image        any size; `input` has no data and gives the wanted size
 *   background removal   the input size, with the cutout in the alpha channel
 *   everything else      the input size, whatever size the model works at
 * Outputs are RGBA8, or A8 for a single grey channel. */

/* Output channel ids for IE_TASK_PBR_MAPS. */
typedef enum ie_pbr_channel {
    IE_PBR_HEIGHT = 0,
    IE_PBR_NORMAL,
    IE_PBR_ROUGHNESS,
    IE_PBR_METALLIC,
    IE_PBR_AO,
    IE_PBR_ALBEDO
} ie_pbr_channel;

typedef enum ie_provider_kind {
    IE_KIND_LOCAL_OPEN = 1,   /* open weights on this machine                */
    IE_KIND_HOSTED_OPEN = 2,  /* open weights on a server the user chooses   */
    IE_KIND_HOSTED_CLOSED = 3 /* a vendor's proprietary model behind its API */
} ie_provider_kind;

/* What a model can do natively; the host emulates what is missing. */
typedef enum ie_model_caps {
    IE_CAP_MASK = 1u << 0,       /* honours a mask exactly                   */
    IE_CAP_SEED = 1u << 1,       /* same seed + input gives the same output  */
    IE_CAP_WRAP = 1u << 2,       /* accepts wrap_edges for seamless output   */
    IE_CAP_PROGRESS = 1u << 3,   /* reports progress between 0 and 1        */
    IE_CAP_PREVIEW = 1u << 4,    /* returns intermediate preview images      */
    IE_CAP_PROMPT = 1u << 5,     /* uses a text prompt                       */
    IE_CAP_DATA_LEAVES = 1u << 6 /* pixels are sent off this machine         */
} ie_model_caps;

typedef struct ie_image_view {
    int32_t width, height;
    int32_t stride; /* bytes per row */
    ie_format format;
    void *data; /* NULL = absent (e.g. no mask) */
} ie_image_view;

typedef struct ie_param {
    const char *key;
    const char *value; /* numbers are passed as text */
} ie_param;

typedef struct ie_model_info {
    uint32_t struct_size;
    const char *id; /* stable, e.g. "classic-normal-from-height" */
    const char *display_name;
    const char *license;    /* SPDX id or "custom: <url>"; shown before use */
    uint32_t task_mask;     /* ie_task bits */
    int32_t max_input_size; /* longest edge in px; 0 = unlimited (host tiles larger inputs) */
    uint32_t output_count;  /* images produced per job */
    ie_provider_kind kind;
    uint32_t caps;           /* ie_model_caps bits */
    const char *version;     /* model version as the provider knows it; may be NULL */
    int32_t native_scale;    /* upscalers: the factor the model produces, 0 = any */
    const char *destination; /* host name pixels are sent to; NULL when they stay here */
} ie_model_info;

/* Estimated cost of one job, shown to the user before it runs. */
typedef struct ie_cost_estimate {
    uint32_t struct_size;
    double amount;        /* 0 for local providers */
    const char *currency; /* ISO 4217 code, or NULL when amount is 0 */
    double seconds;       /* expected wall time, 0 = unknown */
} ie_cost_estimate;

typedef struct ie_infer_request {
    uint32_t struct_size;
    ie_task task;
    ie_image_view input;
    ie_image_view mask; /* 255 = regenerate, 0 = keep */
    const char *prompt; /* may be NULL */
    uint64_t seed;
    int32_t scale;       /* upscale factor, 0 = model default */
    uint32_t wrap_edges; /* nonzero: treat input as a repeating tile */
    const ie_param *params;
    uint32_t param_count;
} ie_infer_request;

typedef enum ie_job_state {
    IE_JOB_PENDING = 0,
    IE_JOB_RUNNING,
    IE_JOB_DONE,
    IE_JOB_FAILED,
    IE_JOB_CANCELLED
} ie_job_state;

typedef struct ie_job_status {
    uint32_t struct_size;
    ie_job_state state;
    float progress;               /* 0..1 */
    const ie_image_view *outputs; /* valid when state == DONE */
    uint32_t output_count;
    const char *error;        /* valid when state == FAILED */
    const uint32_t *channels; /* PBR maps: an ie_pbr_channel per output; NULL = in enum order */
} ie_job_status;

typedef uint64_t ie_job_id; /* 0 = submit failed */

typedef struct ie_provider_vtbl {
    uint32_t struct_size;
    uint32_t api_version; /* IE_PLUGIN_API_VERSION it was built with */
    const char *provider_name;

    /* Settings from the host, before any session opens: for example
     * "endpoint" for a hosted server and "api_key" read by the host from the
     * OS credential store. Providers must not persist or log secrets. */
    bool (*configure)(void *self, const ie_param *settings, uint32_t count, char *err, size_t errlen);

    uint32_t (*model_count)(void *self);
    bool (*model_info)(void *self, uint32_t index, ie_model_info *out);

    void *(*session_open)(void *self, const char *model_id, char *err, size_t errlen);
    void (*session_close)(void *session);

    /* Cost of one request. Returns false when the provider cannot tell. */
    bool (*estimate)(void *session, const ie_infer_request *req, ie_cost_estimate *out);
    /* May run the whole job before it returns: the host process has nothing
     * else to do, and the editor stops a job by ending that process. */
    ie_job_id (*submit)(void *session, const ie_infer_request *req);
    bool (*poll)(void *session, ie_job_id job, ie_job_status *out);
    void (*cancel)(void *session, ie_job_id job);
    void (*release)(void *session, ie_job_id job);

    void (*destroy)(void *self);
} ie_provider_vtbl;

typedef struct ie_provider {
    const ie_provider_vtbl *vtbl;
    void *self;
} ie_provider;

/* Exported by every provider library. Return false if host_api_version is
 * not supported. */
typedef bool (*ie_plugin_entry_fn)(uint32_t host_api_version, ie_provider *out);

#ifdef __cplusplus
}
#endif
#endif
