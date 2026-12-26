/* SPDX-License-Identifier: MIT */
/* Source: the SPIRV-Cross interface, and the resource numbering in SDL_gpu.h. */
#include "spirv_msl.h"

#include <exception>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spirv_msl.hpp"

namespace sc = SPIRV_CROSS_NAMESPACE;

char *spirv_to_msl(const uint32_t *words, size_t count, char *err, size_t errlen) {
    if (errlen) err[0] = 0;
    try {
        sc::CompilerMSL c(words, count);
        sc::CompilerMSL::Options o = c.get_msl_options();
        o.set_msl_version(2, 1);
#if defined(IE_MSL_IOS)
        o.platform = sc::CompilerMSL::Options::iOS;
#else
        o.platform = sc::CompilerMSL::Options::macOS;
#endif
        c.set_msl_options(o);
        /* Every number equals the binding: buffers from cbuffer registers, and a
         * texture and its sampler from the t and s registers of the same number. */
        const sc::ShaderResources all = c.get_shader_resources();
        const auto keep = [&](const sc::SmallVector<sc::Resource> &list) {
            for (const sc::Resource &r : list) {
                sc::MSLResourceBinding b;
                b.stage = c.get_execution_model();
                b.desc_set = c.get_decoration(r.id, spv::DecorationDescriptorSet);
                b.binding = c.get_decoration(r.id, spv::DecorationBinding);
                b.msl_buffer = b.msl_texture = b.msl_sampler = b.binding;
                c.add_msl_resource_binding(b);
            }
        };
        keep(all.uniform_buffers);
        keep(all.separate_images);
        keep(all.separate_samplers);
        const std::string text = c.compile();
        char *out = (char *)malloc(text.size() + 1);
        if (!out) {
            snprintf(err, errlen, "Out of memory.");
            return NULL;
        }
        memcpy(out, text.c_str(), text.size() + 1);
        return out;
    } catch (const std::exception &e) {
        snprintf(err, errlen, "The shader could not be translated for Metal: %s", e.what());
        return NULL;
    }
}
