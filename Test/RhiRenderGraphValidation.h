#pragma once

#include "RhiTextureIntegrationValidation.h"
#include "RHI/Device.h"
#include <set>

namespace Ailu::Tests
{
    namespace RenderGraphValidationDetail
    {
        struct CopyFixture
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _upload;
            Microsoft::WRL::ComPtr<ID3D12Resource> _readback;
            std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 6> _footprints{};
            u64 _size = 0;

            explicit CopyFixture(Render::Texture &texture, float seed)
            {
                auto *device = static_cast<RHI::DX12::D3DContext &>(Render::GraphicsContext::Get()).GetDevice();
                const auto native_desc = texture.NativeResource().As<ID3D12Resource>()->GetDesc();
                device->GetCopyableFootprints(&native_desc, 0, 6, 0, _footprints.data(), nullptr, nullptr, &_size);
                D3D12_RESOURCE_DESC buffer{};
                buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                buffer.Width = _size;
                buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
                buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&_upload))), "RG upload allocation failed");
                heap.Type = D3D12_HEAP_TYPE_READBACK;
                RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&_readback))), "RG readback allocation failed");
                u8 *mapped = nullptr;
                const D3D12_RANGE no_read{0, 0};
                RequirePool(SUCCEEDED(_upload->Map(0, &no_read, reinterpret_cast<void **>(&mapped))), "RG upload Map failed");
                std::memset(mapped, 0, static_cast<size_t>(_size));
                for (u32 subresource = 0; subresource < 6; ++subresource)
                {
                    const auto &placed = _footprints[subresource];
                    for (u32 y = 0; y < placed.Footprint.Height; ++y)
                        for (u32 x = 0; x < placed.Footprint.Width; ++x)
                        {
                            const std::array<float, 4> pixel{seed + subresource * 100.f + y * 10.f + x, seed, 3.f, 1.f};
                            std::memcpy(mapped + placed.Offset + y * placed.Footprint.RowPitch + x * 16u, pixel.data(), 16);
                        }
                }
                _upload->Unmap(0, nullptr);
            }

            void Record(Render::CommandBuffer &command, Render::Texture &texture, bool upload, u32 selected = UINT32_MAX) const
            {
                const auto resource = texture.NativeResource().As<ID3D12Resource>();
                const auto buffer = upload ? _upload : _readback;
                const auto footprints = _footprints;
                for (u32 subresource = 0; subresource < 6; ++subresource)
                    if (selected == UINT32_MAX || subresource == selected)
                        command.RequireState(&texture, upload ? Render::EResourceState::kCopyDest : Render::EResourceState::kCopySource, subresource);
                command.RecordNativeCallback([resource, buffer, footprints, upload, selected](Render::RHICommandBuffer *recording)
                {
                    auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
                    native->RetainResource(resource);
                    native->RetainResource(buffer.Get());
                    for (u32 subresource = 0; subresource < 6; ++subresource)
                    {
                        if (selected != UINT32_MAX && subresource != selected) continue;
                        D3D12_TEXTURE_COPY_LOCATION image{}, staging{};
                        image.pResource = resource;
                        image.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        image.SubresourceIndex = subresource;
                        staging.pResource = buffer.Get();
                        staging.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        staging.PlacedFootprint = footprints[subresource];
                        native->NativeCmdList()->CopyTextureRegion(upload ? &image : &staging, 0, 0, 0, upload ? &staging : &image, nullptr);
                    }
                });
            }

            template<typename Check>
            void Verify(float seed, float replacement_seed, Check &&check) const
            {
                u8 *mapped = nullptr;
                const D3D12_RANGE read{0, static_cast<SIZE_T>(_size)}, no_write{0, 0};
                RequirePool(SUCCEEDED(_readback->Map(0, &read, reinterpret_cast<void **>(&mapped))), "RG readback Map failed");
                bool valid = true;
                for (u32 subresource = 0; subresource < 6; ++subresource)
                {
                    const auto &placed = _footprints[subresource];
                    const auto expected_seed = subresource == 1 ? replacement_seed : seed;
                    for (u32 y = 0; y < placed.Footprint.Height; ++y)
                        for (u32 x = 0; x < placed.Footprint.Width; ++x)
                        {
                            std::array<float, 4> pixel{};
                            std::memcpy(pixel.data(), mapped + placed.Offset + y * placed.Footprint.RowPitch + x * 16u, 16);
                            const std::array<float, 4> expected{expected_seed + subresource * 100.f + y * 10.f + x, expected_seed, 3.f, 1.f};
                            valid &= pixel == expected;
                        }
                }
                _readback->Unmap(0, &no_write);
                check(valid, "RG mip array GPU pixels preserve untouched subresources and the explicit updated mip");
            }
        };
    }

    inline void RunRenderGraphValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &pool = FrameResourceManager::Get();
        u32 checks = 0, failures = 0;
        std::ofstream cases(directory / "rendergraph-cases.csv");
        cases << "test,passed\n";
        const auto check = [&](bool passed, const char *name)
        {
            ++checks;
            failures += !passed;
            cases << name << ',' << passed << '\n' << std::flush;
        };
        pool.NewFrame();
        {
            RDG::RenderGraph graph;
            const auto handle = graph.CreateResource(TextureDesc(7, 5, ERenderTargetFormat::kRGBAFloat), "M14 first transient");
            check(handle.IsValid(), "RG first allocation never returns the invalid zero handle");
            auto *exported = graph.Export(handle);
            check(exported != nullptr && graph.Resolve<GpuResource>(handle) == exported,
                  "RG transient export preserves the resolved physical resource identity");
            check(graph.ContainsResource(exported), "RG transient export remains declared in its graph");
            graph.EndFrame();
        }
        {
            RDG::RenderGraph graph;
            const auto resource = graph.CreateResource(TextureDesc(8, 8, ERenderTargetFormat::kRGBAHalf), "M2 staged color");
            RDG::RGHandle produced{};
            graph.AddPass("M2 Producer", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
            {
                produced = builder.Write(resource, EResourceUsage::kWriteRTV);
            }, {});
            graph.AddPass("M2 Consumer", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(produced, EResourceUsage::kReadSRV);
            }, {});
            const bool compiled = graph.Compile();
            check(compiled && graph.GetCompileStats()._dependency_edge_count == 1u,
                  "M2 resource reads create one Graph ordering edge independent of pass names");
            graph.EndFrame();
        }
        pool.FrameCleanup();
        context.EndFrame();
        context.WaitForGpu();
        // Keep the first three RED checks independent of the expanded GPU fixture.
        RequirePool(failures == 0, "M14 first-handle/export checks failed; inspect rendergraph-cases.csv");
        {
            TextureDesc requested;
            requested._width = 8;
            requested._height = 4;
            requested._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
            requested._mip_num = 3;
            auto sampled = Texture2D::Create(requested);
            auto cube = CubeMap::Create(8, true, ETextureFormat::kRGBAFloat, true);
            requested._dimension = Render::ETextureDimension::kTex3D;
            requested._depth = 4;
            auto volume = Texture3D::Create(requested);
            for (const auto &texture : {std::static_pointer_cast<Texture>(sampled), std::static_pointer_cast<Texture>(cube),
                                        std::static_pointer_cast<Texture>(volume)})
            {
                check(texture->NativeResource().As<ID3D12Resource>() == nullptr,
                      "RG fixture imports legacy CPU metadata before native upload");
                RDG::RenderGraph graph;
                const auto handle = graph.Import(texture.get());
                const auto metadata = graph.GetTextureDesc(handle);
                const auto physical_desc = texture->GetPhysicalTextureDesc();
                check(metadata._width == 8 && metadata._mip_num == 4 && metadata._width == physical_desc._extent._width &&
                      metadata._mip_num == physical_desc._mip_levels && metadata._dimension == texture->Dimension(),
                      "RG pre-upload 2D cube and 3D imports preserve canonical requested dimensions and full mip chains");
                graph.EndFrame();
            }
            requested._dimension = Render::ETextureDimension::kTex2D;
            requested._width = 16;
            sampled->ReCreate(requested);
            const auto recreated = sampled->GetPhysicalTextureDesc();
            check(recreated._extent._width == 16 && recreated._mip_levels == 5 && sampled->NativeResource().As<ID3D12Resource>() == nullptr,
                  "RG legacy ReCreate prepares new canonical metadata after the existing native Release boundary");
        }
        RHI::TextureDesc physical;
        physical._format = RHI::EPixelFormat::kRGBA32Float;
        physical._extent = {8, 4, 1};
        physical._mip_levels = 3;
        physical._array_layers = 2;
        physical._usage = RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
        auto first = context.Device().CreateTexture(physical, "M14 same imported name");
        auto second = context.Device().CreateTexture(physical, "M14 same imported name");
        RenderGraphValidationDetail::CopyFixture original(*first, 1.f), replacement(*first, 9.f), other(*second, 21.f);
        const auto immediate = [&](const char *name, auto &&record)
        {
            auto command = CommandBufferPool::Get(name);
            record(*command);
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            context.WaitForGpu();
        };
        immediate("M14 Immediate initialize imported arrays", [&](CommandBuffer &command)
        {
            original.Record(command, *first, true);
            other.Record(command, *second, true);
        });
        const auto owner_count = first.use_count();
        pool.NewFrame();
        {
            RDG::RenderGraph graph;
            auto first_handle = graph.Import(first.get());
            const auto second_handle = graph.Import(second.get());
            check(first_handle != second_handle && graph.Import(first.get()) == first_handle,
                  "RG same-name native resources have distinct stable import identities");
            const auto metadata = graph.GetTextureDesc(first_handle);
            check(metadata._width == 8 && metadata._height == 4 && metadata._mip_num == 3 && metadata._array_size == 2 &&
                  metadata._dimension == Render::ETextureDimension::kTex2DArray,
                  "RG imported metadata comes from the physical array description");
            graph.AddPass("M14 exact mip copy", RDG::PassDesc(RDG::EPassType::kCopy),
                [&](RDG::RenderGraphBuilder &builder) { first_handle = builder.WriteRange(first_handle, EResourceUsage::kCopyDst, 1, 1, 0, 1); },
                [&, first_handle](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                {
                    replacement.Record(*command, *pass_graph.Resolve<Texture>(first_handle), true, 1);
                });
            graph.AddPass("M14 exact other array read", RDG::PassDesc(RDG::EPassType::kCopy),
                [&](RDG::RenderGraphBuilder &builder) { builder.ReadRange(first_handle, EResourceUsage::kCopySrc, 0, 1, 1, 1); },
                [&, first_handle](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                {
                    original.Record(*command, *pass_graph.Resolve<Texture>(first_handle), false, 3);
                });
            graph.AddPass("M14 complete array readback", RDG::PassDesc(RDG::EPassType::kCopy),
                [&](RDG::RenderGraphBuilder &builder) { builder.Read(first_handle, EResourceUsage::kCopySrc); },
                [&, first_handle](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                {
                    original.Record(*command, *pass_graph.Resolve<Texture>(first_handle), false);
                });
            check(graph.Compile(), "RG physical array supports exact mip and second-layer ranges");
            RequirePool(failures == 0, "M14 physical array compile checks failed");
            graph.Execute(context, RenderPassContext{});
            context.EndFrame();
            context.WaitForGpu();
            original.Verify(1.f, 9.f, check);
            check(graph.Export(first_handle) == first.get() && first.use_count() == owner_count,
                  "RG import export borrows the external owner through completion");
            graph.EndFrame();
            check(first.use_count() == owner_count && first->NativeResource().As<ID3D12Resource>() != second->NativeResource().As<ID3D12Resource>(),
                  "RG EndFrame preserves external native owners and distinct identities");
        }
        pool.FrameCleanup();
        immediate("M14 Immediate second same-name resource readback", [&](CommandBuffer &command) { other.Record(command, *second, false); });
        other.Verify(21.f, 21.f, check);
        {
            RDG::RenderGraph invalid;
            auto handle = invalid.Import(first.get());
            invalid.AddPass("M14 conflicting logical versions", RDG::PassDesc(RDG::EPassType::kCopy),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(handle, EResourceUsage::kCopySrc);
                    handle = builder.Write(handle, EResourceUsage::kCopyDst);
                }, {});
            check(!invalid.Compile(), "RG rejects overlapping incompatible physical accesses across logical versions");
            invalid.EndFrame();
        }
        {
            auto volume_desc = physical;
            volume_desc._dimension = RHI::ETextureDimension::k3D;
            volume_desc._extent = {8, 4, 4};
            volume_desc._array_layers = 1;
            auto volume = context.Device().CreateTexture(volume_desc, "M14 volume physical metadata");
            RDG::RenderGraph graph;
            const auto handle = graph.Import(volume.get());
            const auto metadata = graph.GetTextureDesc(handle);
            check(metadata._dimension == Render::ETextureDimension::kTex3D && metadata._depth == 4 && metadata._array_size == 1,
                  "RG 3D W slices never become array layers");
            graph.AddPass("M14 volume mip", RDG::PassDesc(RDG::EPassType::kCopy),
                [=](RDG::RenderGraphBuilder &builder) { builder.ReadRange(handle, EResourceUsage::kCopySrc, 2, 1, 0, 1); }, {});
            check(graph.Compile(), "RG 3D mip range uses one array subresource");
            graph.EndFrame();
        }
        for (const bool multisampled : {false, true})
        {
            auto exact = physical;
            exact._mip_levels = 1;
            exact._array_layers = 1;
            if (multisampled)
            {
                exact._format = RHI::EPixelFormat::kRGBA8Unorm;
                exact._sample_count = 4;
                exact._usage |= RHI::ETextureUsage::kColorAttachment;
            }
            else
            {
                exact._dimension = RHI::ETextureDimension::k1D;
                exact._extent._height = 1;
            }
            auto texture = context.Device().CreateTexture(exact, "M14 exact metadata cannot narrow to legacy DTO");
            RDG::RenderGraph graph;
            const auto handle = graph.Import(texture.get());
            bool rejected = false;
            try { (void)graph.GetTextureDesc(handle); }
            catch (const std::invalid_argument &) { rejected = true; }
            check(rejected, multisampled ? "RG legacy metadata rejects unrepresentable MSAA without changing the physical resource" :
                                          "RG legacy metadata rejects unrepresentable 1D without changing the physical resource");
            graph.AddPass("M14 exact import read", RDG::PassDesc(RDG::EPassType::kCopy),
                [=](RDG::RenderGraphBuilder &builder) { builder.Read(handle, EResourceUsage::kCopySrc); }, {});
            check(graph.Compile() && texture->GetPhysicalTextureDesc()._sample_count == exact._sample_count,
                  "RG physical import remains usable independently of legacy metadata support");
            graph.EndFrame();
        }
        for (const bool stencil : {false, true})
        {
            auto depth_desc = physical;
            depth_desc._format = stencil ? RHI::EPixelFormat::kD24UnormS8Uint : RHI::EPixelFormat::kD32Float;
            depth_desc._usage |= RHI::ETextureUsage::kDepthStencilAttachment;
            auto depth = context.Device().CreateTexture(depth_desc, "M14 exact depth mip array");
            auto *depth_native = depth->NativeResource().As<ID3D12Resource>();
            RDG::RenderGraph graph;
            const auto handle = graph.Import(depth.get());
            auto exact_range = std::make_shared<std::atomic<bool>>(false);
            graph.AddPass("M14 exact depth subresource state", RDG::PassDesc(RDG::EPassType::kCopy),
                [=](RDG::RenderGraphBuilder &builder) { builder.ReadRange(handle, EResourceUsage::kCopySrc, 1, 1, 1, 1); },
                [exact_range, depth_native, stencil](RDG::RenderGraph &, CommandBuffer *commands, const RenderPassContext &)
                {
                    commands->RecordNativeCallback([exact_range, depth_native, stencil](RHICommandBuffer *recording)
                    {
                        const auto &states = static_cast<RHI::DX12::D3DCommandBuffer *>(recording)->StateTracker().States();
                        for (const auto &[id, state] : states)
                        {
                            if (state._resource.Get() != depth_native) continue;
                            bool valid = true;
                            for (u32 subresource = 0; subresource < (stencil ? 12u : 6u); ++subresource)
                                valid &= state.IsInitialized(subresource) == (subresource == 4u || (stencil && subresource == 10u));
                            *exact_range = valid;
                        }
                    });
                });
            check(graph.Compile(), "RG depth mip array range compiles");
            graph.Execute(context, RenderPassContext{});
            context.EndFrame();
            context.WaitForGpu();
            check(exact_range->load(), stencil ? "RG depth stencil range initializes only the selected mip layer in both planes" :
                                         "RG depth range leaves all undeclared mip layer states untouched");
            graph.EndFrame();
        }
        std::ofstream(directory / "rendergraph-summary.json")
            << "{\"status\":\"" << (failures == 0 ? "PASS" : "FAIL") << "\",\"checks\":" << checks
            << ",\"failures\":" << failures << ",\"gpu_subresources\":12,\"exact_updated_subresources\":1,"
               "\"immediate_interleave\":true,\"native_callback\":\"explicit copy states and retained native resources\"}\n";
        RequirePool(failures == 0, "M14 RenderGraph contract checks failed; inspect rendergraph-cases.csv");
#else
        throw std::runtime_error("RG-CONTRACT requires a Debug build");
#endif
    }

    inline void RunRenderGraphStaticValidation(const std::filesystem::path &directory, u32 iterations)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        auto &pool = FrameResourceManager::Get();
        RequirePool(iterations > 0, "RG-STATIC needs at least one frame");
        RHI::TextureDesc physical;
        physical._format = RHI::EPixelFormat::kRGBA32Float;
        physical._extent = {8, 4, 1};
        physical._mip_levels = 3;
        physical._array_layers = 2;
        physical._usage = RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
        auto source = context.Device().CreateTexture(physical, "M14 persistent static source");
        auto *source_native = source->NativeResource().As<ID3D12Resource>();
        RenderGraphValidationDetail::CopyFixture fixture(*source, 37.f);
        auto command = CommandBufferPool::Get("M14 static initialization");
        fixture.Record(*command, *source, true);
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        // Initialization queues default Texture/mesh uploads on the existing worker. Immediate execution only drains its own command;
        // close the bootstrap frame before freezing the resident working set, as the normal application frame loop does.
        const auto before_bootstrap = native_context.ReadValidationStatistics();
        const auto bootstrap_submitted_before = context.GetFenceValueCPU();
        context.EndFrame();
        context.WaitForGpu();
        native_context.EnableValidationStatistics(true);
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        native_context.CollectRetiredResourceStates();
        const auto resident = native_context.ReadValidationStatistics()._state_entries;
        std::ofstream(directory / "rendergraph-static-bootstrap.json")
            << "{\"state_entries_before\":" << before_bootstrap._state_entries << ",\"state_entries_after\":" << resident
            << ",\"submitted_before\":" << bootstrap_submitted_before << ",\"submitted_after\":" << context.GetFenceValueCPU()
            << ",\"completed_after\":" << context.GetFenceValueGPU() << ",\"protocol\":\"drain existing startup worker uploads through EndFrame\"}\n";
        std::set<u64> transient_ids;
        u64 peak_entries = resident, last_submitted = context.GetFenceValueCPU();
        std::ofstream observations(directory / "rendergraph-static-observations.csv");
        observations << "frame,source_id,transient_id,state_entries,pending,submitted,completed,pixels_match\n";
        for (u32 frame = 0; frame < iterations; ++frame)
        {
            pool.NewFrame();
            RDG::RenderGraph graph;
            const auto imported = graph.Import(source.get());
            TextureDesc temporary(8, 4, ERenderTargetFormat::kRGBAFloat);
            auto destination = graph.CreateResource(temporary, "M14 bounded transient");
            graph.AddPass("M14 static to transient", RDG::PassDesc(RDG::EPassType::kCopy),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    builder.ReadRange(imported, EResourceUsage::kCopySrc, 0, 1, 0, 1);
                    destination = builder.Write(destination, EResourceUsage::kCopyDst);
                },
                [=](RDG::RenderGraph &pass_graph, CommandBuffer *commands, const RenderPassContext &)
                {
                    auto *input = pass_graph.Resolve<Texture>(imported);
                    auto *output = pass_graph.Resolve<Texture>(destination);
                    auto *input_native = input->NativeResource().As<ID3D12Resource>();
                    auto *output_native = output->NativeResource().As<ID3D12Resource>();
                    commands->RecordNativeCallback([=](RHICommandBuffer *recording)
                    {
                        auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
                        native->RetainResource(input_native);
                        native->RetainResource(output_native);
                        D3D12_TEXTURE_COPY_LOCATION input_copy{}, output_copy{};
                        input_copy.pResource = input_native;
                        input_copy.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        output_copy.pResource = output_native;
                        output_copy.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        native->NativeCmdList()->CopyTextureRegion(&output_copy, 0, 0, 0, &input_copy, nullptr);
                    });
                });
            graph.AddPass("M14 transient oracle readback", RDG::PassDesc(RDG::EPassType::kCopy),
                [&](RDG::RenderGraphBuilder &builder) { builder.Read(destination, EResourceUsage::kCopySrc); },
                [&, destination](RDG::RenderGraph &pass_graph, CommandBuffer *commands, const RenderPassContext &)
                {
                    fixture.Record(*commands, *pass_graph.Resolve<Texture>(destination), false, 0);
                });
            RequirePool(graph.Compile(), "RG-STATIC graph compilation failed");
            graph.Execute(context, RenderPassContext{});
            const auto transient_id = graph.Resolve<Texture>(destination)->ID();
            transient_ids.insert(transient_id);
            context.EndFrame();
            last_submitted = context.GetFenceValueCPU();
            context.WaitForFence(last_submitted);
            const auto &placed = fixture._footprints[0];
            u8 *mapped = nullptr;
            const D3D12_RANGE read{0, static_cast<SIZE_T>(fixture._size)}, no_write{0, 0};
            RequirePool(SUCCEEDED(fixture._readback->Map(0, &read, reinterpret_cast<void **>(&mapped))), "RG-STATIC readback Map failed");
            bool matches = true;
            for (u32 y = 0; y < 4; ++y)
                for (u32 x = 0; x < 8; ++x)
                {
                    std::array<float, 4> actual{};
                    std::memcpy(actual.data(), mapped + placed.Offset + y * placed.Footprint.RowPitch + x * 16u, 16);
                    const std::array<float, 4> expected{37.f + y * 10.f + x, 37.f, 3.f, 1.f};
                    matches &= actual == expected;
                }
            fixture._readback->Unmap(0, &no_write);
            graph.EndFrame();
            pool.FrameCleanup();
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            native_context.CollectRetiredResourceStates();
            const auto states = native_context.ReadValidationStatistics();
            peak_entries = (std::max)(peak_entries, states._state_entries);
            observations << frame << ',' << source->ID() << ',' << transient_id << ',' << states._state_entries << ','
                         << states._pending_retire_count << ',' << last_submitted << ',' << context.GetFenceValueGPU() << ',' << matches << '\n';
            RequirePool(matches && source->NativeResource().As<ID3D12Resource>() == source_native,
                        "RG-STATIC persistent source or exact copied GPU pattern changed");
            RequirePool(transient_ids.size() <= FrameResourceManager::kFrameResourceSlotCount + 1u &&
                        states._state_entries <= resident + transient_ids.size() && states._pending_retire_count == 0,
                        "RG-STATIC transient pool/state lifetime exceeded its bounded working set");
        }
        auto readback = CommandBufferPool::Get("M14 static final all-subresource oracle");
        fixture.Record(*readback, *source, false);
        context.ExecuteCommandBufferSync(readback);
        CommandBufferPool::Release(readback);
        context.WaitForGpu();
        fixture.Verify(37.f, 37.f, [](bool valid, const char *message) { RequirePool(valid, message); });
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        native_context.CollectRetiredResourceStates();
        const auto final_states = native_context.ReadValidationStatistics();
        native_context.EnableValidationStatistics(false);
        std::ofstream(directory / "rendergraph-static-summary.json")
            << "{\"status\":\"PASS\",\"static_frames\":" << iterations << ",\"gpu_pixels\":" << iterations * 32ull
            << ",\"transient_allocations\":" << transient_ids.size() << ",\"resident_before\":" << resident
            << ",\"peak_state_entries\":" << peak_entries << ",\"final_state_entries\":" << final_states._state_entries
            << ",\"pending_retire\":" << final_states._pending_retire_count << ",\"submitted\":" << context.GetFenceValueCPU()
            << ",\"completed\":" << context.GetFenceValueGPU() << ",\"final_subresources_verified\":6}\n";
#else
        throw std::runtime_error("RG-STATIC requires a Debug build");
#endif
    }
}
