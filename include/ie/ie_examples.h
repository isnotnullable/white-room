/* SPDX-License-Identifier: MIT */
#ifndef IE_EXAMPLES_H
#define IE_EXAMPLES_H

#include "ie_doc.h"
#include "ie_mesh.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Ready-made things to learn from. First the materials: seamless documents with a layer for each
 * texture channel. The textures are worked out when they are asked for, so
 * they take no room in the program and carry no one else's rights. After them
 * come the example shaders, which work out their whole picture themselves and
 * only need a black layer to start on. */
typedef struct ie_example {
    const char *name;
    const char *about;  /* one or two sentences for people */
    ie_shape shape;     /* the model it looks best on */
    const char *shader; /* a file in shaders/library, "normal map" for 08_normal_map.hlsl */
    const char *values; /* settings that differ from the shader's own, or NULL; see ie_shader_read_values */
    ie_channel show;    /* the layer to start on */
    int width, height;
    const char *group; /* the submenu of an example shader, NULL for a material */
} ie_example;

int ie_example_count(void);
const ie_example *ie_example_at(int i); /* NULL when there is none */
/* The document with its layers and no history. NULL when memory runs out. */
ie_doc *ie_example_new(int i);

#ifdef __cplusplus
}
#endif
#endif
