#pragma once

#include "Render/Shader.h"
#include "FrameResourceValidation.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/RenderConstants.h"
#include "RhiFramePoolValidation.h"
#include <array>
#include <cmath>
#include <cstring>

namespace Ailu::Tests
{
    inline void RunCloudCompositeValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<dx::D3DContext &>(context).GetDevice();
        struct RestoreCompilationMode
        {
            bool _asynchronous;
            ~RestoreCompilationMode() { g_engine_config._enable_async_pso_compilation = _asynchronous; }
        } restore{g_engine_config._enable_async_pso_compilation};
        g_engine_config._enable_async_pso_compilation = false;
        context.EndFrame();
        context.WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        std::ofstream observations(directory / "cloud-composite.csv"), samples(directory / "cloud-composite-pixels.csv");
        observations << "case,check,result\n";
        samples << "x,y,region,channel,actual,expected\n";
        u32 checks = 0u;
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const auto source = AssetSystem::EngineResRootPath() / "Shaders/hlsl/global_volumetric_cloud.hlsl";
        auto shader = Shader::Create(source.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "CLOUD production cloud shader compiles");
        const auto pass = shader->FindPass("CloudBlit");
        check(pass == 1, "CLOUD production CloudBlit remains pass one");
        const auto &depth_state = shader->PipelineDepthStencilState(static_cast<u16>(pass));
        check(depth_state._depth_test_func == ECompareFunc::kAlways && !depth_state._b_depth_write && !depth_state._b_front_stencil,
              "CLOUD production composite disables depth test writes and stencil");
        const bool reverse_z = Shader::GetPreDefinedMacros().contains("_REVERSED_Z");
        constexpr std::array<float, 4> kCloud{.25f, .125f, .0625f, .5f};
        constexpr std::array<float, 4> kBackground{.125f, .25f, .5f, 1.f};
        TextureDesc texture_desc;
        texture_desc._width = texture_desc._height = 4u;
        texture_desc._depth = texture_desc._mip_num = 1u;
        texture_desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        texture_desc._dimension = ETextureDimension::kTex2D;
        texture_desc._is_linear = true;
        std::array<std::array<float, 4>, 16> cloud_pixels{}, depth_pixels{};
        for (u32 y = 0u; y < 4u; ++y)
            for (u32 x = 0u; x < 4u; ++x)
            {
                cloud_pixels[y * 4u + x] = kCloud;
                const float logic_depth = x < 2u ? .5f : 1.f;
                depth_pixels[y * 4u + x] = {reverse_z ? 1.f - logic_depth : logic_depth, 0.f, 0.f, 1.f};
            }
        auto cloud = Texture2D::Create(texture_desc), depth = Texture2D::Create(texture_desc);
        cloud->Name("M13 production CloudBlit constant cloud SRV");
        depth->Name("M13 production CloudBlit foreground and sky depth SRV");
        cloud->SetPixelData(reinterpret_cast<u8 *>(cloud_pixels.data()), 0u);
        depth->SetPixelData(reinterpret_cast<u8 *>(depth_pixels.data()), 0u);
        cloud->ApplySync();
        depth->ApplySync();
        auto target = RenderTexture::Create(4u, 4u, "M13 production CloudBlit color-only target", ERenderTargetFormat::kRGBAFloat,
                                            false, true, false);
        context.CreateResourceSync(target.get());
        const auto fullscreen = Mesh::s_fullscreen_triangle.lock();
        check(fullscreen && fullscreen->GetIndexBuffer(), "CLOUD actual SV_VertexID fullscreen triangle has its production index buffer");
        if (!fullscreen->GetIndexBuffer()->IsReady()) context.CreateResourceSync(fullscreen->GetIndexBuffer().get());
        context.WaitForGpu();
        auto material = MakeRef<Material>(shader.get(), "M13 real CloudBlit numeric regression");
        material->SetTexture("_CloudTex", cloud.get());
        material->SetTexture("_CameraDepthTexture", depth.get());
        CBufferPerCameraData camera_data{};
        camera_data._pre_exposure = 1.f;
        camera_data._pre_exposure_ev_texture_index = 0xffffffffu;
        u32 actual_draws = 0u;
        auto command = CommandBufferPool::Get("M13 production CloudBlit without DSV");
        command->SetRenderTarget(target.get());
        command->SetViewport(Rect(0, 0, 4, 4));
        command->SetScissorRect(Rect(0, 0, 4, 4));
        command->ClearRenderTarget(Color(kBackground[0], kBackground[1], kBackground[2], kBackground[3]));
        command->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(camera_data));
        command->DrawFullScreenQuad(material.get(), static_cast<u16>(pass));
        command->RecordNativeCallback([&actual_draws](RHICommandBuffer *recording)
        {
            actual_draws = static_cast<dx::D3DCommandBuffer *>(recording)->Statistics()._draw_call;
        });
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        check(actual_draws == 1u, "CLOUD actual production pass executes one draw with color attachment and no DSV");
        auto *native = target->NativeResource().As<ID3D12Resource>();
        const auto native_desc = native->GetDesc();
        check(native_desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT && native_desc.Width == 4u && native_desc.Height == 4u,
              "CLOUD native target is exactly four by four float32 RGBA");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0u;
        UINT64 row_bytes = 0u, size = 0u;
        device->GetCopyableFootprints(&native_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &size);
        check(rows == 4u && row_bytes == 64u && footprint.Footprint.Depth == 1u, "CLOUD independent native readback footprint matches all pixels");
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        const auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(size);
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "CLOUD independent native readback allocation");
        auto copy = CommandBufferPool::Get("M13 production cloud color readback");
        copy->RequireState(target.get(), EResourceState::kCopySource);
        copy->RecordNativeCallback([native, readback, footprint](RHICommandBuffer *recording)
        {
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = native;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            to.pResource = readback.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = footprint;
            auto *native_recording = static_cast<dx::D3DCommandBuffer *>(recording);
            native_recording->RetainResource(readback.Get());
            native_recording->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
        });
        context.ExecuteCommandBufferSync(copy);
        CommandBufferPool::Release(copy);
        context.WaitForGpu();
        const D3D12_RANGE range{0u, static_cast<SIZE_T>(size)}, no_write{};
        u8 *mapped = nullptr;
        check(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "CLOUD readback maps only after real GPU completion");
        u32 foreground_pixels = 0u, sky_pixels = 0u;
        for (u32 y = 0u; y < 4u; ++y)
            for (u32 x = 0u; x < 4u; ++x)
            {
                std::array<float, 4> actual{};
                std::memcpy(actual.data(), mapped + footprint.Offset + u64(y) * footprint.Footprint.RowPitch + x * 16u, 16u);
                bool valid = true;
                for (u32 channel = 0u; channel < 3u; ++channel)
                {
                    const float expected = x < 2u ? kBackground[channel] : kCloud[channel] + kBackground[channel] * kCloud[3];
                    samples << x << ',' << y << ',' << (x < 2u ? "foreground" : "sky") << ',' << channel << ','
                            << actual[channel] << ',' << expected << '\n' << std::flush;
                    valid &= std::isfinite(actual[channel]) && std::abs(actual[channel] - expected) <= 1e-6f;
                }
                if (x < 2u) ++foreground_pixels; else ++sky_pixels;
                // Unmap before any assertion throws so a failed oracle does not leave the readback mapped.
                if (!valid)
                {
                    readback->Unmap(0u, &no_write);
                    check(false, "CLOUD actual RGB matches unchanged foreground or cloud plus attenuated sky background");
                }
            }
        readback->Unmap(0u, &no_write);
        check(foreground_pixels == 8u && sky_pixels == 8u, "CLOUD all eight foreground pixels preserve color and all eight sky pixels blend");
        std::ofstream(directory / "cloud-composite.json") << "{\"status\":\"PASS\",\"checks\":" << checks
            << ",\"draws\":" << actual_draws << ",\"pixels_checked\":16,\"rgb_values_checked\":48,\"foreground_pixels\":" << foreground_pixels
            << ",\"sky_pixels\":" << sky_pixels << ",\"reverse_z\":" << (reverse_z ? "true" : "false")
            << ",\"depth_attachment\":false,\"production_shader\":true,\"full_cloud_feature_acceptance\":false}\n";
        material.reset(); shader.reset(); target.reset(); cloud.reset(); depth.reset();
        context.EndFrame();
        context.WaitForGpu();
#else
        throw std::runtime_error("Production cloud composite validation requires Debug");
#endif
    }
}
