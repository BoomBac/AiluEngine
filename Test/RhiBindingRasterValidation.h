#pragma once

#include "RhiFramePoolValidation.h"
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    inline bool ReadBindingRaster(Render::RenderTexture *texture, const std::array<float, 4> &expected, const std::filesystem::path &path)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        auto *native = texture->NativeResource().As<ID3D12Resource>();
        const auto native_desc = native->GetDesc();
        RequirePool(native_desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT, "Binding raster oracle requires native float4 pixels");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0;
        UINT64 row_bytes = 0, size = 0;
        device->GetCopyableFootprints(&native_desc, 0, 1, 0, &footprint, &rows, &row_bytes, &size);
        RequirePool(rows == texture->Height() && row_bytes == u64(texture->Width()) * 16, "Binding raster copy footprint mismatch");
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        const auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(size);
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Binding raster readback allocation failed");
        auto command = CommandBufferPool::Get("M10 independent raster readback");
        command->RequireState(texture, EResourceState::kCopySource);
        command->RecordNativeCallback([readback, native, footprint](RHICommandBuffer *recording)
        {
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            auto *command = static_cast<D3DCommandBuffer *>(recording);
            command->RetainResource(readback.Get());
            command->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        });
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        const D3D12_RANGE range{0, static_cast<SIZE_T>(size)}, no_write{};
        u8 *mapped = nullptr;
        RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Binding raster readback map failed");
        std::ofstream samples(path);
        samples << "x,y,channel,actual,expected\n";
        bool matches = true;
        for (u32 y = 0; y < texture->Height(); ++y)
            for (u32 x = 0; x < texture->Width(); ++x)
            {
                std::array<float, 4> actual{};
                std::memcpy(actual.data(), mapped + footprint.Offset + u64(y) * footprint.Footprint.RowPitch + x * 16, 16);
                for (unsigned channel = 0; channel < 4; ++channel)
                {
                    samples << x << ',' << y << ',' << channel << ',' << actual[channel] << ',' << expected[channel] << '\n' << std::flush;
                    matches &= actual[channel] == expected[channel];
                }
            }
        readback->Unmap(0, &no_write);
        return matches;
    }
}
