/* SPDX-License-Identifier: MIT */
/* Model files. glTF goes through cgltf, FBX and OBJ through ufbx. The .glb
 * writer follows the glTF 2.0 specification. */
#include "mesh_internal.h"
#include "cgltf/cgltf.h"
#include "ufbx/ufbx.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t n, const char *fmt, ...) {
    va_list ap;
    if (!err || !n) return;
    va_start(ap, fmt);
    vsnprintf(err, n, fmt, ap);
    va_end(ap);
}

typedef struct source {
    ie_mesh_read_fn read;
    void *user;
} source;

/* ---- glTF ---- */

static cgltf_result gltf_read(const cgltf_memory_options *mem, const cgltf_file_options *f, const char *path,
                              cgltf_size *size, void **data) {
    const source *s = (const source *)f->user_data;
    size_t n = 0;
    (void)mem;
    void *p = s->read ? s->read(s->user, path, &n) : NULL;
    if (!p) return cgltf_result_file_not_found;
    if (*size && n < *size) {
        free(p);
        return cgltf_result_data_too_short;
    }
    *size = n;
    *data = p;
    return cgltf_result_success;
}
static void gltf_release(const cgltf_memory_options *mem, const cgltf_file_options *f, void *data, cgltf_size size) {
    (void)mem;
    (void)f;
    (void)size;
    free(data);
}

static vec3 xform(const float *m, vec3 p, float w) {
    return v3(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12] * w, m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13] * w,
              m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14] * w);
}

static void gltf_primitive(mesh_builder *b, const cgltf_primitive *p, const float *m) {
    const cgltf_accessor *pos = NULL, *nrm = NULL, *tan = NULL, *uv = NULL;
    if (p->type != cgltf_primitive_type_triangles) return;
    for (cgltf_size i = 0; i < p->attributes_count; i++) {
        const cgltf_attribute *a = &p->attributes[i];
        if (a->type == cgltf_attribute_type_position)
            pos = a->data;
        else if (a->type == cgltf_attribute_type_normal)
            nrm = a->data;
        else if (a->type == cgltf_attribute_type_tangent)
            tan = a->data;
        else if (a->type == cgltf_attribute_type_texcoord && a->index == 0)
            uv = a->data;
    }
    if (!pos) return;
    /* The cofactors of the upper 3x3 turn normals, also under uneven scale. */
    const vec3 c0 = v3p(m), c1 = v3p(m + 4), c2 = v3p(m + 8);
    vec3 n0 = v3cross(c1, c2), n1 = v3cross(c2, c0), n2 = v3cross(c0, c1);
    const bool mirrored = v3dot(c0, n0) < 0;
    if (mirrored) {
        n0 = v3mul(n0, -1);
        n1 = v3mul(n1, -1);
        n2 = v3mul(n2, -1);
    }
    const cgltf_size count = (p->indices ? p->indices->count : pos->count) / 3 * 3;
    builder_part(b, p->material ? p->material->name : NULL);
    ie_vertex *out = builder_corners(b, count);
    if (!out) return;
    for (cgltf_size i = 0; i < count; i++) {
        /* A mirrored node turns the triangles inside out: swap two corners. */
        const cgltf_size corner = mirrored && i % 3 ? i - i % 3 + (3 - i % 3) : i;
        const cgltf_size at = p->indices ? cgltf_accessor_read_index(p->indices, corner) : corner;
        ie_vertex *v = &out[i];
        float f[4] = { 0, 0, 0, 1 };
        if (at >= pos->count) {
            b->failed = true;
            return;
        }
        cgltf_accessor_read_float(pos, at, f, 3);
        v3put(v->pos, xform(m, v3p(f), 1));
        if (nrm && cgltf_accessor_read_float(nrm, at, f, 3)) {
            const vec3 n = v3add(v3mul(n0, f[0]), v3add(v3mul(n1, f[1]), v3mul(n2, f[2])));
            v3put(v->normal, v3norm(n, v3(0, 0, 0)));
        } else
            b->missing_normals = true;
        if (tan && nrm && uv && cgltf_accessor_read_float(tan, at, f, 4)) {
            v3put(v->tangent, v3norm(xform(m, v3p(f), 0), v3(0, 0, 0)));
            v->tangent[3] = mirrored ? -f[3] : f[3];
        } else
            b->missing_tangents = true;
        if (uv && cgltf_accessor_read_float(uv, at, v->uv, 2)) b->any_uv = true;
    }
}

static bool load_gltf(mesh_builder *b, const void *data, size_t len, source *src, char *err, size_t errlen) {
    cgltf_options o;
    memset(&o, 0, sizeof o);
    o.file.read = gltf_read;
    o.file.release = gltf_release;
    o.file.user_data = src;
    cgltf_data *g = NULL;
    cgltf_result r = cgltf_parse(&o, data, len, &g);
    if (r != cgltf_result_success) {
        set_err(err, errlen, "The model is damaged: it is not valid glTF.");
        return false;
    }
    for (cgltf_size i = 0; i < g->extensions_required_count; i++) {
        const char *e = g->extensions_required[i];
        if (strstr(e, "draco") || strstr(e, "meshopt")) {
            set_err(err, errlen,
                    "The model uses mesh compression (%s), which is not supported. Export it without compression.", e);
            cgltf_free(g);
            return false;
        }
    }
    r = cgltf_load_buffers(&o, g, "");
    if (r != cgltf_result_success) {
        set_err(err, errlen,
                r == cgltf_result_file_not_found
                    ? "A file that belongs to the model (.bin) is missing. Keep it next to the .gltf file."
                    : "The model's data could not be read.");
        cgltf_free(g);
        return false;
    }
    if (cgltf_validate(g) != cgltf_result_success) {
        set_err(err, errlen, "The model is damaged: its data does not add up.");
        cgltf_free(g);
        return false;
    }
    for (cgltf_size i = 0; i < g->nodes_count; i++) {
        const cgltf_node *n = &g->nodes[i];
        if (!n->mesh) continue;
        float m[16];
        cgltf_node_transform_world(n, m);
        for (cgltf_size k = 0; k < n->mesh->primitives_count; k++) gltf_primitive(b, &n->mesh->primitives[k], m);
    }
    cgltf_free(g);
    return true;
}

/* ---- FBX and OBJ ---- */

static bool load_ufbx(mesh_builder *b, const void *data, size_t len, char *err, size_t errlen) {
    ufbx_load_opts o;
    memset(&o, 0, sizeof o);
    o.target_axes = ufbx_axes_right_handed_y_up;
    o.target_unit_meters = 1.0f;
    o.generate_missing_normals = true;
    o.ignore_animation = true;
    o.ignore_embedded = true;
    o.load_external_files = false;
    o.obj_search_mtl_by_filename = false;
    ufbx_error e;
    ufbx_scene *s = ufbx_load_memory(data, len, &o, &e);
    if (!s) {
        set_err(err, errlen, "The model could not be read: %.200s",
                e.description.data ? e.description.data : "unknown format");
        return false;
    }
    uint32_t *tri = NULL;
    size_t tri_cap = 0;
    for (size_t i = 0; i < s->nodes.count && !b->failed; i++) {
        const ufbx_node *node = s->nodes.data[i];
        const ufbx_mesh *m = node->mesh;
        if (!m || !node->visible) continue;
        const ufbx_matrix to = node->geometry_to_world, tn = ufbx_matrix_for_normals(&to);
        const bool mirrored = ufbx_matrix_determinant(&to) < 0;
        if (tri_cap < m->max_face_triangles * 3) {
            uint32_t *t = (uint32_t *)realloc(tri, m->max_face_triangles * 3 * sizeof *t);
            if (!t) {
                b->failed = true;
                break;
            }
            tri = t;
            tri_cap = m->max_face_triangles * 3;
        }
        for (size_t p = 0; p < m->material_parts.count && !b->failed; p++) {
            const ufbx_mesh_part *part = &m->material_parts.data[p];
            if (part->num_triangles == 0) continue;
            builder_part(b, p < m->materials.count ? m->materials.data[p]->name.data : NULL);
            for (size_t f = 0; f < part->face_indices.count; f++) {
                const uint32_t n = ufbx_triangulate_face(tri, tri_cap, m, m->faces.data[part->face_indices.data[f]]);
                ie_vertex *out = builder_corners(b, (size_t)n * 3);
                if (!out) break;
                for (uint32_t k = 0; k < n * 3; k++) {
                    const uint32_t at = tri[mirrored && k % 3 ? k - k % 3 + (3 - k % 3) : k];
                    ie_vertex *v = &out[k];
                    const ufbx_vec3 q = ufbx_transform_position(&to, ufbx_get_vertex_vec3(&m->vertex_position, at));
                    const ufbx_vec3 r = ufbx_transform_direction(&tn, ufbx_get_vertex_vec3(&m->vertex_normal, at));
                    v3put(v->pos, v3((float)q.x, (float)q.y, (float)q.z));
                    v3put(v->normal, v3norm(v3((float)r.x, (float)r.y, (float)r.z), v3(0, 0, 0)));
                    if (m->vertex_uv.exists) {
                        const ufbx_vec2 t = ufbx_get_vertex_vec2(&m->vertex_uv, at);
                        v->uv[0] = (float)t.x;
                        v->uv[1] = 1.0f - (float)t.y;
                        b->any_uv = true;
                    }
                }
            }
        }
    }
    b->missing_normals = b->missing_tangents = true;
    free(tri);
    ufbx_free_scene(s);
    return true;
}

static bool looks_like_gltf(const uint8_t *p, size_t n) {
    if (n >= 4 && !memcmp(p, "glTF", 4)) return true;
    size_t i = n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3) ? 3 : 0;
    while (i < n && (p[i] == ' ' || p[i] == '\n' || p[i] == '\r' || p[i] == '\t')) i++;
    return i < n && p[i] == '{';
}

ie_mesh *ie_mesh_load(const void *data, size_t len, ie_mesh_read_fn read, void *user, char *err, size_t errlen) {
    mesh_builder b;
    source src = { read, user };
    memset(&b, 0, sizeof b);
    const bool ok = looks_like_gltf((const uint8_t *)data, len) ? load_gltf(&b, data, len, &src, err, errlen)
                                                                : load_ufbx(&b, data, len, err, errlen);
    if (!ok) {
        free(b.corners);
        free(b.parts);
        return NULL;
    }
    if (b.count == 0 && !b.failed) {
        set_err(err, errlen, "The model has no triangles.");
        free(b.corners);
        free(b.parts);
        return NULL;
    }
    ie_mesh *m = builder_finish(&b);
    if (!m)
        set_err(err, errlen,
                "The model could not be loaded: it is damaged, or larger than memory or %u million triangles.",
                IE_MESH_MAX_TRIANGLES / 1000000u);
    return m;
}

/* ---- writing .glb ---- */

static void str(ie_buf *b, const char *s) { ie_buf_append(b, s, strlen(s)); }
static void fmt(ie_buf *b, const char *f, ...) {
    char t[512];
    va_list ap;
    va_start(ap, f);
    vsnprintf(t, sizeof t, f, ap);
    va_end(ap);
    str(b, t);
}
/* Locale-independent, for the bounds of the positions. */
static void num(ie_buf *b, float v) {
    char t[32];
    snprintf(t, sizeof t, "%.9g", (double)v);
    for (char *c = t; *c; c++)
        if (*c == ',') *c = '.';
    str(b, t);
}
static void json_str(ie_buf *b, const char *s) {
    str(b, "\"");
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') {
            str(b, "\\");
            ie_buf_append(b, s, 1);
        } else if ((unsigned char)*s >= 0x20)
            ie_buf_append(b, s, 1);
    }
    str(b, "\"");
}
static void u32(ie_buf *b, size_t v) {
    const uint8_t t[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    ie_buf_append(b, t, 4);
}
static void pad(ie_buf *b, char with) {
    while (b->len % 4 && !b->failed) ie_buf_append(b, &with, 1);
}

bool ie_mesh_save_glb(const ie_mesh *m, const ie_glb_textures *tex, ie_buf *out) {
    ie_buf j, bin;
    memset(&j, 0, sizeof j);
    memset(&bin, 0, sizeof bin);
    const ie_buf *img[4] = { NULL, NULL, NULL, NULL };
    int slot[4] = { -1, -1, -1, -1 }, images = 0;
    if (tex) {
        img[0] = &tex->colour;
        img[1] = &tex->normal;
        img[2] = &tex->orm;
        img[3] = &tex->emissive;
    }

    ie_buf_append(&bin, m->verts, (size_t)m->vert_count * sizeof(ie_vertex));
    const size_t index_at = bin.len;
    ie_buf_append(&bin, m->indices, (size_t)m->index_count * 4);

    str(&j, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"White Room\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
            "\"nodes\":[{\"mesh\":0}],\"bufferViews\":[");
    fmt(&j, "{\"buffer\":0,\"byteLength\":%zu,\"byteStride\":%zu,\"target\":34962},", index_at, sizeof(ie_vertex));
    fmt(&j, "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu,\"target\":34963}", index_at,
        (size_t)m->index_count * 4);
    for (int i = 0; i < 4; i++) {
        if (!img[i] || !img[i]->len) continue;
        pad(&bin, 0);
        fmt(&j, ",{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}", bin.len, img[i]->len);
        ie_buf_append(&bin, img[i]->data, img[i]->len);
        slot[i] = images++;
    }
    pad(&bin, 0);
    static const struct {
        const char *type;
        size_t at;
    } A[4] = { { "VEC3", offsetof(ie_vertex, pos) },
               { "VEC3", offsetof(ie_vertex, normal) },
               { "VEC4", offsetof(ie_vertex, tangent) },
               { "VEC2", offsetof(ie_vertex, uv) } };
    str(&j, "],\"accessors\":[");
    for (int i = 0; i < 4; i++) {
        fmt(&j, "%s{\"bufferView\":0,\"byteOffset\":%zu,\"componentType\":5126,\"count\":%u,\"type\":\"%s\"",
            i ? "," : "", A[i].at, m->vert_count, A[i].type);
        if (i == 0) {
            str(&j, ",\"min\":[");
            for (int k = 0; k < 3; k++) {
                if (k) str(&j, ",");
                num(&j, m->lo[k]);
            }
            str(&j, "],\"max\":[");
            for (int k = 0; k < 3; k++) {
                if (k) str(&j, ",");
                num(&j, m->hi[k]);
            }
            str(&j, "]");
        }
        str(&j, "}");
    }
    for (uint32_t p = 0; p < m->part_count; p++)
        fmt(&j, ",{\"bufferView\":1,\"byteOffset\":%zu,\"componentType\":5125,\"count\":%u,\"type\":\"SCALAR\"}",
            (size_t)m->parts[p].first * 4, m->parts[p].count);
    str(&j, "],\"meshes\":[{\"primitives\":[");
    for (uint32_t p = 0; p < m->part_count; p++)
        fmt(&j, "%s{\"attributes\":{\"POSITION\":0,\"NORMAL\":1%s},\"indices\":%u,\"material\":%u}", p ? "," : "",
            m->has_uv ? ",\"TANGENT\":2,\"TEXCOORD_0\":3" : "", 4 + p, p);
    str(&j, "]}],\"materials\":[");
    for (uint32_t p = 0; p < m->part_count; p++) {
        str(&j, p ? ",{\"name\":" : "{\"name\":");
        json_str(&j, m->parts[p].name);
        str(&j, ",\"pbrMetallicRoughness\":{");
        if (slot[0] >= 0) fmt(&j, "\"baseColorTexture\":{\"index\":%d},", slot[0]);
        if (slot[2] >= 0)
            fmt(&j, "\"metallicRoughnessTexture\":{\"index\":%d}}", slot[2]);
        else
            str(&j, "\"metallicFactor\":0,\"roughnessFactor\":0.5}");
        if (slot[1] >= 0) fmt(&j, ",\"normalTexture\":{\"index\":%d}", slot[1]);
        if (slot[2] >= 0) fmt(&j, ",\"occlusionTexture\":{\"index\":%d}", slot[2]);
        if (slot[3] >= 0) fmt(&j, ",\"emissiveTexture\":{\"index\":%d},\"emissiveFactor\":[1,1,1]", slot[3]);
        if (tex && tex->cutout) str(&j, ",\"alphaMode\":\"MASK\"");
        str(&j, "}");
    }
    str(&j, "]");
    if (images) {
        str(&j, ",\"samplers\":[{}],\"textures\":[");
        for (int i = 0; i < images; i++) fmt(&j, "%s{\"source\":%d,\"sampler\":0}", i ? "," : "", i);
        str(&j, "],\"images\":[");
        for (int i = 0; i < images; i++)
            fmt(&j, "%s{\"bufferView\":%d,\"mimeType\":\"image/png\"}", i ? "," : "", 2 + i);
        str(&j, "]");
    }
    fmt(&j, ",\"buffers\":[{\"byteLength\":%zu}]}", bin.len);
    pad(&j, ' ');

    const bool fits = (uint64_t)j.len + bin.len < 0xFFFFFF00ull;
    if (fits && !j.failed && !bin.failed) {
        str(out, "glTF");
        u32(out, 2);
        u32(out, 12 + 8 + j.len + 8 + bin.len);
        u32(out, j.len);
        str(out, "JSON");
        ie_buf_append(out, j.data, j.len);
        u32(out, bin.len);
        ie_buf_append(out, "BIN\0", 4);
        ie_buf_append(out, bin.data, bin.len);
    } else
        out->failed = true;
    ie_buf_free(&j);
    ie_buf_free(&bin);
    return !out->failed;
}
