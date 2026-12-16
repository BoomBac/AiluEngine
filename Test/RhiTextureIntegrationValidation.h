#pragma once
#include <d3dx12.h>

#include "FrameResourceValidation.h"
#include "Framework/Common/Application.h"
#include "Assets/TextureArtifact.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/RenderTexturePool.h"
#include "RhiFramePoolValidation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace Ailu::Tests
{
    namespace TextureIntegrationDetail
    {
        inline void CheckImportedMipBytes(Render::Texture2D *texture, u8 expected_byte, u32 &checks)
        {
            using namespace Render;
            using namespace RHI::DX12;
            auto &context = GraphicsContext::Get();
            auto *device = static_cast<D3DContext &>(context).GetDevice();
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            RequirePool(native && native->GetDesc().MipLevels == 2u, "Imported texture native mip count changed");
            const auto native_desc = native->GetDesc();
            std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 2> footprints{};
            std::array<UINT, 2> rows{};
            std::array<UINT64, 2> row_bytes{};
            UINT64 total_bytes = 0;
            device->GetCopyableFootprints(&native_desc, 0, 2, 0, footprints.data(), rows.data(), row_bytes.data(), &total_bytes);
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            auto readback_desc = CD3DX12_RESOURCE_DESC::Buffer(total_bytes);
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Imported texture readback allocation failed");
            auto command = RHICommandBufferPool::Get("TEX imported partial mip readback");
            try
            {
                texture->RequireState(command.get(), EResourceState::kCopySource);
                auto *native_command = static_cast<D3DCommandBuffer *>(command.get())->NativeCmdList();
                for (u32 mip = 0; mip < 2u; ++mip)
                {
                    D3D12_TEXTURE_COPY_LOCATION destination{};
                    destination.pResource = readback.Get();
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    destination.PlacedFootprint = footprints[mip];
                    D3D12_TEXTURE_COPY_LOCATION source{};
                    source.pResource = native;
                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    source.SubresourceIndex = mip;
                    native_command->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                }
                const auto fence = context.ExecuteRHICommandBuffers({command.get()});
                context.WaitForFence(fence);
                RequirePool(context.GetFenceValueGPU() >= fence, "Imported texture readback mapped before its completion fence");
                const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{0, 0};
                u8 *mapped = nullptr;
                RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Imported texture readback Map failed");
                bool matches = true;
                for (u32 mip = 0; mip < 2u; ++mip)
                {
                    const u32 expected_width = mip == 0u ? 4u : 2u;
                    const u32 expected_height = mip == 0u ? 2u : 1u;
                    RequirePool(rows[mip] == expected_height && row_bytes[mip] == expected_width * 4u,
                                "Imported partial mip readback footprint changed");
                    for (u32 row = 0; row < expected_height; ++row)
                        for (u32 byte = 0; byte < expected_width * 4u; ++byte)
                        {
                            matches &= mapped[footprints[mip].Offset + static_cast<u64>(row) * footprints[mip].Footprint.RowPitch + byte] == expected_byte;
                            ++checks;
                        }
                }
                readback->Unmap(0, &no_write);
                RequirePool(matches, "Imported partial mip bytes differ from the independent source payload");
                RHICommandBufferPool::Release(command);
            }
            catch (...)
            {
                RHICommandBufferPool::Release(command);
                throw;
            }
        }

        inline void CheckFloatClear(Render::RenderTexture *texture, const std::array<float, 4> &expected, u32 &checks)
        {
            using namespace Render;
            using namespace RHI::DX12;
            auto &context = GraphicsContext::Get();
            auto *device = static_cast<D3DContext &>(context).GetDevice();
            auto *native = texture->NativeResource().As<ID3D12Resource>();
            RequirePool(native && native->GetDesc().Format == DXGI_FORMAT_R32G32B32A32_FLOAT, "Integration oracle requires an actual float4 resource");
            const auto native_desc = native->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT rows = 0;
            UINT64 row_bytes = 0, total_bytes = 0;
            device->GetCopyableFootprints(&native_desc, 0, 1, 0, &footprint, &rows, &row_bytes, &total_bytes);
            RequirePool(rows == texture->Height() && row_bytes == static_cast<UINT64>(texture->Width()) * 16,
                        "Integration float4 copy footprint disagrees with independent dimensions");
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer_desc{};
            buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer_desc.Width = total_bytes;
            buffer_desc.Height = buffer_desc.DepthOrArraySize = buffer_desc.MipLevels = 1;
            buffer_desc.SampleDesc.Count = 1;
            buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Integration readback allocation failed");
            auto command = CommandBufferPool::Get("TEX integration readback");
            command->RequireState(texture, EResourceState::kCopySource);
            command->RecordNativeCallback(
                [readback, native, footprint](RHICommandBuffer *recording)
                {
                    D3D12_TEXTURE_COPY_LOCATION destination{};
                    destination.pResource = readback.Get();
                    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    destination.PlacedFootprint = footprint;
                    D3D12_TEXTURE_COPY_LOCATION source{};
                    source.pResource = native;
                    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    static_cast<D3DCommandBuffer *>(recording)->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
                });
            command->RequireState(texture, EResourceState::kCommon);
            context.ExecuteCommandBufferSync(command);
            const auto submitted = context.GetFenceValueCPU();
            context.WaitForFence(submitted);
            RequirePool(context.GetFenceValueGPU() >= submitted, "Integration readback mapped before GPU completion");
            command->Clear();
            CommandBufferPool::Release(command);
            const D3D12_RANGE range{0, static_cast<SIZE_T>(total_bytes)}, no_write{0, 0};
            u8 *mapped = nullptr;
            RequirePool(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Integration readback Map failed");
            bool matches = true;
            for (u32 y = 0; y < texture->Height(); ++y)
                for (u32 x = 0; x < texture->Width(); ++x)
                {
                    std::array<float, 4> actual{};
                    std::memcpy(actual.data(), mapped + footprint.Offset + static_cast<u64>(y) * footprint.Footprint.RowPitch + x * 16u, 16);
                    for (u32 channel = 0; channel < 4; ++channel) matches &= actual[channel] == expected[channel];
                    ++checks;
                }
            readback->Unmap(0, &no_write);
            RequirePool(matches, "Integration clear/readback differs from independent per-pixel float4 oracle");
        }
    }

    inline void RunTextureIntegrationValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &pool = FrameResourceManager::Get();
        u32 checks = 0;
        const auto require = [&checks](bool condition, const char *message) { RequirePool(condition, message); ++checks; };

        TextureDesc legacy;
        legacy._width = 9;
        legacy._height = 5;
        legacy._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        legacy._is_linear = false;
        legacy._mip_num = 2;
        const auto original = legacy;
        auto request = MakeTextureCreateDesc(legacy);
        auto physical = request._key._resource;
        require(physical._mip_levels == 4 && legacy == original, "Sampled adapter failed full-chain compatibility or mutated authoring input");
        require(physical._format == RHI::EPixelFormat::kRGBA8Unorm, "Adapter reinterpreted an already-resolved format using authoring sRGB");
        legacy._mip_num = 0;
        require(MakeTextureCreateDesc(legacy)._key._resource._mip_levels == 1, "Legacy zero mip must preserve the previous single-mip behavior");
        legacy._array_size = 0;
        legacy._dimension = ETextureDimension::kTex2DArray;
        bool zero_array_rejected = false;
        try { (void)MakeTextureCreateDesc(legacy); }
        catch (const std::invalid_argument &) { zero_array_rejected = true; }
        require(zero_array_rejected, "An explicit legacy array with zero layers must reject");
        legacy._array_size = 2;
        legacy._is_color_target = true;
        legacy._mip_num = 2;
        require(MakeTextureCreateDesc(legacy)._key._resource._mip_levels == 2, "Attachment mip count must remain explicit");
        legacy._is_color_target = false;
        legacy._dimension = ETextureDimension::kCubeArray;
        legacy._width = legacy._height = 8;
        legacy._array_size = 2;
        request = MakeTextureCreateDesc(legacy);
        physical = request._key._resource;
        require(physical._cube_compatible && physical._array_layers == 12 && physical._mip_levels == 1,
                "Legacy CubeArray face count/single-mip compatibility changed");
        legacy = original;
        auto sampled = Texture2D::Create(legacy);
        require(sampled && sampled->sRGB() && sampled->PixelFormat() == legacy._format, "Sampled texture authoring sRGB contract changed");
        sampled->sRGB(false);
        require(!sampled->sRGB() && sampled->PixelFormat() == legacy._format, "Authoring sRGB setter must not mutate resolved physical format");
        auto sampler = sampled->GetSamplerDesc();
        sampler._filter = EFilterMode::kPoint;
        sampled->SetSamplerDesc(sampler);
        sampled->ReCreate(legacy);
        require(sampled->sRGB() && sampled->GetSamplerDesc()._filter == EFilterMode::kPoint,
                "Sampled resource recreation lost authoring sRGB or sampler settings");
        sampled->ApplySync();
        context.WaitForGpu();
        require(sampled->sRGB() && sampled->PixelFormat() == legacy._format, "Physical upload overwrote legacy sampled sRGB authoring");
        sampled.reset();

        TextureArtifact partial_artifact;
        partial_artifact._desc._width = 4u;
        partial_artifact._desc._height = 2u;
        partial_artifact._desc._mip_count = 2u;
        partial_artifact._desc._array_size = 1u;
        partial_artifact._desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        partial_artifact._desc._dimension = ETextureDimension::kTex2D;
        partial_artifact._desc._is_linear = true;
        partial_artifact._pixel_data.resize(40u);
        std::fill(partial_artifact._pixel_data.begin(), partial_artifact._pixel_data.end(), 0x6du);
        partial_artifact._subresources.resize(2u);
        partial_artifact._subresources[0] = {0u, 32u};
        partial_artifact._subresources[1] = {32u, 8u};
        auto partial_texture = CreateTextureFromArtifact(partial_artifact);
        require(partial_texture && partial_texture->MipmapLevel() == 2u &&
                    partial_texture->GetPhysicalTextureDesc()._mip_levels == 2u,
                "Artifact imports preserve an explicit partial physical mip chain");
        TextureDesc partial_authoring;
        partial_authoring._width = 4u;
        partial_authoring._height = 2u;
        partial_authoring._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        partial_authoring._mip_num = 2u;
        partial_authoring._is_linear = true;
        partial_texture->ReCreate(MakeTextureCreateDesc(partial_authoring));
        require(partial_texture->MipmapLevel() == 2u && partial_texture->GetPhysicalTextureDesc()._mip_levels == 2u &&
                    partial_texture->ImportedSubresources().size() == 2u,
                "Texture recreation retains imported subresources and their partial mip count");
        {
            using namespace RHI::DX12;
            auto &native_context = static_cast<D3DContext &>(context);
            auto recording = RHICommandBufferPool::Get("TEX tagged initial upload lifetime");
            const auto texture_id = partial_texture->ID();
            const auto owner_id = partial_texture->AllocationOwnerId();
            std::ofstream upload_observations(directory / "texture-initial-upload-lifetime.csv");
            upload_observations << "phase,texture_id,allocation_id,helper_count,helper_bytes,primary_count,submitted,completed\n";
            const auto count_allocations = [owner_id](const GpuMemorySnapshot &snapshot, bool upload)
            {
                return std::count_if(snapshot._allocations.begin(), snapshot._allocations.end(), [owner_id, upload](const auto &allocation)
                {
                    return allocation._owner_object_id == owner_id && (allocation._fallback_reason == "upload") == upload;
                });
            };
            try
            {
                partial_texture->Upload(&context, recording.get(), nullptr);
                auto *native = partial_texture->NativeResource().As<ID3D12Resource>();
                require(native != nullptr, "Tagged texture upload must create a primary native resource");
                std::optional<u64> primary_bytes;
                u64 primary_backing = 0u;
                bool primary_dedicated = false;
                GpuNativeAllocationInfo primary_info;
                context.QueryNativeResourceBackingInfo(native, primary_bytes, primary_backing, primary_dedicated, &primary_info);
                require(primary_info._managed && primary_info._resource_object_id == texture_id && primary_info._owner_object_id == owner_id,
                        "Primary native backing projection lost the resource or frozen owner identity");
                require(primary_bytes.has_value() && *primary_bytes == primary_info._allocation_size && primary_info._allocation_id != 0u,
                        "Primary native backing projection disagrees with its actual managed allocation");
                const auto native_desc = native->GetDesc();
                UINT64 copy_footprint_bytes = 0u;
                native_context.GetDevice()->GetCopyableFootprints(&native_desc, 0u, native_desc.MipLevels, 0u, nullptr, nullptr, nullptr,
                                                                 &copy_footprint_bytes);
                const auto opened = context.QueryGpuMemorySnapshot(true);
                require(opened._available && opened._details_included && count_allocations(opened, true) == 1 &&
                            count_allocations(opened, false) == 1,
                        "Open texture upload must expose one helper and one primary allocation for its actual owner");
                const auto upload = *std::find_if(opened._allocations.begin(), opened._allocations.end(), [owner_id](const auto &allocation)
                {
                    return allocation._owner_object_id == owner_id && allocation._fallback_reason == "upload";
                });
                require(owner_id == texture_id && upload._resource_object_id == texture_id && upload._managed && !upload._placed &&
                            !upload._retiring && upload._heap_class == "buffer" && copy_footprint_bytes != 0u &&
                            upload._allocation_size >= copy_footprint_bytes,
                        "Tagged initial upload helper identity, committed buffer kind or native allocation footprint is incorrect");
                upload_observations << "open," << texture_id << ',' << upload._allocation_id << ",1," << upload._allocation_size
                                    << ",1,0," << context.GetFenceValueGPU() << '\n';
                RHICommandBufferPool::ReleaseCompletedTrackedResources();
                native_context.CollectRetiredResourceStates();
                const auto still_open = context.QueryGpuMemorySnapshot(true);
                require(count_allocations(still_open, true) == 1 && std::any_of(still_open._allocations.begin(), still_open._allocations.end(),
                            [&upload](const auto &allocation) { return allocation._allocation_id == upload._allocation_id && !allocation._retiring; }),
                        "A collector released staging retained by an open checked-out command");
                upload_observations << "open_after_collect," << texture_id << ',' << upload._allocation_id << ",1," << upload._allocation_size
                                    << ",1,0," << context.GetFenceValueGPU() << '\n';
                const auto submitted = context.ExecuteRHICommandBuffers({recording.get()});
                partial_texture->SetCreatedFence(submitted);
                context.WaitForFence(submitted);
                require(submitted != 0u && submitted != UINT64_MAX && context.GetFenceValueGPU() >= submitted,
                        "Tagged initial upload lifetime requires an actual completed submission fence");
                RHICommandBufferPool::Release(recording);
                RHICommandBufferPool::ReleaseCompletedTrackedResources();
                native_context.CollectRetiredResourceStates();
                const auto completed = context.QueryGpuMemorySnapshot(true);
                require(count_allocations(completed, true) == 0 && std::none_of(completed._allocations.begin(), completed._allocations.end(),
                            [&upload](const auto &allocation) { return allocation._allocation_id == upload._allocation_id; }),
                        "Completed initial upload staging remained live or retiring after command and allocator collection");
                require(count_allocations(completed, false) == 1 && partial_texture->NativeResource().As<ID3D12Resource>() == native,
                        "Initial upload helper retirement must preserve its primary texture native allocation");
                upload_observations << "completed_collected," << texture_id << ',' << upload._allocation_id << ",0,0,1," << submitted << ','
                                    << context.GetFenceValueGPU() << '\n' << std::flush;
                require(upload_observations.good(), "Tagged initial upload lifetime observations were not persisted");
            }
            catch (...)
            {
                RHICommandBufferPool::Release(recording);
                throw;
            }
        }
        const auto partial_native = partial_texture->NativeResource().As<ID3D12Resource>();
        require(partial_native && partial_native->GetDesc().MipLevels == 2u,
                "Production texture upload allocates the retained imported physical mip chain");
        TextureIntegrationDetail::CheckImportedMipBytes(partial_texture.get(), 0x6du, checks);
        const auto first_imported_upload_revision = partial_texture->UploadRevision();
        partial_texture->ReCreate(MakeTextureCreateDesc(partial_authoring));
        require(partial_texture->UploadRevision() == first_imported_upload_revision && partial_texture->MipmapLevel() == 2u &&
                    partial_texture->GetPhysicalTextureDesc()._mip_levels == 2u,
                "Uploaded imported texture can recreate while preserving its revision and explicit mip chain");
        partial_texture->ApplySync();
        context.WaitForGpu();
        require(partial_texture->UploadRevision() > first_imported_upload_revision &&
                    partial_texture->NativeResource().As<ID3D12Resource>()->GetDesc().MipLevels == 2u,
                "Post-upload imported texture recreation publishes a new native version with the partial mip chain");
        TextureIntegrationDetail::CheckImportedMipBytes(partial_texture.get(), 0x6du, checks);
        partial_texture.reset();

        TextureDesc implicit_attachment;
        implicit_attachment._width = 6u;
        implicit_attachment._height = 4u;
        implicit_attachment._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        implicit_attachment._is_color_target = false;
        implicit_attachment._is_depth_target = false;
        const auto implicit_attachment_original = implicit_attachment;
        auto implicit_render_texture = RenderTexture::Create(implicit_attachment, "TEX integration implicit color target");
        require(implicit_render_texture &&
                    RHI::HasAnyFlags(implicit_render_texture->GetPhysicalTextureDesc()._usage, RHI::ETextureUsage::kColorAttachment) &&
                    !implicit_attachment._is_color_target && !implicit_attachment._is_depth_target &&
                    implicit_attachment == implicit_attachment_original,
                "Legacy RenderTexture creation defaults an unclassified valid format to color without mutating authoring data");
        implicit_render_texture.reset();

        const RDG::RelativeExtentDesc relative{.5f, .25f};
        u32 resolved_width = 0, resolved_height = 0;
        require(RDG::ResolveRelativeExtent(relative, 63, 33, resolved_width, resolved_height) == nullptr &&
                resolved_width == 32 && resolved_height == 9, "Relative extent must round odd viewport dimensions upward");
        for (const float invalid : {0.f, -1.f, (std::numeric_limits<float>::infinity)(), std::numeric_limits<float>::quiet_NaN()})
            require(RDG::ResolveRelativeExtent({invalid, 1.f}, 63, 33, resolved_width, resolved_height) != nullptr &&
                    resolved_width == 0 && resolved_height == 0, "Invalid relative scales must reject and clear output dimensions");
        require(RDG::ResolveRelativeExtent({2.f, 1.f}, (std::numeric_limits<u32>::max)(), 1, resolved_width, resolved_height) != nullptr,
                "Overflowing relative extent was accepted");
        require(RDG::ResolveRelativeExtent(relative, 0, 33, resolved_width, resolved_height) != nullptr, "Zero viewport was accepted");

        TextureDesc lease_desc(17, 7, ERenderTargetFormat::kDefault);
        lease_desc._format = EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB;
        auto lease = RenderTexture::GetTempRT(lease_desc, "TEX integration sRGB lease");
        auto *original_lease_texture = g_pRenderTexturePool->Get(lease);
        const auto original_lease_registry = original_lease_texture->Handle();
        auto *original_lease_native = original_lease_texture->NativeResource().As<ID3D12Resource>();
        require(original_lease_texture->sRGB(), "RenderTexture must derive BGRA sRGB state from resolved format metadata");
        RenderTexture::ReleaseTempRT(lease);
        context.EndFrame();
        context.WaitForGpu();
        lease_desc._load = ELoadStoreAction::kNotCare;
        lease_desc._store = ELoadStoreAction::kNotCare;
        lease_desc._clear_color = Vector4f(.125f, .25f, .75f, 1.f);
        lease_desc._clear_depth = .25f;
        lease_desc._is_readable = true;
        lease_desc._is_linear = true;
        const auto reused_lease = RenderTexture::GetTempRT(lease_desc, "TEX integration refreshed lease");
        auto *leased = g_pRenderTexturePool->Get(reused_lease);
        const auto attachment = leased->GetAttachmentDesc();
        require(leased == original_lease_texture && leased->Handle() == original_lease_registry &&
                    leased->NativeResource().As<ID3D12Resource>() == original_lease_native,
                "Pass/name/readability/authoring flags changed a completed physical texture pool allocation");
        require(reused_lease._id != lease._id && g_pRenderTexturePool->Get(lease) == nullptr,
                "Physical texture reuse retained a stale temporary lease identity");
        require(leased->sRGB() && leased->Readble(), "Reused lease did not refresh readability or resolved sRGB state");
        require(attachment._load == lease_desc._load && attachment._store == lease_desc._store &&
                attachment._clear_color == lease_desc._clear_color && attachment._clear_depth == lease_desc._clear_depth,
                "Reused physical allocation retained stale attachment metadata");
        RenderTexture::ReleaseTempRT(reused_lease);
        context.EndFrame();
        context.WaitForGpu();

        std::ofstream observations(directory / "texture-integration-observations.csv");
        observations << "iteration,viewport_width,viewport_height,relative_width,relative_height,transient_id,external_id,submitted,completed\n";
        const std::array viewport_sizes = {std::array<u32, 2>{63, 33}, std::array<u32, 2>{127, 65}, std::array<u32, 2>{63, 33}};
        auto &window = Application::Get().GetWindow();
        for (u32 iteration = 0; iteration < viewport_sizes.size(); ++iteration)
        {
            const auto viewport_width = viewport_sizes[iteration][0], viewport_height = viewport_sizes[iteration][1];
            context.ResizeSwapChain(window.GetNativeWindowPtr(), viewport_width, viewport_height);
            context.ApplyPendingSwapChainResizes();
            auto *backbuffer = RenderTexture::WindowBackBuffer(&window);
            require(backbuffer && backbuffer->Width() == viewport_width && backbuffer->Height() == viewport_height,
                    "Swapchain resize did not apply at the safe frame boundary");
            auto *backbuffer_native = backbuffer->NativeResource().As<ID3D12Resource>();
            require(backbuffer_native && backbuffer_native->GetDesc().Width == viewport_width && backbuffer_native->GetDesc().Height == viewport_height,
                    "Swapchain native resource dimensions disagree with the viewport");
            Ailu::Tests::AdvanceStandaloneFrameForValidation(pool);
            TextureDesc graph_desc(1, 1, ERenderTargetFormat::kRGBAFloat);
            auto external = RenderTexture::Create(TextureDesc(5, 3, ERenderTargetFormat::kRGBAFloat), "TEX integration external owner");
            // RenderTexture Apply allocates synchronously, unlike the ordinary sampled texture upload queue.
            const auto external_id = external->ID();
            auto *external_native = external->NativeResource().As<ID3D12Resource>();
            require(external_native != nullptr, "External texture native allocation was not completed before import");
            const auto owner_references = external.use_count();
            RDG::RenderGraph graph;
            graph.CreateResource(graph_desc, "Reserved");
            auto transient = graph.CreateResource(graph_desc, relative, viewport_width, viewport_height, "TEX integration relative target");
            auto imported = graph.Import(external.get());
            auto imported_backbuffer = graph.Import(backbuffer);
            require(graph.Import(external.get()) == imported, "Repeated external import produced a second logical identity");
            require(external.use_count() == owner_references, "Graph import unexpectedly acquired external ownership");
            const auto declared = graph.GetTextureCreateDesc(transient)._key._resource;
            const u32 expected_width = (viewport_width + 1u) / 2u, expected_height = (viewport_height + 3u) / 4u;
            require(declared._extent._width == expected_width && declared._extent._height == expected_height,
                    "RG relative adapter did not record an absolute physical extent");
            const std::array<float, 4> expected_color = {.125f * static_cast<float>(iteration + 1), .25f, .75f, 1.f};
            const Color clear(expected_color[0], expected_color[1], expected_color[2], expected_color[3]);
            graph.AddPass("TEX relative and external clear", RDG::PassDesc(RDG::EPassType::kGraphics),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    transient = builder.Write(transient, EResourceUsage::kWriteRTV);
                    imported = builder.Write(imported, EResourceUsage::kWriteRTV);
                    imported_backbuffer = builder.Write(imported_backbuffer, EResourceUsage::kWriteRTV);
                },
                [=](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                {
                    for (const auto handle : {transient, imported, imported_backbuffer})
                    {
                        auto *target = pass_graph.Resolve<RenderTexture>(handle);
                        RequirePool(target != nullptr, "Integration graph failed to resolve an attachment");
                        command->SetRenderTarget(target);
                        command->ClearRenderTarget(clear);
                    }
                    // Imported images retain their owner's policy. Swapchain owner requires PRESENT before the next frame.
                    command->RequireState(pass_graph.Resolve<RenderTexture>(imported_backbuffer), EResourceState::kPresent);
                });
            require(graph.Compile() && graph.GetCompileStats()._compiled_pass_count == 1, "Integration graph compile/pass count failed");
            RenderPassContext data{};
            data._view._width = viewport_width;
            data._view._height = viewport_height;
            graph.Execute(context, data);
            // Keep the release ticket producing through dimension/export and exact-pixel readback oracles.
            context.FlushPendingCommands();
            const auto submitted = context.GetFenceValueCPU();
            context.WaitForFence(submitted);
            require(context.GetFenceValueGPU() >= submitted, "Integration frame fence did not complete");
            auto *physical_target = graph.Resolve<RenderTexture>(transient);
            require(physical_target && physical_target->Width() == expected_width && physical_target->Height() == expected_height,
                    "RG relative dimensions disagree with allocated texture dimensions");
            const auto native_desc = physical_target->NativeResource().As<ID3D12Resource>()->GetDesc();
            require(native_desc.Width == expected_width && native_desc.Height == expected_height, "RG relative native allocation dimensions mismatch");
            require(graph.Export(imported) == external.get() && graph.Export(imported_backbuffer) == backbuffer,
                    "Import/export replaced the external wrapper owner");
            TextureIntegrationDetail::CheckFloatClear(physical_target, expected_color, checks);
            TextureIntegrationDetail::CheckFloatClear(external.get(), expected_color, checks);
            graph.EndFrame();
            std::ofstream(directory / ("texture-external-owner-" + std::to_string(iteration) + ".json"))
                << "{\"external_id_same\":" << (external->ID() == external_id ? "true" : "false")
                << ",\"external_native_same\":" << (external->NativeResource().As<ID3D12Resource>() == external_native ? "true" : "false")
                << ",\"owner_baseline\":" << owner_references << ",\"owner_current\":" << external.use_count() << "}\n";
            require(external->ID() == external_id && external->NativeResource().As<ID3D12Resource>() == external_native &&
                    external.use_count() == owner_references, "Graph EndFrame destroyed, recreated or retained external ownership");
            require(backbuffer->NativeResource().As<ID3D12Resource>() == backbuffer_native,
                    "Graph EndFrame replaced or released the imported swapchain image");
            context.EndFrame();
            const u64 terminal_submitted = context.GetFenceValueCPU();
            context.WaitForFence(terminal_submitted);
            require(terminal_submitted != 0u && terminal_submitted != UINT64_MAX && context.GetFenceValueGPU() >= terminal_submitted,
                    "Integration terminal frame fence did not complete");
            observations << iteration << ',' << viewport_width << ',' << viewport_height << ',' << expected_width << ',' << expected_height << ','
                         << physical_target->ID() << ',' << external_id << ',' << terminal_submitted << ',' << context.GetFenceValueGPU() << '\n' << std::flush;
            pool.FrameCleanup();
        }
        context.WaitForGpu();
        std::ofstream(directory / "texture-integration-summary.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"resize_frames\":3,\"external_import_frames\":3,"
               "\"swapchain_import_frames\":3,\"readback\":\"all float4 pixels match independent clear oracle\","
               "\"swapchain_final_state\":\"explicit owner PRESENT request; debug layer validates transitions\","
               "\"authoring\":\"legacy sampled sRGB and sampler recreation preserved; RT derives resolved-format sRGB\"}\n";
#else
        throw std::runtime_error("TEXTURE-INTEGRATION requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
