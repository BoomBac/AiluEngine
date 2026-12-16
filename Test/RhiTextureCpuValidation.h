#pragma once
#include <d3dx12.h>

#include "Assets/TextureArtifact.h"
#include "RhiFramePoolValidation.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    namespace TextureCpuDetail
    {
        struct ExpectedSubresource
        {
            u32 _width = 1, _height = 1, _depth = 1, _pixel_bytes = 1;
            Vector<u8> _bytes;
            u32 _block_width = 1, _block_height = 1;
        };

        // CPU expected bytes are generated from test coordinates and never read back from the texture's own CPU storage.
        inline void CheckReadback(Render::Texture *texture, const Vector<ExpectedSubresource> &expected, u32 expected_mips, u32 expected_layers,
                                  std::ofstream &observations, const char *name, u32 &checks, bool upload = true)
        {
            using namespace Render;
            using namespace RHI::DX12;
            auto &context = GraphicsContext::Get();
            auto *device = static_cast<D3DContext &>(context).GetDevice();
            if (upload)
                texture->ApplySync();
            else
                context.FlushPendingCommands();
            context.WaitForGpu();
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            RequirePool(native != nullptr, "CPU texture test upload did not create a native resource");
            const auto desc = native->GetDesc();
            RequirePool(desc.MipLevels == expected_mips && desc.Width == expected[0]._width && desc.Height == expected[0]._height &&
                        desc.DepthOrArraySize == (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? expected[0]._depth : expected_layers),
                        "CPU texture test native dimensions/mips disagree with independent requested values");
            Vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(expected.size());
            Vector<UINT> rows(expected.size());
            Vector<UINT64> row_sizes(expected.size());
            UINT64 total_bytes = 0;
            device->GetCopyableFootprints(&desc, 0, static_cast<UINT>(expected.size()), 0,
                                         footprints.data(), rows.data(), row_sizes.data(), &total_bytes);
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "CPU texture test readback allocation failed");
            auto command = RHICommandBufferPool::Get("TEX CPU independent payload readback");
            try
            {
                texture->RequireState(command.get(), EResourceState::kCopySource);
                auto *native_command = static_cast<D3DCommandBuffer *>(command.get())->NativeCmdList();
                for (u32 index = 0; index < expected.size(); ++index)
                {
                    const auto &reference = expected[index];
                    const u32 row_count = (reference._height + reference._block_height - 1u) / reference._block_height;
                    const u64 row_bytes = static_cast<u64>((reference._width + reference._block_width - 1u) / reference._block_width) * reference._pixel_bytes;
                    RequirePool(rows[index] == row_count && row_sizes[index] == row_bytes &&
                                footprints[index].Footprint.Depth == reference._depth, "CPU texture test native row/slice footprint mismatch");
                    D3D12_TEXTURE_COPY_LOCATION destination{};
                    destination.pResource = readback.Get();
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    destination.PlacedFootprint = footprints[index];
                    D3D12_TEXTURE_COPY_LOCATION source{};
                    source.pResource = native;
                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    source.SubresourceIndex = index;
                    native_command->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                }
                const auto fence = context.ExecuteRHICommandBuffers({command.get()});
                context.WaitForFence(fence);
                RequirePool(context.GetFenceValueGPU() >= fence, "CPU texture test mapped before actual completion fence");
                const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{0, 0};
                u8 *mapped = nullptr;
                RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "CPU texture test readback Map failed");
                bool matches = true;
                for (u32 index = 0; index < expected.size(); ++index)
                {
                    const auto &reference = expected[index];
                    const auto &footprint = footprints[index];
                    const u32 row_count = (reference._height + reference._block_height - 1u) / reference._block_height;
                    const u64 row_bytes = static_cast<u64>((reference._width + reference._block_width - 1u) / reference._block_width) * reference._pixel_bytes;
                    const u64 slice_bytes = row_bytes * row_count;
                    for (u32 z = 0; z < reference._depth; ++z)
                        for (u32 y = 0; y < row_count; ++y)
                        {
                            const auto *actual = mapped + footprint.Offset +
                                (static_cast<u64>(z) * rows[index] + y) * footprint.Footprint.RowPitch;
                            const auto *original = reference._bytes.data() + z * slice_bytes + y * row_bytes;
                            matches &= std::memcmp(actual, original, static_cast<size_t>(row_bytes)) == 0;
                            ++checks;
                        }
                    observations << name << ',' << index << ',' << reference._width << ',' << reference._height << ',' << reference._depth
                                 << ',' << reference._bytes.size() << ',' << footprint.Offset << ',' << footprint.Footprint.RowPitch
                                 << ',' << fence << ',' << context.GetFenceValueGPU() << ",PASS\n" << std::flush;
                }
                readback->Unmap(0, &no_write);
                RequirePool(matches, "CPU texture upload/readback differs from independently generated original bytes");
                RHICommandBufferPool::Release(command);
            }
            catch (...)
            {
                RHICommandBufferPool::Release(command);
                throw;
            }
        }
    }

    inline void RunTextureCpuValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace TextureCpuDetail;
        auto &context = GraphicsContext::Get();
        u32 checks = 0, rejected = 0, color_formats = 0;
        const auto require = [&checks](bool condition, const char *message) { RequirePool(condition, message); ++checks; };
        const auto rejects = [&rejected, &require](auto &&operation)
        {
            bool failed = false;
            try { operation(); }
            catch (const std::invalid_argument &) { failed = true; }
            catch (const std::out_of_range &) { failed = true; }
            require(failed, "Invalid CPU texture edit was not explicitly rejected");
            ++rejected;
        };
        struct ColorCase { EALGFormat _format; u32 _channels; bool _floating_point; bool _bgra; };
        const std::array formats = {
            ColorCase{EALGFormat::kALGFormatR8_UNORM, 1, false, false}, ColorCase{EALGFormat::kALGFormatR8G8_UNORM, 2, false, false},
            ColorCase{EALGFormat::kALGFormatR8G8B8A8_UNORM, 4, false, false}, ColorCase{EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, 4, false, false},
            ColorCase{EALGFormat::kALGFormatB8G8R8A8_UNORM, 4, false, true}, ColorCase{EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB, 4, false, true},
            ColorCase{EALGFormat::kALGFormatR32_FLOAT, 1, true, false}, ColorCase{EALGFormat::kALGFormatR32G32_FLOAT, 2, true, false},
            ColorCase{EALGFormat::kALGFormatR32G32B32_FLOAT, 3, true, false}, ColorCase{EALGFormat::kALGFormatR32G32B32A32_FLOAT, 4, true, false}};
        for (const auto &test : formats)
        {
            TextureDesc desc;
            desc._width = 3;
            desc._height = 2;
            desc._format = test._format;
            auto texture = Texture2D::Create(desc);
            const u32 pixel_bytes = test._channels * (test._floating_point ? 4u : 1u);
            auto *pixels = static_cast<u8 *>(texture->GetPixelData(0));
            std::memset(pixels, 0x5a, 6u * pixel_bytes);
            texture->SetPixel(2, 1, Color(.25f, .5f, .75f, 1.f), 0);
            for (u32 index = 0; index < 5u * pixel_bytes; ++index)
                require(pixels[index] == 0x5a, "SetPixel overwrote a neighboring pixel");
            const std::array<float, 4> float_color = {.25f, .5f, .75f, 1.f};
            const std::array<u8, 4> byte_color = {64, 128, 191, 255};
            if (test._floating_point)
                require(std::memcmp(pixels + 5u * pixel_bytes, float_color.data(), pixel_bytes) == 0, "Float CPU channel packing differs");
            else
                for (u32 channel = 0; channel < test._channels; ++channel)
                    require(pixels[5u * pixel_bytes + channel] == byte_color[test._bgra && channel < 3 ? 2u - channel : channel],
                            "UNORM/BGRA CPU encoded bytes differ; sRGB writes must not apply gamma");
            const auto unchanged = Vector<u8>(pixels, pixels + 6u * pixel_bytes);
            rejects([&] { texture->SetPixel(3, 0, Color(), 0); });
            rejects([&] { texture->SetPixel(0, 2, Color(), 0); });
            rejects([&] { texture->SetPixel(0, 0, Color(), 1); });
            require(std::memcmp(pixels, unchanged.data(), unchanged.size()) == 0, "Rejected CPU edit changed pixel data");
            texture->SetPixel32(0, 0, Color32(17, 34, 51, 68), 0);
            if (!test._floating_point)
            {
                const std::array<u8, 4> first = {17, 34, 51, 68};
                for (u32 channel = 0; channel < test._channels; ++channel)
                    require(pixels[channel] == first[test._bgra && channel < 3 ? 2u - channel : channel], "SetPixel32 did not store exact byte channels");
            }
            // Upload once so the existing resource-memory accounting has its usual matching allocation/destruction pair.
            texture->ApplySync();
            context.WaitForGpu();
            ++color_formats;
        }
        for (const auto format : {EALGFormat::kALGFormatR16_FLOAT, EALGFormat::kALGFormatR32_UINT, EALGFormat::kALGFormatBC1_UNORM})
        {
            TextureDesc desc;
            desc._width = desc._height = 4;
            desc._format = format;
            auto texture = Texture2D::Create(desc);
            auto *pixels = static_cast<u8 *>(texture->GetPixelData(0));
            const auto first = pixels[0];
            rejects([&] { texture->SetPixel(0, 0, Color(1.f, 0.f, 0.f, 1.f), 0); });
            require(pixels[0] == first, "Unsupported CPU format rejection changed pixel data");
            if (format == EALGFormat::kALGFormatBC1_UNORM)
            {
                u8 raw_block[8]{};
                rejects([&] { texture->SetPixelData(raw_block, 0, 0); });
            }
            texture->ApplySync();
            context.WaitForGpu();
        }

        std::ofstream observations(directory / "texture-cpu-readback.csv");
        observations << "kind,subresource,width,height,depth,bytes,placed_offset,row_pitch,submitted,completed,result\n";
        u32 volume_mips = 0, cube_subresources = 0, bc_cube_subresources = 0, partial_mips = 0;
        for (const bool full_chain : {false, true})
        {
            TextureDesc desc;
            desc._width = 3;
            desc._height = 9;
            desc._depth = 5;
            desc._mip_num = full_chain ? 2 : 1;
            if (full_chain) desc._dimension = ETextureDimension::kTex3D;
            desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
            auto texture = Texture3D::Create(desc);
            require(texture->GetPhysicalTextureDesc()._dimension == RHI::ETextureDimension::k3D &&
                        texture->GetPhysicalTextureDesc()._extent._depth == 5u,
                    "Texture3D authoring factory must preserve its implicit 3D dimension and depth");
            const u32 mip_count = full_chain ? 4u : 1u;
            require(texture->MipmapLevel() == mip_count, "Legacy 3D full-chain constructor policy changed");
            Vector<ExpectedSubresource> expected;
            for (u32 mip = 0; mip < mip_count; ++mip)
            {
                const u32 width = (std::max)(1u, 3u >> mip), height = (std::max)(1u, 9u >> mip), depth = (std::max)(1u, 5u >> mip);
                ExpectedSubresource reference{width, height, depth, 4};
                for (u32 z = 0; z < depth; ++z)
                    for (u32 y = 0; y < height; ++y)
                        for (u32 x = 0; x < width; ++x)
                        {
                            const Color32 color(static_cast<u8>(x + 17u * mip), static_cast<u8>(y + 31u), static_cast<u8>(z + 67u), 255);
                            texture->SetPixel32(static_cast<u16>(x), static_cast<u16>(y), static_cast<u16>(z), color, static_cast<u16>(mip));
                            reference._bytes.insert(reference._bytes.end(), {color.r, color.g, color.b, color.a});
                        }
                require(std::memcmp(texture->GetPixelData(static_cast<u16>(mip)), reference._bytes.data(), reference._bytes.size()) == 0,
                        "3D CPU tight mip layout differs from independent non-cubic coordinates");
                rejects([&] { texture->SetPixel(static_cast<u16>(width), 0, 0, Color(), static_cast<u16>(mip)); });
                rejects([&] { texture->SetPixel(0, static_cast<u16>(height), 0, Color(), static_cast<u16>(mip)); });
                rejects([&] { texture->SetPixel(0, 0, static_cast<u16>(depth), Color(), static_cast<u16>(mip)); });
                expected.push_back(std::move(reference));
            }
            rejects([&] { texture->SetPixel(0, 0, 0, Color(), static_cast<u16>(mip_count)); });
            CheckReadback(texture.get(), expected, mip_count, 1, observations, full_chain ? "volume-full" : "volume-single", checks);
            volume_mips += mip_count;
        }

        rejects([&] { CubeMap::Create(4, false, ETextureFormat::kBC1_UNorm, true, true); });
        rejects([&] { CubeMap::Create(16385, false, ETextureFormat::kRGBA32, true, false); });
        auto bc_cube = CubeMap::Create(8, true, ETextureFormat::kBC1_UNorm, true, false);
        require(bc_cube->MipmapLevel() == 4u && bc_cube->GetPhysicalTextureDesc()._mip_levels == 4u,
                "BC CubeMap canonical description lost its full mip chain");
        Vector<ExpectedSubresource> bc_expected;
        for (u32 face = 1; face <= 6; ++face)
            for (u32 mip = 0; mip < 4; ++mip)
            {
                const u32 width = 8u >> mip;
                ExpectedSubresource reference{width, width, 1, 8};
                reference._block_width = reference._block_height = 4u;
                // BC1 has eight bytes per 4x4 block, including complete blocks for 2x2 and 1x1 tail mips.
                const u32 byte_count = ((width + 3u) / 4u) * ((width + 3u) / 4u) * 8u;
                for (u32 index = 0; index < byte_count; ++index)
                    reference._bytes.push_back(static_cast<u8>((face * 37u + mip * 13u + index * 11u) & 255u));
                bc_cube->SetPixelData(static_cast<ECubemapFace>(face), reference._bytes.data(), static_cast<u16>(mip));
                const auto cpu_bytes = bc_cube->TryGetCpuMipData(static_cast<ECubemapFace>(face), static_cast<u16>(mip));
                require(cpu_bytes.size() == byte_count && std::memcmp(cpu_bytes.data(), reference._bytes.data(), byte_count) == 0,
                        "BC CubeMap CPU face/mip block payload differs from independent bytes");
                bc_expected.push_back(std::move(reference));
            }
        rejects([&] { bc_cube->SetPixel(ECubemapFace::kPositiveX, 0, 0, Color(), 0); });
        rejects([&] { bc_cube->SetPixel32(ECubemapFace::kPositiveX, 0, 0, Color32(), 0); });
        CheckReadback(bc_cube.get(), bc_expected, 4, 6, observations, "cube-bc1", checks);
        bc_cube_subresources = static_cast<u32>(bc_expected.size());
        auto cube = CubeMap::Create(4, true, ETextureFormat::kRGBA32, true, false);
        Vector<ExpectedSubresource> cube_expected;
        for (u32 face = 1; face <= 6; ++face)
            for (u32 mip = 0; mip < 3; ++mip)
            {
                const u32 width = 4u >> mip;
                ExpectedSubresource reference{width, width, 1, 4};
                for (u32 y = 0; y < width; ++y)
                    for (u32 x = 0; x < width; ++x)
                    {
                        const Color32 color(static_cast<u8>(face * 19u), static_cast<u8>(mip * 23u), static_cast<u8>(x + y * width), 255);
                        cube->SetPixel32(static_cast<ECubemapFace>(face), static_cast<u16>(x), static_cast<u16>(y), color, static_cast<u16>(mip));
                        reference._bytes.insert(reference._bytes.end(), {color.r, color.g, color.b, color.a});
                    }
                require(std::memcmp(cube->GetPixelData(static_cast<ECubemapFace>(face), static_cast<u16>(mip)),
                                    reference._bytes.data(), reference._bytes.size()) == 0, "Cube CPU face/mip packing differs");
                cube_expected.push_back(std::move(reference));
            }
        rejects([&] { cube->SetPixel(ECubemapFace::kUnknown, 0, 0, Color(), 0); });
        rejects([&] { cube->SetPixel(static_cast<ECubemapFace>(7), 0, 0, Color(), 0); });
        rejects([&] { cube->SetPixel(ECubemapFace::kPositiveX, 4, 0, Color(), 0); });
        rejects([&] { cube->SetPixel(ECubemapFace::kPositiveX, 0, 4, Color(), 0); });
        rejects([&] { cube->SetPixel(ECubemapFace::kPositiveX, 0, 0, Color(), 3); });
        require(cube->GetPixelData(ECubemapFace::kUnknown, 0) == nullptr && cube->GetPixelData(ECubemapFace::kPositiveX, 3) == nullptr,
                "Invalid cube face/mip exposed CPU memory");
        CheckReadback(cube.get(), cube_expected, 3, 6, observations, "cube", checks);
        cube_subresources = static_cast<u32>(cube_expected.size());

        TextureArtifact artifact;
        artifact._desc._width = artifact._desc._height = 8;
        artifact._desc._mip_count = 2;
        artifact._desc._dimension = ETextureDimension::kTex2D;
        artifact._desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        artifact._desc._is_linear = false;
        artifact._desc._is_readable = true;
        Vector<ExpectedSubresource> partial_expected;
        for (u32 mip = 0; mip < 2; ++mip)
        {
            const u32 width = 8u >> mip;
            ExpectedSubresource reference{width, width, 1, 4};
            for (u32 index = 0; index < width * width * 4; ++index) reference._bytes.push_back(static_cast<u8>((index * 13u + mip * 71u) & 255u));
            artifact._subresources.push_back({artifact._pixel_data.size(), reference._bytes.size()});
            artifact._pixel_data.insert(artifact._pixel_data.end(), reference._bytes.begin(), reference._bytes.end());
            partial_expected.push_back(std::move(reference));
        }
        auto partial = CreateTextureFromArtifact(artifact);
        require(partial && partial->MipmapLevel() == 2 && partial->GetSize() == 320 && partial->sRGB(),
                "Partial imported artifact did not preserve exact mip count, size or authoring sRGB");
        auto bad_subresources = partial->ImportedSubresources();
        bad_subresources[0]._size -= 1;
        rejects([&] { partial->SetImportedPixelData(artifact._pixel_data, bad_subresources); });
        require(partial->MipmapLevel() == 2 && partial->ImportedSubresources()[0]._size == 256,
                "Rejected imported layout mutated an existing valid mip chain");
        const auto payload = partial->GetCpuPayloadUsage();
        require(payload._available && payload._used_bytes >= artifact._pixel_data.size() &&
                    payload._used_bytes < artifact._pixel_data.size() + 256u,
                "Imported CPU payload unexpectedly retains an additional full mip shadow");
        partial->SetPixel(0u, 0u, {0.0f, 1.0f, 0.0f, 1.0f}, 0u);
        const std::array<u8, 4u> edited_pixel{0u, 255u, 0u, 255u};
        std::copy(edited_pixel.begin(), edited_pixel.end(), partial_expected[0]._bytes.begin());
        Vector<u8> edited_mip(partial_expected[1]._bytes.size(), 233u);
        partial->SetPixelData(edited_mip.data(), 1u);
        partial_expected[1]._bytes = edited_mip;
        CheckReadback(partial.get(), partial_expected, 2, 1, observations, "artifact-partial", checks);
        rejects([&] { partial->SetImportedPixelData(artifact._pixel_data, partial->ImportedSubresources()); });
        TextureDesc recreated_desc;
        recreated_desc._width = recreated_desc._height = 8u;
        recreated_desc._mip_num = 2u;
        recreated_desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        recreated_desc._is_linear = false;
        recreated_desc._is_readable = true;
        partial->ReCreate(recreated_desc);
        CheckReadback(partial.get(), partial_expected, 2, 1, observations, "artifact-recreated", checks);

        TextureArtifact region_artifact = artifact;
        region_artifact._desc._mip_count = 1u;
        region_artifact._subresources.resize(1u);
        region_artifact._pixel_data.resize(256u);
        auto region_texture = CreateTextureFromArtifact(region_artifact);
        require(region_texture != nullptr, "Imported region fixture could not create its canonical backing");
        ExpectedSubresource region_reference{8u, 8u, 1u, 4u};
        for (u32 index = 0u; index < 256u; ++index)
            region_reference._bytes.push_back(static_cast<u8>((index * 13u) & 255u));
        Vector<ExpectedSubresource> region_expected{region_reference};
        CheckReadback(region_texture.get(), region_expected, 1u, 1u, observations, "artifact-region-original", checks);
        const std::array<u8, 8u> region_bytes{11u, 22u, 33u, 44u, 55u, 66u, 77u, 88u};
        region_texture->UpdateRegion(0u, 2u, 3u, 2u, 1u, region_bytes, 8u);
        std::copy(region_bytes.begin(), region_bytes.end(), region_expected[0]._bytes.begin() + (3u * 8u + 2u) * 4u);
        CheckReadback(region_texture.get(), region_expected, 1u, 1u, observations, "artifact-region-updated", checks, false);
        partial_mips = 2;
        context.WaitForGpu();
        std::ofstream(directory / "texture-cpu-summary.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"color_formats\":" << color_formats << ",\"rejections\":" << rejected
            << ",\"volume_mips\":" << volume_mips << ",\"cube_subresources\":" << cube_subresources << ",\"partial_artifact_mips\":" << partial_mips
            << ",\"bc_cube_subresources\":" << bc_cube_subresources
            << ",\"oracle\":\"independent coordinate/byte payloads; all rows/slices/mips compared after completion fence\"}\n";
#else
        throw std::runtime_error("TEXTURE-CPU requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
