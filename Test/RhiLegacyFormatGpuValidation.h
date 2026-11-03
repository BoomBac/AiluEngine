#pragma once

#include "Assets/TextureArtifact.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DTexture.h"
#include "RhiFramePoolValidation.h"
#include <array>
#include <cstring>
#include <d3d12sdklayers.h>
#include <filesystem>
#include <fstream>

namespace Ailu::Tests
{
    struct LegacyFormatGpuCase
    {
        const char *_name;
        EALGFormat _format;
        DXGI_FORMAT _native_format;
        u32 _bytes_per_block;
        bool _compressed;
    };

    inline u64 LegacyFormatDebugErrors(ID3D12InfoQueue *queue, u64 start)
    {
        if (queue == nullptr) return 0;
        u64 errors = 0;
        const auto end = queue->GetNumStoredMessagesAllowedByRetrievalFilter();
        for (u64 index = start; index < end; ++index)
        {
            SIZE_T size = 0;
            RequirePool(SUCCEEDED(queue->GetMessage(index, nullptr, &size)), "Legacy format diagnostic size");
            Vector<u8> storage(size);
            auto *message = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
            RequirePool(SUCCEEDED(queue->GetMessage(index, message, &size)), "Legacy format diagnostic read");
            if (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR || message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) ++errors;
        }
        return errors;
    }

    inline void RunLegacyFormatUpload(const LegacyFormatGpuCase &test, std::ofstream &csv)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        TextureArtifact artifact;
        artifact._desc._width = test._compressed ? 20u : 7u;
        artifact._desc._height = test._compressed ? 28u : 5u;
        artifact._desc._mip_count = test._compressed ? 5u : 3u;
        artifact._desc._format = test._format;
        artifact._desc._dimension = Render::ETextureDimension::kTex2D;
        artifact._desc._is_linear = true;
        artifact._desc._is_readable = true;
        const u32 block_extent = test._compressed ? 4u : 1u;
        Vector<u64> row_sizes;
        Vector<u32> row_counts;
        for (u32 mip = 0; mip < artifact._desc._mip_count; ++mip)
        {
            const u32 width = (std::max)(1u, artifact._desc._width >> mip);
            const u32 height = (std::max)(1u, artifact._desc._height >> mip);
            // Independent oracle: do not use the new production FormatInfo/footprint calculations here.
            const u64 row_bytes = ((width + block_extent - 1u) / block_extent) * test._bytes_per_block;
            const u32 rows = (height + block_extent - 1u) / block_extent;
            row_sizes.push_back(row_bytes);
            row_counts.push_back(rows);
            artifact._subresources.push_back({artifact._pixel_data.size(), row_bytes * rows});
            for (u64 index = 0; index < row_bytes * rows; ++index)
                artifact._pixel_data.push_back(static_cast<u8>((index * 37u + mip * 19u + static_cast<u32>(test._format)) & 255u));
        }
        AssetArtifactKey key;
        key._source_hash = 0x4d35466f726d6174ull;
        key._importer_version = 2u;
        key._artifact_version = 3u;
        Vector<u8> serialized;
        RequirePool(SerializeTextureArtifact(artifact, key, serialized), "Legacy GPU artifact serialize");
        TextureArtifact restored;
        RequirePool(DeserializeTextureArtifact(serialized, key, restored), "Legacy GPU artifact decode");
        RequirePool(restored._desc._format == test._format && restored._pixel_data == artifact._pixel_data, "Legacy GPU artifact exact payload");
        auto texture = CreateTextureFromArtifact(restored);
        RequirePool(texture != nullptr && texture->PixelFormat() == test._format, "Legacy GPU CreateTextureFromArtifact");
        auto recording = RHICommandBufferPool::Get("FMT legacy artifact upload/readback");
        try
        {
            texture->Upload(&context, recording.get(), nullptr);
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            RequirePool(native != nullptr && native->GetDesc().Format == test._native_format, "Legacy GPU native format preserved");
            const auto desc = native->GetDesc();
            RequirePool(desc.MipLevels == artifact._desc._mip_count && desc.Width == artifact._desc._width &&
                        desc.Height == artifact._desc._height, "Legacy GPU dimensions/mips preserved");
            Vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(desc.MipLevels);
            Vector<UINT> native_rows(desc.MipLevels);
            Vector<UINT64> native_row_bytes(desc.MipLevels);
            UINT64 total_bytes = 0;
            device->GetCopyableFootprints(&desc, 0, desc.MipLevels, 0, footprints.data(), native_rows.data(), native_row_bytes.data(), &total_bytes);
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            const auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
            ComPtr<ID3D12Resource> readback;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Legacy GPU readback allocation");
            auto *commands = static_cast<D3DCommandBuffer *>(recording.get());
            texture->RequireState(recording.get(), EResourceState::kCopySource);
            for (u32 mip = 0; mip < desc.MipLevels; ++mip)
            {
                RequirePool(native_rows[mip] == row_counts[mip] && native_row_bytes[mip] == row_sizes[mip], "Legacy GPU native block layout oracle");
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = readback.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                destination.PlacedFootprint = footprints[mip];
                D3D12_TEXTURE_COPY_LOCATION source{};
                source.pResource = native;
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                source.SubresourceIndex = mip;
                commands->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            }
            const u64 fence = context.ExecuteRHICommandBuffers({recording.get()});
            texture->SetCreatedFence(fence);
            context.WaitForFence(fence);
            RequirePool(context.GetFenceValueGPU() >= fence, "Legacy GPU readback actual completion");
            const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{0, 0};
            u8 *mapped = nullptr;
            RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Legacy GPU readback map");
            bool matches = true;
            for (u32 mip = 0; mip < desc.MipLevels; ++mip)
                for (u32 row = 0; row < row_counts[mip]; ++row)
                {
                    const auto *actual = mapped + footprints[mip].Offset + static_cast<u64>(row) * footprints[mip].Footprint.RowPitch;
                    const auto *expected = artifact._pixel_data.data() + artifact._subresources[mip]._offset + row * row_sizes[mip];
                    matches &= std::memcmp(actual, expected, static_cast<size_t>(row_sizes[mip])) == 0;
                }
            readback->Unmap(0, &no_write);
            RequirePool(matches, "Legacy GPU bytes differ from independent original payload");
            csv << "artifact," << test._name << ',' << static_cast<u32>(test._format) << ',' << test._native_format << ','
                << desc.MipLevels << ',' << artifact._pixel_data.size() << ',' << fence << ",PASS,none\n";
            RHICommandBufferPool::Release(recording);
        }
        catch (...)
        {
            RHICommandBufferPool::Release(recording);
            throw;
        }
    }

    inline void RunLegacyNormalFormatUpload(const LegacyFormatGpuCase &test, std::ofstream &csv)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        TextureDesc desc;
        desc._width = 7;
        desc._height = 5;
        desc._mip_num = 1;
        desc._format = test._format;
        desc._is_linear = true;
        desc._is_readable = true;
        auto texture = Texture2D::Create(desc);
        // Fail before copying/reading if the legacy helper allocates the old four-byte fallback for RG8.
        RequirePool(texture != nullptr && GetPixelByteSize(test._format) == 2u && texture->GetSize() == 70u,
                    "Ordinary RG8 allocation must use two bytes per pixel");
        std::array<u8, 70> payload{};
        for (u32 index = 0; index < payload.size(); ++index)
            payload[index] = static_cast<u8>(index * 43u + static_cast<u32>(test._format));
        texture->SetPixelData(payload.data(), 0);
        RequirePool(texture->ImportedPixelData().empty() && texture->ImportedSubresources().empty(), "Ordinary RG8 bypasses imported upload path");
        RequirePool(std::memcmp(texture->GetPixelData(0), payload.data(), payload.size()) == 0, "Ordinary RG8 CPU payload preserved");
        auto recording = RHICommandBufferPool::Get("FMT ordinary RG8 upload/readback");
        try
        {
            texture->Upload(&context, recording.get(), nullptr);
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            RequirePool(native != nullptr && native->GetDesc().Format == test._native_format, "Ordinary RG8 native format preserved");
            const auto native_desc = native->GetDesc();
            RequirePool(native_desc.Width == 7u && native_desc.Height == 5u && native_desc.MipLevels == 1u, "Ordinary RG8 native dimensions");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows = 0;
            UINT64 row_bytes = 0, total_bytes = 0;
            device->GetCopyableFootprints(&native_desc, 0, 1, 0, &footprint, &rows, &row_bytes, &total_bytes);
            RequirePool(rows == 5u && row_bytes == 14u, "Ordinary RG8 independent row pitch oracle");
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            const auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
            ComPtr<ID3D12Resource> readback;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Ordinary RG8 readback allocation");
            texture->RequireState(recording.get(), EResourceState::kCopySource);
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = 0;
            static_cast<D3DCommandBuffer *>(recording.get())->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            const u64 fence = context.ExecuteRHICommandBuffers({recording.get()});
            texture->SetCreatedFence(fence);
            context.WaitForFence(fence);
            RequirePool(context.GetFenceValueGPU() >= fence, "Ordinary RG8 actual GPU completion");
            const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{0, 0};
            u8 *mapped = nullptr;
            RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Ordinary RG8 readback map");
            bool matches = true;
            for (u32 row = 0; row < 5u; ++row)
                matches &= std::memcmp(mapped + footprint.Offset + static_cast<u64>(row) * footprint.Footprint.RowPitch,
                                       payload.data() + row * 14u, 14u) == 0;
            readback->Unmap(0, &no_write);
            RequirePool(matches, "Ordinary RG8 GPU bytes differ from independent payload");
            csv << "ordinary," << test._name << ',' << static_cast<u32>(test._format) << ',' << test._native_format << ",1,70," << fence << ",PASS,none\n";
            const auto physical_before = texture->GetPhysicalTextureDesc();
            const auto view_desc_before = RHI::DefaultTextureViewDesc(physical_before);
            const auto view_before = texture->GetOrCreateTextureView(view_desc_before);
            RequirePool(texture->IsTextureViewValid(view_before), "Ordinary RG8 typed view must be live before invalid recreation");
            const u64 size_before = texture->GetSize(), memory_before = GpuResource::TotalMemSize();
            const auto format_before = texture->PixelFormat();
            const u16 width_before = texture->Width(), height_before = texture->Height();
            std::array<u8, 70> cpu_before{};
            RequirePool(texture->GetPixelData(0) != nullptr, "Ordinary RG8 readable CPU payload must survive upload");
            std::memcpy(cpu_before.data(), texture->GetPixelData(0), cpu_before.size());
            auto invalid_desc = desc;
            invalid_desc._format = EALGFormat::kALGFormatUNKOWN;
            invalid_desc._width = 11;
            invalid_desc._height = 13;
            bool recreate_rejected = false;
            try { texture->ReCreate(invalid_desc); }
            catch (const std::invalid_argument &) { recreate_rejected = true; }
            RequirePool(recreate_rejected && texture->NativeResource().As<ID3D12Resource>() == native,
                        "Invalid RG8 recreation must reject before releasing the existing native resource");
            RHI::TextureViewDesc retained_view;
            RequirePool(texture->IsTextureViewValid(view_before) && texture->TryGetTextureViewDesc(view_before, retained_view) &&
                        retained_view == view_desc_before, "Invalid RG8 recreation must preserve the existing typed view and generation");
            const auto retained_desc = native->GetDesc();
            RequirePool(retained_desc.Format == native_desc.Format && retained_desc.Width == native_desc.Width &&
                        retained_desc.Height == native_desc.Height && retained_desc.MipLevels == native_desc.MipLevels &&
                        texture->PixelFormat() == format_before && texture->Width() == width_before && texture->Height() == height_before &&
                        RHI::CanonicalTextureEqual(texture->GetPhysicalTextureDesc(), physical_before),
                        "Invalid RG8 recreation must preserve native and physical texture metadata");
            RequirePool(texture->GetSize() == size_before && GpuResource::TotalMemSize() == memory_before &&
                        texture->GetPixelData(0) != nullptr &&
                        std::memcmp(texture->GetPixelData(0), cpu_before.data(), cpu_before.size()) == 0 &&
                        std::memcmp(texture->GetPixelData(0), payload.data(), payload.size()) == 0,
                        "Invalid RG8 recreation must preserve readable CPU bytes and resource bookkeeping");
            csv << "recreate-negative," << test._name << ',' << static_cast<u32>(test._format) << ',' << test._native_format
                << ",1,70," << fence << ",PASS,recreate\n";
            RHICommandBufferPool::Release(recording);
        }
        catch (...)
        {
            RHICommandBufferPool::Release(recording);
            throw;
        }
    }

    inline void RunLegacyFormatGpu(const std::filesystem::path &output)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        ComPtr<ID3D12InfoQueue> diagnostics;
        device->QueryInterface(IID_PPV_ARGS(&diagnostics));
        const u64 diagnostic_start = diagnostics ? diagnostics->GetNumStoredMessagesAllowedByRetrievalFilter() : 0;
        std::ofstream csv(output / "legacy-format-gpu.csv");
        csv << "kind,name,legacy_format,native_format,mips,bytes,fence,result,rejection_stage\n";
        constexpr LegacyFormatGpuCase kOrdinaryCases[] = {
            {"RG8-Unorm", EALGFormat::kALGFormatR8G8_UNORM, DXGI_FORMAT_R8G8_UNORM, 2, false},
            {"RG8-Uint", EALGFormat::kALGFormatR8G8_UINT, DXGI_FORMAT_R8G8_UINT, 2, false},
            {"RG8-Snorm", EALGFormat::kALGFormatR8G8_SNORM, DXGI_FORMAT_R8G8_SNORM, 2, false},
            {"RG8-Sint", EALGFormat::kALGFormatR8G8_SINT, DXGI_FORMAT_R8G8_SINT, 2, false},
        };
        for (const auto &test : kOrdinaryCases) RunLegacyNormalFormatUpload(test, csv);
        constexpr LegacyFormatGpuCase kCases[] = {
            {"RGBA8-linear", EALGFormat::kALGFormatR8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 4, false},
            {"RGBA8-sRGB", EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 4, false},
            {"RGBA16F-HDR", EALGFormat::kALGFormatR16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, false},
            {"R32F", EALGFormat::kALGFormatR32_FLOAT, DXGI_FORMAT_R32_FLOAT, 4, false},
            {"BC1", EALGFormat::kALGFormatBC1_UNORM, DXGI_FORMAT_BC1_UNORM, 8, true},
            {"BC1-sRGB", EALGFormat::kALGFormatBC1_UNORM_SRGB, DXGI_FORMAT_BC1_UNORM_SRGB, 8, true},
            {"BC3", EALGFormat::kALGFormatBC3_UNORM, DXGI_FORMAT_BC3_UNORM, 16, true},
            {"BC5", EALGFormat::kALGFormatBC5_UNORM, DXGI_FORMAT_BC5_UNORM, 16, true},
            {"BC6H-UF16", EALGFormat::kALGFormatBC6H_UF16, DXGI_FORMAT_BC6H_UF16, 16, true},
            {"BC6H-SF16", EALGFormat::kALGFormatBC6H_SF16, DXGI_FORMAT_BC6H_SF16, 16, true},
            {"BC7", EALGFormat::kALGFormatBC7_UNORM, DXGI_FORMAT_BC7_UNORM, 16, true},
            {"BC7-sRGB", EALGFormat::kALGFormatBC7_UNORM_SRGB, DXGI_FORMAT_BC7_UNORM_SRGB, 16, true},
        };
        for (const auto &test : kCases) RunLegacyFormatUpload(test, csv);
        const std::array<std::pair<EALGFormat, DXGI_FORMAT>, 4> depth_cases{{
            {EALGFormat::kALGFormatD16_UNORM, DXGI_FORMAT_R16_TYPELESS},
            {EALGFormat::kALGFormatD24S8_UINT, DXGI_FORMAT_R24G8_TYPELESS},
            {EALGFormat::kALGFormatD32_FLOAT, DXGI_FORMAT_R32_TYPELESS},
            {EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32G8X24_TYPELESS},
        }};
        for (const auto &[format, native_format] : depth_cases)
        {
            TextureDesc desc;
            desc._width = desc._height = 8;
            desc._format = format;
            desc._is_linear = true;
            desc._is_depth_target = true;
            desc._is_color_target = false;
            auto texture = RenderTexture::Create(desc, "FMT legacy depth");
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            RequirePool(native != nullptr && native->GetDesc().Format == native_format &&
                        (native->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0, "Legacy depth resource/DSV creation");
            csv << "depth,DSV," << static_cast<u32>(format) << ',' << native_format << ",1,0,0,PASS,none\n";
        }
        const std::array<std::pair<EALGFormat, bool>, 4> rejected_cases{{
            {EALGFormat::kALGFormatUNKOWN, false},
            {EALGFormat::kALGFormatR8G8B8A8_TYPELESS, false},
            {EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, true},
            {EALGFormat::kALGFormatBC1_UNORM, true},
        }};
        std::ofstream accounting(output / "format-rejection-accounting.csv");
        accounting << "format,usage,before,after,expected_delta,rejection_stage\n";
        for (const auto &[format, storage] : rejected_cases)
        {
            TextureDesc desc;
            desc._width = desc._height = 4;
            desc._format = format;
            desc._is_random_access = storage;
            const u64 memory_before = GpuResource::TotalMemSize();
            Ref<Texture2D> texture;
            const char *rejection_stage = "constructor";
            bool rejected = false;
            try
            {
                texture = Texture2D::Create(desc);
                rejection_stage = "upload";
                auto recording = RHICommandBufferPool::Get("FMT rejected production texture");
                try { texture->Upload(&context, recording.get(), nullptr); }
                catch (...) { RHICommandBufferPool::Release(recording); throw; }
                RHICommandBufferPool::Release(recording);
            }
            catch (const std::invalid_argument &) { rejected = true; }
            const bool native_absent = !texture || texture->NativeResource()._res == nullptr;
            const u64 expected_delta = texture ? texture->GetSize() : 0;
            const u64 memory_after = GpuResource::TotalMemSize();
            const bool passed = rejected && native_absent && memory_after == memory_before + expected_delta;
            accounting << static_cast<u32>(format) << (storage ? ",storage," : ",sampled,") << memory_before << ','
                       << memory_after << ',' << expected_delta << ',' << rejection_stage << '\n';
            csv << "negative,2D," << static_cast<u32>(format) << ",0,0,0,0," << (passed ? "PASS" : "FAIL") << ',' << rejection_stage << '\n';
            accounting.flush();
            csv.flush();
            RequirePool(rejected && native_absent, "Legacy invalid format/usage must reject before native creation");
            // Constructor unwind must leave no bookkeeping delta. Upload rejection retains the original live resource accounting;
            // registry/Fence retirement remains deferred and is not claimed to be an immediate-destructor check here.
            RequirePool(memory_after == memory_before + expected_delta, "Rejected texture constructor/upload bookkeeping mismatch");
        }
        {
            TextureDesc desc;
            desc._width = desc._height = 4;
            desc._format = EALGFormat::kALGFormatBC1_UNORM;
            desc._is_color_target = true;
            desc._is_depth_target = false;
            const u64 memory_before = GpuResource::TotalMemSize();
            bool rejected = false;
            try { auto invalid_target = RenderTexture::Create(desc, "FMT rejected BC render target"); }
            catch (const std::invalid_argument &) { rejected = true; }
            RequirePool(rejected, "Legacy BC render target must reject in production upload");
            RequirePool(GpuResource::TotalMemSize() == memory_before + 4u, "Rejected render target must retain base bookkeeping");
            accounting << static_cast<u32>(desc._format) << ",attachment," << memory_before << ',' << GpuResource::TotalMemSize()
                       << ",4,factory\n";
            csv << "negative,BC-RTV," << static_cast<u32>(desc._format) << ",0,0,0,0,PASS,factory\n";
        }
        accounting.flush();
        RequirePool(accounting.good(), "Legacy format accounting evidence write");
        RunLegacyFormatUpload(kCases[0], csv);
        RequirePool(LegacyFormatDebugErrors(diagnostics.Get(), diagnostic_start) == 0, "Legacy format GPU debug layer error");
        csv.flush();
        RequirePool(csv.good(), "Legacy format evidence write");
    }
}
