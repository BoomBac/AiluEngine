#include "Render/Shader.h"
#include "Render/GpuResourceRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "GraphicsAnalyzerFormatValidation.h"
#include "VolumeTexturePreviewValidation.h"
#include <bit>

namespace Ailu::Tests
{
    namespace GraphicsAnalyzerVolumeDetail
    {
        using namespace Render;
        using namespace Render::FrameDebugger;
        struct Format { const char *_name; EALGFormat _legacy; RHI::EPixelFormat _format; u32 _kind; };
        constexpr std::array<Format, 3> kFormats{{
            {"RGBA32Float", EALGFormat::kALGFormatR32G32B32A32_FLOAT, RHI::EPixelFormat::kRGBA32Float, 0u},
            {"R32Uint", EALGFormat::kALGFormatR32_UINT, RHI::EPixelFormat::kR32Uint, 1u},
            {"R32Sint", EALGFormat::kALGFormatR32_SINT, RHI::EPixelFormat::kR32Sint, 2u}
        }};
        inline std::array<u32, 3> Extent(u32 mip) { return {std::max(1u, 8u >> mip), std::max(1u, 4u >> mip), std::max(1u, 2u >> mip)}; }
        inline u32 Unsigned(u32 phase, u32 mip, u32 x, u32 y, u32 z)
        { return 16777217u + phase * 1073741824u + mip * 389u + x + y * 17u + z * 71u; }
        inline i32 Signed(u32 phase, u32 mip, u32 x, u32 y, u32 z)
        { return -16777217 + static_cast<i32>(phase * 536870912u + mip * 389u + x + y * 17u + z * 71u); }
        inline std::array<f32, 4> Color(u32 phase, u32 mip, u32 x, u32 y, u32 z, bool uniform, f32 density_factor = 1.0f)
        {
            if (uniform) return phase == 0u ? std::array<f32, 4>{0.25f, 0.5f, 0.75f, 0.1f * density_factor} : phase == 1u ?
                std::array<f32, 4>{0.5f, 0.25f, 0.75f, 0.2f * density_factor} : std::array<f32, 4>{0.75f, 0.5f, 0.25f, 0.3f * density_factor};
            return {phase + mip * 0.125f + x * 0.015625f, y * 0.125f, z * 0.25f, (phase + 1u) * 0.25f};
        }
        inline std::array<f32, 4> Display(const Format &format, u32 phase, u32 mip, u32 x, u32 y, u32 z, bool uniform)
        {
            if (!format._kind) return Color(phase, mip, x, y, z, uniform);
            const f64 raw = format._kind == 1u ? static_cast<f64>(Unsigned(phase, mip, x, y, z)) :
                static_cast<f64>(Signed(phase, mip, x, y, z)) + 2147483648.0;
            const auto value = static_cast<f32>(raw / 4294967295.0);
            return {value, value, value, 1.0f};
        }

        inline void Upload(CommandBuffer &command, Texture &texture, Format format, u32 phase, bool uniform, f32 density_factor = 1.0f)
        {
            command.RequireState(&texture, EResourceState::kCopyDest);
            command.RecordNativeCallback([handle = texture.Handle(), format, phase, uniform, density_factor](RHICommandBuffer *rhi)
            {
                auto *source = dynamic_cast<Texture *>(GpuResourceRegistry::Get().Resolve(handle));
                RequirePool(source != nullptr, "Volume fixture source lifetime expired");
                auto *resource = source->NativeResource().As<ID3D12Resource>();
                RequirePool(resource != nullptr, "Volume fixture has no native texture");
                const auto desc = resource->GetDesc();
                RequirePool(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D && desc.Width == 8u && desc.Height == 4u &&
                    desc.DepthOrArraySize == 2u && desc.MipLevels == 4u, "Volume fixture physical dimensions are wrong");
                auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(rhi);
                Microsoft::WRL::ComPtr<ID3D12Device> device;
                RequirePool(SUCCEEDED(native->NativeCmdList()->GetDevice(IID_PPV_ARGS(&device))), "Volume fixture cannot query its device");
                std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 4> footprints{};
                std::array<UINT, 4> rows{}; std::array<UINT64, 4> row_bytes{};
                UINT64 bytes = 0u;
                device->GetCopyableFootprints(&desc, 0u, 4u, 0u, footprints.data(), rows.data(), row_bytes.data(), &bytes);
                D3D12_RESOURCE_DESC upload_desc{};
                upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; upload_desc.Width = bytes;
                upload_desc.Height = upload_desc.DepthOrArraySize = upload_desc.MipLevels = upload_desc.SampleDesc.Count = 1u;
                upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                Microsoft::WRL::ComPtr<ID3D12Resource> upload;
                RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload))), "Volume fixture upload allocation failed");
                u8 *mapped = nullptr; const D3D12_RANGE no_read{0u, 0u};
                RequirePool(SUCCEEDED(upload->Map(0u, &no_read, reinterpret_cast<void **>(&mapped))), "Volume fixture upload mapping failed");
                std::memset(mapped, 0, static_cast<size_t>(bytes));
                for (u32 mip = 0u; mip < 4u; ++mip)
                {
                    const auto extent = Extent(mip);
                    RequirePool(rows[mip] == extent[1] && row_bytes[mip] == extent[0] * (format._kind ? 4u : 16u),
                        "Volume fixture footprint has wrong logical rows");
                    for (u32 z = 0u; z < extent[2]; ++z)
                        for (u32 y = 0u; y < extent[1]; ++y)
                            for (u32 x = 0u; x < extent[0]; ++x)
                            {
                                auto *pixel = mapped + footprints[mip].Offset +
                                    (static_cast<u64>(z) * rows[mip] + y) * footprints[mip].Footprint.RowPitch + x * (format._kind ? 4u : 16u);
                                if (!format._kind)
                                {
                                    const auto color = Color(phase, mip, x, y, z, uniform, density_factor);
                                    std::memcpy(pixel, color.data(), 16u);
                                }
                                else
                                {
                                    const u32 raw = format._kind == 1u ? Unsigned(phase, mip, x, y, z) : std::bit_cast<u32>(Signed(phase, mip, x, y, z));
                                    std::memcpy(pixel, &raw, 4u);
                                }
                            }
                }
                upload->Unmap(0u, nullptr);
                native->RetainResource(upload.Get()); native->RetainResource(resource);
                for (u32 mip = 0u; mip < 4u; ++mip)
                {
                    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                    from.pResource = upload.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; from.PlacedFootprint = footprints[mip];
                    to.pResource = resource; to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; to.SubresourceIndex = mip;
                    native->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
                }
            });
            command.RequireState(&texture, EResourceState::kUnorderedAccess);
        }

        struct History { Ref<const CapturedTexturePixels> _pixels; Vector<f32> _rgba; Vector<u32> _raw; };
    }

    inline void RunGraphicsAnalyzerVolumeValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace GraphicsAnalyzerVolumeDetail;
        auto &context = GraphicsContext::Get();
        auto &dx = static_cast<RHI::DX12::D3DContext &>(context);
        struct Restore
        {
            bool _jobs, _async;
            ~Restore()
            {
                Application::Get().SetMultiThreadRendering(false);
                g_engine_config.enable_graphics_job = _jobs; g_engine_config._enable_async_pso_compilation = _async;
            }
        } restore{g_engine_config.enable_graphics_job, g_engine_config._enable_async_pso_compilation};
        Application::Get().SetMultiThreadRendering(false);
        g_engine_config._enable_async_pso_compilation = false;
        CapturedTextureNativeDetail::EndFrame(false);
        const auto volume_shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/blit_volume.alasset");
        RequirePool(volume_shader && volume_shader->Compile(EShaderCompilePolicy::kForceCompile), "Volume typed shader compilation failed");
        RequirePool(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/blit_volume.alasset").ResolveMutableSnapshot().get() == volume_shader.get() &&
            AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/blit_volume.alasset").get() == volume_shader.get(),
            "The typed 3D shader asset did not reuse its registered shared shader identity");
        const auto volume_material = MakeRef<Material>(volume_shader.get(), "Volume native validation material");
        for (u16 pass : {0u, 1u, 2u}) RequirePool(volume_material->IsReadyForDraw(pass), "A typed 3D preview shader pass is not ready");
        std::ofstream pixels(directory / "volume-live-pixels.csv"), frames(directory / "volume-live-frames.csv");
        pixels << "mode,format,axis,mip,boundary,path,x,y,z,channel,expected,actual\n";
        pixels << std::setprecision(12);
        frames << "mode,format,axis,mip,source_frame,before_source_frame,after_source_frame,cpu_fence,gpu_fence\n";
        Vector<History> history;
        Vector<Ref<Texture3D>> sources;
        Camera camera;
        u32 cases = 0u, live_images = 0u, captured_images = 0u, exact_picks = 0u, fence_checks = 0u, freeze_checks = 0u;
        u32 soft_view_update_checks = 0u, hard_view_invalidation_checks = 0u;
        u64 texels = 0u;
        for (u32 mode = 0u; mode < 2u; ++mode)
            for (const auto &format : kFormats)
                for (u32 axis = 0u; axis < 3u; ++axis)
                    for (u32 mip : {0u, 1u, 3u})
                    {
                        if (format._kind && mip == 0u) continue;
                        if (format._kind == 2u && axis != 2u) continue;
                        g_engine_config.enable_graphics_job = mode == 1u;
                        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
                        TextureDesc desc;
                        desc._width = 8u; desc._height = 4u; desc._depth = 2u; desc._mip_num = 4u;
                        desc._dimension = ETextureDimension::kTex3D; desc._format = format._legacy;
                        desc._is_linear = true; desc._is_random_access = true;
                        const auto source = Texture3D::Create(desc);
                        const auto physical_name = std::format("Volume physical storage {}", cases);
                        source->Name(physical_name); source->ApplySync();
                        context.WaitForGpu(); RequirePool(source->IsReady(), "Volume source allocation did not retire");
                        sources.push_back(source);
                        const u64 view_id = 2101u + cases;
                        const u64 frame = context.GetFrameCount();
                        FrameCaptureOptions options; options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
                        for (bool output : {false, true})
                        {
                            CapturedTextureSelection selection;
                            selection._view_id = view_id; selection._pass_record_index = 1u; selection._access_index = 0u;
                            selection._is_output = output; selection._mip_level = mip;
                            selection._expected_pass_name = "Volume mutation"; selection._expected_resource_name = "Volume exact-boundary source";
                            options._texture_selections.push_back(selection);
                        }
                        FrameCaptureService::RequestCapture(options); FrameCaptureService::BeginFrame(frame);
                        RDG::RenderGraph graph;
                        graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kRGBAFloat), "Reserved volume fixture handle");
                        auto handle = graph.Import(source.get());
                        graph.SetResourceDebugName(handle, "Volume exact-boundary source");
                        RequirePool(source->Name() == physical_name, "Graph logical debug role renamed the physical texture");
                        graph.SetTextureDebugSemantic(handle, format._kind ? EVolumeTextureAlphaInterpretation::kUnspecified :
                            EVolumeTextureAlphaInterpretation::kDensity);
                        std::array<RDG::RGHandle, 3> outputs;
                        for (u32 phase = 0u; phase < 3u; ++phase)
                            graph.AddPass(phase == 0u ? "Volume initialize" : phase == 1u ? "Volume mutation" : "Volume later physical overwrite",
                                RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
                                {
                                    if (phase == 1u) builder.Read(handle, Render::EResourceUsage::kWriteUAV);
                                    handle = builder.WriteAfter(handle, Render::EResourceUsage::kWriteUAV); outputs[phase] = handle;
                                }, [source, format, phase](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
                                { Upload(*cmd, *source, format, phase, false); });
                        const auto extent = Extent(mip);
                        DebugTextureVolumeView view;
                        view._mode = static_cast<EDebugTextureVolumeMode>(axis);
                        view._slice_x = extent[0] - 1u; view._slice_y = extent[1] - 1u; view._slice_z = extent[2] - 1u;
                        RenderGraphTextureDebugger before, after;
                        for (auto *debugger : {&before, &after}) debugger->SetDebugTextureVolumeView(view);
                        before.SetDebugTexturePreviewRequest(view_id, "Volume exact-boundary source", 1u, "Volume mutation", 0u, 0u, false, mip, 0u);
                        after.SetDebugTexturePreviewRequest(view_id, "Volume exact-boundary source", 1u, "Volume mutation", 0u, 0u, true, mip, 0u);
                        before.Record(camera, view_id, graph, context, frame);
            after.Record(camera, view_id, graph, context, frame);
                        std::unique_ptr<QueueGate> gate;
                        if (cases == 0u) gate = std::make_unique<QueueGate>(dx.GetDevice(), dx.GetValidationQueue());
                        RenderPassContext data{};
                        data._frame._frame_index = frame;
                        data._view._view_id = view_id;
                        RequirePool(graph.Execute(context, data), "Exact volume boundary graph failed"); graph.EndFrame();
                        if (gate)
                        {
                            context.EndFrame();
                            const auto pending = FrameCaptureService::LatestCapture();
                            RequirePool(pending && pending->CapturedImages().size() == 2u && context.GetFenceValueGPU() < context.GetFenceValueCPU(),
                                "Volume fence fixture did not hold a real submitted readback");
                            for (const auto &slot : pending->CapturedImages())
                                RequirePool(slot->Snapshot()._status == ECapturedTextureStatus::kPending,
                                    "Volume pixels published before the actual GPU fence");
                            gate->Release(); context.WaitForGpu(); RequirePool(!gate->Expired(), "Volume fence fixture watchdog released the gate");
                            ++fence_checks;
                        }
                        else CapturedTextureNativeDetail::EndFrame(false);
                        const auto before_preview = before.GetDebugTexturePreview(), after_preview = after.GetDebugTexturePreview();
                        RequirePool(before_preview && after_preview, std::format("3D preview rejected: Before={} After={}",
                            before.GetDebugTexturePreviewStatus(), after.GetDebugTexturePreviewStatus()).c_str());
                        RequirePool(before.GetDebugTexturePreviewSourceFrame() == frame && after.GetDebugTexturePreviewSourceFrame() == frame,
                            "Volume live source frame is not the actual selected graph frame");
                        const auto capture = FrameCaptureService::LatestCapture();
                        RequirePool(capture && capture->CapturedImages().size() == 2u, "Volume capture omitted a selected boundary");
                        const auto results = CapturedTextureNativeDetail::WaitForImages(capture);
                        for (const auto &result : results)
                        {
                            const auto phase = result._identity._is_output ? 1u : 0u;
                            RequirePool(result._status == ECapturedTextureStatus::kReady && result._pixels && result._pixels->_is_volume &&
                                result._identity._frame_index == frame && result._identity._array_slice == 0u && result._identity._mip_level == mip &&
                                result._identity._resource_handle == outputs[phase] && result._pixels->_width == extent[0] &&
                                result._pixels->_height == extent[1] && result._pixels->_depth == extent[2], "Retained volume identity/dimensions are wrong");
                            const auto &volume = *result._pixels;
                            for (u32 z = 0u; z < extent[2]; ++z)
                                for (u32 y = 0u; y < extent[1]; ++y)
                                    for (u32 x = 0u; x < extent[0]; ++x)
                                    {
                                        CapturedTexturePixelValue value; String error;
                                        RequirePool(CapturedTextureImage::PickVoxel(volume, x, y, z, value, error) && value._source_x == x &&
                                            value._source_y == y && value._source_z == z && !value._is_resampled, "Exact volume voxel provenance is wrong");
                                        if (format._kind == 1u) RequirePool(value._kind == ECapturedTextureValueKind::kUint &&
                                            value._uint[0] == Unsigned(phase, mip, x, y, z), "Volume uint pick lost exact 32-bit source bits");
                                        else if (format._kind == 2u) RequirePool(value._kind == ECapturedTextureValueKind::kSint &&
                                            value._sint[0] == Signed(phase, mip, x, y, z), "Volume sint pick lost exact signed source bits");
                                        else
                                        {
                                            const auto expected = Color(phase, mip, x, y, z, false);
                                            for (u32 channel = 0u; channel < 4u; ++channel)
                                                RequirePool(value._float[channel] == expected[channel], "Float voxel pick differs from literal uploaded bits");
                                        }
                                        ++exact_picks;
                                    }
                            history.push_back({result._pixels, volume._rgba, volume._integer_rgba});
                            ++captured_images;
                        }
                        for (u32 phase = 0u; phase < 2u; ++phase)
                        {
                            const auto image = GraphicsAnalyzerFormatDetail::ReadPreview(phase == 0u ? *before_preview : *after_preview);
                            const auto &sub = image->_sub_resources.front();
                            const u32 width = axis == 0u ? extent[1] : extent[0], height = axis == 2u ? extent[1] : extent[2];
                            RequirePool(image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && sub._width == width && sub._height == height,
                                "Typed volume plane dimensions/format are wrong");
                            for (u32 y = 0u; y < height; ++y)
                                for (u32 x = 0u; x < width; ++x)
                                {
                                    const std::array<u32, 3> voxel = axis == 0u ? std::array<u32, 3>{view._slice_x, x, y} :
                                        axis == 1u ? std::array<u32, 3>{x, view._slice_y, y} : std::array<u32, 3>{x, y, view._slice_z};
                                    auto expected = Display(format, phase, mip, voxel[0], voxel[1], voxel[2], false); expected[3] = 1.0f;
                                    std::array<f32, 4> actual{};
                                    std::memcpy(actual.data(), sub._data + static_cast<u64>(y) * sub._row_pitch + x * 16u, 16u);
                                    for (u32 channel = 0u; channel < 4u; ++channel)
                                    {
                                        pixels << mode << ',' << format._name << ',' << axis << ',' << mip << ',' << phase << ",Live," << voxel[0] << ','
                                            << voxel[1] << ',' << voxel[2] << ',' << channel << ',' << expected[channel] << ',' << actual[channel] << '\n';
                                        pixels.flush();
                                        RequirePool(std::isfinite(actual[channel]) && std::abs(actual[channel] - expected[channel]) <= 1e-6f,
                                            std::format("Volume live mismatch mode={} format={} axis={} mip={} phase={} "
                                                "xyz={},{},{} channel={} expected={} actual={}",
                                                mode, format._name, axis, mip, phase, voxel[0], voxel[1], voxel[2], channel,
                                                expected[channel], actual[channel]).c_str());
                                    }
                                    ++texels;
                                }
                            ++live_images;
                        }
                        frames << mode << ',' << format._name << ',' << axis << ',' << mip << ',' << frame << ',' << before.GetDebugTexturePreviewSourceFrame()
                            << ',' << after.GetDebugTexturePreviewSourceFrame() << ',' << context.GetFenceValueCPU() << ','
                            << context.GetFenceValueGPU() << '\n';
                        if (cases == 0u)
                        {
                            before.SetDebugTexturePreviewFrozen(true);
                            auto changed = view; changed._mode = EDebugTextureVolumeMode::kVolume; changed._camera_position.z += 1.0f;
                            before.SetDebugTextureVolumeView(changed);
                            before.SetDebugTexturePreviewRequest(view_id, "different source", 0u, "different pass");
                            RequirePool(before.GetDebugTexturePreview().get() == before_preview.get() &&
                                before.GetDebugTexturePreviewSourceFrame() == frame, "Frozen volume presentation rebound to a different live source");
                            ++freeze_checks;
                            before.SetDebugTexturePreviewFrozen(false);
                            for (u32 step = 0u; step < 16u; ++step)
                            {
                                auto moving = view;
                                moving._camera_position.x += (step + 1u) * 0.01f;
                                moving._slice_x = step % extent[0];
                                moving._density_scale = step % 2u ? 10.0f : 100.0f;
                                before.SetDebugTextureVolumeView(moving);
                                RequirePool(before.GetDebugTexturePreview().get() == before_preview.get() &&
                                    before.GetDebugTexturePreviewSourceFrame() == frame,
                                    "A same-layout camera/coordinate/gain update discarded the last actual live projection");
                                ++soft_view_update_checks;
                            }
                            auto changed_mode = view; changed_mode._mode = EDebugTextureVolumeMode::kPlaneY;
                            before.SetDebugTextureVolumeView(changed_mode);
                            RequirePool(!before.GetDebugTexturePreview(), "Changing the plane layout did not invalidate its previous live projection");
                            ++hard_view_invalidation_checks;
                        }
                        ++cases;
                    }
        g_engine_config.enable_graphics_job = false;
        const auto cube = Mesh::s_cube.lock(), plane_mesh = Mesh::s_plane.lock();
        RequirePool(cube && plane_mesh, "Volume projection meshes are unavailable");
        for (const auto &mesh : {cube, plane_mesh})
        {
            if (!mesh->GetVertexBuffer()->IsReady()) context.CreateResourceSync(mesh->GetVertexBuffer().get());
            if (!mesh->GetIndexBuffer()->IsReady()) context.CreateResourceSync(mesh->GetIndexBuffer().get());
        }
        auto shader_owner = MakeRef<VolumeTexturePreviewPass>();
        RequirePool(shader_owner->_slice_mat->GetShader()->Compile(EShaderCompilePolicy::kForceCompile), "Shared M1 projection shader did not compile");
        CapturedTextureNativeDetail::EndFrame(false);
        const auto vertices = cube->GetVertices();
        RequirePool(!vertices.empty(), "Projection oracle has no real cube vertices");
        AABB box(vertices.front(), vertices.front());
        for (const auto &vertex : vertices)
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                box._min.data[axis] = std::min(box._min.data[axis], vertex.data[axis]);
                box._max.data[axis] = std::max(box._max.data[axis], vertex.data[axis]);
            }
        struct Special
        {
            const char *_name;
            EDebugTextureVolumeMode _mode;
            EVolumeTextureAlphaInterpretation _semantic;
            bool _accepted;
            u32 _display = 0u, _kind = 0u;
            bool _over_budget = false, _cancel_generation = false;
            f32 _density_scale = 1.0f;
        };
        const std::array<Special, 13> specials{{
            {"orbit-unknown-raw", EDebugTextureVolumeMode::kOrbitSlices, EVolumeTextureAlphaInterpretation::kUnspecified, true},
            {"orbit-transmittance-alpha", EDebugTextureVolumeMode::kOrbitSlices, EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance, true, 4u},
            {"volume-density", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kDensity, true},
            {"plane-raw-alpha", EDebugTextureVolumeMode::kPlaneZ, EVolumeTextureAlphaInterpretation::kUnspecified, true, 4u},
            {"volume-unknown-rejected", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kUnspecified, false},
            {"volume-transmittance-rejected", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance, false},
            {"integer-orbit-rejected", EDebugTextureVolumeMode::kOrbitSlices, EVolumeTextureAlphaInterpretation::kUnspecified, false, 0u, 1u},
            {"invalid-mode-rejected", static_cast<EDebugTextureVolumeMode>(255u), EVolumeTextureAlphaInterpretation::kDensity, false},
            {"projection-budget-rejected", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kDensity, false, 0u, 0u, true},
            {"generation-stale-before-rejected", EDebugTextureVolumeMode::kPlaneZ, EVolumeTextureAlphaInterpretation::kDensity, true, 0u, 0u, false, true},
            {"volume-density-scale100", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kDensity, true, 0u, 0u, false, false, 100.0f},
            {"zero-density-scale-rejected", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kDensity, false, 0u, 0u, false, false, 0.0f},
            {"nan-density-scale-rejected", EDebugTextureVolumeMode::kVolume, EVolumeTextureAlphaInterpretation::kDensity, false,
                0u, 0u, false, false, std::numeric_limits<f32>::quiet_NaN()}
        }};
        u32 projection_images = 0u, capability_rejections = 0u, generation_checks = 0u;
        u32 density_gain_raw_images = 0u, density_gain_raw_voxels = 0u;
        std::ofstream special_results(directory / "volume-projection-cases.csv");
        special_results << "case,boundary,source_frame,published_frame,status\n";
        std::ofstream density_raw(directory / "volume-density-gain-raw.csv");
        density_raw << "density_scale,boundary,x,y,z,channel,expected_raw,actual_raw\n" << std::setprecision(12);
        u32 special_index = 0u;
        for (const auto &entry : specials)
        {
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            const auto format = kFormats[entry._kind];
            TextureDesc desc;
            desc._width = 8u; desc._height = 4u; desc._depth = 2u; desc._mip_num = 4u;
            desc._dimension = ETextureDimension::kTex3D; desc._format = format._legacy; desc._is_linear = true; desc._is_random_access = true;
            const auto source = Texture3D::Create(desc); source->Name("Projection physical storage"); source->ApplySync(); context.WaitForGpu();
            sources.push_back(source);
            const u64 frame = context.GetFrameCount(), view_id = 3101u + special_index++;
            const f32 density_factor = entry._density_scale == 100.0f ? 0.01f : 1.0f;
            if (entry._density_scale == 100.0f)
            {
                FrameCaptureOptions options; options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
                for (bool output : {false, true})
                {
                    CapturedTextureSelection selection;
                    selection._view_id = view_id; selection._pass_record_index = 1u; selection._access_index = 0u;
                    selection._is_output = output; selection._mip_level = 1u;
                    selection._expected_pass_name = "Projection mutation"; selection._expected_resource_name = "Volume projection role";
                    options._texture_selections.push_back(selection);
                }
                FrameCaptureService::RequestCapture(options); FrameCaptureService::BeginFrame(frame);
            }
            RDG::RenderGraph graph;
            auto handle = graph.Import(source.get()); graph.SetResourceDebugName(handle, "Volume projection role");
            graph.SetTextureDebugSemantic(handle, entry._semantic);
            for (u32 phase = 0u; phase < 3u; ++phase)
                graph.AddPass(phase == 1u ? "Projection mutation" : phase == 0u ? "Projection initialize" : "Projection later overwrite",
                    RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
                    {
                        if (phase == 1u) builder.Read(handle, Render::EResourceUsage::kWriteUAV);
                        handle = builder.WriteAfter(handle, Render::EResourceUsage::kWriteUAV);
                    }, [source, format, phase, density_factor](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
                    { Upload(*cmd, *source, format, phase, true, density_factor); });
            DebugTextureVolumeView view;
            view._mode = entry._mode; view._camera_position = Vector3f(0.0f, 0.0f, -4.0f);
            view._view_width = view._view_height = entry._over_budget ? 4096u : 65u;
            view._density_scale = entry._density_scale;
            RenderGraphTextureDebugger before, after;
            before.SetDebugTextureVolumeView(view); after.SetDebugTextureVolumeView(view);
            before.SetDebugTexturePreviewRequest(view_id, "Volume projection role", 1u, "Projection mutation", 0u, 0u, false, 1u, 0u, entry._display);
            after.SetDebugTexturePreviewRequest(view_id, "Volume projection role", 1u, "Projection mutation", 0u, 0u, true, 1u, 0u, entry._display);
            before.Record(camera, view_id, graph, context, frame);
            after.Record(camera, view_id, graph, context, frame);
            if (entry._cancel_generation)
            {
                auto changed = view; changed._mode = EDebugTextureVolumeMode::kPlaneX;
                before.SetDebugTextureVolumeView(changed);
            }
            RenderPassContext data{};
            data._frame._frame_index = frame;
            data._view._view_id = view_id;
            RequirePool(graph.Execute(context, data), "Volume projection graph failed"); graph.EndFrame(); CapturedTextureNativeDetail::EndFrame(false);
            if (entry._density_scale == 100.0f)
            {
                const auto capture = FrameCaptureService::LatestCapture();
                RequirePool(capture && capture->CapturedImages().size() == 2u, "Density display gain capture omitted Before/After raw voxels");
                for (const auto &result : CapturedTextureNativeDetail::WaitForImages(capture))
                {
                    RequirePool(result._status == ECapturedTextureStatus::kReady && result._pixels && result._pixels->_is_volume,
                        "Density display gain failed to retain original volume values");
                    const auto phase = result._identity._is_output ? 1u : 0u;
                    const auto expected = Color(phase, 1u, 0u, 0u, 0u, true, density_factor);
                    const auto extent = Extent(1u);
                    for (u32 z = 0u; z < extent[2]; ++z)
                        for (u32 y = 0u; y < extent[1]; ++y)
                            for (u32 x = 0u; x < extent[0]; ++x)
                            {
                                CapturedTexturePixelValue value; String error;
                                RequirePool(CapturedTextureImage::PickVoxel(*result._pixels, x, y, z, value, error),
                                    "Density display gain broke raw voxel picking");
                                for (u32 channel = 0u; channel < 4u; ++channel)
                                {
                                    density_raw << entry._density_scale << ',' << phase << ',' << x << ',' << y << ',' << z << ',' << channel << ','
                                        << expected[channel] << ',' << value._float[channel] << '\n';
                                    RequirePool(value._float[channel] == expected[channel], "Display density gain modified a retained raw component");
                                }
                                ++density_gain_raw_voxels;
                            }
                    ++density_gain_raw_images;
                    history.push_back({result._pixels, result._pixels->_rgba, result._pixels->_integer_rgba});
                }
            }
            for (u32 phase = 0u; phase < 2u; ++phase)
            {
                auto &debugger = phase == 0u ? before : after;
                auto status = debugger.GetDebugTexturePreviewStatus(); std::replace(status.begin(), status.end(), ',', ';');
                special_results << entry._name << ',' << phase << ',' << frame << ',' << debugger.GetDebugTexturePreviewSourceFrame() << ',' << status << '\n';
                const auto target = debugger.GetDebugTexturePreview();
                if (!entry._accepted || (entry._cancel_generation && phase == 0u))
                {
                    RequirePool(!target && debugger.GetDebugTexturePreviewSourceFrame() == 0u && !status.empty(),
                        "Rejected/stale 3D request published live pixels or a source frame");
                    if (entry._cancel_generation) ++generation_checks; else ++capability_rejections;
                    continue;
                }
                RequirePool(target && debugger.GetDebugTexturePreviewSourceFrame() == frame, "Projection did not retain its actual boundary source frame");
                const auto image = GraphicsAnalyzerFormatDetail::ReadPreview(*target);
                const auto &sub = image->_sub_resources.front();
                const auto color = Color(phase, 1u, 0u, 0u, 0u, true, density_factor);
                const bool flat = IsDebugTextureVolumePlane(entry._mode);
                const auto points = flat ? std::array<std::array<u32, 2>, 3>{{{0u, 0u}, {1u, 0u}, {2u, 1u}}} :
                    std::array<std::array<u32, 2>, 3>{{{32u, 32u}, {31u, 32u}, {32u, 31u}}};
                for (const auto &point : points)
                {
                    std::array<f32, 4> actual{};
                    std::memcpy(actual.data(), sub._data + static_cast<u64>(point[1]) * sub._row_pitch + point[0] * 16u, 16u);
                    const f64 length = flat ? 0.0 : VolumeTexturePreviewDetail::RayLength(point[0], point[1], view._camera_position, box);
                    const f64 opacity = 1.0 - std::exp(-2.0 * color[3] * length * entry._density_scale);
                    for (u32 channel = 0u; channel < 4u; ++channel)
                    {
                        const f64 expected = channel == 3u ? 1.0 : entry._display == 4u ? color[3] :
                            entry._mode == EDebugTextureVolumeMode::kVolume ? color[channel] * opacity + 0.2 * (1.0 - opacity) : color[channel];
                        pixels << "special," << entry._name << ",0,1," << phase << ",Projection," << point[0] << ',' << point[1] << ",0,"
                            << channel << ',' << expected << ',' << actual[channel] << '\n'; pixels.flush();
                        RequirePool(std::isfinite(actual[channel]) && std::abs(actual[channel] - expected) <= (flat ? 1e-6 : 1e-5),
                            std::format("Shared M1 projection mismatch case={} phase={} xy={},{} channel={} expected={} actual={}",
                                entry._name, phase, point[0], point[1], channel, expected, actual[channel]).c_str());
                    }
                }
                ++projection_images;
            }
        }
        // Every source was overwritten twice after Before, including one overwrite after the selected After boundary.
        // Further real native writes prove retained voxel arrays and exact integer sidecars have independent ownership.
        for (u32 index = 0u; index < sources.size(); ++index)
        {
            const auto physical = sources[index]->GetPhysicalTextureDesc();
            const auto format = *std::find_if(kFormats.begin(), kFormats.end(), [&](const auto &entry) { return entry._format == physical._format; });
            auto command = CommandBufferPool::Get("Volume retained pixel overwrite proof");
            Upload(*command, *sources[index], format, 3u, false);
            context.ExecuteCommandBuffer(command); CommandBufferPool::Release(command);
        }
        CapturedTextureNativeDetail::EndFrame(false);
        for (const auto &retained : history)
            RequirePool(retained._pixels->_rgba == retained._rgba && retained._pixels->_integer_rgba == retained._raw,
                "Retained volume pixels changed after later physical source writes");
        FrameCaptureService::CancelCapture(); ImageCaptureService::Tick();
        std::ofstream(directory / "volume-live.json") << std::format("{{\"status\":\"PASS\",\"cases\":{},\"live_images\":{},\"captured_images\":{},"
            "\"live_texels\":{},\"exact_voxel_picks\":{},\"fence_pending_checks\":{},\"freeze_checks\":{},\"thread_modes\":2,"
            "\"source_extent\":[8,4,2],\"mips\":[0,1,3],\"selected_access_before_after\":true,\"later_same_physical_overwrite\":true,"
            "\"retained_immutable\":true,\"shared_shader_asset\":true,\"float_tolerance\":0.000001,\"projection_cases\":13,\"projection_images\":{},"
            "\"capability_rejections\":{},\"generation_checks\":{},\"projection_tolerance\":0.00001,\"density_scale\":100,"
            "\"density_gain_raw_images\":{},\"density_gain_raw_voxels\":{},\"density_gain_changes_raw_values\":false,"
            "\"soft_view_update_checks\":{},\"hard_view_invalidation_checks\":{}}}\n",
            cases, live_images, captured_images, texels, exact_picks, fence_checks, freeze_checks, projection_images, capability_rejections, generation_checks,
            density_gain_raw_images, density_gain_raw_voxels, soft_view_update_checks, hard_view_invalidation_checks);
#else
        throw std::runtime_error("VOLUME-PREVIEW requires Debug with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
