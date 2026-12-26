/* SPDX-License-Identifier: MIT */
#ifndef APP_AI_SETTINGS_H
#define APP_AI_SETTINGS_H
#include <SDL3/SDL.h>
#include "ie/ie_plugin_api.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Which model connections exist, what they may cost, and which model was used
 * last for each task. Kept in ai.json in the user's settings folder. Keys are
 * in the system's credential store, see secrets.h. */

typedef struct ai_task_info {
    ie_task task;
    const char *key;  /* in files */
    const char *name; /* in menus */
    const char *help;
} ai_task_info;
enum { AI_TASKS = 9 };
extern const ai_task_info AI_TASK[AI_TASKS];

typedef struct ai_template { /* a kind of connection */
    const char *key, *plugin, *name, *help;
    const char *endpoint; /* default; NULL = nothing to set */
    const char *model;    /* default; NULL = the connection lists its models */
    bool key_needed, key_possible, quality, price;
} ai_template;
enum { AI_BUILTIN, AI_LOCAL, AI_FIRST_ADDED, AI_TEMPLATES = 9 };
extern const ai_template AI_TEMPLATE[AI_TEMPLATES];

typedef struct ai_connection {
    char id[24]; /* names the key in the credential store */
    int kind;    /* AI_TEMPLATE index */
    bool enabled;
    char endpoint[256], model[128], quality[16], price[16], cap[16];
    char month[8];  /* "2026-12" */
    double spent;   /* in that month, by estimate */
    bool key_saved; /* the credential store has it */
    char key[512];  /* once needed; never written to a file */
} ai_connection;

enum { AI_MAX_CONNECTIONS = 16, AI_ORDER = 6 };
typedef struct ai_settings {
    ai_connection c[AI_MAX_CONNECTIONS]; /* 0 and 1 are the built-in and the local ones */
    int count;
    char order[AI_TASKS][AI_ORDER][160]; /* "connection/model", latest choice first */
    char folder[1024];                   /* settings folder, ends in a separator */
    char models_dir[1100], app_dir[1024];
} ai_settings;

/* The settings folder, ending in a separator, or "". */
void ai_settings_folder(char *out, size_t cap);
void ai_settings_load(ai_settings *s);
bool ai_settings_save(const ai_settings *s);
ai_connection *ai_settings_add(ai_settings *s, int kind);
void ai_settings_remove(ai_settings *s, int i);
void ai_settings_prefer(ai_settings *s, int task, const char *ref); /* moves it to the front */
/* Spent this month. */
double ai_spent(ai_connection *c);

/* The message for the host process, to be freed with SDL_free. Fields that
 * describe the job may be NULL for a listing. */
typedef struct ai_request {
    const char *model, *prompt;
    int task, w, h, scale;
    uint64_t seed;
    bool wrap, local_only;
    const ie_param *params;
    int param_count;
} ai_request;
char *ai_request_json(const ai_settings *s, ai_connection *c, const ai_request *r);

/* The models the editor can download. */
enum { AI_MAX_FILES = 5 }; /* what a model can need besides its own file */
typedef struct ai_part {
    char file[96], url[400], sha256[65];
    uint64_t bytes;
} ai_part;
typedef struct ai_download {
    char id[64], name[96], file[96], license[64], license_url[256], url[400], source[256], sha256[65];
    char note[160]; /* what sets it apart from others for its task */
    int task;       /* AI_TASK index, or -1 */
    uint64_t bytes; /* of all its files */
    uint64_t file_bytes;
    ai_part part[AI_MAX_FILES];
    int parts;
    bool installed; /* all of it is there */
} ai_download;
int ai_catalog(const ai_settings *s, ai_download *out, int max);
bool ai_runtime_present(const ai_settings *s);
/* The library that runs them, for the system this is. */
typedef struct ai_runtime {
    char version[48], license[64], license_url[256], url[400], sha256[65];
    char name[4][96], as[4][64]; /* in the package, and in the models folder */
    int files;
    uint64_t bytes;
} ai_runtime;
bool ai_runtime_offer(const ai_settings *s, ai_runtime *out); /* false: none for this system */
/* It is there, but in a build that leaves the graphics card alone. */
bool ai_runtime_slow(const ai_settings *s);

#ifdef __cplusplus
}
#endif
#endif
