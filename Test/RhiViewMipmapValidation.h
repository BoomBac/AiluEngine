#pragma once
#include <d3dx12.h>
#include "RhiFramePoolValidation.h"
#include <array>
#include <cstring>
#include <vector>

namespace Ailu::Tests
{
    inline void RunViewMipmapValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        namespace dx = RHI::DX12;
        auto &context = Render::GraphicsContext::Get();
        auto *device = static_cast<dx::D3DContext &>(context).GetDevice();
        u32 checks = 0, cases = 0, generated_mips = 0, undispatched_tail_mips = 0;
        u64 verified_texels = 0;
        std::ofstream observations(directory / "view-mipmap.csv");
        observations << "case,mip,width,height,depth,kind,submitted,completed,result\n";
        const auto check = [&](bool valid, const char *message) { ++checks; RequirePool(valid, message); };
        constexpr std::array<float, 4> kConstant{.25f, .5f, .75f, 1.f};
        struct MipmapCase { u16 _size; bool _volume; bool _full_chain; u16 _generated_levels; };
        // Current 3D dispatch dimensions use floor(size / 8). Its second batch is zero for 128^3 and 32^3;
        // numerical acceptance covers only levels actually dispatched, while all binding slots must remain valid.
        constexpr std::array kCases{
            MipmapCase{128, true, true, 4}, MipmapCase{32, true, true, 4}, MipmapCase{16, true, true, 4},
            MipmapCase{8, true, true, 0}, MipmapCase{16, true, false, 0}, MipmapCase{32, false, true, 5},
            MipmapCase{8, false, true, 0}, MipmapCase{16, false, false, 0}};
        for (const auto &test : kCases)
        {
            const auto name = std::string(test._volume ? "3d-" : "2d-") + std::to_string(test._size) + (test._full_chain ? "-chain" : "-single");
            Render::TextureDesc desc;
            desc._width = desc._height = test._size;
            desc._depth = test._volume ? test._size : 1;
            desc._dimension = test._volume ? Render::ETextureDimension::kTex3D : Render::ETextureDimension::kTex2D;
            desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
            desc._is_random_access = true;
            desc._is_linear = true;
            desc._is_readable = true;
            desc._mip_num = test._full_chain ? 2 : 1;
            const std::size_t base_texels = static_cast<std::size_t>(test._size) * test._size * (test._volume ? test._size : 1u);
            std::vector<std::array<float, 4>> base(base_texels, kConstant);
            Ref<Render::Texture> texture;
            if (test._volume)
            {
                auto volume = Render::Texture3D::Create(desc);
                volume->SetPixelData(reinterpret_cast<u8 *>(base.data()), 0);
                texture = volume;
            }
            else
            {
                auto image = Render::Texture2D::Create(desc);
                image->SetPixelData(reinterpret_cast<u8 *>(base.data()), 0);
                texture = image;
            }
            texture->Name("M9 mip boundary " + name);
            texture->ApplySync();
            context.WaitForGpu();
            const auto physical = texture->GetPhysicalTextureDesc();
            const auto expected_mips = test._full_chain ? RHI::FullTextureMipCount({test._size, test._size, test._volume ? test._size : 1u}) : 1u;
            check(physical._mip_levels == expected_mips, "VIEW mipgen fixture physical chain differs from explicit source dimensions");
            check(physical._format == RHI::EPixelFormat::kRGBA32Float, "VIEW mipgen fixture must use float4 for an independent exact oracle");
            // This is the production wrapper entry which previously bound nonexistent output mip slots.
            texture->GenerateMipmap();
            context.EndFrame();
            context.WaitForGpu();
            check(texture->IsTextureViewValid(texture->GetOrCreateTextureView(RHI::DefaultTextureViewDesc(physical))),
                  "VIEW mipgen preserves the wrapper's valid physical-resource generation");

            auto *native = texture->NativeResource().As<ID3D12Resource>();
            const auto native_desc = native->GetDesc();
            const u32 copied_mips = 1u + test._generated_levels;
            check(copied_mips <= physical._mip_levels, "VIEW mipgen numerical oracle cannot include nonexistent output levels");
            std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(copied_mips);
            std::vector<UINT> rows(copied_mips);
            std::vector<UINT64> row_sizes(copied_mips);
            UINT64 total_bytes = 0;
            device->GetCopyableFootprints(&native_desc, 0, copied_mips, 0, footprints.data(), rows.data(), row_sizes.data(), &total_bytes);
            D3D12_HEAP_PROPERTIES readback_heap{};
            readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
            const auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            check(SUCCEEDED(device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "VIEW mipgen readback allocation failed");
            auto command = Render::RHICommandBufferPool::Get("M9 mipgen independent numerical readback");
            auto *recording = static_cast<dx::D3DCommandBuffer *>(command.get());
            texture->RequireState(command.get(), Render::EResourceState::kCopySource);
            recording->RetainResource(readback.Get());
            for (u32 mip = 0; mip < copied_mips; ++mip)
            {
                D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
                source.pResource = native;
                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                source.SubresourceIndex = mip;
                destination.pResource = readback.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                destination.PlacedFootprint = footprints[mip];
                recording->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            }
            const auto submitted = context.ExecuteRHICommandBuffers({command.get()});
            context.WaitForFence(submitted);
            check(context.GetFenceValueGPU() >= submitted, "VIEW mipgen readback mapped before the actual completion Fence");
            const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{};
            u8 *mapped = nullptr;
            check(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "VIEW mipgen readback Map failed");
            for (u32 mip = 0; mip < copied_mips; ++mip)
            {
                const auto width = (std::max)(1u, static_cast<u32>(test._size) >> mip);
                const auto height = width;
                const auto depth = test._volume ? width : 1u;
                const auto &footprint = footprints[mip];
                bool valid = rows[mip] == height && row_sizes[mip] == width * 16u && footprint.Footprint.Depth == depth;
                for (u32 z = 0; z < depth; ++z)
                    for (u32 y = 0; y < height; ++y)
                    {
                        const auto *row = mapped + footprint.Offset + (static_cast<u64>(z) * rows[mip] + y) * footprint.Footprint.RowPitch;
                        for (u32 x = 0; x < width; ++x)
                        {
                            std::array<float, 4> actual;
                            std::memcpy(actual.data(), row + x * 16u, 16);
                            valid &= actual == kConstant;
                        }
                    }
                observations << name << ',' << mip << ',' << width << ',' << height << ',' << depth << ','
                    << (mip == 0 ? "unchanged-base" : "generated-dispatched") << ',' << submitted << ',' << context.GetFenceValueGPU()
                    << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
                check(valid, "VIEW mipgen generated values differ from independently supplied constant-color oracle");
                verified_texels += static_cast<u64>(width) * height * depth;
                generated_mips += mip != 0;
            }
            readback->Unmap(0, &no_write);
            Render::RHICommandBufferPool::Release(command);
            for (u32 mip = copied_mips; mip < physical._mip_levels; ++mip)
            {
                observations << name << ',' << mip << ",,,,undispatched-existing-floor-policy,,,NOT_NUMERICALLY_VALIDATED\n";
                ++undispatched_tail_mips;
            }
            ++cases;
        }
        context.EndFrame();
        context.WaitForGpu();
        std::ofstream(directory / "view-mipmap.json") << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"cases\":" << cases
            << ",\"numerically_verified_generated_mips\":" << generated_mips << ",\"verified_texels\":" << verified_texels
            << ",\"undispatched_tail_mips\":" << undispatched_tail_mips
            << ",\"oracle\":\"exact float4 constant in unchanged base and levels covered by existing nonzero dispatches\"}\n";
#else
        (void)directory;
        throw std::runtime_error("VIEW-MIPMAP requires Debug");
#endif
    }
}
