#pragma once

#include "CapturedTextureNativeValidation.h"
#include "GraphicsAnalyzerVolumeValidation.h"

namespace Ailu::Tests
{
    inline void RunGraphicsAnalyzerFullFrameValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace CapturedTextureNativeDetail;
        using namespace Render;
        using namespace Render::FrameDebugger;
        auto &context = GraphicsContext::Get();
        const bool previous_jobs = g_engine_config.enable_graphics_job;
        struct Restore
        {
            bool _jobs;
            ~Restore() { Application::Get().SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _jobs; }
        } restore{previous_jobs};
        context.EndFrame();
        context.WaitForGpu();
        u32 checks = 0u, ready_images = 0u;
        u64 verified_texels = 0u;
        const auto check = [&](bool valid, const char *message) { ++checks; RequirePool(valid, message); };
        std::ofstream observations(directory / "graphics-full-frame.csv");
        observations << "mode,view,execution,frame,pass,output,handle,version,mip,slice,status,texels\n";
        FrameCaptureOptions full;
        full._output_mode = EFrameCaptureOutputMode::kFullFrame;
        // Full-frame history allocates no GPU preview targets. This must not prevent CPU pixel retention.
        full._gpu_preview_budget = 0u;
        Ref<const FrameCapture> retained;
        Vector<Vector<f32>> retained_values;
        for (u32 mode : {0u, 1u, 2u})
        {
            const bool asynchronous = mode == 2u;
            Application::Get().SetMultiThreadRendering(asynchronous);
            g_engine_config.enable_graphics_job = mode != 0u;
            FrameResourceManager::Get().NewFrame(
                FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
            FrameCaptureService::RequestCapture(full);
            const auto frame = context.GetFrameCount();
            const u32 seed = static_cast<u32>(frame);
            FrameCaptureService::BeginFrame(frame);
            RecordGraph(kView, seed);
            RecordGraph(kView, seed + 3u);
            RecordGraph(kView + 1u, seed + 6u);
            EndFrame(asynchronous);
            Application::Get().SetMultiThreadRendering(false);
            auto capture = FrameCaptureService::LatestCapture();
            check(capture && capture->Graphs().size() == 3u && capture->Options()._texture_selections.empty(),
                "Full-frame capture required staged selections or lost a graph execution");
            // Each graph has three output boundaries and one input, each with 3 mips x 2 layers, plus one explicit discarded output.
            check(capture->CapturedImages().size() == 75u, "Full-frame capture lost unselected boundaries or kept the old 64-image limit");
            check(capture->ImageStatistics()._gpu_preview_bytes == 0u && capture->ImageStatistics()._readback_bytes > 0u &&
                capture->ImageStatistics()._cpu_image_bytes > 0u, "Full-frame history incorrectly allocates aggregate GPU previews");
            check(capture->ImageStatistics()._cpu_image_bytes == 3u * 3u * 2u * (64u + 16u + 4u) * 16u &&
                capture->ImageStatistics()._readback_bytes == 3u * 3u * 2u * (8u + 4u + 2u) * 256u,
                "Read-only input aliases consumed duplicate CPU/readback budget");
            auto images = WaitForImages(capture);
            std::set<std::tuple<u64, u32, u32, bool, u32, u32>> identities;
            u32 discarded = 0u;
            for (const auto &image : images)
            {
                const auto &id = image._identity;
                check(id._frame_index == frame && id._capture_revision == capture->Statistics()._capture_revision &&
                    identities.emplace(id._graph_execution_id, id._pass_record_index, id._access_index, id._is_output,
                        id._mip_level, id._array_slice).second, "Full-frame capture identities collide across graphs or boundaries");
                if (id._pass_record_index == 4u)
                {
                    check(image._status == ECapturedTextureStatus::kDiscarded && !image._pixels,
                        "Full-frame capture fabricated pixels for a discarded output");
                    ++discarded;
                    continue;
                }
                check(image._status == ECapturedTextureStatus::kReady && image._pixels,
                    "Full-frame capture failed a supported automatically selected boundary");
                check(id._pass_record_index <= 2u && (id._is_output || id._pass_record_index == 1u) && id._access_index == 0u,
                    "Full-frame capture included an unrelated access or buffer");
                u32 execution = 0u;
                while (execution < capture->Graphs().size() && capture->Graphs()[execution]->_execution_id != id._graph_execution_id) ++execution;
                check(execution < capture->Graphs().size(), "Full-frame image references an unknown execution");
                if (!id._is_output)
                {
                    const auto original = std::find_if(images.begin(), images.end(), [&id](const auto &entry)
                    {
                        const auto &source = entry._identity;
                        return source._graph_execution_id == id._graph_execution_id && source._pass_record_index == 0u && source._is_output &&
                            source._mip_level == id._mip_level && source._array_slice == id._array_slice;
                    });
                    check(original != images.end() && original->_pixels == image._pixels,
                        "Read-only Before boundary did not share its producer's immutable pixels");
                }
                const u32 phase = id._is_output ? id._pass_record_index : 0u;
                check(id._resource_handle._version == phase + 1u, "Full-frame boundary has the wrong logical handle version");
                const auto texels = CheckPixels(*image._pixels, seed + execution * 3u, phase, id._mip_level, id._array_slice, false, "full-frame");
                verified_texels += texels;
                ++ready_images;
                observations << mode << ',' << id._view_id << ',' << id._graph_execution_id << ',' << frame << ',' << id._pass_record_index
                    << ',' << id._is_output << ',' << id._resource_handle._id << ',' << id._resource_handle._version << ',' << id._mip_level
                    << ',' << id._array_slice << ',' << static_cast<u32>(image._status) << ',' << texels << '\n';
            }
            check(discarded == 3u && capture->ImageStatistics()._is_partial, "Full-frame missing output coverage was not marked partial");
            retained = capture;
            retained_values.clear();
            for (const auto &image : images) retained_values.push_back(image._pixels ? image._pixels->_rgba : Vector<f32>{});
        }
        // Real later frames overwrite/reuse graph resources; retained pixels are independent values, never resolved from a future graph.
        for (u32 iteration = 0u; iteration < 4u; ++iteration)
        {
            FrameResourceManager::Get().NewFrame(
                FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
            RecordGraph(kView + 11u, static_cast<u32>(context.GetFrameCount()) + 11u);
            EndFrame(false);
        }
        const auto retained_images = WaitForImages(retained);
        for (u32 index = 0u; index < retained_images.size(); ++index)
            check(!retained_images[index]._pixels || retained_images[index]._pixels->_rgba == retained_values[index],
                "Later graph writes mutated full-frame historical pixels");
        const auto capture_once = [&](FrameCaptureOptions options, bool unsupported = false)
        {
            FrameResourceManager::Get().NewFrame(
                FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
            FrameCaptureService::RequestCapture(options);
            FrameCaptureService::BeginFrame(context.GetFrameCount());
            RecordGraph(kView, static_cast<u32>(context.GetFrameCount()), false, unsupported);
            EndFrame(false);
            auto capture = FrameCaptureService::LatestCapture();
            check(capture != nullptr, "Full-frame fixture failed to publish capture metadata");
            return capture;
        };
        FrameCaptureOptions metadata;
        metadata._texture_selections = {Selection(true)};
        auto metadata_capture = capture_once(metadata);
        check(metadata_capture->CapturedImages().empty() && metadata_capture->ImageStatistics()._readback_bytes == 0u &&
            metadata_capture->ImageStatistics()._cpu_image_bytes == 0u && metadata_capture->ImageStatistics()._gpu_preview_bytes == 0u,
            "MetadataOnly regressed to automatic image capture");
        for (u32 budget : {0u, 1u})
        {
            auto tiny = full;
            if (budget == 0u) tiny._readback_budget = 1u;
            else tiny._cpu_image_budget = 1u;
            const auto capture = capture_once(tiny);
            const auto images = WaitForImages(capture);
            check(capture->ImageStatistics()._is_partial && images.size() == 25u,
                "Full-frame budget failure lost explicit boundary statuses");
            for (const auto &image : images)
                check((image._status == ECapturedTextureStatus::kBudgetExceeded || image._status == ECapturedTextureStatus::kDiscarded) && !image._pixels,
                    "Full-frame image exceeded a CPU/readback budget");
            check(capture->ImageStatistics()._readback_bytes == 0u && capture->ImageStatistics()._cpu_image_bytes == 0u,
                "Failed full-frame admission partially consumed another budget");
        }
        const auto unsupported = capture_once(full, true);
        const auto unsupported_images = WaitForImages(unsupported);
        check(unsupported->ImageStatistics()._is_partial && unsupported_images.size() == 5u,
            "Unsupported whole-access results were omitted from full-frame capture");
        for (const auto &image : unsupported_images)
            check((image._status == ECapturedTextureStatus::kUnsupported || image._status == ECapturedTextureStatus::kDiscarded) && !image._pixels,
                "Unsupported full-frame texture fabricated pixels");
        auto staged = full;
        staged._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
        staged._gpu_preview_budget = 64ull * 1024ull * 1024ull;
        staged._texture_selections = {Selection(true)};
        const auto staged_capture = capture_once(staged);
        check(staged_capture->CapturedImages().size() == 6u, "Existing selected FullOutputHistory changed to full-frame coverage");
        for (const auto &image : WaitForImages(staged_capture))
            check(image._status == ECapturedTextureStatus::kReady && image._identity._pass_record_index == 1u && image._identity._is_output,
                "Existing selected FullOutputHistory regressed");
        // Automatic 3D ranges retain complete mips, including 1x1x1; W is never enumerated as an array layer.
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
        TextureDesc volume_desc;
        volume_desc._width = 8u; volume_desc._height = 4u; volume_desc._depth = 2u; volume_desc._mip_num = 4u;
        volume_desc._dimension = ETextureDimension::kTex3D; volume_desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        volume_desc._is_linear = true; volume_desc._is_random_access = true;
        const auto volume = Texture3D::Create(volume_desc);
        volume->ApplySync(); context.WaitForGpu();
        check(volume->IsReady(), "Full-frame 3D source allocation did not retire");
        FrameCaptureService::RequestCapture(full); FrameCaptureService::BeginFrame(context.GetFrameCount());
        {
            RDG::RenderGraph graph;
            auto handle = graph.Import(volume.get());
            for (u32 phase = 0u; phase < 3u; ++phase)
                graph.AddPass("Full-frame volume boundary", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
                {
                    if (phase == 1u) builder.Read(handle, Render::EResourceUsage::kWriteUAV);
                    handle = builder.WriteAfter(handle, Render::EResourceUsage::kWriteUAV);
                }, [volume, phase](RDG::RenderGraph &, CommandBuffer *command, const RenderPassContext &)
                { GraphicsAnalyzerVolumeDetail::Upload(*command, *volume, GraphicsAnalyzerVolumeDetail::kFormats[0], phase, false); });
            graph.AddPass("Full-frame internal observer", RDG::PassDesc{RDG::EPassType::kCompute, true}, [&](RDG::RenderGraphBuilder &builder)
            { builder.Read(handle); }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            RequirePool(graph.Execute(context, RenderPassContext{}), "Full-frame automatic 3D graph failed");
            graph.EndFrame();
        }
        EndFrame(false);
        const auto volume_capture = FrameCaptureService::LatestCapture();
        const auto volumes = WaitForImages(volume_capture);
        check(volumes.size() == 16u && !volume_capture->ImageStatistics()._is_partial,
            "Full-frame capture lost a whole 3D mip or included debugger-internal accesses");
        for (const auto &image : volumes)
        {
            const auto &id = image._identity;
            const auto extent = GraphicsAnalyzerVolumeDetail::Extent(id._mip_level);
            check(image._status == ECapturedTextureStatus::kReady && image._pixels && image._pixels->_is_volume &&
                image._pixels->_width == extent[0] && image._pixels->_height == extent[1] && image._pixels->_depth == extent[2] &&
                id._array_slice == 0u && id._pass_record_index < 3u, "Full-frame 3D shape or access identity is invalid");
            const u32 phase = id._is_output ? id._pass_record_index : 0u;
            for (u32 z = 0u; z < extent[2]; ++z)
                for (u32 y = 0u; y < extent[1]; ++y)
                    for (u32 x = 0u; x < extent[0]; ++x)
                    {
                        CapturedTexturePixelValue value;
                        String error;
                        check(CapturedTextureImage::PickVoxel(*image._pixels, x, y, z, value, error),
                            "Full-frame 3D raw voxel pick failed");
                        const auto expected = GraphicsAnalyzerVolumeDetail::Color(phase, id._mip_level, x, y, z, false);
                        for (u32 channel = 0u; channel < 4u; ++channel)
                            check(value._float[channel] == expected[channel], "Full-frame 3D boundary contains a later overwrite");
                        ++verified_texels;
                    }
            ++ready_images;
        }
        // Force actual order 1 -> 0 -> 2 -> 3. The final internal write must invalidate the old read-only image.
        const auto reordered_texture = RenderTexture::Create(Description(), "Full-frame reordered physical source");
        context.EndFrame(); context.WaitForGpu();
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
        FrameCaptureService::RequestCapture(full); FrameCaptureService::BeginFrame(context.GetFrameCount());
        const auto reordered_seed = static_cast<u32>(context.GetFrameCount());
        {
            RDG::RenderGraph graph;
            auto texture = graph.Import(reordered_texture.get());
            BufferDesc buffer_desc;
            buffer_desc._size = 64u; buffer_desc._element_num = 16u; buffer_desc._element_size = 4u;
            buffer_desc._target = EGPUBufferTarget::kStructured;
            auto producer_token = graph.CreateResource(buffer_desc, "Full-frame reorder producer token");
            auto consumer_token = graph.CreateResource(buffer_desc, "Full-frame reorder consumer token");
            graph.AddPass("Full-frame declared first, executed second", RDG::PassDesc{}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(texture);
                consumer_token = builder.Write(consumer_token, Render::EResourceUsage::kWriteUAV);
            }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            graph.AddPass("Full-frame declared second, executed first", RDG::PassDesc{RDG::EPassType::kCompute},
                [&](RDG::RenderGraphBuilder &builder)
            {
                texture = builder.WriteAfter(texture, Render::EResourceUsage::kWriteRTV);
                producer_token = builder.Write(producer_token, Render::EResourceUsage::kWriteUAV);
            }, [reordered_texture, reordered_seed](RDG::RenderGraph &, CommandBuffer *command, const RenderPassContext &)
            { FillPattern(command, reordered_texture.get(), reordered_seed, 1u); });
            graph.AddPass("Full-frame internal physical overwrite", RDG::PassDesc{RDG::EPassType::kCompute, true},
                [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(consumer_token);
                texture = builder.WriteAfter(texture, Render::EResourceUsage::kWriteRTV);
            }, [reordered_texture, reordered_seed](RDG::RenderGraph &, CommandBuffer *command, const RenderPassContext &)
            { FillPattern(command, reordered_texture.get(), reordered_seed, 2u); });
            graph.AddPass("Full-frame after internal overwrite", RDG::PassDesc{}, [&](RDG::RenderGraphBuilder &builder)
            { builder.Read(texture); }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            graph.AddVertexBufferReads({producer_token});
            RequirePool(graph.Execute(context, RenderPassContext{}), "Full-frame reordered alias graph failed");
            graph.EndFrame();
        }
        EndFrame(false);
        const auto reordered = FrameCaptureService::LatestCapture();
        const auto reordered_images = WaitForImages(reordered);
        check(reordered_images.size() == 18u && !reordered->ImageStatistics()._is_partial &&
            reordered->Graphs().front()->_passes[0]._record_index == 1u && reordered->Graphs().front()->_passes[1]._record_index == 0u,
            "Full-frame alias fixture did not execute its required reordered pass sequence");
        check(reordered->ImageStatistics()._cpu_image_bytes == 2u * 2u * (64u + 16u + 4u) * 16u &&
            reordered->ImageStatistics()._readback_bytes == 2u * 2u * (8u + 4u + 2u) * 256u,
            "Reordered read alias or debugger-internal invalidation charged the wrong number of physical copies");
        for (const auto &image : reordered_images)
        {
            const auto &id = image._identity;
            check(image._status == ECapturedTextureStatus::kReady && image._pixels && id._pass_record_index != 2u,
                "Reordered alias retained an internal pass or lost a supported boundary");
            verified_texels += CheckPixels(*image._pixels, reordered_seed, id._pass_record_index == 3u ? 2u : 1u,
                id._mip_level, id._array_slice, false, "reordered-read-alias");
            ++ready_images;
            const auto original = std::find_if(reordered_images.begin(), reordered_images.end(), [&id](const auto &entry)
            {
                return entry._identity._pass_record_index == 1u && entry._identity._mip_level == id._mip_level &&
                    entry._identity._array_slice == id._array_slice;
            });
            check(original != reordered_images.end() && ((id._pass_record_index != 3u) == (original->_pixels == image._pixels)),
                "Read alias followed declaration order or survived an internal physical overwrite");
        }
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
        FrameCaptureService::RequestCapture(full);
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        {
            RDG::RenderGraph graph;
            TextureDesc large(16u, 16u, ERenderTargetFormat::kRGBAFloat, ETextureDimension::kTex2DArray);
            large._mip_num = 5u;
            large._array_size = 1024u;
            auto texture = graph.CreateResource(large, "Full-frame image-count limit");
            graph.AddPass("Full-frame image-count limit", RDG::PassDesc{}, [&](RDG::RenderGraphBuilder &builder)
            { texture = builder.Write(texture, Render::EResourceUsage::kWriteRTV); },
                [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            RequirePool(graph.Execute(context, RenderPassContext{}), "Full-frame image-count fixture failed to compile");
            graph.EndFrame();
        }
        EndFrame(false);
        auto limited = FrameCaptureService::LatestCapture();
        auto limited_images = WaitForImages(limited);
        check(limited->ImageStatistics()._is_partial && limited_images.size() == 1u &&
            limited_images.front()._status == ECapturedTextureStatus::kBudgetExceeded && limited->ImageStatistics()._readback_bytes == 0u,
            "Full-frame image-count guard did not reject before recording an oversized access");
        std::ofstream(directory / "graphics-full-frame.json") << std::format(
            "{{\"checks\":{},\"modes\":3,\"graphs_per_capture\":3,\"images_per_capture\":75,\"ready_images\":{},\"texels\":{},"
            "\"automatic_selection\":true,\"metadata_zero_images\":true,\"budgets\":true,\"count_limit\":true,\"legacy_staged\":true,"
            "\"whole_volume_mips\":4,\"internal_excluded\":true}}\n",
            checks, ready_images, verified_texels);
#else
        (void)directory;
        throw std::runtime_error("GRAPHICS-FULL-FRAME requires a Debug build with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
