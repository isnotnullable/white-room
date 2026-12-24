/* SPDX-License-Identifier: MIT */
#ifndef IE_MESH_H
#define IE_MESH_H

#include "ie_doc.h"
#include "ie_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Static triangle meshes: the CPU side of the 3D workspace. Right-handed, Y
 * up. Texture coordinates start at the top left, like image pixels and glTF. */
typedef struct ie_vertex {
    float pos[3];
    float normal[3];
    float tangent[4];      /* w: sign of the bitangent, cross(normal, tangent) * w,
                            * which points up in the image */
    float uv[2];
} ie_vertex;

typedef struct ie_mesh_part {      /* triangles that share a material */
    char     name[64];
    uint32_t first, count;         /* range in indices */
} ie_mesh_part;

typedef struct ie_mesh {
    ie_vertex    *verts;
    uint32_t     *indices;         /* 3 per triangle, counter-clockwise from outside */
    ie_mesh_part *parts;
    uint32_t      vert_count, index_count, part_count;
    float         lo[3], hi[3];    /* bounds */
    bool          has_uv;          /* false: every uv is 0 and nothing can be painted */
} ie_mesh;

#define IE_MESH_MAX_TRIANGLES 8000000u

void     ie_mesh_free(ie_mesh *m);

typedef enum ie_shape { IE_SHAPE_SPHERE = 0, IE_SHAPE_CUBE, IE_SHAPE_PLANE, IE_SHAPE_CYLINDER, IE_SHAPE_TORUS, IE_SHAPE_COUNT } ie_shape;
const char *ie_shape_name(ie_shape s);
ie_mesh *ie_mesh_shape(ie_shape s);

/* Read a file that a model refers to, such as the .bin next to a .gltf. The
 * name comes from the model and is relative to it. Returns malloc'd data. */
typedef void *(*ie_mesh_read_fn)(void *user, const char *name, size_t *len);

/* glTF 2.0 (.gltf, .glb), FBX and OBJ, recognised by content. All meshes are
 * joined in their scene position and in metres; missing normals and tangents
 * are generated. `read` may be NULL. */
ie_mesh *ie_mesh_load(const void *data, size_t len, ie_mesh_read_fn read, void *user, char *err, size_t errlen);

/* One texture to put into a .glb, as an encoded PNG. */
typedef struct ie_glb_textures {
    ie_buf colour, normal, orm, emissive;      /* empty = none. orm: AO, roughness, metallic */
    bool   cutout;                             /* use the alpha of colour */
} ie_glb_textures;

/* Writes a .glb. `tex` may be NULL. */
bool     ie_mesh_save_glb(const ie_mesh *m, const ie_glb_textures *tex, ie_buf *out);

/* ---- ray casting ---- */

typedef struct ie_bvh ie_bvh;      /* keeps a pointer to the mesh */
ie_bvh  *ie_bvh_new(const ie_mesh *m);
void     ie_bvh_free(ie_bvh *b);

typedef struct ie_hit {
    float    t;
    uint32_t tri;                  /* index of the triangle */
    float    u, v;                 /* weights of its second and third corner */
} ie_hit;

/* Nearest hit with t in (tmin, tmax), from either side of a surface. */
bool     ie_bvh_ray(const ie_bvh *b, const float org[3], const float dir[3], float tmin, float tmax, ie_hit *hit);
/* Calls fn for every triangle whose box touches the sphere. */
void     ie_bvh_sphere(const ie_bvh *b, const float c[3], float r, void (*fn)(void *user, uint32_t tri), void *user);

/* ---- painting on the surface ---- */

/* Which pixels of a W x H texture the mesh uses. */
typedef struct ie_uvmap ie_uvmap;
ie_uvmap *ie_uvmap_new(const ie_mesh *m, int w, int h);
void      ie_uvmap_free(ie_uvmap *u);
bool      ie_uvmap_used(const ie_uvmap *u, int x, int y);

/* World size of one texture pixel at a triangle, 0 when it has no area. */
float     ie_mesh_pixel_size(const ie_mesh *m, uint32_t tri, int w, int h);

/* One round dab at a point of the surface, added to the open cover stroke of
 * d. It reaches across UV seams, because distance is measured on the model,
 * and spreads a few pixels past island borders so that seams do not show. */
void      ie_mesh_dab(ie_doc *d, const ie_mesh *m, const ie_bvh *b, const ie_uvmap *u,
                      const ie_hit *hit, float radius, float hardness, float strength);

#ifdef __cplusplus
}
#endif
#endif
