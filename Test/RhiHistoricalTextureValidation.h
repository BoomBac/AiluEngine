#pragma once

#include "RhiLegacyFormatGpuValidation.h"
#include "BuildPipeline/PackageManifest.h"
#include <cstdlib>

namespace Ailu::Tests
{
    inline void RunHistoricalTextureValidation(const std::filesystem::path &output)
    {
        const auto *package_name = std::getenv("AILU_RHI_HISTORICAL_PACKAGE");
        if (package_name == nullptr) return;
        using namespace Render;
        using namespace RHI::DX12;
        const std::filesystem::path package(package_name);
        Build::PackageManifest manifest;
        String error;
        RequirePool(Build::PackageManifestReader::Load((package / "Data/manifest.json").wstring(), (package / "Data").wstring(),
            manifest, error, true), "Historical manifest and original payload hashes must validate");
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        std::ofstream csv(output / "historical-textures.csv");
        csv << "source,format,width,height,mips,bytes,submitted,completed,result\n";
        u32 count = 0;
        for (const auto &asset : manifest._assets)
        {
            if (asset._format != "cooked-texture-v1") continue;
            RequirePool(asset._has_artifact_key, "Historical texture retains its original full artifact key");
            const auto cooked = std::find_if(asset._files.begin(), asset._files.end(),
                [](const auto &file) { return file._role == "cooked"; });
            RequirePool(cooked != asset._files.end(), "Historical manifest identifies its cooked texture sidecar");
            const auto source_path = package / "Data" / cooked->_path;
            std::ifstream source_file(source_path, std::ios::binary);
            RequirePool(source_file.good(), "Open genuine historical texture payload");
            const Vector<u8> bytes(std::istreambuf_iterator<char>(source_file), {});
            TextureArtifact artifact;
            RequirePool(DeserializeTextureArtifact(bytes, asset._artifact_key, artifact), "Decode genuine historical texture with current production reader");
            Vector<u8> roundtrip;
            RequirePool(SerializeTextureArtifact(artifact, asset._artifact_key, roundtrip) && roundtrip == bytes,
                "Historical cooked texture format metadata and payload roundtrip byte exactly");
            RequirePool(artifact._desc._array_size == 1 && artifact._desc._depth == 1, "Historical fixture is an ordinary 2D mip chain");
            auto texture = CreateTextureFromArtifact(artifact);
            RequirePool(texture != nullptr, "Create genuine historical cooked texture");
            auto recording = RHICommandBufferPool::Get("M15 genuine historical texture upload/readback");
            try
            {
                texture->Upload(&context, recording.get(), nullptr);
                auto *resource = texture->NativeResource().As<ID3D12Resource>();
                RequirePool(resource != nullptr, "Historical texture has a real native resource");
                const auto desc = resource->GetDesc();
                RequirePool(desc.Width == artifact._desc._width && desc.Height == artifact._desc._height &&
                    desc.MipLevels == artifact._desc._mip_count, "Historical dimensions and mip chain are preserved");
                Vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(desc.MipLevels);
                Vector<UINT> rows(desc.MipLevels);
                Vector<UINT64> row_bytes(desc.MipLevels);
                UINT64 total_bytes = 0;
                device->GetCopyableFootprints(&desc, 0, desc.MipLevels, 0, footprints.data(), rows.data(), row_bytes.data(), &total_bytes);
                auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
                const auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
                Microsoft::WRL::ComPtr<ID3D12Resource> readback;
                RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Historical texture readback allocation");
                texture->RequireState(recording.get(), EResourceState::kCopySource);
                auto *commands = static_cast<D3DCommandBuffer *>(recording.get());
                for (u32 mip = 0; mip < desc.MipLevels; ++mip)
                {
                    RequirePool(mip < artifact._subresources.size() && artifact._subresources[mip]._size == rows[mip] * row_bytes[mip],
                        "Historical mip byte size agrees with native layout");
                    D3D12_TEXTURE_COPY_LOCATION destination{}, source{};
                    destination.pResource = readback.Get();
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    destination.PlacedFootprint = footprints[mip];
                    source.pResource = resource;
                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    source.SubresourceIndex = mip;
                    commands->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                }
                const auto submitted = context.ExecuteRHICommandBuffers({recording.get()});
                texture->SetCreatedFence(submitted);
                context.WaitForFence(submitted);
                const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{0, 0};
                u8 *mapped = nullptr;
                RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Map historical texture GPU readback");
                bool matches = true;
                for (u32 mip = 0; mip < desc.MipLevels; ++mip)
                    for (u32 row = 0; row < rows[mip]; ++row)
                        matches &= std::memcmp(mapped + footprints[mip].Offset + static_cast<u64>(row) * footprints[mip].Footprint.RowPitch,
                            artifact._pixel_data.data() + artifact._subresources[mip]._offset + row * row_bytes[mip], row_bytes[mip]) == 0;
                readback->Unmap(0, &no_write);
                RequirePool(matches, "Every genuine historical mip byte survives production GPU upload/readback");
                csv << source_path.string() << ',' << static_cast<u32>(artifact._desc._format) << ',' << desc.Width << ',' << desc.Height << ','
                    << desc.MipLevels << ',' << artifact._pixel_data.size() << ',' << submitted << ',' << context.GetFenceValueGPU() << ",PASS\n";
                ++count;
                RHICommandBufferPool::Release(recording);
            }
            catch (...)
            {
                RHICommandBufferPool::Release(recording);
                throw;
            }
        }
        csv.flush();
        RequirePool(count > 0 && csv.good(), "Genuine historical texture coverage and evidence are required");
    }
}
