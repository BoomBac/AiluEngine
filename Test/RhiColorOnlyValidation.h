#pragma once

#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/AssetSystem.h"
#include "RHI/Device.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/RenderConstants.h"
#include "Render/Shader.h"
#include "RhiBaselineValidation.h"
#include <array>
#include <fstream>
#include <set>

namespace Ailu::Tests
{
    inline void RunColorOnlyValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        app.SetMultiThreadRendering(false);
        struct RestoreCompilationMode
        {
            bool _asynchronous;
            ~RestoreCompilationMode() { g_engine_config._enable_async_pso_compilation = _asynchronous; }
        } restore{g_engine_config._enable_async_pso_compilation};
        g_engine_config._enable_async_pso_compilation = false;
        const auto drain = [&] { context.EndFrame(); context.WaitForGpu(); };
        drain();
        std::ofstream observations(directory / "color-only.csv");
        observations << "case,check,result\n";
        u32 checks = 0, color_pipelines = 0, depth_pipelines = 0, depth_rejections = 0;
        const auto check = [&](bool condition, const String &name)
        {
            observations << name << ',' << ++checks << ',' << (condition ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(condition, name.c_str());
        };
        struct ShaderCase
        {
            const char *_file;
            const char *_pass;
            const char *_keyword = "";
            bool _hdr = false;
        };
        const auto make_state = [](Shader &shader, u16 pass, bool hdr, bool depth, bool color)
        {
            GraphicsPipelineStateInitializer state;
            state._p_vertex_shader = state._p_pixel_shader = &shader;
            state._raster_state = shader.PipelineRasterizerState(pass);
            state._depth_stencil_state = shader.PipelineDepthStencilState(pass);
            state._blend_state = shader.PipelineBlendState(pass);
            state._topology = shader.PipelineTopology(pass);
            state._rt_state._color_rt_num = color ? 1u : 0u;
            state._rt_state._color_rt[0] = color ? (hdr ? RenderConstants::kHDRFormat : RenderConstants::kLDRFormat) : EALGFormat::kALGFormatUNKOWN;
            state._rt_state._depth_rt = depth ? EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT : EALGFormat::kALGFormatUNKOWN;
            return state;
        };
        const auto compile = [&](const ShaderCase &test, const String &label, Ref<Shader> &shader, u16 &pass)
        {
            shader = Shader::Create((AssetSystem::EngineResRootPath() / "Shaders/hlsl" / test._file).wstring());
            check(shader != nullptr, label + "/shader-created");
            const i16 named_pass = shader->FindPass(test._pass);
            check(named_pass >= 0, label + "/named-pass-found");
            pass = static_cast<u16>(named_pass);
            std::set<String> keywords;
            if (test._keyword[0] != '\0') keywords.insert(test._keyword);
            const auto variant = shader->ConstructVariantHash(pass, keywords);
            check(shader->Compile(pass, variant, EShaderCompilePolicy::kForceCompile), label + "/selected-production-variant-compiles");
            return variant;
        };
        constexpr std::array<ShaderCase, 12> kColorCases{{
            {"default_ui.hlsl", "ui_default"},
            {"ui_shadow.hlsl", "ui_shadow"},
            {"ui_cache_opaque.hlsl", "ui_cache_opaque"},
            {"default_text.hlsl", "default_font"},
            {"default_text.hlsl", "default_font", "_MSDF"},
            {"color_picker_sv.hlsl", "color_picker_sv"},
            {"PostProcess/bloom.hlsl", "UpSample", "", true},
            {"global_volumetric_cloud.hlsl", "CloudBlit", "", true},
            {"defered_standard_lit.hlsl", "VoxelLit"},
            {"plane_grid.hlsl", "plane_grid_2d"},
            {"deferred_lighting.hlsl", "deferred_lighting", "", true},
            {"sky_atmosphere.hlsl", "SkyAtmosphereCubemap", "", true}
        }};
        for (const auto &test : kColorCases)
        {
            const String label = String(test._file) + '/' + test._pass + '/' + (test._keyword[0] ? test._keyword : "default");
            Ref<Shader> shader;
            u16 pass = 0;
            const auto variant = compile(test, label, shader, pass);
            const auto &depth = shader->PipelineDepthStencilState(pass);
            check(!depth._b_depth_write && depth._depth_test_func == ECompareFunc::kAlways && !depth._b_front_stencil,
                  label + "/parsed-state-is-color-only");
            const auto request = GraphicsPipelineStateObject::BuildRequest(make_state(*shader, pass, test._hdr, false, true), pass, variant);
            const auto *native_request = dynamic_cast<const dx::D3DGraphicsPsoRequest *>(request.get());
            check(native_request && native_request->_native.DSVFormat == DXGI_FORMAT_UNKNOWN &&
                  !native_request->_native.DepthStencilState.DepthEnable && !native_request->_native.DepthStencilState.StencilEnable &&
                  native_request->_native.DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ZERO,
                  label + "/native-state-requires-no-depth-stencil-attachment");
            auto pipeline = context.Device().CreatePipeline(request);
            check(pipeline != nullptr, label + "/pipeline-created");
            pipeline->WaitForCompilation();
            drain();
            check(pipeline->IsReady(), label + "/native-pipeline-ready-without-dsv");
            ++color_pipelines;
            pipeline.reset(); shader.reset();
            drain();
        }
        constexpr std::array<ShaderCase, 3> kDepthCases{{
            {"plane_grid.hlsl", "plane_grid", "", true},
            {"sky_atmosphere.hlsl", "SkyAtmosphere", "", true},
            {"postprocess_overlay_depth.hlsl", "overlay_depth"}
        }};
        for (const auto &test : kDepthCases)
        {
            const String label = String(test._file) + '/' + test._pass;
            Ref<Shader> shader;
            u16 pass = 0;
            const auto variant = compile(test, label, shader, pass);
            const bool writes_sv_depth = String(test._pass) == "overlay_depth";
            const auto &depth = shader->PipelineDepthStencilState(pass);
            check(depth._b_depth_write || depth._depth_test_func != ECompareFunc::kAlways || depth._b_front_stencil,
                  label + "/intentional-depth-or-stencil-remains-enabled");
            if (writes_sv_depth)
                check(depth._b_depth_write && depth._depth_test_func == ECompareFunc::kAlways,
                      label + "/unconditional-sv-depth-copy-retains-writes");
            bool rejected = false;
            try
            {
                (void)GraphicsPipelineStateObject::BuildRequest(make_state(*shader, pass, test._hdr, false, !writes_sv_depth), pass, variant);
            }
            catch (const std::invalid_argument &error)
            {
                rejected = String(error.what()).find("Enabled depth or stencil requires a depth attachment") != String::npos;
            }
            check(rejected, label + "/missing-dsv-is-rejected");
            ++depth_rejections;
            const auto request = GraphicsPipelineStateObject::BuildRequest(make_state(*shader, pass, test._hdr, true, !writes_sv_depth), pass, variant);
            const auto *native_request = dynamic_cast<const dx::D3DGraphicsPsoRequest *>(request.get());
            check(native_request && native_request->_native.DSVFormat == DXGI_FORMAT_D32_FLOAT_S8X24_UINT &&
                  (native_request->_native.DepthStencilState.DepthEnable || native_request->_native.DepthStencilState.StencilEnable),
                  label + "/native-state-retains-required-dsv");
            auto pipeline = context.Device().CreatePipeline(request);
            check(pipeline != nullptr, label + "/pipeline-created");
            pipeline->WaitForCompilation();
            drain();
            check(pipeline->IsReady(), label + "/native-pipeline-ready-with-dsv");
            ++depth_pipelines;
            pipeline.reset(); shader.reset();
            drain();
        }
        drain();
        std::ofstream(directory / "color-only.json") << "{\"checks\":" << checks << ",\"color_only_pipelines\":" << color_pipelines
            << ",\"depth_required_pipelines\":" << depth_pipelines << ",\"missing_depth_rejections\":" << depth_rejections
            << ",\"pixel_oracle\":false,\"editor_visual_acceptance\":false,\"result\":\"PASS\"}\n";
#endif
    }
}
