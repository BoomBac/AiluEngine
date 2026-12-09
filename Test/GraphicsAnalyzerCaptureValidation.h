#pragma once

#include "FrameResourceValidation.h"
#include "RhiFramePoolValidation.h"
#include "Framework/Common/EngineConfig.h"
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "../Tools/DiagnosticsDashboard/native/CaptureExporter.h"
#include <array>
#include <set>
#include <tuple>

namespace Ailu::Tests
{
    inline void RunGraphicsAnalyzerCaptureValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace Render;
        using namespace FrameDebugger;
        auto &context = GraphicsContext::Get();
        const bool previous_jobs = g_engine_config.enable_graphics_job;
        struct RestoreJobs
        {
            bool _enabled;
            ~RestoreJobs() { Application::Get().SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _enabled; }
        } restore{previous_jobs};
        context.EndFrame();
        context.WaitForGpu();
        TextureDesc texture_desc(16u, 16u, ERenderTargetFormat::kRGBAFloat);
        texture_desc._is_random_access = true;
        auto first = RenderTexture::Create(texture_desc, "GA duplicate resource");
        auto second = RenderTexture::Create(texture_desc, "GA duplicate resource");
        auto shader = ComputeShader::Create((std::filesystem::path(Application::GetWorkingPath()) / "RhiValidation.hlsl").wstring());
        RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Graphics capture fixture shader compilation failed");
        const auto fill = shader->FindKernel("Fill");
        RequirePool(shader->IsKernelValid(fill), "Graphics capture fixture kernel missing");
        context.EndFrame();
        context.WaitForGpu();

        using Edge = std::tuple<u32, u32, u32, u32, u32>;
        struct ExpectedGraph
        {
            u64 _view_id;
            RDG::RGHandle _first_v1, _first_v2, _second_v0, _second_v1, _buffer_v1;
        };
        const auto record_graph = [&](u64 view_id)
        {
            RDG::RenderGraph graph;
            auto first_handle = graph.Import(first.get());
            RDG::RGHandle first_v1{};
            auto second_handle = graph.Import(second.get());
            const auto second_v0 = second_handle;
            RequirePool(first_handle._id != second_handle._id, "Same-name imports lost physical identity");
            BufferDesc buffer_desc;
            buffer_desc._size = 64u;
            buffer_desc._element_num = 16u;
            buffer_desc._element_size = 4u;
            buffer_desc._target = EGPUBufferTarget::kStructured;
            auto buffer_handle = graph.CreateResource(buffer_desc, "GA transient buffer");
            const auto dispatch = [&](RDG::RGHandle output, RDG::RenderGraph &pass_graph, CommandBuffer *command)
            {
                shader->SetInt("_Width", 16);
                shader->SetInt("_Height", 16);
                shader->SetInt("_Seed", 17);
                shader->SetInt("_Iteration", 0);
                shader->SetTexture(fill, "_Output", pass_graph.Resolve<Texture>(output));
                command->Dispatch(shader.get(), fill, 2u, 2u, 1u);
            };
            graph.AddPass("GA duplicate pass", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(second_handle);
                first_handle = builder.Write(first_handle, Render::EResourceUsage::kWriteUAV);
                first_v1 = first_handle;
                buffer_handle = builder.Write(buffer_handle, Render::EResourceUsage::kWriteUAV);
            }, [&](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
            {
                dispatch(first_v1, pass_graph, command);
            });
            graph.AddPass("GA duplicate pass", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(first_handle);
                builder.Read(buffer_handle);
            }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            graph.AddPass("GA duplicate pass", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(first_handle);
                second_handle = builder.Write(second_handle, Render::EResourceUsage::kWriteUAV);
            }, [&](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
            {
                dispatch(second_handle, pass_graph, command);
            });
            graph.AddPass("GA duplicate pass", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(second_handle);
                builder.Read(buffer_handle);
                first_handle = builder.Write(first_handle, Render::EResourceUsage::kWriteUAV);
            }, [&](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
            {
                dispatch(first_handle, pass_graph, command);
            });
            RenderPassContext pass_context{};
            pass_context._frame._frame_index = context.GetFrameCount();
            pass_context._view._view_id = view_id;
            pass_context._view._scene_identity = 303u;
            RequirePool(graph.Execute(context, pass_context), "Graphics capture controlled graph failed to record");
            const ExpectedGraph expected{view_id, first_v1, first_handle, second_v0, second_handle, buffer_handle};
            // Retire pooled passes, graph resources and the graph object before native command recording starts.
            graph.EndFrame();
            return expected;
        };
        std::ofstream observations(directory / "graphics-capture.csv");
        observations << "async,parallel,frame,revision,graphs,passes,edges,dispatches,barriers\n";
        Ref<const FrameCapture> retained;
        for (const u32 mode : {0u, 1u, 2u})
        {
            const bool parallel = mode != 0u;
            const bool asynchronous = mode == 2u;
            Application::Get().SetMultiThreadRendering(asynchronous);
            g_engine_config.enable_graphics_job = parallel;
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            FrameCaptureService::RequestCapture(FrameCaptureOptions{});
            const auto frame_index = context.GetFrameCount();
            FrameCaptureService::BeginFrame(frame_index);
            const std::array<ExpectedGraph, 3> expected{record_graph(101u), record_graph(202u), record_graph(101u)};
            context.EndFrame();
            if (asynchronous)
            {
                Application::Get().NotifyRender();
                Application::Get().WaitForRender();
            }
            context.WaitForGpu();
            Application::Get().SetMultiThreadRendering(false);
            const auto capture = FrameCaptureService::LatestCapture();
            RequirePool(capture && capture->FrameIndex() == frame_index && !capture->Statistics()._is_truncated,
                "Graphics capture lost its frame identity or exceeded the default budget");
            RequirePool(capture->Graphs().size() == 3u && capture->RGPasses().size() == 12u,
                "Graphics capture overwrote a repeated view execution or lost pass metadata");
            std::set<u64> executions;
            std::set<std::pair<u64, u32>> pass_keys;
            u32 edge_count = 0u;
            for (u32 graph_index = 0u; graph_index < expected.size(); ++graph_index)
            {
                const auto &snapshot = *capture->Graphs()[graph_index];
                const auto &oracle = expected[graph_index];
                RequirePool(snapshot._frame_index == frame_index && snapshot._view_id == oracle._view_id &&
                    snapshot._scene_identity == 303u && executions.insert(snapshot._execution_id).second,
                    "Graphics capture graph execution identity is ambiguous");
                RequirePool(snapshot._passes.size() == 4u, "Graphics capture graph lost a duplicate-name pass");
                const auto edge = [](u32 producer, u32 consumer, RDG::RGHandle handle)
                {
                    return Edge{producer, consumer, handle._id, handle._version, static_cast<u32>(Render::EResourceUsage::kReadSRV)};
                };
                const std::set<Edge> expected_edges{edge(0u, 1u, oracle._first_v1), edge(0u, 1u, oracle._buffer_v1),
                    edge(0u, 2u, oracle._first_v1), edge(2u, 3u, oracle._second_v1), edge(0u, 3u, oracle._buffer_v1)};
                std::set<Edge> observed_edges;
                std::array<u32, 4> sorted_by_record{};
                std::set<u32> record_indices;
                bool saw_buffer = false, saw_import = false, saw_final = false;
                for (const auto &pass : snapshot._passes)
                {
                    RequirePool(pass._record_index < 4u && pass._sorted_index < 4u && record_indices.insert(pass._record_index).second &&
                        pass._name == "GA duplicate pass", "Graphics capture pass record identity or name changed");
                    sorted_by_record[pass._record_index] = pass._sorted_index;
                    for (const auto &access : pass._accesses)
                    {
                        saw_buffer |= access._handle == oracle._buffer_v1 && !access._is_texture && !access._is_imported;
                        saw_import |= access._handle == oracle._second_v0 && access._is_imported && !access._has_producer;
                        saw_final |= access._handle == oracle._first_v2 && access._is_output && access._has_producer;
                    }
                }
                for (const auto &dependency : snapshot._dependencies)
                {
                    RequirePool(dependency._producer_record_index < 4u && dependency._consumer_record_index < 4u,
                        "Graphics capture dependency references a missing pass");
                    RequirePool(sorted_by_record[dependency._producer_record_index] < sorted_by_record[dependency._consumer_record_index],
                        "Graphics capture dependency violates compiled topological order");
                    observed_edges.emplace(dependency._producer_record_index, dependency._consumer_record_index, dependency._handle._id,
                        dependency._handle._version, static_cast<u32>(dependency._access._usage));
                }
                RequirePool(observed_edges == expected_edges && snapshot._dependencies.size() == 5u && saw_buffer && saw_import && saw_final,
                    "Graphics capture dependency/value oracle mismatch");
                edge_count += static_cast<u32>(snapshot._dependencies.size());
                for (const auto &pass : capture->RGPasses())
                    if (pass._graph_execution_id == snapshot._execution_id)
                    {
                        RequirePool(pass._view_id == snapshot._view_id && pass._pass_record_index < 4u &&
                            pass._sorted_index == sorted_by_record[pass._pass_record_index] &&
                            pass_keys.emplace(pass._graph_execution_id, pass._pass_record_index).second,
                            "Graphics capture event payload is not linked to its exact graph pass");
                        const auto &source = snapshot._passes[pass._sorted_index];
                        RequirePool(pass._input_range_begin + pass._input_count <= capture->RGResourceAccesses().size() &&
                            pass._output_range_begin + pass._output_count <= capture->RGResourceAccesses().size() &&
                            pass._input_count + pass._output_count == source._accesses.size(),
                            "Graphics capture resource access range was not remapped");
                        for (const auto &access : source._accesses)
                        {
                            const u32 begin = access._is_output ? pass._output_range_begin : pass._input_range_begin;
                            const auto &copied = capture->RGResourceAccesses()[begin + access._access_index];
                            RequirePool(copied._handle_id == access._handle._id && copied._handle_version == access._handle._version &&
                                copied._usage == static_cast<u32>(access._access._usage) && copied._mip_level == access._access._mip_level &&
                                copied._array_slice == access._access._array_slice &&
                                capture->Strings().Get(copied._resource_name) == access._resource_name,
                                "Graphics capture access payload differs from its immutable graph snapshot");
                        }
                    }
            }
            RequirePool(pass_keys.size() == 12u && edge_count == 15u, "Graphics capture omitted event/pass identities or resource edges");
            std::set<u32> event_ids;
            std::set<u32> pass_payloads;
            u32 pass_events = 0u, dispatches = 0u;
            for (const auto &event : capture->Events())
            {
                RequirePool(event_ids.insert(event._event_id).second, "Graphics capture merged duplicate event identities");
                if (event._type == EFrameEventType::kRenderGraphPass)
                {
                    ++pass_events;
                    RequirePool(event._payload_index < capture->RGPasses().size() && pass_payloads.insert(event._payload_index).second,
                        "Graphics capture pass payload offset was not remapped");
                }
                if (event._type != EFrameEventType::kDispatch) continue;
                ++dispatches;
                RequirePool(event._payload_index < capture->Dispatches().size(), "Graphics capture dispatch payload offset was not remapped");
                const FrameEvent *parent = &event;
                u32 depth = 0u;
                while (parent->_type != EFrameEventType::kRenderGraphPass && ++depth <= capture->Events().size())
                {
                    const auto found = std::find_if(capture->Events().begin(), capture->Events().end(),
                        [&](const FrameEvent &candidate) { return candidate._event_id == parent->_parent_event_id; });
                    RequirePool(found != capture->Events().end(), "Graphics capture dispatch lost its parent event");
                    parent = &*found;
                }
                RequirePool(parent->_type == EFrameEventType::kRenderGraphPass, "Graphics capture event hierarchy contains a cycle");
            }
            observations << asynchronous << ',' << parallel << ',' << frame_index << ',' << capture->Statistics()._capture_revision << ','
                << capture->Graphs().size() << ',' << pass_events << ',' << edge_count << ',' << dispatches << ',' << capture->Barriers().size() << '\n' << std::flush;
            RequirePool(pass_events == 12u && dispatches == 9u && !capture->Barriers().empty(),
                "Graphics capture did not retain pass/dispatch/barrier execution metadata");
            std::ofstream exported(directory / std::format("graphics-capture-{}-{}.json", asynchronous, parallel));
            Diagnostics::WriteCapture(exported, *capture);
            RequirePool(exported.good(), "Immutable graphics capture export failed");
            retained = capture;
        }

        const auto retained_revision = retained->Statistics()._capture_revision;
        record_graph(404u);
        context.EndFrame();
        context.WaitForGpu();
        RequirePool(FrameCaptureService::LatestCapture() == retained && retained->Graphs().size() == 3u &&
            retained->Statistics()._capture_revision == retained_revision, "Capture-off execution mutated the retained historical capture");

        FrameCaptureService::RequestCapture(FrameCaptureOptions{});
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        {
            RDG::RenderGraph graph;
            const auto unwritten = graph.CreateResource(texture_desc, "GA invalid unwritten transient");
            graph.AddPass("GA invalid read", RDG::PassDesc{}, [unwritten](RDG::RenderGraphBuilder &builder) { builder.Read(unwritten); },
                [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
            RenderPassContext pass_context{};
            pass_context._frame._frame_index = context.GetFrameCount();
            RequirePool(!graph.Execute(context, pass_context), "Graphics capture failure fixture unexpectedly compiled");
            graph.EndFrame();
        }
        context.EndFrame();
        const auto failed = FrameCaptureService::LatestCapture();
        RequirePool(failed && failed->Graphs().size() == 1u &&
            failed->Graphs().front()->_execution_status == "RenderGraph compilation failed" && failed->RGPasses().empty(),
            "Graphics capture reported a failed graph as executed");

        FrameCaptureOptions tiny_budget;
        tiny_budget._memory_budget = 1u;
        FrameCaptureService::RequestCapture(tiny_budget);
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        record_graph(505u);
        context.EndFrame();
        const auto truncated = FrameCaptureService::LatestCapture();
        RequirePool(truncated && truncated->Statistics()._is_truncated && truncated->Statistics()._capture_cpu_memory <= 1u,
            "Graphics capture metadata ignored its memory budget");

        FrameCaptureService::RequestCapture(FrameCaptureOptions{});
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        record_graph(606u);
        FrameCaptureService::CancelCapture();
        context.EndFrame();
        RequirePool(FrameCaptureService::State() == EFrameCaptureState::kIdle && !FrameCaptureService::ActiveSession() &&
            !FrameCaptureService::LatestCapture(), "Cancelled queued capture was published or remained active after recorder retirement");
        FrameCaptureService::RequestCapture(FrameCaptureOptions{});
        FrameCaptureService::BeginFrame(context.GetFrameCount());
        record_graph(707u);
        context.EndFrame();
        context.WaitForGpu();
        RequirePool(FrameCaptureService::LatestCapture() && FrameCaptureService::LatestCapture()->Graphs().size() == 1u &&
            !FrameCaptureService::LatestCapture()->Statistics()._is_truncated, "Fresh capture did not recover after truncation/cancellation");
        std::ofstream(directory / "graphics-capture.json") << "{\"capture_modes\":3,\"graphs_per_capture\":3,\"passes_per_capture\":12,"
            "\"resource_edges_per_capture\":15,\"dispatches_per_capture\":9,\"failure\":true,\"truncation\":true,"
            "\"cancel_recovery\":true,\"capture_off\":true}\n";
#else
        (void)directory;
        throw std::runtime_error("GRAPHICS-CAPTURE requires a Debug build with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
