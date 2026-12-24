/* SPDX-License-Identifier: MIT */
#ifndef IE_SHADER_H
#define IE_SHADER_H

#include "ie_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* User shaders: HLSL text with a `surface` function (runs on the model) or an
 * `image` function (runs on a layer), and settings declared as
 *
 *     uniform float RimPower < label = "Rim power"; min = 0.5; max = 8; > = 3;
 *
 * This part takes the declarations out, gives each setting a place in a
 * constant buffer, and puts the text between the fixed parts that the editor
 * supplies. It does no compiling. */
#define IE_SHADER_MAX_PARAMS 32

typedef enum ie_shader_kind { IE_SHADER_SURFACE = 0, IE_SHADER_IMAGE } ie_shader_kind;

typedef enum ie_param_type {
    IE_PARAM_FLOAT = 0, IE_PARAM_FLOAT2, IE_PARAM_FLOAT3, IE_PARAM_FLOAT4,
    IE_PARAM_COLOUR,          /* float3 with type = "colour" */
    IE_PARAM_INT, IE_PARAM_BOOL
} ie_param_type;

typedef struct ie_shader_param {
    char          name[48], label[64];
    ie_param_type type;
    float         value[4], initial[4];
    float         lo, hi;     /* range of the slider; lo >= hi means none given */
} ie_shader_param;

typedef struct ie_shader {
    ie_shader_kind  kind;
    bool            has_vertex;         /* has a `vertex` function */
    ie_shader_param params[IE_SHADER_MAX_PARAMS];
    int             param_count;        /* setting i is float4 i of the buffer */
    char           *code;               /* everything, ready for the compiler */
} ie_shader;

/* `before` and `after` are the fixed parts. On failure returns NULL with a
 * message and the line it is about. */
ie_shader *ie_shader_parse(const char *source, const char *before, const char *after,
                           char *err, size_t errlen, int *line);
void       ie_shader_free(ie_shader *s);
/* Keep the values of settings that have the same name and type. */
void       ie_shader_copy_values(ie_shader *to, const ie_shader *from);
/* The buffer contents: param_count x 4 numbers. Integers and switches are
 * stored as numbers and converted in the shader. */
void       ie_shader_constants(const ie_shader *s, float out[IE_SHADER_MAX_PARAMS][4]);

/* Values as text, one setting per line, to be kept in the document. The
 * result is malloc'd. Reading skips what does not fit. */
char      *ie_shader_write_values(const ie_shader *s);
void       ie_shader_read_values(ie_shader *s, const char *text, size_t len);

#ifdef __cplusplus
}
#endif
#endif
