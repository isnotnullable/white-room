/* SPDX-License-Identifier: MIT */
#ifndef IE_MESH_INTERNAL_H
#define IE_MESH_INTERNAL_H
#include "ie/ie_mesh.h"
#include "vec.h"

/* Three vertices per triangle, one part name per triangle range. */
typedef struct mesh_builder {
    ie_vertex    *corners;
    size_t        count, cap;
    ie_mesh_part *parts;
    size_t        part_count, part_cap;
    bool          failed, any_uv, missing_tangents, missing_normals;
} mesh_builder;

ie_vertex *builder_corners(mesh_builder *b, size_t n);        /* NULL when out of memory */
bool       builder_part(mesh_builder *b, const char *name);   /* the following corners belong to it */
/* Takes over and clears the builder. Joins equal vertices and fills in what is missing. */
ie_mesh   *builder_finish(mesh_builder *b);
#endif
