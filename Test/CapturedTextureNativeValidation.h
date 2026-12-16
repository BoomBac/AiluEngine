#include "Framework/Common/Log.h"
#include <thread>
#include <chrono>
#include <algorithm>
#include "Render/GpuResourceRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "RhiFramePoolValidation.h"
#include "Framework/Common/EngineConfig.h"
#include "Render/FrameDebugger/CapturedTextureImage.h"
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <tuple>

namespace Ailu::Tests
{
    namespace CapturedTextureNativeDetail
    {
        using namespace Render;
        using namespace Render::FrameDebugger;
        constexpr u32 kSize = 8u;
        constexpr u32 kMips = 3u;
        constexpr u32 kSlices = 2u;
        constexpr u64 kView = 401u;

        inline std::array<f32, 4> Pattern(u32 seed, u32 phase, u32 mip, u32 slice, u32 quadrant, bool unorm)
        {
            std::array<f32, 4> result{static_cast<f32>((seed % 16u) + phase * 16u + quadrant) / 64.0f,
                static_cast<f32>(mip + 1u) / 8.0f, static_cast<f32>(slice + 1u) / 4.0f, 1.0f};
            if (unorm)
                for (auto &channel : result) channel = std::round(channel * 255.0f) / 255.0f;
            return result;
        }

        inline TextureDesc Description(bool unorm = false)
        {
            TextureDesc desc(kSize, kSize, unorm ? ERenderTargetFormat::kDefault : ERenderTargetFormat::kRGBAFloat,
                ETextureDimension::kTex2DArray);
            desc._mip_num = kMips;
            desc._array_size = kSlices;
            desc._is_linear = true;
            return desc;
        }

        inline void FillPattern(CommandBuffer *command, RenderTexture *texture, u32 seed, u32 phase)
        {
            const auto handle = texture->Handle();
            command->RecordNativeCallback([handle, seed, phase](RHICommandBuffer *rhi)
            {
                auto *source = dynamic_cast<Texture *>(GpuResourceRegistry::Get().Resolve(handle));
                RequirePool(source != nullptr, "Captured fixture lost its queued texture identity");
                auto *native_command = static_cast<RHI::DX12::D3DCommandBuffer *>(rhi);
                auto *native_resource = source->NativeResource().As<ID3D12Resource>();
                RequirePool(native_resource != nullptr, "Captured fixture native texture missing");
                const auto physical = native_resource->GetDesc();
                const bool unorm = physical.Format == DXGI_FORMAT_R8G8B8A8_UNORM;
                if (unorm)
                {
                    const auto first_color = Pattern(seed, phase, 0u, 0u, 0u, unorm);
                    LOG_INFO("[CapturedTextureFixture] UNORM fill seed={} phase={} format={} size={}x{} mip0slice0q0=({},{},{},{})", seed, phase,
                        static_cast<u32>(physical.Format), physical.Width, physical.Height, first_color[0], first_color[1], first_color[2], first_color[3]);
                }
                Microsoft::WRL::ComPtr<ID3D12Device> device;
                RequirePool(SUCCEEDED(native_command->NativeCmdList()->GetDevice(IID_PPV_ARGS(&device))),
                    "Captured fixture native device lookup failed");
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
                heap_desc.NumDescriptors = kMips * kSlices;
                Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
                RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap))),
                    "Captured fixture RTV heap allocation failed");
                native_command->RetainPipelineObject(heap.Get());
                native_command->RetainResource(native_resource);
                const auto increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
                const auto first = heap->GetCPUDescriptorHandleForHeapStart();
                for (u32 slice = 0u; slice < kSlices; ++slice)
                    for (u32 mip = 0u; mip < kMips; ++mip)
                    {
                        const auto width = std::max(1u, kSize >> mip), height = width;
                        D3D12_RENDER_TARGET_VIEW_DESC view{};
                        view.Format = physical.Format;
                        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                        view.Texture2DArray.MipSlice = mip;
                        view.Texture2DArray.FirstArraySlice = slice;
                        view.Texture2DArray.ArraySize = 1u;
                        D3D12_CPU_DESCRIPTOR_HANDLE rtv{first.ptr + static_cast<SIZE_T>(slice * kMips + mip) * increment};
                        device->CreateRenderTargetView(native_resource, &view, rtv);
                        source->RequireState(rhi, EResourceState::kRenderTarget, mip + slice * physical.MipLevels);
                        for (u32 quadrant = 0u; quadrant < 4u; ++quadrant)
                        {
                            // Select an explicit representable UNORM codepoint before the clear, avoiding half-code rounding ambiguity.
                            const auto color = Pattern(seed, phase, mip, slice, quadrant, unorm);
                            const LONG left = static_cast<LONG>((quadrant & 1u) * (width / 2u));
                            const LONG top = static_cast<LONG>((quadrant >> 1u) * (height / 2u));
                            const D3D12_RECT rect{left, top, left + static_cast<LONG>(width / 2u), top + static_cast<LONG>(height / 2u)};
                            native_command->NativeCmdList()->ClearRenderTargetView(rtv, color.data(), 1u, &rect);
                        }
                    }
            });
        }

        struct GraphResult
        {
            RDG::RGHandle _before{}, _after{};
            u64 _physical_identity = 0u;
        };

        inline GraphResult RecordGraph(u64 view_id, u32 seed, bool unorm = false, bool unsupported_format = false)
        {
            auto &context = GraphicsContext::Get();
            RDG::RenderGraph graph;
            auto texture_desc = Description(unorm);
            // Integer formats are supported now; retain a real unsupported-color-format preflight negative.
            if (unsupported_format) texture_desc._format = EALGFormat::kALGFormatB5G6R5_UNORM;
            auto texture = graph.CreateResource(texture_desc, "Captured duplicate resource");
            RDG::RGHandle before{}, after{};
            std::array<RDG::RGHandle, 3> outputs{};
            for (u32 phase = 0u; phase < 3u; ++phase)
            {
                graph.AddPass("Captured duplicate pass", RDG::PassDesc{}, [&](RDG::RenderGraphBuilder &builder)
                {
                    // Attachment load and overwrite share the RTV state; do not declare an illegal simultaneous SRV/RTV alias.
                    if (phase == 1u) builder.Read(texture, Render::EResourceUsage::kWriteRTV);
                    texture = builder.WriteAfter(texture, Render::EResourceUsage::kWriteRTV);
                    outputs[phase] = texture;
                    if (phase == 0u) before = texture;
                    if (phase == 1u) after = texture;
                }, [&outputs, seed, phase](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                {
                    FillPattern(command, pass_graph.Resolve<RenderTexture>(outputs[phase]), seed, phase);
                });
            }
            BufferDesc buffer_desc;
            buffer_desc._size = 64u;
            buffer_desc._element_num = 16u;
            buffer_desc._element_size = 4u;
            buffer_desc._target = EGPUBufferTarget::kStructured;
            auto buffer = graph.CreateResource(buffer_desc, "Captured unsupported buffer");
            graph.AddPass("Captured buffer", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            { buffer = builder.Write(buffer, Render::EResourceUsage::kWriteUAV); },
                [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            graph.AddPass("Captured discard", RDG::PassDesc{}, [&](RDG::RenderGraphBuilder &builder)
            {
                RDG::ResourceAccess access;
                access._usage = Render::EResourceUsage::kWriteRTV;
                access._store = Render::ELoadStoreAction::kNotCare;
                texture = builder.WriteAfter(texture, access);
            }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            RenderPassContext pass_context{};
            pass_context._frame._frame_index = context.GetFrameCount();
            pass_context._view._view_id = view_id;
            pass_context._view._scene_identity = 998u;
            RequirePool(graph.Execute(context, pass_context), "Captured texture controlled graph failed to compile/record");
            const auto identity = reinterpret_cast<u64>(graph.Resolve<RenderTexture>(texture));
            graph.EndFrame();
            return {before, after, identity};
        }

        inline CapturedTextureSelection Selection(bool output)
        {
            CapturedTextureSelection selection;
            selection._view_id = kView;
            selection._pass_record_index = 1u;
            selection._access_index = 0u;
            selection._is_output = output;
            selection._mip_count = kMips;
            selection._array_slice_count = kSlices;
            selection._expected_pass_name = "Captured duplicate pass";
            selection._expected_resource_name = "Captured duplicate resource";
            return selection;
        }

        inline Vector<CapturedTextureResult> WaitForImages(const Ref<const FrameCapture> &capture)
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            for (;;)
            {
                ImageCaptureService::Tick();
                Vector<CapturedTextureResult> images;
                bool pending = false;
                for (const auto &slot : capture->CapturedImages())
                {
                    images.push_back(slot->Snapshot());
                    pending |= images.back()._status == ECapturedTextureStatus::kPending;
                }
                if (!pending) return images;
                RequirePool(std::chrono::steady_clock::now() < deadline, "Captured image publication timed out after GPU completion");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }

        inline u64 CheckPixels(const CapturedTexturePixels &pixels, u32 seed, u32 phase, u32 mip, u32 slice, bool unorm, const char *stage)
        {
            RequirePool(pixels._width > 0u && pixels._height > 0u && pixels._rgba.size() == pixels._width * pixels._height * 4u,
                "Captured pixels have invalid owned dimensions");
            const auto source_width = std::max(1u, kSize >> mip), source_height = source_width;
            u64 texels = 0u;
            for (u32 y = 0u; y < pixels._height; ++y)
                for (u32 x = 0u; x < pixels._width; ++x)
                {
                    const u32 source_x = static_cast<u32>((static_cast<u64>(x) * 2u + 1u) * source_width / (2ull * pixels._width));
                    const u32 source_y = static_cast<u32>((static_cast<u64>(y) * 2u + 1u) * source_height / (2ull * pixels._height));
                    const u32 quadrant = (source_x >= source_width / 2u ? 1u : 0u) + (source_y >= source_height / 2u ? 2u : 0u);
                    const auto expected = Pattern(seed, phase, mip, slice, quadrant, unorm);
                    for (u32 channel = 0u; channel < 4u; ++channel)
                    {
                        const auto actual = pixels._rgba[(static_cast<size_t>(y) * pixels._width + x) * 4u + channel];
                        if (!std::isfinite(actual) || std::abs(actual - expected[channel]) > 0.000001f)
                            throw std::runtime_error(std::format("Captured pixel oracle failure: stage={} seed={} phase={} mip={} slice={} unorm={} "
                                "size={}x{} x={} y={} source_x={} source_y={} quadrant={} channel={} expected={:.9g} actual={:.9g} delta={:.9g}",
                                stage, seed, phase, mip, slice, unorm, pixels._width, pixels._height, x, y, source_x, source_y, quadrant, channel,
                                expected[channel], actual, actual - expected[channel]));
                    }
                    ++texels;
                }
            return texels;
        }

        inline void EndFrame(bool asynchronous)
        {
            auto &context = GraphicsContext::Get();
            context.EndFrame();
            if (asynchronous)
            {
                Application::Get().NotifyRender();
                Application::Get().WaitForRender();
            }
            context.WaitForGpu();
        }
    }

    inline void RunCapturedTextureNativeValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace CapturedTextureNativeDetail;
        using namespace Render;
        using namespace Render::FrameDebugger;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        const bool previous_jobs = g_engine_config.enable_graphics_job;
        struct Restore
        {
            bool _jobs;
            ~Restore() { Application::Get().SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _jobs; }
        } restore{previous_jobs};
        context.EndFrame();
        context.WaitForGpu();
        std::ofstream observations(directory / "captured-texture.csv");
        observations << "mode,view,execution,revision,frame,pass,output,handle,version,mip,slice,width,height,texels\n";
        std::ofstream reuse_observations(directory / "captured-texture-reuse.csv");
        reuse_observations << "stage,mode,iteration,graph,revision,frame_before,frame_after,slot,physical_identity,cpu_fence_before,cpu_fence_after,"
            "gpu_fence_after,retained_source\n";
        std::ofstream stages(directory / "captured-texture-stages.csv");
        stages << "stage,frame,cpu_fence,gpu_fence\n";
        String current_stage = "setup";
        u64 expected_capture_frame = kInvalidRenderingFrameId;
        const auto stage = [&](const char *name)
        {
            current_stage = name;
            stages << name << ',' << context.GetFrameCount() << ',' << context.GetFenceValueCPU() << ',' << context.GetFenceValueGPU() << '\n';
            stages.flush();
            LOG_INFO("[CapturedTextureFixture] stage={} frame={} cpu_fence={} gpu_fence={}", name, context.GetFrameCount(),
                context.GetFenceValueCPU(), context.GetFenceValueGPU());
        };
        u64 verified_texels = 0u;
        u32 verified_images = 0u, checks = 0u;
        const auto check = [&](bool valid, const char *message)
        {
            ++checks;
            if (valid)
                return;
            const auto capture = FrameCaptureService::LatestCapture();
            throw std::runtime_error(std::format("{} [stage={} expected_frame={} capture_frame={} backend_frame={} graphs={} images={}]",
                message, current_stage, expected_capture_frame, capture ? capture->FrameIndex() : kInvalidRenderingFrameId,
                context.GetFrameCount(), capture ? capture->Graphs().size() : 0u, capture ? capture->CapturedImages().size() : 0u));
        };
        Ref<const FrameCapture> retained;
        Vector<CapturedTextureResult> retained_images;
        Vector<Vector<f32>> retained_values;
        std::set<u64> retained_physical_identities;
        for (u32 mode : {0u, 1u, 2u})
        {
            stage("full-history-mode-begin");
            const bool asynchronous = mode == 2u;
            Application::Get().SetMultiThreadRendering(asynchronous);
            g_engine_config.enable_graphics_job = mode != 0u;
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            FrameCaptureOptions options;
            options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
            options._texture_selections = {Selection(false), Selection(true)};
            auto repeated_execution = Selection(true);
            repeated_execution._execution_ordinal = 1u;
            repeated_execution._mip_level = 1u;
            repeated_execution._mip_count = 1u;
            repeated_execution._array_slice = 1u;
            repeated_execution._array_slice_count = 1u;
            options._texture_selections.push_back(repeated_execution);
            auto other_view = repeated_execution;
            other_view._view_id = kView + 1u;
            other_view._execution_ordinal = 0u;
            options._texture_selections.push_back(other_view);
            FrameCaptureService::RequestCapture(options);
            const auto frame = context.GetFrameCount();
            const u32 seed = static_cast<u32>(frame);
            expected_capture_frame = frame;
            FrameCaptureService::BeginFrame(frame);
            const auto first = RecordGraph(kView, seed);
            const auto repeated = RecordGraph(kView, seed + 3u);
            const auto other = RecordGraph(kView + 1u, seed + 6u);
            const auto fence_before = context.GetFenceValueCPU();
            EndFrame(asynchronous);
            Application::Get().SetMultiThreadRendering(false);
            auto capture = FrameCaptureService::LatestCapture();
            check(capture && capture->Graphs().size() == 3u && capture->CapturedImages().size() == 14u,
                "Captured texture lost a selected mip/slice or repeated View execution");
            check(capture->Options()._output_mode == EFrameCaptureOutputMode::kFullOutputHistory && capture->FrameIndex() == frame,
                "Captured texture lost frozen options/frame identity");
            auto images = WaitForImages(capture);
            std::set<std::tuple<u64, u32, bool, u32, u32>> identities;
            for (const auto &image : images)
            {
                check(image._status == ECapturedTextureStatus::kReady && image._pixels != nullptr,
                    "Captured texture rejected a supported selected subresource");
                const auto &id = image._identity;
                check(id._frame_index == frame && id._capture_revision == capture->Statistics()._capture_revision && id._pass_record_index == 1u &&
                    id._access_index == 0u &&
                    identities.emplace(id._graph_execution_id, id._access_index, id._is_output, id._mip_level, id._array_slice).second,
                    "Captured texture identity collided or associated metadata from another frame/pass");
                u32 expected_seed = seed;
                const GraphResult *expected_graph = &first;
                if (id._graph_execution_id == capture->Graphs()[1]->_execution_id) { expected_seed += 3u; expected_graph = &repeated; }
                else if (id._graph_execution_id == capture->Graphs()[2]->_execution_id) { expected_seed += 6u; expected_graph = &other; }
                else check(id._graph_execution_id == capture->Graphs()[0]->_execution_id, "Captured texture references an unknown execution");
                check(id._resource_handle == (id._is_output ? expected_graph->_after : expected_graph->_before),
                    "Captured texture result has the wrong source handle version");
                check(image._pixels->_width == (kSize >> id._mip_level) && image._pixels->_height == (kSize >> id._mip_level),
                    "Full Output History unexpectedly downsampled a selected mip");
                const auto texels = CheckPixels(*image._pixels, expected_seed, id._is_output ? 1u : 0u, id._mip_level, id._array_slice, false,
                    "full-history");
                verified_texels += texels;
                ++verified_images;
                observations << mode << ',' << id._view_id << ',' << id._graph_execution_id << ',' << id._capture_revision << ',' << id._frame_index
                    << ',' << id._pass_record_index << ',' << id._is_output << ',' << id._resource_handle._id << ',' << id._resource_handle._version
                    << ',' << id._mip_level << ',' << id._array_slice << ',' << image._pixels->_width << ',' << image._pixels->_height << ',' << texels << '\n';
            }
            retained = capture;
            retained_images = std::move(images);
            retained_physical_identities = {first._physical_identity, repeated._physical_identity, other._physical_identity};
            const std::array sources{first, repeated, other};
            for (u32 graph_index = 0u; graph_index < sources.size(); ++graph_index)
                reuse_observations << "capture," << mode << ",0," << graph_index << ',' << capture->Statistics()._capture_revision << ',' << frame
                    << ',' << context.GetFrameCount() << ',' << FrameResourceManager::Get().GetActiveFrameSlot() << ','
                    << sources[graph_index]._physical_identity << ',' << fence_before << ',' << context.GetFenceValueCPU() << ','
                    << context.GetFenceValueGPU() << ',' << (mode == 2u) << '\n';
            reuse_observations.flush();
            stage("full-history-mode-verified");
        }

        stage("retained-reuse-begin");
        for (const auto &image : retained_images) retained_values.push_back(image._pixels->_rgba);
        Application::Get().SetMultiThreadRendering(false);
        bool reused = false;
        for (u32 index = 0u; index < 24u; ++index)
        {
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            const auto frame_before = context.GetFrameCount();
            const auto fence_before = context.GetFenceValueCPU();
            // Match the captured frame's three concurrent leases; a single graph can keep selecting older free pool entries forever.
            std::array<GraphResult, 3> next;
            for (u32 graph_index = 0u; graph_index < next.size(); ++graph_index)
                next[graph_index] = RecordGraph(kView + 3u + graph_index, static_cast<u32>(frame_before) + 11u + graph_index * 3u);
            EndFrame(false);
            const auto frame_after = context.GetFrameCount();
            const auto fence_after = context.GetFenceValueCPU();
            const auto completed_fence = context.GetFenceValueGPU();
            for (u32 graph_index = 0u; graph_index < next.size(); ++graph_index)
            {
                const bool retained_source = retained_physical_identities.contains(next[graph_index]._physical_identity);
                reused |= retained_source;
                reuse_observations << "later,2," << index << ',' << graph_index << ',' << retained->Statistics()._capture_revision << ','
                    << frame_before << ',' << frame_after << ',' << FrameResourceManager::Get().GetActiveFrameSlot() << ','
                    << next[graph_index]._physical_identity << ',' << fence_before << ',' << fence_after << ',' << completed_fence << ','
                    << retained_source << '\n';
            }
            reuse_observations.flush();
            check(frame_after == frame_before + 1u, "Historical texture reuse fixture did not advance its actual context frame");
            check(fence_after > fence_before && completed_fence >= fence_after,
                "Historical texture reuse fixture did not submit and complete its later GPU frame");
            ImageCaptureService::Tick();
        }
        check(reused, "Captured fixture did not observe reuse of the original transient pool texture");
        for (u32 index = 0u; index < retained_images.size(); ++index)
            check(retained_images[index]._pixels->_rgba == retained_values[index], "Later frames/pool reuse changed retained historical image bytes");
        stage("retained-reuse-verified");

        const auto capture_once = [&](FrameCaptureOptions options, bool unorm = false, bool unsupported_format = false)
        {
            Application::Get().SetMultiThreadRendering(false);
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            FrameCaptureService::RequestCapture(options);
            const auto frame = context.GetFrameCount();
            expected_capture_frame = frame;
            FrameCaptureService::BeginFrame(frame);
            RecordGraph(kView, static_cast<u32>(frame), unorm, unsupported_format);
            EndFrame(false);
            RequirePool(context.GetFrameCount() == frame + 1u, "Captured texture fixture did not advance its synchronous context frame");
            auto capture = FrameCaptureService::LatestCapture();
            RequirePool(capture != nullptr, "Captured texture fixture did not publish metadata");
            return capture;
        };
        FrameCaptureOptions metadata;
        stage("metadata-only-begin");
        metadata._texture_selections = {Selection(true)};
        auto metadata_capture = capture_once(metadata);
        check(metadata_capture->CapturedImages().empty() && metadata_capture->ImageStatistics()._readback_bytes == 0u &&
            metadata_capture->ImageStatistics()._cpu_image_bytes == 0u && metadata_capture->ImageStatistics()._gpu_preview_bytes == 0u,
            "MetadataOnly allocated captured image/readback/upload work");
        FrameCaptureOptions thumbnails;
        stage("thumbnail-unorm-begin");
        thumbnails._output_mode = EFrameCaptureOutputMode::kOutputThumbnails;
        thumbnails._thumbnail_width = thumbnails._thumbnail_height = 4u;
        auto thumbnail_selection = Selection(true);
        thumbnail_selection._mip_count = thumbnail_selection._array_slice_count = 1u;
        thumbnails._texture_selections = {thumbnail_selection};
        auto thumbnail_capture = capture_once(thumbnails, true);
        const auto thumbnail_images = WaitForImages(thumbnail_capture);
        check(thumbnail_images.size() == 1u && thumbnail_images.front()._status == ECapturedTextureStatus::kReady &&
            thumbnail_images.front()._pixels->_width == 4u && thumbnail_images.front()._pixels->_height == 4u,
            "Thumbnail mode did not publish its explicitly bounded dimensions");
        stage("thumbnail-unorm-check-pixels");
        {
            std::ofstream thumbnail_values(directory / "captured-thumbnail-pixels.csv");
            thumbnail_values << "seed,phase,mip,slice,x,y,r,g,b,a\n";
            const auto &pixels = *thumbnail_images.front()._pixels;
            for (u32 y = 0u; y < pixels._height; ++y)
                for (u32 x = 0u; x < pixels._width; ++x)
                {
                    const auto offset = (static_cast<size_t>(y) * pixels._width + x) * 4u;
                    thumbnail_values << thumbnail_capture->FrameIndex() << ",1,0,0," << x << ',' << y << std::format(",{:.9g},{:.9g},{:.9g},{:.9g}\n",
                        pixels._rgba[offset], pixels._rgba[offset + 1u], pixels._rgba[offset + 2u], pixels._rgba[offset + 3u]);
                }
        }
        verified_texels += CheckPixels(*thumbnail_images.front()._pixels, static_cast<u32>(thumbnail_capture->FrameIndex()), 1u, 0u, 0u, true,
            "thumbnail-unorm");
        ++verified_images;
        stage("thumbnail-unorm-verified");
        stage("separate-budgets-begin");
        for (u32 budget = 0u; budget < 3u; ++budget)
        {
            auto tiny = thumbnails;
            if (budget == 0u) tiny._readback_budget = 1u;
            if (budget == 1u) tiny._cpu_image_budget = 1u;
            if (budget == 2u) tiny._gpu_preview_budget = 1u;
            auto rejected = capture_once(tiny);
            const auto images = WaitForImages(rejected);
            check(images.size() == 1u && images.front()._status == ECapturedTextureStatus::kBudgetExceeded &&
                rejected->ImageStatistics()._is_partial, "Captured image exceeded a separate budget without an explicit partial result");
        }
        auto states = thumbnails;
        stage("missing-buffer-discard-begin");
        auto missing = thumbnail_selection;
        missing._pass_record_index = 99u;
        auto unsupported = thumbnail_selection;
        unsupported._pass_record_index = 3u;
        unsupported._expected_pass_name = "Captured buffer";
        unsupported._expected_resource_name = "Captured unsupported buffer";
        auto discarded = thumbnail_selection;
        discarded._pass_record_index = 4u;
        discarded._expected_pass_name = "Captured discard";
        states._texture_selections = {missing, unsupported, discarded};
        const auto state_images = WaitForImages(capture_once(states));
        std::set<ECapturedTextureStatus> statuses;
        for (const auto &image : state_images) { statuses.insert(image._status); check(!image._pixels, "Rejected image retained fabricated pixels"); }
        check(statuses == std::set{ECapturedTextureStatus::kNotFound, ECapturedTextureStatus::kUnsupported, ECapturedTextureStatus::kDiscarded},
            "Missing/buffer/discard capture reasons were conflated");
        stage("unsupported-format-begin");
        const auto unsupported_images = WaitForImages(capture_once(thumbnails, false, true));
        check(unsupported_images.size() == 1u && unsupported_images.front()._status == ECapturedTextureStatus::kUnsupported &&
            !unsupported_images.front()._pixels && !unsupported_images.front()._message.empty(),
            "Unsupported physical pixel format did not report its reason without fabricated pixels");

        stage("uninitialized-graph-begin");
        // The preceding standalone terminal closed its allocation slot; this manual capture starts one new allocation epoch.
        AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        FrameCaptureService::RequestCapture(thumbnails);
        expected_capture_frame = context.GetFrameCount();
        FrameCaptureService::BeginFrame(expected_capture_frame);
        {
            RDG::RenderGraph graph;
            const auto unwritten = graph.CreateResource(Description(), "Captured uninitialized input");
            graph.AddPass("Captured invalid read", RDG::PassDesc{},
                [unwritten](RDG::RenderGraphBuilder &builder) { builder.Read(unwritten); },
                [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            RenderPassContext pass_context{};
            pass_context._frame._frame_index = expected_capture_frame;
            pass_context._view._view_id = kView;
            check(!graph.Execute(context, pass_context), "Uninitialized transient read incorrectly executed");
            graph.EndFrame();
        }
        EndFrame(false);
        const auto failed_capture = FrameCaptureService::LatestCapture();
        check(failed_capture && failed_capture->Graphs().size() == 1u &&
            failed_capture->Graphs().front()->_execution_status == "RenderGraph compilation failed", "Failed capture lost its graph failure reason");
        const auto failed_images = WaitForImages(failed_capture);
        check(failed_images.size() == 1u && (failed_images.front()._status == ECapturedTextureStatus::kFailed ||
            failed_images.front()._status == ECapturedTextureStatus::kUninitialized) && !failed_images.front()._pixels &&
            !failed_images.front()._message.empty(), "Uninitialized graph capture did not publish an explicit failure without pixels");

        stage("queued-cancellation-begin");
        // The preceding standalone terminal closed its allocation slot; this manual capture starts one new allocation epoch.
        AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        FrameCaptureService::RequestCapture(thumbnails);
        expected_capture_frame = context.GetFrameCount();
        FrameCaptureService::BeginFrame(expected_capture_frame);
        RecordGraph(kView, 5u);
        // Like GRAPHICS-CAPTURE, cancellation happens after frontend recording with no native recorders using session writers.
        FrameCaptureService::CancelCapture();
        EndFrame(false);
        check(FrameCaptureService::State() == EFrameCaptureState::kIdle && !FrameCaptureService::LatestCapture(),
            "Cancelled queued frame capture published a result or retained an active session");
        const auto recovered = WaitForImages(capture_once(thumbnails));
        check(recovered.size() == 1u && recovered.front()._status == ECapturedTextureStatus::kReady,
            "Fresh texture capture did not recover after queued cancellation");

        // Exercise the original readback transport with all mip/slice footprints in one command, independently of slot expansion.
        stage("direct-memory-six-subresources-begin");
        auto source = RenderTexture::Create(Description(), "Captured direct memory source");
        context.EndFrame(); context.WaitForGpu();
        auto fill = CommandBufferPool::Get("Captured all subresources fill");
        FillPattern(fill.get(), source.get(), 7u, 0u);
        context.ExecuteCommandBuffer(fill); CommandBufferPool::Release(fill);
        EndFrame(false);
        Ref<const ImageCaptureCpuImage> compact;
        std::mutex compact_mutex;
        ImageCaptureSequenceDesc memory;
        memory._output_directory = (directory / "memory-only-no-directory").wstring();
        memory._memory_sink = [&](Ref<const ImageCaptureCpuImage> image, u64) { std::lock_guard lock(compact_mutex); compact = std::move(image); };
        const auto memory_session = ImageCaptureService::BeginSequence(memory);
        check(memory_session != 0u && !std::filesystem::exists(memory._output_directory), "Memory capture created a disk output directory");
        auto readback = CommandBufferPool::Get("Captured all subresources readback");
        ImageCaptureTextureDesc range;
        range._has_explicit_restore_state = true;
        range._restore_state = EResourceState::kRenderTarget;
        check(ImageCaptureService::TryCapture(memory_session, *readback, source.get(), range), "Memory readback request rejected valid texture");
        context.ExecuteCommandBuffer(readback); CommandBufferPool::Release(readback);
        EndFrame(false);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        for (;;)
        {
            bool ready = false;
            { std::lock_guard lock(compact_mutex); ready = compact != nullptr; }
            if (ready) break;
            check(std::chrono::steady_clock::now() < deadline, "Memory-only all-subresource readback timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(compact->_sub_resources.size() == kMips * kSlices, "Multi-mip readback footprint packing lost a subresource");
        for (const auto &subresource : compact->_sub_resources)
        {
            check(subresource._width == (kSize >> subresource._mip_level) && subresource._row_pitch == subresource._width * 16u,
                "Compacted memory image retained aligned row padding or wrong mip dimensions");
            CapturedTextureRawImage raw;
            raw._format = RHI::EPixelFormat::kRGBA32Float;
            raw._data = subresource._data;
            raw._data_size = subresource._data_size;
            raw._width = subresource._width;
            raw._height = subresource._height;
            raw._row_pitch = subresource._row_pitch;
            Ref<const CapturedTexturePixels> pixels;
            String error;
            check(CapturedTextureImage::Convert(raw, 0u, 0u, pixels, error), "Compacted memory source could not be interpreted as its native float format");
            verified_texels += CheckPixels(*pixels, 7u, 0u, subresource._mip_level, subresource._array_slice, false, "direct-memory");
        }
        ImageCaptureService::ReleaseMemorySession(memory_session);
        for (u32 retry = 0u; retry < 100u && ImageCaptureService::GetStatus(memory_session)._error != "invalid session"; ++retry)
        { ImageCaptureService::Tick(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        check(ImageCaptureService::GetStatus(memory_session)._error == "invalid session" && !std::filesystem::exists(memory._output_directory),
            "Released memory session remained retained or wrote files");
        check(!compact->_owned_data.empty() && compact->_sub_resources.front()._data == compact->_owned_data.front().data(),
            "Memory image rows lost ownership after session release/move");

        // The default disk route must keep its original encoding/session behavior when no memory sink is requested.
        const auto capture_disk = [&](EImageCaptureOutputFormat format, const char *folder, const char *extension)
        {
            ImageCaptureSequenceDesc disk;
            disk._output_format = format;
            disk._output_directory = (directory / folder).wstring();
            disk._tone_map_hdr = false;
            auto selected = range;
            selected._all_sub_resources = false;
            auto command = CommandBufferPool::Get("Captured default disk regression");
            const auto session = ImageCaptureService::CaptureOnce(*command, source.get(), selected, disk);
            check(session != 0u, "Default disk capture did not create a session");
            context.ExecuteCommandBuffer(command); CommandBufferPool::Release(command);
            EndFrame(false);
            const auto disk_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            for (;;)
            {
                ImageCaptureService::Tick();
                const auto status = ImageCaptureService::GetStatus(session);
                check(status._state != EImageCaptureState::kFailed && status._state != EImageCaptureState::kCancelled && status._error.empty(),
                    "Default disk capture failed during native readback or encoding");
                if (status._state == EImageCaptureState::kCompleted)
                {
                    check(status._submitted_frame_count == 1u && status._completed_frame_count == 1u && status._in_flight_count == 0u &&
                        status._in_flight_bytes == 0u, "Default disk capture completed with incorrect session/readback accounting");
                    break;
                }
                check(std::chrono::steady_clock::now() < disk_deadline, "Default disk capture did not complete within its deadline");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            const auto path = std::filesystem::path(disk._output_directory) / std::format("session_{}", session) /
                (String("capture_0000") + extension);
            check(std::filesystem::is_regular_file(path), "Completed default disk capture has no encoded output file");
            return path;
        };
        const auto read_file = [&](const std::filesystem::path &path)
        {
            std::ifstream input(path, std::ios::binary | std::ios::ate);
            check(input.is_open() && input.tellg() > 0, "Encoded capture file could not be opened or is empty");
            Vector<u8> bytes(static_cast<size_t>(input.tellg()));
            input.seekg(0);
            input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            check(input.good(), "Encoded capture file could not be read completely");
            return bytes;
        };
        stage("default-disk-dds-begin");
        const auto dds = read_file(capture_disk(EImageCaptureOutputFormat::kDdsNative, "disk-dds", ".dds"));
        const auto little_u32 = [&](size_t offset)
        {
            check(offset + 4u <= dds.size(), "DDS header is truncated");
            return static_cast<u32>(dds[offset]) | (static_cast<u32>(dds[offset + 1u]) << 8u) |
                (static_cast<u32>(dds[offset + 2u]) << 16u) | (static_cast<u32>(dds[offset + 3u]) << 24u);
        };
        check(dds.size() >= 128u && little_u32(0u) == 0x20534444u && little_u32(4u) == 124u && little_u32(76u) == 32u &&
            (little_u32(80u) & 4u) != 0u && little_u32(12u) == kSize && little_u32(16u) == kSize && little_u32(28u) == 1u,
            "Default native DDS did not preserve its signature, dimensions, or single selected mip");
        const auto fourcc = little_u32(84u);
        size_t dds_payload = 128u;
        if (fourcc == 0x30315844u) // A checked DX10 extension precedes pixels.
        {
            check(dds.size() >= 148u && little_u32(128u) == static_cast<u32>(DXGI_FORMAT_R32G32B32A32_FLOAT) &&
                little_u32(132u) == 3u && little_u32(140u) == 1u, "Native DDS DX10 header changed its float format/dimension/slice count");
            dds_payload = 148u;
        }
        else
            check(fourcc == 116u, "Native DDS legacy FourCC is not D3DFMT_A32B32G32R32F");
        CapturedTexturePixels disk_pixels;
        disk_pixels._width = disk_pixels._height = kSize;
        disk_pixels._rgba.resize(kSize * kSize * 4u);
        const auto pixel_bytes = disk_pixels._rgba.size() * sizeof(f32);
        check(dds.size() == dds_payload + pixel_bytes, "Native DDS contains an incomplete float image or unselected mip/slice payload");
        std::memcpy(disk_pixels._rgba.data(), dds.data() + dds_payload, pixel_bytes);
        verified_texels += CheckPixels(disk_pixels, 7u, 0u, 0u, 0u, false, "default-disk-dds");

        stage("default-disk-png-begin");
        const auto png = read_file(capture_disk(EImageCaptureOutputFormat::kPng, "disk-png", ".png"));
        constexpr std::array<u8, 8> kPngSignature{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
        const auto big_u32 = [&](size_t offset)
        {
            check(offset + 4u <= png.size(), "PNG header is truncated");
            return (static_cast<u32>(png[offset]) << 24u) | (static_cast<u32>(png[offset + 1u]) << 16u) |
                (static_cast<u32>(png[offset + 2u]) << 8u) | static_cast<u32>(png[offset + 3u]);
        };
        check(png.size() >= 33u && std::equal(kPngSignature.begin(), kPngSignature.end(), png.begin()) && big_u32(8u) == 13u &&
            std::memcmp(png.data() + 12u, "IHDR", 4u) == 0 && big_u32(16u) == kSize && big_u32(20u) == kSize && png[24u] == 8u &&
            png[25u] == 6u, "Default PNG capture did not preserve its signature, selected dimensions, or RGBA8 encoding");

        stage("inflight-cancellation-begin");
        std::atomic<bool> cancelled_published{false};
        auto cancelled_desc = memory;
        cancelled_desc._memory_sink = [&](Ref<const ImageCaptureCpuImage>, u64) { cancelled_published.store(true); };
        const auto cancelled = ImageCaptureService::BeginSequence(cancelled_desc);
        {
            QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
            auto command = CommandBufferPool::Get("Captured cancellation in flight");
            check(ImageCaptureService::TryCapture(cancelled, *command, source.get(), range), "Cancellation fixture failed to queue readback");
            context.ExecuteCommandBuffer(command); CommandBufferPool::Release(command);
            context.EndFrame();
            const auto submitted = context.GetFenceValueCPU();
            const auto pending = ImageCaptureService::GetStatus(cancelled);
            check(pending._in_flight_count == 1u && pending._in_flight_bytes > 0u && context.GetFenceValueGPU() < submitted,
                "Cancellation fixture did not hold a genuinely submitted GPU readback behind its fence");
            ImageCaptureService::Cancel(cancelled);
            const auto cancelled_in_flight = ImageCaptureService::GetStatus(cancelled);
            check(cancelled_in_flight._state == EImageCaptureState::kCancelled && cancelled_in_flight._in_flight_count == 1u &&
                cancelled_in_flight._in_flight_bytes == pending._in_flight_bytes, "Cancellation freed readback accounting before GPU completion");
            gate.Release(); context.WaitForGpu();
            check(!gate.Expired(), "Cancellation fixture watchdog had to release the queue");
        }
        const auto cancel_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (ImageCaptureService::GetStatus(cancelled)._in_flight_count != 0u)
        {
            check(std::chrono::steady_clock::now() < cancel_deadline, "Cancelled readback did not retire after the actual fence");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(!cancelled_published.load(), "Cancelled memory readback published an image");
        ImageCaptureService::ReleaseMemorySession(cancelled);
        ImageCaptureService::Tick();

        stage("retained-release-begin");
        Weak<CapturedTextureImageSlot> old_slot = retained->CapturedImages().front();
        Weak<const CapturedTexturePixels> old_pixels = retained_images.front()._pixels;
        retained.reset(); retained_images.clear(); retained_values.clear();
        check(old_slot.expired() && old_pixels.expired(), "Historical result or transport sink formed a retention cycle after capture release");
        context.EndFrame(); context.WaitForGpu(); ImageCaptureService::Tick();
        stage("all-stages-verified");
        std::ofstream(directory / "captured-texture.json") << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"images\":" << verified_images
            << ",\"verified_texels\":" << verified_texels << ",\"recording_modes\":3,\"views\":2,\"executions_per_capture\":3,\"mips\":3,\"slices\":2,"
            "\"later_frames\":24,\"later_graphs_per_frame\":3,\"transient_pool_reused\":true,\"before_after_distinct\":true,\"memory_only_no_files\":true,"
            "\"cancel_fence_retirement\":true,\"full_history_opt_in\":true,\"separate_budgets\":true,\"default_disk_dds_exact_texels\":64,"
            "\"default_disk_png_header\":true}\n";
#else
        (void)directory;
        throw std::runtime_error("CAPTURED-TEXTURE requires Debug with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
