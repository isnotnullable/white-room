/* SPDX-License-Identifier: MIT */
#include "render3d.h"
#include "shader_compile.h"
#include "ie/ie_composite.h"

#define MAX_TEXTURE 8192
#define MAX_LEVELS  14 /* 8192 down to 1 */
#define PIECE                                                                                                          \
    1024 /* image shaders run in squares of this size, so
                                    * that a slow one cannot block the GPU for long */

typedef struct frame_constants { /* IeFrame in shaders/before.hlsl */
    float view_projection[16];
    float camera[3], time;
    float light[3], light_strength;
    float light_colour[3], environment;
    float options[4];
    float mode[4];
    float texture_size[4];
    float region[4];
} frame_constants;

/* small[k] is the texture at half the size of the level before, for k from 1. */
typedef struct channel_texture {
    SDL_GPUTexture *tex;
    int w, h, levels;
    bool has;
    uint8_t *small[MAX_LEVELS];
} channel_texture;

struct r3d {
    SDL_GPUDevice *dev;
    SDL_GPUShaderFormat format;
    SDL_GPUTextureFormat depth_format;
    SDL_GPUSampleCount samples;
    SDL_GPUSampler *sampler, *point;
    channel_texture ch[IE_CH_COUNT];
    SDL_GPUBuffer *vb, *ib;
    ie_mesh_part *parts;
    uint32_t part_count;
    SDL_GPUTexture *colour, *resolved, *depth;
    int w, h;
    SDL_GPUTransferBuffer *down;
    Uint32 down_size;
    bool lost;
};

struct r3d_code {
    sc_blob vs, fs;
    ie_shader_kind kind;
};
struct r3d_program {
    SDL_GPUGraphicsPipeline *fill, *lines;
    ie_shader_kind kind;
};

static bool fail(r3d *r) {
    /* Direct3D and Vulkan report a dead device on the next call. */
    const char *e = SDL_GetError();
    if (SDL_strcasestr(e, "device") &&
        (SDL_strcasestr(e, "lost") || SDL_strcasestr(e, "removed") || SDL_strcasestr(e, "hung")))
        r->lost = true;
    SDL_Log("3D: %s", e);
    return false;
}

/* ---- device ---- */

static bool make_default(r3d *r, ie_channel c) {
    uint8_t v[4];
    ie_channel_default(c, v);
    if (c == IE_CH_COLOUR) {
        v[0] = v[1] = v[2] = 200;
    }
    if (!r3d_set_channel(r, c, v, 1, 1, NULL)) return false;
    r->ch[c].has = false;
    return true;
}

/* Asks only for what the shaders here use, so that phones and older cards
 * are not turned away for features nobody needs. */
static SDL_GPUDevice *make_device(SDL_GPUShaderFormat can, bool anisotropy) {
    const SDL_PropertiesID p = SDL_CreateProperties();
    if (!p) return NULL;
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN,
                           (can & SDL_GPU_SHADERFORMAT_SPIRV) != 0);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN, (can & SDL_GPU_SHADERFORMAT_DXBC) != 0);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, (can & SDL_GPU_SHADERFORMAT_MSL) != 0);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, anisotropy);
    /* Allowed as long as nothing is drawn into an sRGB texture. */
    SDL_SetBooleanProperty(p, SDL_PROP_GPU_DEVICE_CREATE_METAL_ALLOW_MACFAMILY1_BOOLEAN, true);
    SDL_GPUDevice *d = SDL_CreateGPUDeviceWithProperties(p);
    SDL_DestroyProperties(p);
    return d;
}

r3d *r3d_new(char *err, size_t errlen) {
    const SDL_GPUShaderFormat can = sc_formats();
    r3d *r = (r3d *)SDL_calloc(1, sizeof *r);
    if (!r) {
        SDL_strlcpy(err, "Out of memory.", errlen);
        return NULL;
    }
    bool sharp = true; /* anisotropic filtering: some phones and old cards lack it */
    r->dev = make_device(can, true);
    if (!r->dev) {
        sharp = false;
        r->dev = make_device(can, false);
    }
    if (!r->dev && SDL_GetHint(SDL_HINT_GPU_DRIVER)) { /* the 2D view's driver may not do for 3D */
        SDL_ResetHint(SDL_HINT_GPU_DRIVER);
        sharp = true;
        r->dev = make_device(can, true);
    }
    if (!r->dev) {
#if defined(__APPLE__)
        const char *needs = "a Mac or iPhone with Metal";
#elif defined(_WIN32)
        const char *needs = "a graphics card with Direct3D 12 or Vulkan";
#else
        const char *needs = "a graphics card with a Vulkan driver";
#endif
        SDL_snprintf(err, errlen, "The 3D view needs %s. (%s)", needs, SDL_GetError());
        SDL_free(r);
        return NULL;
    }
    r->format = SDL_GetGPUShaderFormats(r->dev) & can;
    r->format = r->format & SDL_GPU_SHADERFORMAT_DXBC  ? SDL_GPU_SHADERFORMAT_DXBC
                : r->format & SDL_GPU_SHADERFORMAT_MSL ? SDL_GPU_SHADERFORMAT_MSL
                                                       : SDL_GPU_SHADERFORMAT_SPIRV;
    r->depth_format = SDL_GPUTextureSupportsFormat(r->dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D,
                                                   SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)
                          ? SDL_GPU_TEXTUREFORMAT_D32_FLOAT
                          : SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    r->samples = SDL_GPUTextureSupportsSampleCount(r->dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                   SDL_GPU_SAMPLECOUNT_4) &&
                         SDL_GPUTextureSupportsSampleCount(r->dev, r->depth_format, SDL_GPU_SAMPLECOUNT_4)
                     ? SDL_GPU_SAMPLECOUNT_4
                     : SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUSamplerCreateInfo si;
    SDL_zero(si);
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    si.enable_anisotropy = sharp;
    si.max_anisotropy = sharp ? 8 : 1;
    si.max_lod = 16;
    r->sampler = SDL_CreateGPUSampler(r->dev, &si);
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.enable_anisotropy = false;
    r->point = SDL_CreateGPUSampler(r->dev, &si);
    bool ok = r->sampler && r->point;
    for (int c = 0; ok && c < IE_CH_COUNT; c++) ok = make_default(r, (ie_channel)c);
    if (!ok) {
        SDL_snprintf(err, errlen, "The 3D view could not start: %s", SDL_GetError());
        r3d_free(r);
        return NULL;
    }
    return r;
}

static void free_targets(r3d *r) {
    if (r->resolved && r->resolved != r->colour) SDL_ReleaseGPUTexture(r->dev, r->resolved);
    if (r->colour) SDL_ReleaseGPUTexture(r->dev, r->colour);
    if (r->depth) SDL_ReleaseGPUTexture(r->dev, r->depth);
    r->colour = r->resolved = r->depth = NULL;
    r->w = r->h = 0;
}

static void free_mesh(r3d *r) {
    if (r->vb) SDL_ReleaseGPUBuffer(r->dev, r->vb);
    if (r->ib) SDL_ReleaseGPUBuffer(r->dev, r->ib);
    SDL_free(r->parts);
    r->vb = r->ib = NULL;
    r->parts = NULL;
    r->part_count = 0;
}

static void free_channel(r3d *r, channel_texture *t) {
    if (t->tex) SDL_ReleaseGPUTexture(r->dev, t->tex);
    for (int k = 1; k < MAX_LEVELS; k++) SDL_free(t->small[k]);
    SDL_zerop(t);
}

void r3d_free(r3d *r) {
    if (!r) return;
    SDL_WaitForGPUIdle(r->dev);
    free_targets(r);
    free_mesh(r);
    for (int c = 0; c < IE_CH_COUNT; c++) free_channel(r, &r->ch[c]);
    if (r->down) SDL_ReleaseGPUTransferBuffer(r->dev, r->down);
    if (r->sampler) SDL_ReleaseGPUSampler(r->dev, r->sampler);
    if (r->point) SDL_ReleaseGPUSampler(r->dev, r->point);
    SDL_DestroyGPUDevice(r->dev);
    SDL_free(r);
}

const char *r3d_driver(const r3d *r) { return SDL_GetGPUDeviceDriver(r->dev); }
bool r3d_lost(const r3d *r) { return r->lost; }

/* ---- uploads ---- */

bool r3d_set_mesh(r3d *r, const ie_mesh *m) {
    const size_t vn = (size_t)m->vert_count * sizeof(ie_vertex), in = (size_t)m->index_count * 4;
    free_mesh(r);
    if (vn + in > 0xFFFFFFFFu) {
        SDL_SetError("The model is too large for the 3D view.");
        return false;
    }
    const SDL_GPUBufferCreateInfo vi = { SDL_GPU_BUFFERUSAGE_VERTEX, (Uint32)vn, 0 },
                                  ii = { SDL_GPU_BUFFERUSAGE_INDEX, (Uint32)in, 0 };
    const SDL_GPUTransferBufferCreateInfo ti = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, (Uint32)(vn + in), 0 };
    r->vb = SDL_CreateGPUBuffer(r->dev, &vi);
    r->ib = SDL_CreateGPUBuffer(r->dev, &ii);
    r->parts = (ie_mesh_part *)SDL_malloc(m->part_count * sizeof *r->parts);
    SDL_GPUTransferBuffer *up = SDL_CreateGPUTransferBuffer(r->dev, &ti);
    uint8_t *p = up ? (uint8_t *)SDL_MapGPUTransferBuffer(r->dev, up, false) : NULL;
    SDL_GPUCommandBuffer *cb = p && r->vb && r->ib && r->parts ? SDL_AcquireGPUCommandBuffer(r->dev) : NULL;
    if (p) {
        SDL_memcpy(p, m->verts, vn);
        SDL_memcpy(p + vn, m->indices, in);
        SDL_UnmapGPUTransferBuffer(r->dev, up);
    }
    bool ok = false;
    if (cb) {
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
        const SDL_GPUTransferBufferLocation a = { up, 0 }, b = { up, (Uint32)vn };
        const SDL_GPUBufferRegion va = { r->vb, 0, (Uint32)vn }, ia = { r->ib, 0, (Uint32)in };
        SDL_UploadToGPUBuffer(cp, &a, &va, false);
        SDL_UploadToGPUBuffer(cp, &b, &ia, false);
        SDL_EndGPUCopyPass(cp);
        ok = SDL_SubmitGPUCommandBuffer(cb);
    }
    if (up) SDL_ReleaseGPUTransferBuffer(r->dev, up);
    if (!ok) {
        fail(r);
        free_mesh(r);
        return false;
    }
    SDL_memcpy(r->parts, m->parts, m->part_count * sizeof *r->parts);
    r->part_count = m->part_count;
    return true;
}

typedef struct level {
    const uint8_t *px;
    int stride;
    ie_mat_rect q;
} level;

/* Copies a rectangle of each level of a texture. */
static bool upload(r3d *r, SDL_GPUTexture *tex, const level *v, int levels) {
    size_t n = 0;
    for (int k = 0; k < levels; k++) n += (size_t)v[k].q.w * (size_t)v[k].q.h * 4;
    const SDL_GPUTransferBufferCreateInfo ti = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, (Uint32)n, 0 };
    SDL_GPUTransferBuffer *up = SDL_CreateGPUTransferBuffer(r->dev, &ti);
    uint8_t *p = up ? (uint8_t *)SDL_MapGPUTransferBuffer(r->dev, up, false) : NULL;
    bool ok = false;
    if (p) {
        for (int k = 0; k < levels; k++) {
            const ie_mat_rect *q = &v[k].q;
            const size_t row = (size_t)q->w * 4;
            for (int y = 0; y < q->h; y++, p += row)
                SDL_memcpy(p, v[k].px + ((size_t)(q->y + y) * (size_t)v[k].stride + (size_t)q->x) * 4, row);
        }
        SDL_UnmapGPUTransferBuffer(r->dev, up);
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(r->dev);
        if (cb) {
            SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
            Uint32 at = 0;
            for (int k = 0; k < levels; k++) {
                const ie_mat_rect *q = &v[k].q;
                const SDL_GPUTextureTransferInfo from = { up, at, (Uint32)q->w, (Uint32)q->h };
                SDL_GPUTextureRegion to;
                SDL_zero(to);
                to.texture = tex;
                to.mip_level = (Uint32)k;
                to.x = (Uint32)q->x;
                to.y = (Uint32)q->y;
                to.w = (Uint32)q->w;
                to.h = (Uint32)q->h;
                to.d = 1;
                SDL_UploadToGPUTexture(cp, &from, &to, false);
                at += (Uint32)q->w * (Uint32)q->h * 4;
            }
            SDL_EndGPUCopyPass(cp);
            ok = SDL_SubmitGPUCommandBuffer(cb);
        }
    }
    if (up) SDL_ReleaseGPUTransferBuffer(r->dev, up);
    return ok || fail(r);
}

/* Redoes the part of the next smaller level (dw x dh) that rectangle q of a level (w x h)
 * covers, and returns that part. The last pixel of an odd side takes in three. */
static ie_mat_rect halve(const uint8_t *src, int w, int h, const ie_mat_rect *q, uint8_t *dst, int dw, int dh,
                         bool colour) {
    const float *lin = ie_srgb8_to_linear_table();
    const uint8_t *enc = ie_linear_to_srgb8_table();
    const int x0 = SDL_min(q->x / 2, dw - 1), x1 = SDL_min((q->x + q->w - 1) / 2, dw - 1);
    const int y0 = SDL_min(q->y / 2, dh - 1), y1 = SDL_min((q->y + q->h - 1) / 2, dh - 1);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            const int ex = x == dw - 1 ? w : x * 2 + 2, ey = y == dh - 1 ? h : y * 2 + 2;
            uint8_t *d = dst + ((size_t)y * (size_t)dw + (size_t)x) * 4;
            float light[3] = { 0, 0, 0 };
            int sum[4] = { 0, 0, 0, 0 }, n = 0;
            for (int sy = y * 2; sy < ey; sy++)
                for (int sx = x * 2; sx < ex; sx++, n++) {
                    const uint8_t *s = src + ((size_t)sy * (size_t)w + (size_t)sx) * 4;
                    for (int c = 0; c < 4; c++) sum[c] += s[c];
                    if (colour)
                        for (int c = 0; c < 3; c++) light[c] += lin[s[c]];
                }
            for (int c = 0; c < 4; c++) d[c] = (uint8_t)((sum[c] + n / 2) / n);
            if (colour)
                for (int c = 0; c < 3; c++) d[c] = enc[(int)(light[c] / (float)n * 65535.0f + 0.5f)];
        }
    const ie_mat_rect out = { x0, y0, x1 - x0 + 1, y1 - y0 + 1 };
    return out;
}

bool r3d_set_channel(r3d *r, ie_channel ch, const uint8_t *px, int w, int h, const ie_mat_rect *dirty) {
    channel_texture *t = &r->ch[ch];
    if (!px) return !t->has || make_default(r, ch);
    if (w > MAX_TEXTURE || h > MAX_TEXTURE) {
        SDL_SetError("The texture is too large.");
        return false;
    }
    ie_mat_rect all = { 0, 0, w, h };
    if (!t->tex || t->w != w || t->h != h) {
        free_channel(r, t);
        SDL_GPUTextureCreateInfo ci;
        SDL_zero(ci);
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = ie_channel_is_colour(ch) ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
                                             : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = (Uint32)w;
        ci.height = (Uint32)h;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        for (int s = SDL_max(w, h); s > 1; s >>= 1) ci.num_levels++;
        for (Uint32 k = 1; k < ci.num_levels; k++) {
            t->small[k] = (uint8_t *)SDL_malloc((size_t)SDL_max(w >> k, 1) * (size_t)SDL_max(h >> k, 1) * 4);
            if (!t->small[k]) {
                free_channel(r, t);
                return false;
            }
        }
        t->tex = SDL_CreateGPUTexture(r->dev, &ci);
        t->levels = (int)ci.num_levels;
        t->w = w;
        t->h = h;
        if (!t->tex) return fail(r);
        dirty = NULL;
    }
    t->has = true;
    /* The smaller levels are made here and not by SDL_GenerateMipmapsForGPUTexture,
     * which left them empty with Direct3D 12 under Wine. */
    level v[MAX_LEVELS];
    v[0].px = px;
    v[0].stride = w;
    v[0].q = dirty ? *dirty : all;
    for (int k = 1; k < t->levels; k++) {
        const int dw = SDL_max(w >> k, 1), dh = SDL_max(h >> k, 1);
        v[k].q = halve(v[k - 1].px, v[k - 1].stride, SDL_max(h >> (k - 1), 1), &v[k - 1].q, t->small[k], dw, dh,
                       ie_channel_is_colour(ch));
        v[k].px = t->small[k];
        v[k].stride = dw;
    }
    return upload(r, t->tex, v, t->levels);
}

/* ---- shaders ---- */

r3d_code *r3d_compile(const r3d *r, const ie_shader *s, char *messages, size_t len) {
    r3d_code *c = (r3d_code *)SDL_calloc(1, sizeof *c);
    if (!c) return NULL;
    c->kind = s->kind;
    if (sc_compile(s->code, false, r->format, &c->fs, messages, len)) {
        char second[2048];
        if (sc_compile(s->code, true, r->format, &c->vs, second, sizeof second)) return c;
        SDL_strlcpy(messages, second, len);
    }
    r3d_code_free(c);
    return NULL;
}

void r3d_code_free(r3d_code *c) {
    if (!c) return;
    sc_blob_free(&c->vs);
    sc_blob_free(&c->fs);
    SDL_free(c);
}

static SDL_GPUShader *shader(r3d *r, const sc_blob *b, bool vertex) {
    SDL_GPUShaderCreateInfo i;
    SDL_zero(i);
    i.code = (const Uint8 *)b->data;
    i.code_size = b->size;
    i.entrypoint = sc_entry(r->format);
    i.format = r->format;
    i.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    i.num_samplers = vertex ? 0 : IE_CH_COUNT;
    i.num_uniform_buffers = 2;
    return SDL_CreateGPUShader(r->dev, &i);
}

r3d_program *r3d_program_new(r3d *r, const r3d_code *c) {
    r3d_program *p = (r3d_program *)SDL_calloc(1, sizeof *p);
    SDL_GPUShader *vs = shader(r, &c->vs, true), *fs = shader(r, &c->fs, false);
    if (p && vs && fs) {
        const SDL_GPUVertexBufferDescription vb = { 0, sizeof(ie_vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
        const SDL_GPUVertexAttribute at[4] = {
            { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(ie_vertex, pos) },
            { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(ie_vertex, normal) },
            { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(ie_vertex, tangent) },
            { 3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(ie_vertex, uv) }
        };
        SDL_GPUColorTargetDescription ct;
        SDL_zero(ct);
        ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        SDL_GPUGraphicsPipelineCreateInfo i;
        SDL_zero(i);
        i.vertex_shader = vs;
        i.fragment_shader = fs;
        i.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        i.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        i.rasterizer_state.enable_depth_clip = true;
        i.target_info.color_target_descriptions = &ct;
        i.target_info.num_color_targets = 1;
        p->kind = c->kind;
        if (c->kind == IE_SHADER_SURFACE) {
            i.vertex_input_state.vertex_buffer_descriptions = &vb;
            i.vertex_input_state.num_vertex_buffers = 1;
            i.vertex_input_state.vertex_attributes = at;
            i.vertex_input_state.num_vertex_attributes = 4;
            i.multisample_state.sample_count = r->samples;
            i.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
            i.depth_stencil_state.enable_depth_test = i.depth_stencil_state.enable_depth_write = true;
            i.target_info.has_depth_stencil_target = true;
            i.target_info.depth_stencil_format = r->depth_format;
        }
        p->fill = SDL_CreateGPUGraphicsPipeline(r->dev, &i);
        if (p->fill && c->kind == IE_SHADER_SURFACE) {
            i.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
            p->lines = SDL_CreateGPUGraphicsPipeline(r->dev, &i); /* optional */
        }
    }
    if (vs) SDL_ReleaseGPUShader(r->dev, vs);
    if (fs) SDL_ReleaseGPUShader(r->dev, fs);
    if (p && p->fill) return p;
    fail(r);
    SDL_free(p);
    return NULL;
}

void r3d_program_free(r3d *r, r3d_program *p) {
    if (!p) return;
    if (p->fill) SDL_ReleaseGPUGraphicsPipeline(r->dev, p->fill);
    if (p->lines) SDL_ReleaseGPUGraphicsPipeline(r->dev, p->lines);
    SDL_free(p);
}

/* ---- camera ---- */

typedef struct axes {
    float right[3], up[3], back[3];
} axes;

static void norm3(float *v) {
    const float l = SDL_sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; i++) v[i] = l > 0 ? v[i] / l : 0;
}
static void cross3(float *o, const float *a, const float *b) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

static axes camera_axes(const r3d_scene *s) {
    axes a;
    const float up[3] = { 0, 1, 0 };
    for (int i = 0; i < 3; i++) a.back[i] = s->eye[i] - s->target[i];
    norm3(a.back);
    cross3(a.right, up, a.back);
    norm3(a.right);
    cross3(a.up, a.back, a.right);
    return a;
}

/* Column-major, depth 0..1, camera looks along -z. */
static void view_projection(const r3d_scene *s, float *m) {
    const axes a = camera_axes(s);
    const float f = 1.0f / SDL_tanf(s->fov * 0.5f), asp = (float)s->width / (float)s->height;
    const float zr = s->far_z / (s->near_z - s->far_z);
    const float *row[3] = { a.right, a.up, a.back };
    float v[3][4];
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) v[i][k] = row[i][k];
        v[i][3] = -(row[i][0] * s->eye[0] + row[i][1] * s->eye[1] + row[i][2] * s->eye[2]);
    }
    for (int k = 0; k < 4; k++) {
        m[k * 4 + 0] = v[0][k] * f / asp;
        m[k * 4 + 1] = v[1][k] * f;
        m[k * 4 + 2] = v[2][k] * zr + (k == 3 ? s->near_z * zr : 0);
        m[k * 4 + 3] = -v[2][k];
    }
}

void r3d_ray(const r3d_scene *s, float x, float y, float org[3], float dir[3]) {
    const axes a = camera_axes(s);
    const float t = SDL_tanf(s->fov * 0.5f), asp = (float)s->width / (float)s->height;
    const float px = (2.0f * x / (float)s->width - 1.0f) * t * asp, py = (1.0f - 2.0f * y / (float)s->height) * t;
    for (int i = 0; i < 3; i++) {
        org[i] = s->eye[i];
        dir[i] = a.right[i] * px + a.up[i] * py - a.back[i];
    }
    norm3(dir);
}

/* ---- drawing ---- */

static bool need_download(r3d *r, size_t n) {
    if (r->down && r->down_size >= n) return true;
    if (r->down) SDL_ReleaseGPUTransferBuffer(r->dev, r->down);
    const SDL_GPUTransferBufferCreateInfo ti = { SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, (Uint32)n, 0 };
    r->down = SDL_CreateGPUTransferBuffer(r->dev, &ti);
    r->down_size = r->down ? (Uint32)n : 0;
    return r->down != NULL;
}

static SDL_GPUTexture *target(r3d *r, int w, int h, SDL_GPUTextureFormat f, SDL_GPUTextureUsageFlags usage,
                              SDL_GPUSampleCount n) {
    SDL_GPUTextureCreateInfo ci;
    SDL_zero(ci);
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = f;
    ci.usage = usage;
    ci.sample_count = n;
    ci.width = (Uint32)w;
    ci.height = (Uint32)h;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    return SDL_CreateGPUTexture(r->dev, &ci);
}

static bool need_targets(r3d *r, int w, int h) {
    if (r->colour && r->w == w && r->h == h) return true;
    free_targets(r);
    const bool ms = r->samples != SDL_GPU_SAMPLECOUNT_1;
    r->colour = target(r, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, r->samples);
    r->resolved = ms ? target(r, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET,
                              SDL_GPU_SAMPLECOUNT_1)
                     : r->colour;
    r->depth = target(r, w, h, r->depth_format, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, r->samples);
    if (!r->colour || !r->resolved || !r->depth) {
        free_targets(r);
        return false;
    }
    r->w = w;
    r->h = h;
    return true;
}

static void bind_textures(r3d *r, SDL_GPURenderPass *rp, SDL_GPUTexture *source) {
    SDL_GPUTextureSamplerBinding b[IE_CH_COUNT];
    for (int c = 0; c < IE_CH_COUNT; c++) {
        b[c].texture = r->ch[c].tex;
        b[c].sampler = r->sampler;
    }
    if (source) {
        b[0].texture = source;
        b[0].sampler = r->point;
    }
    SDL_BindGPUFragmentSamplers(rp, 0, b, IE_CH_COUNT);
}

static void push(SDL_GPUCommandBuffer *cb, const frame_constants *f, float constants[IE_SHADER_MAX_PARAMS][4]) {
    const Uint32 n = IE_SHADER_MAX_PARAMS * 4 * sizeof(float);
    SDL_PushGPUVertexUniformData(cb, 0, f, sizeof *f);
    SDL_PushGPUVertexUniformData(cb, 1, constants, n);
    SDL_PushGPUFragmentUniformData(cb, 0, f, sizeof *f);
    SDL_PushGPUFragmentUniformData(cb, 1, constants, n);
}

/* Submit, wait, and copy w x h pixels out of the download buffer. */
static bool finish(r3d *r, SDL_GPUCommandBuffer *cb, uint8_t *out, int w, int h, int stride) {
    SDL_GPUFence *f = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
    if (!f) return fail(r);
    bool ok = SDL_WaitForGPUFences(r->dev, true, &f, 1);
    SDL_ReleaseGPUFence(r->dev, f);
    const uint8_t *p = ok ? (const uint8_t *)SDL_MapGPUTransferBuffer(r->dev, r->down, false) : NULL;
    if (!p) return fail(r);
    for (int y = 0; y < h; y++)
        SDL_memcpy(out + (size_t)y * (size_t)stride * 4, p + (size_t)y * (size_t)w * 4, (size_t)w * 4);
    SDL_UnmapGPUTransferBuffer(r->dev, r->down);
    return true;
}

static void download(r3d *r, SDL_GPUCommandBuffer *cb, SDL_GPUTexture *tex, int w, int h) {
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTextureRegion from;
    SDL_zero(from);
    from.texture = tex;
    from.w = (Uint32)w;
    from.h = (Uint32)h;
    from.d = 1;
    const SDL_GPUTextureTransferInfo to = { r->down, 0, (Uint32)w, (Uint32)h };
    SDL_DownloadFromGPUTexture(cp, &from, &to);
    SDL_EndGPUCopyPass(cp);
}

bool r3d_draw(r3d *r, const r3d_program *p, r3d_scene *s, uint8_t *rgba) {
    if (r->lost || p->kind != IE_SHADER_SURFACE || s->width < 1 || s->height < 1) return false;
    if (!need_targets(r, s->width, s->height) || !need_download(r, (size_t)s->width * (size_t)s->height * 4))
        return fail(r);
    frame_constants f;
    SDL_zero(f);
    view_projection(s, f.view_projection);
    for (int i = 0; i < 3; i++) {
        f.camera[i] = s->eye[i];
        f.light[i] = s->light[i];
        f.light_colour[i] = s->light_colour[i];
    }
    norm3(f.light);
    f.time = s->time;
    f.light_strength = s->light_strength;
    f.environment = s->environment;
    f.options[0] = s->height_strength;
    f.options[1] = s->repeat;
    f.options[2] = s->exposure;
    f.options[3] = s->environment_turn;
    f.mode[0] = (float)s->view;
    f.mode[1] = r->ch[IE_CH_HEIGHT].has ? 1.0f : 0.0f;
    f.mode[2] = s->cutout ? 1.0f : 0.0f;
    int tw = 1, th = 1;
    for (int c = IE_CH_COUNT - 1; c >= 0; c--)
        if (r->ch[c].has) {
            tw = r->ch[c].w;
            th = r->ch[c].h;
        }
    f.texture_size[0] = (float)tw;
    f.texture_size[1] = (float)th;
    f.texture_size[2] = 1.0f / (float)tw;
    f.texture_size[3] = 1.0f / (float)th;

    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(r->dev);
    if (!cb) return fail(r);
    SDL_GPUColorTargetInfo ct;
    SDL_zero(ct);
    ct.texture = r->colour;
    ct.clear_color.r = s->background[0];
    ct.clear_color.g = s->background[1];
    ct.clear_color.b = s->background[2];
    ct.clear_color.a = 1.0f;
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = r->resolved != r->colour ? SDL_GPU_STOREOP_RESOLVE : SDL_GPU_STOREOP_STORE;
    if (r->resolved != r->colour) ct.resolve_texture = r->resolved;
    SDL_GPUDepthStencilTargetInfo dt;
    SDL_zero(dt);
    dt.texture = r->depth;
    dt.clear_depth = 1.0f;
    dt.load_op = SDL_GPU_LOADOP_CLEAR;
    dt.store_op = SDL_GPU_STOREOP_DONT_CARE;
    dt.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    dt.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cb, &ct, 1, &dt);
    if (r->vb && r->ib) {
        const SDL_GPUBufferBinding vb = { r->vb, 0 }, ib = { r->ib, 0 };
        SDL_BindGPUGraphicsPipeline(rp, s->wireframe && p->lines ? p->lines : p->fill);
        SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
        SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        bind_textures(r, rp, NULL);
        push(cb, &f, s->constants);
        for (uint32_t i = 0; i < r->part_count; i++)
            if (i >= 64 || !(s->hidden_parts >> i & 1))
                SDL_DrawGPUIndexedPrimitives(rp, r->parts[i].count, 1, r->parts[i].first, 0, 0);
    }
    SDL_EndGPURenderPass(rp);
    download(r, cb, r->resolved, s->width, s->height);
    return finish(r, cb, rgba, s->width, s->height, s->width);
}

bool r3d_run_image(r3d *r, const r3d_program *p, const uint8_t *src, int w, int h, bool colour, float time,
                   float constants[IE_SHADER_MAX_PARAMS][4], uint8_t *out) {
    if (r->lost || p->kind != IE_SHADER_IMAGE) return false;
    if (w > MAX_TEXTURE || h > MAX_TEXTURE) {
        SDL_SetError("Image shaders work on images up to %d pixels on a side.", MAX_TEXTURE);
        return false;
    }
    SDL_GPUTexture *in = target(r, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                SDL_GPU_SAMPLECOUNT_1);
    SDL_GPUTexture *to = target(r, PIECE, PIECE, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, SDL_GPU_SAMPLECOUNT_1);
    const level whole = { src, w, { 0, 0, w, h } };
    bool ok = in && to && need_download(r, (size_t)PIECE * PIECE * 4) && upload(r, in, &whole, 1);
    for (int y = 0; ok && y < h; y += PIECE) {
        for (int x = 0; ok && x < w; x += PIECE) {
            frame_constants f;
            SDL_zero(f);
            f.time = time;
            f.environment = f.options[1] = f.options[2] = 1.0f;
            f.mode[3] = colour ? 1.0f : 0.0f;
            f.mode[1] = r->ch[IE_CH_HEIGHT].has ? 1.0f : 0.0f;
            f.texture_size[0] = (float)w;
            f.texture_size[1] = (float)h;
            f.texture_size[2] = 1.0f / (float)w;
            f.texture_size[3] = 1.0f / (float)h;
            f.region[0] = (float)x / (float)w;
            f.region[1] = (float)y / (float)h;
            f.region[2] = (float)PIECE / (float)w;
            f.region[3] = (float)PIECE / (float)h;
            SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(r->dev);
            if (!cb) {
                ok = false;
                break;
            }
            SDL_GPUColorTargetInfo ct;
            SDL_zero(ct);
            ct.texture = to;
            ct.load_op = SDL_GPU_LOADOP_CLEAR;
            ct.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cb, &ct, 1, NULL);
            SDL_BindGPUGraphicsPipeline(rp, p->fill);
            bind_textures(r, rp, in);
            push(cb, &f, constants);
            SDL_DrawGPUPrimitives(rp, 3, 1, 0, 0);
            SDL_EndGPURenderPass(rp);
            const int cw = SDL_min(PIECE, w - x), ch = SDL_min(PIECE, h - y);
            download(r, cb, to, cw, ch);
            ok = finish(r, cb, out + ((size_t)y * (size_t)w + (size_t)x) * 4, cw, ch, w);
        }
    }
    if (in) SDL_ReleaseGPUTexture(r->dev, in);
    if (to) SDL_ReleaseGPUTexture(r->dev, to);
    return ok || fail(r);
}
