#include "Render/Shader.h"
#include "Render/ShaderBindingLayout.h"
#pragma once

#include "FrameResourceValidation.h"
#include "RhiBindingRasterValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include <array>
#include <cstring>
#include <vector>

namespace Ailu::Tests
{
    inline void RunBindingGraphicsUavValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<dx::D3DContext &>(context);
        auto *device = native_context.GetDevice();
        std::ofstream observations(directory / "binding-graphics-uav.csv");
        observations << "case,check,result\n";
        u32 checks = 0;
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        const auto fullscreen = Mesh::s_fullscreen_triangle.lock();
        check(fullscreen && fullscreen->GetIndexBuffer(), "BIND graphics UAV fixture owns fullscreen mesh and index buffer");
        const auto indices = fullscreen->GetIndexBuffer();
        if (!indices->IsReady() || !indices->NativeResource()._res) context.CreateResourceSync(indices.get());
        if (const auto vertices = fullscreen->GetVertexBuffer(); vertices && !vertices->IsReady()) context.CreateResourceSync(vertices.get());
        context.WaitForGpu();
        std::array<u32, 3> actual_indices{};
        native_context.ReadBack(static_cast<dx::D3DIndexBuffer *>(indices.get())->Resource(),
            reinterpret_cast<u8 *>(actual_indices.data()), sizeof(actual_indices));
        check(indices->IsReady() && actual_indices == std::array<u32, 3>{0, 1, 2}, "BIND graphics UAV actual fullscreen GPU indices are ready and exact");
        constexpr std::array<float, 4> kSentinel{.0625f, .1875f, .3125f, .4375f};
        constexpr std::array<float, 4> kWritten2D{.125f, .375f, .625f, 1.f};
        constexpr std::array<float, 4> kWritten3D{.25f, .5f, .75f, 1.f};
        constexpr std::array<float, 4> kAttachment{.875f, .625f, .375f, 1.f};
        TextureDesc desc;
        desc._width = desc._height = 4;
        desc._depth = 1;
        desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        desc._dimension = ETextureDimension::kTex2D;
        desc._mip_num = 1;
        desc._is_random_access = true;
        desc._is_linear = true;
        std::vector<std::array<float, 4>> initial_2d(16, kSentinel), initial_3d(48, kSentinel);
        auto image = Texture2D::Create(desc);
        image->Name("M10 PS UAV 2D storage");
        image->SetPixelData(reinterpret_cast<u8 *>(initial_2d.data()), 0);
        image->ApplySync();
        desc._depth = 3;
        desc._dimension = ETextureDimension::kTex3D;
        auto volume = Texture3D::Create(desc);
        volume->Name("M10 PS UAV 3D storage slice one");
        volume->SetPixelData(reinterpret_cast<u8 *>(initial_3d.data()), 0);
        volume->ApplySync();
        auto attachment = RenderTexture::Create(4, 4, "M10 independent color attachment", ERenderTargetFormat::kRGBAFloat, false, true, false);
        context.CreateResourceSync(attachment.get());
        context.WaitForGpu();
        check(image->NativeResource()._res != attachment->NativeResource()._res && volume->NativeResource()._res != attachment->NativeResource()._res,
              "BIND graphics UAV storage resources are separate from the active color attachment");
        const auto source = directory / "BindingGraphicsUav.hlsl";
        std::ofstream(source) << R"(//info begin
//pass begin::
//name: M10GraphicsUav
//vert: FullscreenVSMain
//pixel: PSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//pass end::
//info end
#include "Engine/Res/Shaders/hlsl/fullscreen_quad.hlsli"
RWTexture2D<float4> _M10Storage2D : register(u1);
RWTexture3D<float4> _M10Storage3D : register(u2);
float4 PSMain(FullScreenPSInput input) : SV_TARGET
{
    uint2 pixel = uint2(input.position.xy);
    _M10Storage2D[pixel] = float4(.125, .375, .625, 1);
    _M10Storage3D[uint3(pixel, 1)] = float4(.25, .5, .75, 1);
    return float4(.875, .625, .375, 1);
}
)";
        auto shader = Shader::Create(source.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "BIND graphics UAV production pixel shader compiles 2D and 3D storage resources");
        const auto *layout = shader->GetBindingLayout(0, 0);
        check(layout && layout->ResourceLayout()._bindings.size() == 2, "BIND graphics UAV reflection contains both storage bindings");
        for (const auto &binding : layout->ResourceLayout()._bindings)
            check(binding._type == RHI::EBindingType::kStorageTexture && binding._stages == RHI::EShaderStage::kPixel && binding._count == 1,
                  "BIND graphics UAV reflection preserves pixel stage storage type and count");
        auto material = MakeRef<Material>(shader.get(), "M10 graphics UAV adapter");
        material->SetTexture("_M10Storage2D", image.get());
        material->SetTexture("_M10Storage3D", volume.get());
        auto command = CommandBufferPool::Get("M10 actual pixel shader storage writes");
        command->SetRenderTarget(attachment.get());
        command->DrawFullScreenQuad(material.get());
        u32 actual_draws = 0;
        command->RecordNativeCallback([&](RHICommandBuffer *recording)
        {
            actual_draws = static_cast<dx::D3DCommandBuffer *>(recording)->Statistics()._draw_call;
            std::ofstream(directory / "binding-graphics-uav-draw.json") << "{\"draws\":" << actual_draws << "}\n";
        });
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        check(actual_draws == 1, "BIND graphics UAV actual native pixel shader draw executes exactly once");

        u32 verified_texels = 0;
        std::ofstream samples(directory / "binding-graphics-uav-samples.csv");
        samples << "dimension,x,y,z,channel,actual,expected\n";
        const auto read_storage = [&](Texture *texture, bool is_volume)
        {
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            const auto native_desc = native->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows = 0;
            UINT64 row_bytes = 0, size = 0;
            device->GetCopyableFootprints(&native_desc, 0, 1, 0, &footprint, &rows, &row_bytes, &size);
            const auto depth = is_volume ? 3u : 1u;
            check(native_desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT && rows == 4 && row_bytes == 64 && footprint.Footprint.Depth == depth,
                  "BIND graphics UAV independent readback footprint matches actual float4 resource dimensions");
            const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
            const auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(size);
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "BIND graphics UAV readback buffer allocation");
            auto copy = RHICommandBufferPool::Get("M10 PS UAV independent copy");
            auto *recording = static_cast<dx::D3DCommandBuffer *>(copy.get());
            texture->RequireState(copy.get(), EResourceState::kCopySource);
            recording->RetainResource(readback.Get());
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            recording->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            const auto submitted = context.ExecuteRHICommandBuffers({copy.get()});
            context.WaitForFence(submitted);
            check(context.GetFenceValueGPU() >= submitted, "BIND graphics UAV readback waits for exact completed queue Fence");
            const D3D12_RANGE range{0, static_cast<SIZE_T>(size)}, no_write{};
            u8 *mapped = nullptr;
            check(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "BIND graphics UAV readback maps after completion");
            bool valid = true;
            for (u32 z = 0; z < depth; ++z)
                for (u32 y = 0; y < 4; ++y)
                    for (u32 x = 0; x < 4; ++x)
                    {
                        std::array<float, 4> actual{};
                        std::memcpy(actual.data(), mapped + footprint.Offset + (u64(z) * rows + y) * footprint.Footprint.RowPitch + x * 16, 16);
                        const auto &expected = is_volume ? (z == 1 ? kWritten3D : kSentinel) : kWritten2D;
                        for (u32 channel = 0; channel < 4; ++channel)
                        {
                            samples << (is_volume ? "3D" : "2D") << ',' << x << ',' << y << ',' << z << ',' << channel << ','
                                    << actual[channel] << ',' << expected[channel] << '\n' << std::flush;
                            valid &= actual[channel] == expected[channel];
                        }
                        ++verified_texels;
                    }
            readback->Unmap(0, &no_write);
            RHICommandBufferPool::Release(copy);
            check(valid, is_volume ? "BIND graphics UAV exact 3D slice one written and both other slices retain sentinel" :
                                     "BIND graphics UAV exact 2D pixel storage output");
        };
        read_storage(image.get(), false);
        read_storage(volume.get(), true);
        check(ReadBindingRaster(attachment.get(), kAttachment, directory / "binding-graphics-uav-attachment.csv"),
              "BIND graphics UAV normal color attachment receives separate exact pixel output");
        std::ofstream(directory / "binding-graphics-uav.json") << "{\"status\":\"PASS\",\"checks\":" << checks
            << ",\"draws\":" << actual_draws << ",\"gpu_cases\":3,\"storage_cases\":2,\"verified_storage_texels\":" << verified_texels
            << ",\"verified_attachment_texels\":16,\"written_3d_slice\":1,\"untouched_3d_slices\":[0,2]}\n";
#else
        throw std::runtime_error("Graphics UAV binding validation requires Debug");
#endif
    }
}
