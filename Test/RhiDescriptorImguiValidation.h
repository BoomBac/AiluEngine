#include "RHI/DX12/D3DFormat.h"
#pragma once
#include "RhiDescriptorValidation.h"
#include "RHI/DX12/DescriptorManager.h"
#if AILU_RHI_VALIDATE_IMGUI
#include "Render/ImGuiRenderer.h"
#include "RHI/DX12/D3DTexture.h"
#include "imgui.h"
#include "backends/imgui_impl_dx12.h"
#include "backends/imgui_impl_win32.h"
#endif

namespace Ailu::Tests
{
    inline void RunDescriptorImgui(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_RHI_VALIDATE_IMGUI
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &allocator = *static_cast<D3DContext &>(context).ValidationDescriptorAllocator();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        RequirePool(ImGui::GetCurrentContext() != nullptr, "Legacy ImGui context is unavailable");
        const DXGI_FORMAT format = ConvertToDXGIFormat(RenderConstants::kColorRange == EColorRange::kLDR
            ? RenderConstants::kLDRFormat : RenderConstants::kHDRFormat);
        RequirePool(format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R8G8B8A8_UNORM, "Unsupported ImGui oracle target format");
        const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(format, 64u, 64u, 1u, 1u, 1u, 0u, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        auto default_heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT), readback_heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        ComPtr<ID3D12Resource> target_resource, readback;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
            nullptr, IID_PPV_ARGS(&target_resource))), "ImGui target creation failed");
        D3DResource target(target_resource);
        target._state_id = {0xF0001200u, 1u};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        u64 readback_size = 0u;
        device->GetCopyableFootprints(&desc, 0u, 1u, 0u, &footprint, nullptr, nullptr, &readback_size);
        const auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(readback_size);
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr, IID_PPV_ARGS(&readback))), "ImGui readback creation failed");
        D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
        rtv_desc.NumDescriptors = 1u; rtv_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        ComPtr<ID3D12DescriptorHeap> rtv;
        RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&rtv))), "ImGui RTV creation failed");
        const auto rtv_handle = rtv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(target.Get(), nullptr, rtv_handle);
        u32 platform_windows = 0u, checked = 0u;
        std::ofstream trace(directory / "imgui-descriptors.csv");
        trace << "round,handle,ring_before,ring_after,owners_after,secondary_windows,pixels_checked\n";
        for (u32 round = 0u; round < 3u; ++round)
        {
            TextureDesc texture_desc;
            texture_desc._width = texture_desc._height = 4u;
            texture_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
            texture_desc._mip_num = 1u;
            texture_desc._is_readable = true;
            Ref<Texture2D> texture;
            Ref<RenderTexture> preview;
            ComPtr<ID3D12DescriptorHeap> preview_rtv;
            if (round == 2u)
            {
                texture_desc._is_color_target = true;
                preview = RenderTexture::Create(texture_desc, "DESC ImGui versioned render target");
                context.EndFrame(); context.WaitForGpu();
                RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&rtv_desc, IID_PPV_ARGS(&preview_rtv))), "Preview RTV creation failed");
                auto *preview_native = static_cast<D3DRenderTexture *>(preview.get());
                const auto preview_handle = preview_rtv->GetCPUDescriptorHandleForHeapStart();
                device->CreateRenderTargetView(preview_native->Resource().Get(), nullptr, preview_handle);
                auto initialize = RHICommandBufferPool::Get("DESC ImGui initialize old render target");
                auto *initialize_native = static_cast<D3DCommandBuffer *>(initialize.get());
                initialize_native->RequireState(preview_native->Resource(), EResourceState::kRenderTarget);
                constexpr float kRed[4]{1.0f, 0.0f, 0.0f, 1.0f};
                initialize_native->NativeCmdList()->ClearRenderTargetView(preview_handle, kRed, 0u, nullptr);
                context.WaitForFence(context.ExecuteRHICommandBuffers({initialize.get()}));
                RHICommandBufferPool::Release(initialize);
            }
            else
            {
                texture = Texture2D::Create(texture_desc);
                std::array<u8, 64> pixels{};
                for (u32 index = 0u; index < 16u; ++index) { pixels[index * 4u] = 255u; pixels[index * 4u + 3u] = 255u; }
                texture->SetPixelData(pixels.data(), 0u, 0u); texture->ApplySync(); context.WaitForGpu();
            }
            allocator.CollectCompleted();
            ImGuiRenderer::Get().BeginFrame();
            ImGui_ImplDX12_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
            auto *main = ImGui::GetMainViewport();
            const u64 handle = preview ? preview->ColorTexture(Texture::kMainSRVIndex) : texture->GetNativeTextureHandle();
            RequirePool(handle != 0u, "ImGui texture getter returned no descriptor");
            ImGui::SetNextWindowViewport(main->ID);
            ImGui::SetNextWindowPos(main->Pos); ImGui::SetNextWindowSize(ImVec2(64.0f, 64.0f));
            ImGui::Begin("DESC primary", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
            ImGui::SetCursorScreenPos(ImVec2(main->Pos.x + 8.0f, main->Pos.y + 8.0f));
            ImGui::Image((ImTextureID)(uintptr_t)handle, ImVec2(16.0f, 16.0f)); ImGui::End();
            ImGui::SetNextWindowPos(ImVec2(main->Pos.x + main->Size.x + 96.0f, main->Pos.y));
            ImGui::SetNextWindowSize(ImVec2(96.0f, 96.0f));
            ImGui::Begin("DESC platform", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            ImGui::Image((ImTextureID)(uintptr_t)handle, ImVec2(16.0f, 16.0f)); ImGui::End();
            ImGui::Render();
            // Staging view and native wrapper disappear before ImGui consumes the returned GPU handle.
            if (texture)
            {
                texture->ReleaseView(Texture::kSRV, 0u); texture->Release(); texture.reset();
            }
            else
            {
                auto update = RHICommandBufferPool::Get("DESC ImGui replace preview after querying handle");
                preview->Upload(&context, update.get(), nullptr);
                context.WaitForFence(context.ExecuteRHICommandBuffers({update.get()}));
                RHICommandBufferPool::Release(update);
                preview.reset();
            }
            const auto before = allocator.ReadValidationStatistics();
            auto command = RHICommandBufferPool::Get("DESC ImGui primary and platform");
            auto *native = static_cast<D3DCommandBuffer *>(command.get());
            native->RequireState(target, EResourceState::kRenderTarget);
            native->NativeCmdList()->OMSetRenderTargets(1u, &rtv_handle, FALSE, nullptr);
            constexpr float kBlack[4]{0.0f, 0.0f, 0.0f, 1.0f};
            native->NativeCmdList()->ClearRenderTargetView(rtv_handle, kBlack, 0u, nullptr);
            ImGuiRenderer::Get().Render(command.get());
            for (auto *viewport : ImGui::GetPlatformIO().Viewports)
                if (viewport != main && viewport->PlatformHandle != nullptr)
                {
                    ++platform_windows;
                    ShowWindow(static_cast<HWND>(viewport->PlatformHandle), SW_HIDE);
                }
            native->RequireState(target, EResourceState::kCopySource);
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = target.Get(); source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.pResource = readback.Get(); destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            native->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
            context.WaitForFence(context.ExecuteRHICommandBuffers({command.get()}));
            RHICommandBufferPool::Release(command); allocator.CollectCompleted();
            u8 *mapped = nullptr;
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(readback_size)}, no_write{0u, 0u};
            RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&mapped))), "ImGui readback map failed");
            bool matches = true;
            for (u32 y = 10u; y < 22u; ++y)
                for (u32 x = 10u; x < 22u; ++x)
                {
                    const u8 *pixel = mapped + footprint.Offset + y * footprint.Footprint.RowPitch +
                        x * (format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u : 4u);
                    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT)
                    {
                        const auto *rgba = reinterpret_cast<const u16 *>(pixel);
                        matches &= rgba[0] == 0x3C00u && rgba[1] == 0u && rgba[2] == 0u && rgba[3] == 0x3C00u;
                    }
                    else matches &= pixel[0] == 255u && pixel[1] == 0u && pixel[2] == 0u && pixel[3] == 255u;
                    ++checked;
                }
            readback->Unmap(0u, &no_write);
            RequirePool(matches, "ImGui read a replaced/freed descriptor instead of the original red texture");
            const auto after = allocator.ReadValidationStatistics();
            trace << round << ',' << handle << ',' << before._ring_used << ',' << after._ring_used << ',' << after._recording_owners
                << ',' << platform_windows << ',' << checked << '\n';
            context.EndFrame(); context.WaitForGpu();
        }
        ImGui::DestroyPlatformWindows();
        RequirePool(platform_windows > 0u, "ImGui secondary platform window path did not execute");
        std::ofstream(directory / "imgui-oracle.json") << "{\"status\":\"PASS\",\"rounds\":3,\"pixels_checked\":" << checked
            << ",\"platform_windows\":" << platform_windows << ",\"format\":" << static_cast<u32>(format) << "}\n";
#else
        throw std::runtime_error("Legacy ImGui descriptor validation requires the configured ImGui backend");
#endif
    }
}
