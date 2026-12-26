/* SPDX-License-Identifier: MIT */
/* Runs one editing task on a provider's model and fills the gaps between what
 * the task needs and what the model can do: it crops around the mask, splits
 * large images, makes textures seamless with a model that only knows how to
 * inpaint, and keeps every pixel outside the mask as it was. */
#ifndef IE_RUN_H
#define IE_RUN_H

#include "ie_image.h"
#include "ie_plugin_api.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ie_run_request {
    ie_task         task;
    ie_image        input;       /* no pixels for text to image, only the wanted size */
    const uint8_t  *mask;        /* input size, 255 = regenerate; NULL = none. For
                                  * outpaint without a mask, transparent pixels count */
    const char     *prompt;      /* may be NULL */
    uint64_t        seed;
    int             scale;       /* upscale: 2..8 */
    bool            wrap;        /* the image is a repeating tile */
    const ie_param *params;
    uint32_t        param_count;
} ie_run_request;

typedef struct ie_run_plan {     /* what will happen, before it does */
    int         calls;           /* requests to the model */
    int         x, y, w, h;      /* part of the image the model gets to see */
    int         out_w, out_h;
    bool        cost_known;
    double      cost;            /* for all calls together */
    char        currency[8];
} ie_run_plan;

typedef struct ie_run_output {   /* place at (x, y) over the input */
    const char *name;            /* static text */
    int         x, y;
    ie_image    image;
} ie_run_output;

#define IE_RUN_MAX_OUTPUTS 8
typedef struct ie_run_result {
    ie_run_output out[IE_RUN_MAX_OUTPUTS];
    int           count;
} ie_run_result;

/* Return false to stop the job. */
typedef bool (*ie_run_progress_fn)(float done, void *user);

/* Can this model do the task, natively or with help from the host? */
bool ie_run_supports(const ie_model_info *m, ie_task task);

bool ie_run_make_plan(const ie_provider *p, void *session, const ie_model_info *m, const ie_run_request *r,
                      ie_run_plan *plan, char *err, size_t errlen);
bool ie_run_job(const ie_provider *p, void *session, const ie_model_info *m, const ie_run_request *r,
                ie_run_progress_fn progress, void *user, ie_run_result *res, char *err, size_t errlen);
void ie_run_result_free(ie_run_result *res);

/* ---- the separate process that runs providers ---- */

/* Serves one request read from stdin and writes the answer to stdout, see
 * src/infer/host.c for the messages. Returns the process exit code. */
int  ie_host_main(void);
/* The same inside this program, for phones, which do not let an app start
 * another process. Reads and writes the two file descriptors and closes them.
 * Providers keep their state in static memory, so only one may run at a time. */
int  ie_host_serve(int in, int out);

#ifdef __cplusplus
}
#endif
#endif
