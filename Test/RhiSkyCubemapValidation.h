#pragma once

#include "Render/Shader.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "FrameResourceValidation.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/AssetSystem.h"
#include "RHI/Device.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include "Render/Features/CommonPasses.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "LightTransportGeneratedEnvironmentValidation.h"
#include "RhiBaselineValidation.h"
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    inline void RunSkyCubemapValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *native_device = static_cast<dx::D3DContext &>(context).GetDevice();
        app.SetMultiThreadRendering(false);
        // This fixture isolates pass selection and pixels; pending optional PSO compilation must not skip its first source draw.
        struct RestoreCompilationMode
        {
            bool _asynchronous;
            ~RestoreCompilationMode() { g_engine_config._enable_async_pso_compilation = _asynchronous; }
        } restore{g_engine_config._enable_async_pso_compilation};
        g_engine_config._enable_async_pso_compilation = false;
        const auto drain = [&] { context.EndFrame(); context.WaitForGpu(); };
        drain();
        std::ofstream observations(directory / "sky-cubemap.csv"), pixels(directory / "sky-cubemap-pixels.csv");
        observations << "case,check,result\n";
        pixels << "route,face,x,y,packed_r11g11b10\n";
        u32 checks = 0, pixels_checked = 0, source_runs = 0;
        const auto check = [&](bool condition, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (condition ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(condition, name);
        };
        const auto rejects = [](auto &&operation)
        {
            try { operation(); } catch (const std::invalid_argument &) { return true; }
            return false;
        };
        const auto make_state = [](Shader &shader, u16 pass, bool depth)
        {
            GraphicsPipelineStateInitializer state;
            state._p_vertex_shader = state._p_pixel_shader = &shader;
            state._raster_state = shader.PipelineRasterizerState(pass);
            state._depth_stencil_state = shader.PipelineDepthStencilState(pass);
            state._blend_state = shader.PipelineBlendState(pass);
            state._topology = shader.PipelineTopology(pass);
            state._rt_state._color_rt_num = 1u;
            state._rt_state._color_rt[0] = depth ? RenderConstants::kHDRFormat : ConvertRenderTextureFormatToPixelFormat(ERenderTargetFormat::kDefaultHDR);
            state._rt_state._depth_rt = depth ? EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT : EALGFormat::kALGFormatUNKOWN;
            return state;
        };
        const auto sky_path = AssetSystem::EngineResRootPath() / "Shaders/hlsl/sky_atmosphere.hlsl";
        auto real_sky = Shader::Create(sky_path.wstring());
        check(real_sky && real_sky->Compile(EShaderCompilePolicy::kForceCompile), "sky-real-shader-compiles-both-production-passes");
        const auto main_pass = real_sky->FindPass("SkyAtmosphere"), cube_pass = real_sky->FindPass("SkyAtmosphereCubemap");
        check(main_pass == 0 && cube_pass >= 0 && cube_pass != main_pass, "sky-main-stays-pass-zero-and-cubemap-has-dedicated-name");
        const auto &main_depth = real_sky->PipelineDepthStencilState(static_cast<u16>(main_pass));
        const auto &cube_depth = real_sky->PipelineDepthStencilState(static_cast<u16>(cube_pass));
        check(main_depth._b_front_stencil && main_depth._stencil_test_func == ECompareFunc::kEqual,
              "sky-main-retains-stencil-equal-contract");
        check(cube_depth._depth_test_func == ECompareFunc::kAlways && !cube_depth._b_depth_write && !cube_depth._b_front_stencil,
              "sky-cubemap-is-always-no-depth-write-and-no-stencil");
        const auto main_state = make_state(*real_sky, static_cast<u16>(main_pass), true);
        const auto main_request = GraphicsPipelineStateObject::BuildRequest(main_state, static_cast<u16>(main_pass));
        auto main_pipeline = context.Device().CreatePipeline(main_request);
        main_pipeline->WaitForCompilation();
        const auto cube_state = make_state(*real_sky, static_cast<u16>(cube_pass), false);
        const auto cube_request = GraphicsPipelineStateObject::BuildRequest(cube_state, static_cast<u16>(cube_pass));
        auto cube_pipeline = context.Device().CreatePipeline(cube_request);
        cube_pipeline->WaitForCompilation();
        drain();
        check(main_pipeline->IsReady() && cube_pipeline->IsReady(), "sky-production-main-with-dsv-and-cubemap-without-dsv-create-real-psos");
        const auto *native_cube_request = dynamic_cast<const dx::D3DGraphicsPsoRequest *>(cube_request.get());
        check(native_cube_request && native_cube_request->_native.DSVFormat == DXGI_FORMAT_UNKNOWN &&
              !native_cube_request->_native.DepthStencilState.DepthEnable && !native_cube_request->_native.DepthStencilState.StencilEnable,
              "sky-cubemap-native-pso-does-not-enable-missing-depth-stencil-attachment");
        const auto no_depth_main_state = make_state(*real_sky, static_cast<u16>(main_pass), false);
        check(rejects([&] { (void)GraphicsPipelineStateObject::BuildRequest(no_depth_main_state, static_cast<u16>(main_pass)); }),
              "sky-main-without-dsv-still-rejects-enabled-depth-stencil");

        const auto cube_mesh = Mesh::s_cube.lock();
        check(cube_mesh && cube_mesh->GetVertexBuffer() && cube_mesh->GetIndexBuffer(), "sky-fixture-owns-real-production-cube-mesh");
        if (!cube_mesh->GetVertexBuffer()->IsReady()) context.CreateResourceSync(cube_mesh->GetVertexBuffer().get());
        if (!cube_mesh->GetIndexBuffer()->IsReady()) context.CreateResourceSync(cube_mesh->GetIndexBuffer().get());
        drain();
        const auto source_path = directory / "sky-cubemap-source.hlsl";
        const auto write_source = [&](u32 mode)
        {
            const String main = "//pass begin::\n//name: Main\n//vert: VS\n//pixel: Red\n//Cull: Front\n"
                                "//Stencil: {Ref:0,Comp:Equal,Pass:Keep}\n//pass end::\n";
            const String cubemap = "//pass begin::\n//name: SkyAtmosphereCubemap\n//vert: VS\n//pixel: Green\n//Cull: Front\n"
                                   "//ZTest: Always\n//ZWrite: Off\n//pass end::\n";
            const String compatible = "//pass begin::\n//name: CompatibleColor\n//vert: VS\n//pixel: Green\n//Cull: Front\n"
                                      "//ZTest: Always\n//ZWrite: Off\n//pass end::\n";
            std::ofstream source(source_path);
            source << "//info begin\n" << (mode == 0 ? main + cubemap : mode == 1 ? cubemap + main : mode == 2 ? main : compatible)
                   << "//info end\n#include \"" << (AssetSystem::EngineResRootPath() / "Shaders/hlsl/common.hlsli").generic_string() << "\"\n"
                      "float4 VS(float3 position:POSITION):SV_POSITION {float4 p=TransformToClipSpace(position);p.z=p.w*.5;return p;}\n"
                      "float4 Red():SV_TARGET{return float4(1,0,0,1);}\nfloat4 Green():SV_TARGET{return float4(0,1,0,1);}\n";
            check(source.good(), "sky-fixture-writes-isolated-output-shader");
        };
        write_source(0);
        auto synthetic = Shader::Create(source_path.wstring());
        check(synthetic && synthetic->Compile(EShaderCompilePolicy::kForceCompile) && synthetic->FindPass("SkyAtmosphereCubemap") == 1,
              "sky-fixture-starts-with-depth-stencil-red-pass-zero-and-green-named-pass-one");
        auto material = MakeRef<Material>(synthetic.get(), "M13 isolated sky cubemap material");
        auto generation = MakeScope<CubeMapGenPass>(material.get(), 16);
        auto lut = RenderTexture::Create(1, 1, "M13 unused synthetic sky LUT", ERenderTargetFormat::kRGBAFloat);
        context.CreateResourceSync(lut.get());
        drain();
        const auto check_faces = [&](RenderTexture &cubemap, const char *route)
        {
            auto *resource = cubemap.NativeResource().As<ID3D12Resource>();
            const auto desc = resource->GetDesc();
            check(desc.Format == DXGI_FORMAT_R11G11B10_FLOAT && desc.DepthOrArraySize == 6 && desc.Width == 16 && desc.Height == 16,
                  "sky-source-is-real-six-face-r11g11b10-cubemap");
            std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 6> readbacks;
            std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 6> footprints{};
            std::array<u64, 6> byte_counts{};
            for (u32 face = 0; face < 6; ++face)
            {
                UINT rows = 0; UINT64 row_bytes = 0;
                native_device->GetCopyableFootprints(&desc, face * desc.MipLevels, 1, 0, &footprints[face], &rows, &row_bytes, &byte_counts[face]);
                check(rows == 16 && row_bytes == 64, "sky-face-readback-has-independent-packed-rgb-row-footprint");
                readbacks[face] = CreateReadbackBuffer(native_device, byte_counts[face]);
            }
            auto command = CommandBufferPool::Get("M13 actual sky six-face source readback");
            command->RequireState(&cubemap, EResourceState::kCopySource);
            command->RecordNativeCallback([resource, desc, readbacks, footprints](RHICommandBuffer *recording)
            {
                for (u32 face = 0; face < 6; ++face)
                {
                    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                    from.pResource = resource; from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    from.SubresourceIndex = face * desc.MipLevels;
                    to.pResource = readbacks[face].Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    to.PlacedFootprint = footprints[face];
                    static_cast<dx::D3DCommandBuffer *>(recording)->NativeCmdList()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                }
            });
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            context.WaitForGpu();
            constexpr std::array<std::array<u32, 2>, 5> kPoints{{{8, 8}, {4, 4}, {12, 4}, {4, 12}, {12, 12}}};
            for (u32 face = 0; face < 6; ++face)
            {
                const D3D12_RANGE range{0, static_cast<SIZE_T>(byte_counts[face])}, no_write{0, 0};
                u8 *mapped = nullptr;
                check(SUCCEEDED(readbacks[face]->Map(0, &range, reinterpret_cast<void **>(&mapped))), "sky-face-readback-maps-after-real-gpu-fence");
                bool green = true;
                for (const auto &point : kPoints)
                {
                    u32 pixel = 0u;
                    std::memcpy(&pixel, mapped + footprints[face].Offset + point[1] * footprints[face].Footprint.RowPitch + point[0] * 4, 4);
                    pixels << route << ',' << face << ',' << point[0] << ',' << point[1] << ',' << pixel << '\n' << std::flush;
                    // R/G use 5 exponent + 6 mantissa bits. Green 1.0 has exponent 15 and zero mantissa at bit 11.
                    constexpr u32 kPackedGreen = (15u << 6u) << 11u;
                    green &= pixel == kPackedGreen;
                    ++pixels_checked;
                }
                readbacks[face]->Unmap(0, &no_write);
                check(green, "sky-source-face-interior-is-green-from-dedicated-pass-and-never-red-main-pass");
            }
        };
        const auto run = [&](const char *route)
        {
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            // Poison every face so a skipped producer cannot pass by preserving the previous run's green pixels.
            auto poison = CommandBufferPool::Get("M13 poison cubemap source before production regeneration");
            for (u16 face = 0; face < 6; ++face)
            {
                const auto view = generation->_src_cubemap->CalculateViewIndex(Texture::ETextureViewType::kRTV,
                    static_cast<ECubemapFace>(face + 1), 0, 0);
                poison->SetRenderTarget(generation->_src_cubemap.get(), view);
                poison->ClearRenderTarget(Color(1, 0, 1, 1));
            }
            context.ExecuteCommandBufferSync(poison);
            CommandBufferPool::Release(poison);
            context.WaitForGpu();
            RenderPassContext data{};
            data._view._width = data._view._height = 16;
            {
                RDG::RenderGraph graph;
                graph.CreateResource(TextureDesc(1, 1, ERenderTargetFormat::kRGBAFloat), "M13 reserved invalid handle");
                data._rg_handles._sky_view_lut = graph.Import(lut.get());
                data._rg_handles._environment_transmittance_lut = data._rg_handles._sky_view_lut;
                generation->OnRecordRenderGraph(graph, data);
                check(graph.Compile(), "sky-production-cubemap-render-graph-compiles-real-source-and-filter-passes");
                graph.Execute(context, data);
                drain();
                graph.EndFrame();
            }
            check_faces(*generation->_src_cubemap, route);
            ++source_runs;
        };
        run("rendergraph-initial");
        write_source(1);
        context.CompileShaderAsync(synthetic.get());
        drain();
        check(synthetic->FindPass("SkyAtmosphereCubemap") == 0 && synthetic->FindPass("Main") == 1,
              "sky-hot-reload-reorders-the-existing-material-shader-passes");
        run("rendergraph-reordered");
        write_source(2);
        context.CompileShaderAsync(synthetic.get());
        drain();
        check(synthetic->FindPass("SkyAtmosphereCubemap") < 0, "sky-depth-only-source-has-no-dedicated-color-pass");
        RenderPassContext rejected_data{};
        {
            RDG::RenderGraph rejected_graph;
            check(rejects([&] { generation->OnRecordRenderGraph(rejected_graph, rejected_data); }),
                  "sky-rendergraph-rejects-missing-name-with-depth-stencil-pass-zero");
        }
        write_source(3);
        context.CompileShaderAsync(synthetic.get());
        drain();
        check(synthetic->FindPass("SkyAtmosphereCubemap") < 0 && synthetic->FindPass("CompatibleColor") == 0,
              "sky-compatible-source-has-only-color-pass-zero");
        run("rendergraph-color-fallback");
        Ailu::Render::LightTransport::CpuEnvironmentSnapshot green_snapshot;
        String green_error;
        check(Ailu::Render::LightTransport::BuildCpuEnvironmentSnapshot(*generation->_src_cubemap, green_snapshot,
                                                                        green_error, 16u, 0.0f, 1.0f),
              "sky-generated-green-sentinel-cubemap-builds-cpu-environment-snapshot");
        bool green_snapshot_matches_packed_oracle = Ailu::Render::LightTransport::ValidateCpuEnvironmentSnapshot(green_snapshot);
        for (const auto &face : green_snapshot._faces)
        {
            const auto &center = face._texels[size_t(face._height / 2u) * face._width + face._width / 2u];
            green_snapshot_matches_packed_oracle &= center.x == 0.0f && std::abs(center.y - 1.0f) < 1e-6f && center.z == 0.0f;
        }
        check(green_snapshot_matches_packed_oracle,
              "sky-generated-green-snapshot-matches-independent-six-face-r11g11b10-packed-readback-oracle");
        RunGeneratedEnvironmentSnapshotValidation(app, directory, check);
        generation.reset(); material.reset(); synthetic.reset(); lut.reset(); main_pipeline.reset(); cube_pipeline.reset(); real_sky.reset();
        drain(); drain();
        g_engine_config._enable_async_pso_compilation = restore._asynchronous;
        drain();
        std::ofstream(directory / "sky-cubemap.json") << "{\"checks\":" << checks << ",\"source_runs\":" << source_runs
            << ",\"faces_checked\":" << source_runs * 6 << ",\"pixels_checked\":" << pixels_checked
            << ",\"filter_pixel_oracle\":false,\"editor_visual_acceptance\":false,\"result\":\"PASS\"}\n";
#endif
    }
}
