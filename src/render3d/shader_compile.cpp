/* SPDX-License-Identifier: MIT */
/* Sources: Microsoft's public documentation of D3DCompile, and the public
 * headers of glslang. */
#include "shader_compile.h"

#include <stdint.h>
#include <stdlib.h>
#include <vector>

#include "SPIRV/GlslangToSpv.h"
#include "glslang/Public/ResourceLimits.h"
#include "glslang/Public/ShaderLang.h"
#ifdef __APPLE__
#  include "spirv_msl.h"
#endif

void sc_blob_free(sc_blob *b) {
    SDL_free(b->data);
    b->data = NULL;
    b->size = 0;
}

/* ---- d3dcompiler_47.dll ---- */

#ifdef _WIN32
/* A COM-style library, loaded when first needed. The few interfaces used are
 * declared here. */
#  define SC_CALL __stdcall
typedef int32_t sc_result; /* HRESULT */
struct sc_guid {
    uint32_t a;
    uint16_t b, c;
    uint8_t d[8];
};

struct sc_unknown {
    virtual sc_result SC_CALL QueryInterface(const sc_guid &id, void **out) = 0;
    virtual unsigned long SC_CALL AddRef() = 0;
    virtual unsigned long SC_CALL Release() = 0;
};
struct sc_com_blob : sc_unknown { /* ID3DBlob */
    virtual void *SC_CALL GetBufferPointer() = 0;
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

struct d3d_macro {
    const char *name, *value;
};
typedef sc_result(SC_CALL *d3d_compile_fn)(const void *src, size_t len, const char *name, const d3d_macro *defines,
                                           void *include, const char *entry, const char *target, unsigned flags1,
                                           unsigned flags2, sc_com_blob **code, sc_com_blob **errors);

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
    const sc_result r = d3d_compile()(hlsl, SDL_strlen(hlsl), "editor", defines, NULL, "main",
                                      vertex ? "vs_5_1" : "ps_5_1", 0, 0, &code, &errors);
    copy_text(msg, msg_len, errors);
    const bool ok = r >= 0 && code && take(out, code);
    if (code) code->Release();
    if (errors) errors->Release();
    return ok;
}
#endif

/* ---- glslang ---- */

static bool compile_spirv(const char *hlsl, bool vertex, std::vector<uint32_t> *out, char *msg, size_t msg_len) {
    static const bool started = glslang::InitializeProcess();
    if (!started) {
        SDL_strlcpy(msg, "The shader compiler did not start.", msg_len);
        return false;
    }
    const EShLanguage stage = vertex ? EShLangVertex : EShLangFragment;
    const EShMessages rules = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules | EShMsgReadHlsl);
    glslang::TShader sh(stage);
    glslang::TProgram pr; /* must go before the shader does */
    const char *name = "editor";
    sh.setStringsWithLengthsAndNames(&hlsl, NULL, &name, 1);
    sh.setPreamble(vertex ? "#define IE_STAGE_VERTEX 1\n" : "#define IE_STAGE_FRAGMENT 1\n");
    sh.setEnvInput(glslang::EShSourceHlsl, stage, glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    sh.setEntryPoint("main");
    sh.setSourceEntryPoint("main");
    const bool parsed = sh.parse(GetDefaultResources(), 100, false, rules);
    SDL_strlcpy(msg, sh.getInfoLog(), msg_len);
    if (!parsed) return false;
    pr.addShader(&sh);
    if (!pr.link(rules)) {
        SDL_strlcpy(msg, pr.getInfoLog(), msg_len);
        return false;
    }
    glslang::GlslangToSpv(*pr.getIntermediate(stage), *out);
    if (!out->empty()) return true;
    SDL_strlcpy(msg, "The shader compiler made no code.", msg_len);
    return false;
}

static bool give(sc_blob *out, const void *data, size_t size) {
    out->data = SDL_malloc(size);
    if (!out->data) return false;
    SDL_memcpy(out->data, data, size);
    out->size = size;
    return true;
}

/* ---- both ---- */

SDL_GPUShaderFormat sc_formats(void) {
#if defined(__APPLE__)
    return SDL_GPU_SHADERFORMAT_MSL;
#elif defined(_WIN32)
    return SDL_GPU_SHADERFORMAT_SPIRV | (d3d_compile() ? SDL_GPU_SHADERFORMAT_DXBC : 0);
#else
    return SDL_GPU_SHADERFORMAT_SPIRV;
#endif
}

const char *sc_entry(SDL_GPUShaderFormat format) { return format == SDL_GPU_SHADERFORMAT_MSL ? "main0" : "main"; }

bool sc_compile(const char *hlsl, bool vertex, SDL_GPUShaderFormat format, sc_blob *out, char *msg, size_t msg_len) {
    out->data = NULL;
    out->size = 0;
    if (msg_len) msg[0] = 0;
#ifdef _WIN32
    if (format == SDL_GPU_SHADERFORMAT_DXBC && d3d_compile()) return compile_dxbc(hlsl, vertex, out, msg, msg_len);
#endif
    std::vector<uint32_t> code;
    if (format == SDL_GPU_SHADERFORMAT_SPIRV)
        return compile_spirv(hlsl, vertex, &code, msg, msg_len) && give(out, code.data(), code.size() * 4);
#ifdef __APPLE__
    if (format == SDL_GPU_SHADERFORMAT_MSL) {
        if (!compile_spirv(hlsl, vertex, &code, msg, msg_len)) return false;
        char *text = spirv_to_msl(code.data(), code.size(), msg, msg_len);
        const bool ok = text && give(out, text, SDL_strlen(text) + 1); /* SDL reads it as a string */
        free(text);
        return ok;
    }
#endif
    SDL_strlcpy(msg, "There is no shader compiler for this graphics system.", msg_len);
    return false;
}
