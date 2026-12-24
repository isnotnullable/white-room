/* SPDX-License-Identifier: MIT */
/* Both compilers are COM-style libraries that are loaded when first needed.
 * The few interfaces used are declared here, from Microsoft's public
 * documentation of D3DCompile and dxcapi.h (NCSA licence). */
#include "shader_compile.h"

#include <stdint.h>
#include <wchar.h>

#ifdef _WIN32
#  define SC_CALL __stdcall
#else
#  define SC_CALL
#endif

typedef int32_t sc_result;             /* HRESULT */
struct sc_guid { uint32_t a; uint16_t b, c; uint8_t d[8]; };

struct sc_unknown {
    virtual sc_result SC_CALL QueryInterface(const sc_guid &id, void **out) = 0;
#ifdef _WIN32
    virtual unsigned long SC_CALL AddRef() = 0;
    virtual unsigned long SC_CALL Release() = 0;
#else
    virtual uint32_t AddRef() = 0;
    virtual uint32_t Release() = 0;
#endif
};
struct sc_com_blob : sc_unknown {      /* ID3DBlob and IDxcBlob are the same */
    virtual void  *SC_CALL GetBufferPointer() = 0;
    virtual size_t SC_CALL GetBufferSize() = 0;
};

static void copy_text(char *dst, size_t cap, sc_com_blob *b) {
    if (!b || !cap) return;
    const size_t n = SDL_min(b->GetBufferSize(), cap - 1);
    if (n) SDL_memcpy(dst, b->GetBufferPointer(), n);
    dst[n] = 0;
}

static bool take(sc_blob *out, sc_com_blob *b) {
    out->size = b->GetBufferSize();
    out->data = SDL_malloc(out->size ? out->size : 1);
    if (out->data) SDL_memcpy(out->data, b->GetBufferPointer(), out->size);
    return out->data != NULL;
}

void sc_blob_free(sc_blob *b) { SDL_free(b->data); b->data = NULL; b->size = 0; }

/* ---- d3dcompiler_47.dll ---- */

#ifdef _WIN32
struct d3d_macro { const char *name, *value; };
typedef sc_result (SC_CALL *d3d_compile_fn)(const void *src, size_t len, const char *name, const d3d_macro *defines,
    void *include, const char *entry, const char *target, unsigned flags1, unsigned flags2, sc_com_blob **code, sc_com_blob **errors);

static d3d_compile_fn d3d_compile(void) {
    static d3d_compile_fn fn;
    static bool tried;
    if (!tried) {
        tried = true;
        SDL_SharedObject *lib = SDL_LoadObject("d3dcompiler_47.dll");
        if (lib) fn = (d3d_compile_fn)SDL_LoadFunction(lib, "D3DCompile");
    }
    return fn;
}

static bool compile_dxbc(const char *hlsl, bool vertex, sc_blob *out, char *msg, size_t msg_len) {
    const d3d_macro defines[] = { { vertex ? "IE_STAGE_VERTEX" : "IE_STAGE_FRAGMENT", "1" }, { NULL, NULL } };
    sc_com_blob *code = NULL, *errors = NULL;
    const sc_result r = d3d_compile()(hlsl, SDL_strlen(hlsl), "editor", defines, NULL, "main", vertex ? "vs_5_1" : "ps_5_1", 0, 0, &code, &errors);
    copy_text(msg, msg_len, errors);
    const bool ok = r >= 0 && code && take(out, code);
    if (code) code->Release();
    if (errors) errors->Release();
    return ok;
}
#endif

/* ---- dxcompiler ---- */

struct dxc_buffer { const void *ptr; size_t size; uint32_t encoding; };
struct dxc_result : sc_unknown {       /* IDxcOperationResult */
    virtual sc_result SC_CALL GetStatus(sc_result *status) = 0;
    virtual sc_result SC_CALL GetResult(sc_com_blob **out) = 0;
    virtual sc_result SC_CALL GetErrorBuffer(sc_com_blob **out) = 0;
};
struct dxc_compiler : sc_unknown {     /* IDxcCompiler3 */
    virtual sc_result SC_CALL Compile(const dxc_buffer *src, const wchar_t **args, uint32_t arg_count, void *include,
                                      const sc_guid &id, void **out) = 0;
};
typedef sc_result (SC_CALL *dxc_create_fn)(const sc_guid &cls, const sc_guid &id, void **out);

static const sc_guid CLS_COMPILER = { 0x73e22d93, 0xe6ce, 0x47f3, { 0xb5, 0xbf, 0xf0, 0x66, 0x4f, 0x39, 0xc1, 0xb0 } };
static const sc_guid ID_COMPILER3 = { 0x228B4687, 0x5A6A, 0x4730, { 0x90, 0x0C, 0x97, 0x02, 0xB2, 0x20, 0x3F, 0x54 } };
static const sc_guid ID_OPERATION = { 0xCEDB484A, 0xD4E9, 0x445A, { 0xB9, 0x91, 0xCA, 0x21, 0xCA, 0x15, 0x7D, 0xC2 } };

static dxc_create_fn dxc_create(void) {
    static dxc_create_fn fn;
    static bool tried;
    if (tried) return fn;
    tried = true;
#if defined(_WIN32)
    const char *name = "dxcompiler.dll";
#elif defined(__APPLE__)
    const char *name = NULL;           /* Metal would need a second translation step */
#else
    const char *name = "libdxcompiler.so";
#endif
    if (!name) return NULL;
    char path[1024];
    const char *base = SDL_GetBasePath();
    SDL_SharedObject *lib = NULL;
    if (base) { SDL_snprintf(path, sizeof path, "%s%s", base, name); lib = SDL_LoadObject(path); }
    if (!lib) lib = SDL_LoadObject(name);
#if defined(__linux__)
    if (!lib) lib = SDL_LoadObject("/usr/lib/dxc/libdxcompiler.so");      /* Debian and Ubuntu, package dxc */
#endif
    if (lib) fn = (dxc_create_fn)SDL_LoadFunction(lib, "DxcCreateInstance");
    return fn;
}

static bool compile_spirv(const char *hlsl, bool vertex, sc_blob *out, char *msg, size_t msg_len) {
    dxc_compiler *c = NULL;
    if (dxc_create()(CLS_COMPILER, ID_COMPILER3, (void **)&c) < 0 || !c) { SDL_strlcpy(msg, "The shader compiler did not start.", msg_len); return false; }
    const wchar_t *args[] = { L"editor", L"-E", L"main", L"-T", vertex ? L"vs_6_0" : L"ps_6_0", L"-spirv", L"-O3",
                              vertex ? L"-DIE_STAGE_VERTEX=1" : L"-DIE_STAGE_FRAGMENT=1" };
    const dxc_buffer src = { hlsl, SDL_strlen(hlsl), 65001 };      /* UTF-8 */
    dxc_result *r = NULL;
    bool ok = false;
    if (c->Compile(&src, args, SDL_arraysize(args), NULL, ID_OPERATION, (void **)&r) >= 0 && r) {
        sc_result status = -1;
        sc_com_blob *code = NULL, *errors = NULL;
        r->GetErrorBuffer(&errors);
        copy_text(msg, msg_len, errors);
        if (r->GetStatus(&status) >= 0 && status >= 0 && r->GetResult(&code) >= 0 && code) ok = take(out, code);
        if (code) code->Release();
        if (errors) errors->Release();
        r->Release();
    }
    c->Release();
    return ok;
}

/* ---- both ---- */

SDL_GPUShaderFormat sc_formats(void) {
    SDL_GPUShaderFormat f = 0;
#ifdef _WIN32
    if (d3d_compile()) f |= SDL_GPU_SHADERFORMAT_DXBC;
#endif
    if (dxc_create()) f |= SDL_GPU_SHADERFORMAT_SPIRV;
    return f;
}

bool sc_compile(const char *hlsl, bool vertex, SDL_GPUShaderFormat format, sc_blob *out, char *msg, size_t msg_len) {
    out->data = NULL;
    out->size = 0;
    if (msg_len) msg[0] = 0;
#ifdef _WIN32
    if (format == SDL_GPU_SHADERFORMAT_DXBC && d3d_compile()) return compile_dxbc(hlsl, vertex, out, msg, msg_len);
#endif
    if (format == SDL_GPU_SHADERFORMAT_SPIRV && dxc_create()) return compile_spirv(hlsl, vertex, out, msg, msg_len);
    SDL_strlcpy(msg, "There is no shader compiler on this computer.", msg_len);
    return false;
}
