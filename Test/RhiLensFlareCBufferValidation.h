#include "Render/Shader.h"
#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>

namespace Ailu::Tests
{
    inline void RunLensFlareCBufferValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<dx::D3DContext &>(context).GetDevice();
        context.EndFrame();
        context.WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());

        u32 checks = 0u;
        const auto check = [&](bool valid, const char *message)
        {
            RequirePool(valid, message);
            ++checks;
        };

        struct LensFlareElementGpuData
        {
            Vector4f _position_type;
            Vector4f _shape;
            Vector4f _color_intensity;
        };
        static_assert(sizeof(LensFlareElementGpuData) == 48u);
        const auto shader_path = AssetSystem::EngineResRootPath() / "Shaders/hlsl/PostProcess/lens_flare.hlsl";
        auto shader = Shader::Create(shader_path.wstring());
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "production lens flare shader compiles");
        const u16 pass = static_cast<u16>(shader->FindPass("LensFlare"));
        auto material = MakeRef<Material>(shader.get(), "LensFlareCBufferSmoke");
        BufferDesc element_desc{};
        element_desc._target = EGPUBufferTarget::kStructured;
        element_desc._element_size = sizeof(LensFlareElementGpuData);
        element_desc._element_num = 1u;
        element_desc._size = sizeof(LensFlareElementGpuData);
        element_desc._is_create_srv = true;
        auto elements = GPUBuffer::Create(element_desc, "LensFlareCBufferSmokeElements");
        const LensFlareElementGpuData element{Vector4f(0.f), Vector4f(1.f), Vector4f(1.f)};
        elements->SetData(reinterpret_cast<const u8 *>(&element), sizeof(element));
        TextureDesc visibility_desc;
        visibility_desc._width = visibility_desc._height = 1u;
        visibility_desc._depth = visibility_desc._mip_num = 1u;
        visibility_desc._format = EALGFormat::kALGFormatR32_FLOAT;
        visibility_desc._dimension = ETextureDimension::kTex2D;
        visibility_desc._is_linear = true;
        auto visibility = Texture2D::Create(visibility_desc);
        f32 visibility_value = 1.f;
        visibility->SetPixelData(reinterpret_cast<u8 *>(&visibility_value), 0u);
        visibility->ApplySync();
        material->SetBuffer("_LensFlareElements", elements.get());
        material->SetTexture("_SunVisibility", visibility.get());
        const Vector4f kViewport(64.f, 64.f, .125f, .25f);
        const Vector4f kSunScreenPos(.375f, .625f, 1.f, 0.f);
        material->SetFloat("_LensFlareIntensity", .5f);
        material->SetInt("_LensFlareElementCount", 1);
        material->SetVector("_LensFlareViewport", kViewport);
        material->SetVector("_SunScreenPos", kSunScreenPos);

        const auto *layout = shader->GetBindingLayout(pass, material->ActiveVariantHash(pass));
        check(layout != nullptr, "smoke shader publishes a material binding layout");
        const auto *viewport_binding = layout->Find(ShaderPropertyRegistry::Get().Intern("_LensFlareViewport"));
        const auto *sun_binding = layout->Find(ShaderPropertyRegistry::Get().Intern("_SunScreenPos"));
        check(viewport_binding != nullptr && viewport_binding->_buffer_offset == 16u && viewport_binding->_buffer_size == 16u,
              "compiled viewport binding is at byte 16");
        check(sun_binding != nullptr && sun_binding->_buffer_offset == 32u && sun_binding->_buffer_size == 16u,
              "compiled sun binding is at byte 32");

        auto *frame_allocator = FrameResourceManager::Get().GetActiveFrameAllocator();
        const u32 frame_slot = FrameResourceManager::Get().GetActiveFrameSlot();
        const u64 frame_count = context.GetFrameCount();
        auto block = material->GetPropertyBlockForFrame(pass, frame_slot, frame_count, *frame_allocator, true);
        check(block._data != nullptr && block._size >= 48u && block._gpu_handle != 0u,
              "material produces an uploaded cbuffer block");
        check(std::memcmp(block._data + 16u, &kViewport, sizeof(kViewport)) == 0,
              "cached block retains viewport at byte 16");
        check(std::memcmp(block._data + 32u, &kSunScreenPos, sizeof(kSunScreenPos)) == 0,
              "cached block retains sun position at byte 32");

        auto *upload_resource = block._upload_buffer->NativeResource().As<ID3D12Resource>();
        const u64 upload_base = upload_resource->GetGPUVirtualAddress();
        const u64 upload_offset = block._gpu_handle - upload_base;
        D3D12_RANGE read_range{static_cast<SIZE_T>(upload_offset), static_cast<SIZE_T>(upload_offset + 48u)};
        D3D12_RANGE no_write{};
        u8 *mapped_upload = nullptr;
        check(SUCCEEDED(upload_resource->Map(0u, &read_range, reinterpret_cast<void **>(&mapped_upload))),
              "frame upload page maps for byte inspection");
        check(std::memcmp(mapped_upload + upload_offset + 24u, &kViewport.z, sizeof(f32) * 2u) == 0,
              "uploaded bytes 24-31 contain viewport zw");
        check(std::memcmp(mapped_upload + upload_offset + 32u, &kSunScreenPos, sizeof(kSunScreenPos)) == 0,
              "uploaded bytes 32-47 contain sun screen position");
        upload_resource->Unmap(0u, &no_write);

        const auto draw_state = material->CaptureDrawState(pass, frame_slot, frame_count, *frame_allocator,
                                                            Shader::CaptureGlobalResourceSnapshot());
        bool cbuffer_bound = false;
        for (u16 index = 0u; index < draw_state._bindings._entry_count; ++index)
        {
            const auto &binding = draw_state._bindings._entries[index];
            cbuffer_bound |= binding._resource_type == EBindResDescType::kConstBufferRaw && binding._slot == 0u &&
                             binding._addi_info._gpu_handle == block._gpu_handle;
        }
        check(cbuffer_bound, "draw snapshot binds this upload address at root parameter zero for shader b1");

        TextureDesc texture_desc;
        texture_desc._width = texture_desc._height = 64u;
        texture_desc._depth = texture_desc._mip_num = 1u;
        texture_desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        texture_desc._dimension = ETextureDimension::kTex2D;
        texture_desc._is_linear = true;
        auto target = RenderTexture::Create(64u, 64u, "LensFlareCBufferSmokeTarget", ERenderTargetFormat::kRGBAFloat,
                                            false, true, false);
        context.CreateResourceSync(target.get());
        auto command = CommandBufferPool::Get("LensFlareCBufferSmokeDraw");
        command->SetRenderTarget(target.get());
        command->SetViewport(Rect(0, 0, 64, 64));
        command->SetScissorRect(Rect(0, 0, 64, 64));
        command->ClearRenderTarget(Color(0.f, 0.f, 0.f, 0.f));
        command->DrawProcedural(material.get(), pass, 6u, 1u);
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();

        auto *native_target = target->NativeResource().As<ID3D12Resource>();
        const auto native_desc = native_target->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0u;
        UINT64 row_bytes = 0u, readback_size = 0u;
        device->GetCopyableFootprints(&native_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &readback_size);
        auto readback_heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(readback_size);
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        check(SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "GPU result readback buffer allocates");
        auto copy = CommandBufferPool::Get("LensFlareCBufferSmokeReadback");
        copy->RequireState(target.get(), EResourceState::kCopySource);
        copy->RecordNativeCallback([native_target, readback, footprint](RHICommandBuffer *recording)
        {
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = native_target;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            auto *native_recording = static_cast<dx::D3DCommandBuffer *>(recording);
            native_recording->RetainResource(readback.Get());
            native_recording->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
        });
        context.ExecuteCommandBufferSync(copy);
        CommandBufferPool::Release(copy);
        context.WaitForGpu();
        const D3D12_RANGE readback_range{0u, static_cast<SIZE_T>(readback_size)};
        const D3D12_RANGE no_read{};
        u8 *mapped_readback = nullptr;
        check(SUCCEEDED(readback->Map(0u, &readback_range, reinterpret_cast<void **>(&mapped_readback))),
              "GPU result readback maps after fence completion");
        u32 expected_pixels = 0u, viewport_alias_pixels = 0u;
        for (u32 y = 0u; y < 64u; ++y)
            for (u32 x = 0u; x < 64u; ++x)
            {
                std::array<f32, 4> pixel{};
                const u64 offset = footprint.Offset + static_cast<u64>(y) * footprint.Footprint.RowPitch + x * 16u;
                std::memcpy(pixel.data(), mapped_readback + offset, sizeof(pixel));
                if (pixel[0] > .25f)
                {
                    if (x >= 40u && x <= 47u && y >= 8u && y <= 15u) ++expected_pixels;
                    if (x >= 32u && x <= 39u && y >= 20u && y <= 27u) ++viewport_alias_pixels;
                }
            }
        readback->Unmap(0u, &no_read);
        check(expected_pixels > 0u, "GPU rasterization places flare using SunScreenPos xy");
        check(viewport_alias_pixels == 0u, "GPU rasterization does not use viewport zw as SunScreenPos xy");

        std::ofstream(directory / "lens-flare-cbuffer-smoke.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"expected_pixels\":" << expected_pixels
            << ",\"viewport_alias_pixels\":" << viewport_alias_pixels << "}\n";
        readback.Reset();
        target.reset();
        elements.reset();
        visibility.reset();
        material.reset();
        shader.reset();
        context.EndFrame();
        context.WaitForGpu();
#else
        throw std::runtime_error("Lens flare cbuffer validation requires Debug");
#endif
    }
}
