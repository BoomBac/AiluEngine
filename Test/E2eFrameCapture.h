#pragma once
#include "BenchmarkGpuQueries.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingStates.h"
#include "Scene/Scene.h"
#include "UI/UIRenderer.h"
#include "RenderCpuBenchmarkDriver.h"
#include <psapi.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <memory>
#include <optional>

#pragma comment(lib, "psapi.lib")

namespace Ailu::Tests
{
    // Entry-point owned; only serialized rendering is supported. Detach and drain before Application teardown.
    class E2eFrameCapture final
    {
    public:
        E2eFrameCapture(Application &app, u32 warmup, u32 samples, std::function<void(u32)> camera_step = {},
                        std::optional<RenderCpuBenchmarkConfig> render_cpu_config = {}, bool background = false) :
            _app(app), _context(static_cast<RHI::DX12::D3DContext &>(Render::GraphicsContext::Get())),
            _queries(_context.GetDevice(), _context.GetValidationQueue(), kRingSize), _warmup(warmup),
            _frames(warmup + samples), _camera_step(std::move(camera_step)), _background(background),
            _render_cpu_driver(render_cpu_config ? std::make_unique<RenderCpuBenchmarkDriver>(std::move(*render_cpu_config)) : nullptr)
        {
            Require(!app._is_multi_thread_rendering.load() && !g_engine_config.enable_graphics_job,
                    "E2E capture requires serialized rendering/recording");
            Require(Render::GraphicsContext::Get().GetSwapchainCount() == 1 && warmup > 0 && samples > 0 && _frames.size() <= 20000,
                    "E2E capture requires one real window and bounded samples");
            Check(_context.GetDevice()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)));
            for (auto &slot: _slots)
            {
                for (u32 marker = 0; marker < 2; ++marker)
                {
                    Check(_context.GetDevice()->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot._allocators[marker])));
                    Check(_context.GetDevice()->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot._allocators[marker].Get(),
                                                                  nullptr, IID_PPV_ARGS(&slot._commands[marker])));
                    Check(slot._commands[marker]->Close());
                }
            }
            if (_render_cpu_driver)
            {
                auto *renderer = Render::RenderPipeline::Instance() ? Render::RenderPipeline::Get().GetRenderer() : nullptr;
                Require(renderer != nullptr, "CPU renderer benchmark requires the production Renderer");
                _render_cpu_driver->Attach(*renderer);
            }
            if (_background)
            {
                const auto window = static_cast<HWND>(_app.GetWindow().GetNativeWindowPtr());
                Require(_render_cpu_driver != nullptr && _app.GetGraphicsMode() == EApplicationGraphicsMode::kHiddenCompat &&
                        window != nullptr && !IsWindowVisible(window),
                        "Background E2E requires a hidden-compat window and a CPU renderer fixture");
            }
            _begin_handle = app._before_update.Subscribe([this] { Begin(); });
            _render_handle = app._before_render.Subscribe([this] { BeforeRender(); });
            _end_handle = app._after_update.Subscribe([this] { End(); });
        }
        ~E2eFrameCapture()
        {
            Detach();
            // Includes exception exits: never release a query/list/readback still referenced by the GPU.
            Render::GraphicsContext::Get().WaitForGpu();
        }
        void Detach()
        {
            _app._before_update.Unsubscribe(_begin_handle);
            _app._before_render.Unsubscribe(_render_handle);
            _app._after_update.Unsubscribe(_end_handle);
            _begin_handle = _render_handle = _end_handle = Delegate<>::kInvalidHandle;
        }
        bool Write(const std::filesystem::path &path)
        {
            Detach();
            Require(_count == _frames.size(), "Incomplete E2E frame sequence");
            const auto deadline = Clock::now() + std::chrono::seconds(15);
            for (u32 index = 0; index < kRingSize; ++index)
            {
                if (!_slots[index]._pending) continue;
                while (!_queries.Ready(index, _fence.Get()))
                {
                    Require(Clock::now() < deadline, "Final timestamp drain timed out");
                    Sleep(1); // Only after all measured frames, never in the sample loop.
                }
                Collect(index);
            }
            std::ofstream output(path);
            output << std::setprecision(12)
                   << "frame_id,gpu_frame_id,warmup,cpu_frame_wall_ms,frame_interval_ms,cpu_main_work_ms,cpu_render_work_ms,cpu_submit_ms,"
                      "cpu_wait_ms,cpu_render_frontend_ms,ui_prepare_record_ms,draw_count,scene_draw_count,dispatch_count,"
                      "pso_misses,pso_skips,entity_count,pass_count,scene_primitive_count,scene_prepare_count,view_count,"
                      "view_visible_primitive_counts,visible_primitive_count,visible_queue_count,render_graph_execution_count,"
                      "render_graph_pass_count,render_graph_resource_count,render_graph_resource_version_count,"
                      "render_graph_dependency_edge_count,render_graph_usage_count,draw_sort_item_count,draw_sort_compare_count,"
                      "draw_batch_compare_count,draw_state_bucket_count,draw_batch_count,draw_instanced_batch_count,"
                      "draw_instanced_primitive_count,draw_non_contiguous_batch_count,material_submission_cache_hit_count,"
                      "material_submission_cache_miss_count,pipeline_intern_count,material_intern_count,cpu_render_recording_ms,"
                      "driver_transform_ms,render_width,render_height,camera_x,camera_y,camera_z,foreground,"
                      "working_set_bytes,private_commit_bytes,render_texture_bytes,marker_submit_id,marker_fence,completed_fence,"
                      "timestamp_frequency,tick0,tick1,tick2,tick3,production_fence,query_slot,adapter_luid\n";
            const auto luid = _context.GetDevice()->GetAdapterLuid();
            const u64 adapter_luid = (static_cast<u64>(static_cast<u32>(luid.HighPart)) << 32) | luid.LowPart;
            for (u32 index = 0; index < _frames.size(); ++index)
            {
                const auto &frame = _frames[index];
                const auto &gpu = frame._gpu;
                output << frame._frame_id << ',' << gpu._frame_id << ',' << (index < _warmup) << ',' << frame._wall << ','
                       << frame._interval << ',' << frame._main << ',' << frame._stats.CommandRecordingTimeMs << ','
                       << frame._stats.CommandSubmissionTimeMs << ','
                       << frame._stats.GpuLatency << ',' << frame._frontend << ',' << frame._ui << ',' << frame._stats.DrawCall << ','
                       << frame._stats.SceneDrawCount << ',' << frame._stats.DispatchCall << ',' << frame._stats.PsoCacheMissCount << ','
                       << frame._stats.PsoDrawSkippedCount << ',' << frame._entities << ',';
                WriteOptional(output, !frame._render_cpu_stats || frame._graph_stats_available, frame._passes);
                output << ',';
                WriteOptional(output, frame._scene_stats_available, frame._scene_primitive_count);
                output << ',';
                WriteOptional(output, frame._scene_stats_available, frame._scene_prepare_count);
                output << ',';
                WriteOptional(output, frame._render_cpu_stats, frame._view_count);
                output << ',';
                if (frame._render_cpu_stats)
                {
                    output << '"' << '[';
                    for (u32 view_index = 0u; view_index < frame._view_count; ++view_index)
                    {
                        if (view_index != 0u) output << ',';
                        output << frame._visible_counts[view_index];
                    }
                    output << ']';
                    output << '"';
                }
                output << ',';
                WriteOptional(output, frame._render_cpu_stats, frame._visible_primitive_count);
                output << ',';
                WriteOptional(output, frame._render_cpu_stats, frame._visible_queue_count);
                output << ',' << frame._stats.CpuRenderRecordingFrameCount << ',';
                WriteOptional(output, frame._graph_stats_available, frame._passes);
                output << ',';
                WriteOptional(output, frame._graph_stats_available, frame._graph_resources);
                output << ',';
                WriteOptional(output, frame._graph_stats_available, frame._graph_resource_versions);
                output << ',';
                WriteOptional(output, frame._graph_stats_available, frame._graph_dependency_edges);
                output << ',';
                WriteOptional(output, frame._graph_stats_available, frame._graph_usages);
                output << ',' << frame._stats.DrawSortItemCount << ',';
#if AILU_ENABLE_ENGINE_PROFILER || defined(TRACY_ENABLE)
                output << frame._stats.DrawSortCompareCount;
#endif
                output << ',';
#if AILU_ENABLE_ENGINE_PROFILER || defined(TRACY_ENABLE)
                output << frame._stats.DrawBatchCompareCount;
#endif
                output << ',' << frame._stats.DrawStateBucketCount << ',' << frame._stats.DrawBatchCount << ','
                       << frame._stats.DrawInstancedBatchCount << ',' << frame._stats.DrawInstancedPrimitiveCount << ','
                       << frame._stats.DrawNonContiguousBatchCount << ',' << frame._stats.MaterialSubmissionCacheHitCount << ','
                       << frame._stats.MaterialSubmissionCacheMissCount << ',' << frame._stats.PipelineInternCount << ','
                       << frame._stats.MaterialInternCount << ',' << frame._stats.CpuRenderRecordingTimeMs << ',';
                WriteOptional(output, frame._render_cpu_stats, frame._driver_transform_ms);
                output << ',' << frame._width << ',' << frame._height << ','
                       << frame._camera.x << ',' << frame._camera.y << ',' << frame._camera.z << ',' << frame._foreground << ','
                       << frame._working_set << ',' << frame._private_commit << ',' << frame._texture_bytes << ','
                       << gpu._submit_id << ',' << gpu._fence_value << ',' << gpu._completed_value << ',' << gpu._frequency;
                for (const auto tick: gpu._ticks) output << ',' << tick;
                output << ',' << frame._production_fence << ',' << gpu._slot << ',' << adapter_luid << '\n';
            }
            if (!output.good())
                return false;
            if (_render_cpu_driver)
            {
                std::ofstream runtime(path.parent_path() / "render-cpu-runtime.json");
                const auto graphics_mode = _app.GetGraphicsMode();
                const char *window_mode = graphics_mode == EApplicationGraphicsMode::kHiddenCompat ? "hidden_compat" :
                    graphics_mode == EApplicationGraphicsMode::kOffscreen ? "offscreen" :
                    graphics_mode == EApplicationGraphicsMode::kNone ? "none" : "windowed";
                const auto window = static_cast<HWND>(_app.GetWindow().GetNativeWindowPtr());
                runtime << "{\"schema_version\":1,\"job_system_worker_count\":" << JobSystem::Get().GetWorkerCount()
                        << ",\"serialized_render\":" << (_app._is_multi_thread_rendering.load() ? "false" : "true")
                        << ",\"graphics_job\":" << (g_engine_config.enable_graphics_job ? "true" : "false")
                        << ",\"window_mode\":\"" << window_mode << "\",\"background\":"
                        << (_background ? "true" : "false") << ",\"window_hidden\":"
                        << (window != nullptr && !IsWindowVisible(window) ? "true" : "false") << "}\n";
                if (!runtime.good())
                    return false;
            }
            return true;
        }
        static void AwaitForeground(Application &app, const std::filesystem::path &ready_path)
        {
            const auto window = static_cast<HWND>(app.GetWindow().GetNativeWindowPtr());
            {
                std::ofstream output(ready_path);
                output << "{\"pid\":" << GetCurrentProcessId() << ",\"window_handle\":" << reinterpret_cast<uintptr_t>(window) << "}\n";
                Require(output.good(), "Cannot write foreground-ready handshake");
            }
            const auto deadline = Clock::now() + std::chrono::seconds(12);
            auto stable_since = Clock::now();
            while (Milliseconds(stable_since, Clock::now()) < 200)
            {
                Require(Clock::now() < deadline && app.State() != EApplicationState::EApplicationState_Exit,
                        "Benchmark main window could not obtain foreground before sampling");
                app.GetWindow().OnUpdate();
                if (GetForegroundWindow() != window) stable_since = Clock::now();
                Sleep(10); // One startup handshake, before the first warmup frame or GPU marker.
            }
        }
        static bool CaptureScene(const std::filesystem::path &output_directory)
        {
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *target = pipeline ? pipeline->GetTarget(0) : nullptr;
            if (!target) return false;
            auto commands = Render::CommandBufferPool::Get("E2E validation outside samples");
            Vector<Render::ImageCaptureSessionId> sessions;
            for (const bool png: {false, true})
            {
                Render::ImageCaptureSequenceDesc sequence;
                sequence._output_directory = (output_directory / (png ? "png" : "native")).wstring();
                sequence._output_format = png ? Render::EImageCaptureOutputFormat::kPng : Render::EImageCaptureOutputFormat::kDdsNative;
                sessions.push_back(Render::ImageCaptureService::CaptureOnce(*commands, target, {}, sequence));
            }
            Render::ImageCaptureSequenceDesc window_sequence;
            window_sequence._output_directory = (output_directory / "window").wstring();
            window_sequence._output_format = Render::EImageCaptureOutputFormat::kPng;
            window_sequence._tone_map_hdr = false;
            Render::ImageCaptureTextureDesc window_source;
            window_source._debug_name = "E2E composed window outside samples";
            window_source._has_explicit_restore_state = true;
            window_source._restore_state = Render::EResourceState::kPresent;
            sessions.push_back(Render::ImageCaptureService::CaptureOnce(*commands,
                Render::RenderTexture::WindowBackBuffer(&Application::Get().GetWindow()), window_source, window_sequence));
            Render::GraphicsContext::Get().ExecuteCommandBufferSync(commands);
            Render::GraphicsContext::Get().WaitForGpu();
            Render::CommandBufferPool::Release(commands);
            const auto deadline = Clock::now() + std::chrono::seconds(30);
            for (;;)
            {
                Render::ImageCaptureService::Tick();
                bool complete = true;
                for (const auto session: sessions)
                {
                    const auto status = Render::ImageCaptureService::GetStatus(session);
                    if (status._state == Render::EImageCaptureState::kFailed) return false;
                    complete &= status._state == Render::EImageCaptureState::kCompleted;
                }
                if (complete) return true;
                if (Clock::now() >= deadline) return false;
                Sleep(1);
            }
        }
    private:
        using Clock = std::chrono::steady_clock;
        static constexpr u32 kRingSize = 8;
        struct Slot
        {
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> _allocators[2];
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> _commands[2];
            u32 _frame_index = 0;
            bool _pending = false;
        };
        struct Frame
        {
            u64 _frame_id = 0, _production_fence = 0, _working_set = 0, _private_commit = 0, _texture_bytes = 0;
            u64 _render_frame_index = 0u;
            u32 _entities = 0, _passes = 0, _width = 0, _height = 0;
            u32 _scene_primitive_count = 0u, _scene_prepare_count = 0u, _view_count = 0u;
            u32 _visible_primitive_count = 0u, _visible_queue_count = 0u;
            u32 _graph_resources = 0u, _graph_resource_versions = 0u, _graph_dependency_edges = 0u, _graph_usages = 0u;
            std::array<u32, 4> _visible_counts{};
            double _wall = 0, _interval = 0, _main = 0, _frontend = 0, _ui = 0, _driver_transform_ms = 0.0;
            bool _foreground = false;
            bool _render_cpu_stats = false, _scene_stats_available = false, _graph_stats_available = false;
            Vector3f _camera{};
            Render::RenderingStatesData _stats{};
            BenchmarkGpuQueries::Result _gpu;
        };
        static void Require(bool valid, const char *reason) { if (!valid) throw std::runtime_error(reason); }
        static void Check(HRESULT result) { Require(SUCCEEDED(result), "E2E native marker operation failed"); }
        static double Milliseconds(Clock::time_point start, Clock::time_point end)
        {
            return std::chrono::duration<double, std::milli>(end - start).count();
        }
        template<typename T>
        static void WriteOptional(std::ostream &output, bool available, T value)
        {
            if (available)
                output << value;
        }
        void Collect(u32 index)
        {
            auto &slot = _slots[index];
            _frames[slot._frame_index]._gpu = _queries.Collect(index, _fence.Get());
            slot._pending = false;
        }
        ID3D12GraphicsCommandList *ResetMarker(u32 slot_index, u32 marker)
        {
            auto &slot = _slots[slot_index];
            Check(slot._allocators[marker]->Reset());
            Check(slot._commands[marker]->Reset(slot._allocators[marker].Get(), nullptr));
            return slot._commands[marker].Get();
        }
        void SubmitMarker(ID3D12GraphicsCommandList *command)
        {
            Check(command->Close());
            ID3D12CommandList *commands[]{command};
            _context.GetValidationQueue()->ExecuteCommandLists(1, commands);
        }
        void Begin()
        {
            Require(_count < _frames.size(), "Unexpected extra E2E frame");
            auto &frame = _frames[_count];
            frame._render_frame_index = _context.GetFrameCount();
            frame._render_cpu_stats = _render_cpu_driver != nullptr;
            if (_render_cpu_driver)
            {
                auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                frame._driver_transform_ms = _render_cpu_driver->BeforeUpdate(_count, scene);
            }
            _begin = Clock::now();
            frame._frame_id = _app.GetFrameCount();
            frame._interval = _count ? Milliseconds(_previous_begin, _begin) : 0;
            _previous_begin = _begin;
            if (_camera_step && !_render_cpu_driver) _camera_step(_count);
            const u32 index = _count % kRingSize;
            if (_slots[index]._pending) Collect(index); // Reject rather than wait if the ring unexpectedly fills.
            auto *command = ResetMarker(index, 0);
            _queries.Begin(command, index, _context.GetFrameCount());
            SubmitMarker(command);
            frame._foreground = GetForegroundWindow() == _app.GetWindow().GetNativeWindowPtr();
        }
        void BeforeRender()
        {
            _render_begin = Clock::now();
            if (_render_cpu_driver)
                _render_cpu_driver->ApplyMainCamera();
            else
            {
                // The existing ordinary E2E workload declares 704x384; pin it after Editor viewport layout updates.
                auto *camera = Render::Camera::sCurrent;
                Require(camera != nullptr, "Ordinary E2E raster workload requires its active camera");
                if (camera->OutputSize() != Vector2UInt{704u, 384u})
                {
                    camera->OutputSize(704u, 384u);
                    camera->MarkDirty();
                }
            }
        }
        void End()
        {
            const auto end = Clock::now();
            auto &frame = _frames[_count];
            frame._wall = Milliseconds(_begin, end);
            frame._main = Milliseconds(_begin, _render_begin);
            frame._frontend = Milliseconds(_render_begin, end);
            frame._stats = Render::RenderingStates::DisplayData();
            const auto &ui = UI::UIRenderer::Get()->GetFrameStats();
            frame._ui = ui._ui_paint_build_time + ui._ui_gpu_upload_time + ui._ui_submit_time;
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            frame._entities = scene ? scene->GetRegister().EntityNum() : 0;
            auto *renderer = Render::RenderPipeline::Get().GetRenderer();
            const auto graph_stats = renderer ? renderer->GetRenderGraphCompileStats() : Render::RDG::RenderGraphCompileStats{};
            frame._passes = graph_stats._compiled_pass_count;
            if (_render_cpu_driver && scene != nullptr && renderer != nullptr)
            {
                _render_cpu_driver->ValidateViewsRecorded();
                _render_cpu_driver->CaptureFrameViews(*renderer, *scene, frame._render_frame_index, frame._visible_counts,
                    frame._view_count, frame._visible_queue_count, frame._visible_primitive_count);
                const auto prep_stats = renderer->GetFrameScenePreparationStats(*scene, frame._render_frame_index);
                frame._scene_stats_available = prep_stats._available;
                frame._scene_primitive_count = prep_stats._primitive_count;
                frame._scene_prepare_count = prep_stats._prepare_count;
                frame._graph_stats_available = frame._view_count == 1u;
                if (frame._graph_stats_available)
                {
                    frame._graph_resources = graph_stats._resource_count;
                    frame._graph_resource_versions = graph_stats._resource_version_count;
                    frame._graph_dependency_edges = graph_stats._dependency_edge_count;
                    frame._graph_usages = graph_stats._usage_count;
                }
                Require(frame._scene_stats_available && frame._scene_primitive_count == _render_cpu_driver->PrimitiveCount(),
                        "CPU renderer prepared Primitive count differs from manifest");
                Require(frame._scene_prepare_count == 1u, "CPU renderer Scene Preparation did not execute once this frame");
            }
            auto *target = Render::RenderPipeline::Get().GetTarget(0);
            frame._width = target ? target->Width() : 0;
            frame._height = target ? target->Height() : 0;
            if (_render_cpu_driver)
            {
                Require(target != nullptr && frame._width == _render_cpu_driver->RenderWidth() &&
                        frame._height == _render_cpu_driver->RenderHeight(),
                        "CPU renderer main View dimensions differ from fixture manifest");
            }
            if (Render::Camera::sCurrent) frame._camera = Render::Camera::sCurrent->Position();
            frame._foreground &= GetForegroundWindow() == _app.GetWindow().GetNativeWindowPtr();
            PROCESS_MEMORY_COUNTERS_EX memory{};
            Require(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory)),
                    "Process memory query failed");
            frame._working_set = memory.WorkingSetSize;
            frame._private_commit = memory.PrivateUsage;
            frame._texture_bytes = Render::RenderTexture::TotalGPUMemerySize();
            frame._production_fence = Render::GraphicsContext::Get().GetFenceValueCPU();
            const u32 index = _count % kRingSize;
            auto *command = ResetMarker(index, 1);
            _queries.End(command, index);
            SubmitMarker(command);
            Check(_context.GetValidationQueue()->Signal(_fence.Get(), _count + 1));
            _queries.Submitted(index, _count + 1, _count + 1);
            _slots[index]._frame_index = _count;
            _slots[index]._pending = true;
            if (++_count == _frames.size()) _app.RequestExit();
        }
        Application &_app;
        RHI::DX12::D3DContext &_context;
        BenchmarkGpuQueries _queries;
        Microsoft::WRL::ComPtr<ID3D12Fence> _fence;
        std::array<Slot, kRingSize> _slots;
        u32 _warmup, _count = 0;
        std::vector<Frame> _frames;
        std::function<void(u32)> _camera_step;
        bool _background = false;
        std::unique_ptr<RenderCpuBenchmarkDriver> _render_cpu_driver;
        Clock::time_point _begin, _previous_begin, _render_begin;
        Delegate<>::Handle _begin_handle = Delegate<>::kInvalidHandle, _render_handle = Delegate<>::kInvalidHandle;
        Delegate<>::Handle _end_handle = Delegate<>::kInvalidHandle;
    };
}
