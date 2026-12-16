#include <thread>
#include "Framework/Common/StringConversion.h"
#include "Framework/Common/LogAppender.h"
#include "Ailu.h"
#include "Automation/AutomationBatchReport.h"
#if AILU_ENABLE_EDITOR_TEST_HARNESSES
#include "Automation/AutomationBatchRunner.h"
#include "Automation/EditorTestHarness.h"
#endif
#include "Automation/BenchmarkFrameCapture.h"
#include "Common/CameraControllers.h"
#include "EditorApp.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Plugin/PluginManager.h"
#include "UI/UIRenderer.h"
#if defined(_DEBUG)
#include "RHI/DX12/D3DValidationFrame.h"
#endif
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/RenderingStates.h"
#include "Scene/Scene.h"

#include <shellapi.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>

#pragma comment(lib, "Shell32.lib")

// #define _DEBUG_MEM_LEAK 1

#ifdef _DEBUG_MEM_LEAK
#define _CRTDBG_MAP_ALLOC
#include <crtdbg.h>
#include <stdlib.h>
#endif

using namespace Ailu;

namespace
{
    struct ProfileCaptureOptions
    {
        u32 _warmup_frames = 0;
        u32 _sample_frames = 0;
        WString _output_path;
    };

    bool CaptureRhiProfileScene(const std::filesystem::path &profile_path)
    {
        // SceneView::Update displays exactly this target. Capture after CPU/GPU metrics have stopped.
        auto *pipeline = Render::RenderPipeline::Instance();
        auto *target = pipeline != nullptr ? pipeline->GetTarget(0u) : nullptr;
        if (target == nullptr) return false;
        auto output = profile_path;
        output.replace_extension(L".rhi-golden");
        auto commands = Render::CommandBufferPool::Get("RHI baseline scene capture");
        Vector<Render::ImageCaptureSessionId> sessions;
        for (const bool png : {false, true})
        {
            Render::ImageCaptureSequenceDesc sequence;
            sequence._output_directory = (output / (png ? "png" : "native")).wstring();
            sequence._output_format = png ? Render::EImageCaptureOutputFormat::kPng : Render::EImageCaptureOutputFormat::kDdsNative;
            auto &context = Render::GraphicsContext::Get();
            const u64 source_frame_id = context.HasProducingFrame() ? context.GetProducingFrameId() : context.LastSubmissionFrameId();
            sessions.push_back(Render::ImageCaptureService::CaptureOnce(*commands, target, {}, sequence, source_frame_id));
        }
        Render::GraphicsContext::Get().ExecuteCommandBufferSync(commands);
        Render::GraphicsContext::Get().WaitForGpu();
        Render::CommandBufferPool::Release(commands);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;)
        {
            Render::ImageCaptureService::Tick();
            bool complete = true;
            for (const auto session : sessions)
            {
                const auto status = Render::ImageCaptureService::GetStatus(session);
                if (status._state == Render::EImageCaptureState::kFailed) return false;
                complete &= status._state == Render::EImageCaptureState::kCompleted;
            }
            if (complete) break;
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::yield();
        }
        std::ofstream(output / "source.json") << "{\"source\":\"SceneView RenderPipeline.GetTarget(0)\",\"texture_id\":\"" << target->ID() << "\""
            << ",\"width\":" << target->Width() << ",\"height\":" << target->Height() << ",\"capture_outside_samples\":true}\n";
        return true;
    }

    void LogEditorStartupError(const std::wstring &message,
                               const std::source_location &location = std::source_location::current())
    {
        FileAppender file_appender;
        file_appender.Print(LogMessage(ELogLevel::kError, message, location.file_name(), location.line(),
                                       location.function_name()));
    }

    // Keep the concrete Editor teardown ahead of Application/EngineRuntime member destruction on exceptions.
    class EditorApplicationFinalizer final
    {
    public:
        explicit EditorApplicationFinalizer(Editor::EditorApp &app) : _app(&app) {}
        EditorApplicationFinalizer(const EditorApplicationFinalizer &) = delete;
        EditorApplicationFinalizer &operator=(const EditorApplicationFinalizer &) = delete;
        ~EditorApplicationFinalizer()
        {
            try
            {
                Finalize();
            }
            catch (const std::exception &error)
            {
                LogEditorStartupError(L"Editor teardown failed: " + ToWChar(error.what()));
            }
            catch (...)
            {
                LogEditorStartupError(L"Editor teardown failed with an unknown exception.");
            }
        }
        void Finalize()
        {
            if (_app == nullptr) return;
            auto *app = _app;
            _app = nullptr; // Finalize is staged and must not be retried after partial teardown.
            app->Finalize();
        }

    private:
        Editor::EditorApp *_app;
    };

    std::string QuoteCsv(const String &value)
    {
        std::string quoted = "\"";
        for (const char character : value)
        {
            if (character == '"')
                quoted += '"';
            quoted += character;
        }
        quoted += '"';
        return quoted;
    }

    bool WriteProfileCaptureCsv(const WString &output_path,
                                const List<ProfileFrameData> &frames,
                                u32 minimum_frames)
    {
        if (frames.size() < minimum_frames)
            return false;

        const std::filesystem::path path(output_path);
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output)
            return false;

        output << "frame_index,frame_start_ms,frame_end_ms,thread_id,block_name,start_ms,duration_ms,call_depth\r\n";
        size_t event_count = 0;
        for (const auto &frame : frames)
        {
            for (const auto &[thread_id, blocks] : frame._data_threads)
            {
                const size_t thread_hash = std::hash<std::thread::id>{}(thread_id);
                for (const auto &block : blocks)
                {
                    output << frame._frame_index << ',' << std::fixed << std::setprecision(4)
                           << frame._start_time << ',' << frame._end_time << ',' << thread_hash << ','
                           << QuoteCsv(block._name) << ',' << block._start_time << ',' << block._duration << ','
                           << block._call_depth << "\r\n";
                    ++event_count;
                }
            }
        }
        output.flush();
        return output.good() && event_count > 0;
    }


    struct SubmissionProfileFrame
    {
        u64 _observed_main_frame_id = 0u;
        u64 _snapshot_frame_id = 0u;
        double _frame_interval_ms = 0.0;
        Render::RenderingStatesData _stats;
        u64 _working_set_bytes = 0u;
        u64 _peak_working_set_bytes = 0u;
        u64 _private_commit_bytes = 0u;
        bool _memory_available = false;
        bool _async_rendering = false;
        bool _graphics_jobs = false;
        bool _vsync = false;
        u64 _entity_count = 0u;
        u32 _render_width = 0u;
        u32 _render_height = 0u;
        u32 _view_count = 0u;
        u32 _visible_primitive_count = 0u;
    };

    bool WriteSubmissionProfileCsv(const WString &output_path, const Vector<SubmissionProfileFrame> &frames)
    {
        std::filesystem::path path(output_path);
        path.replace_extension(L".submission.csv");
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output || frames.empty())
            return false;
        output << "observed_main_frame_id,snapshot_frame_id,frame_interval_ms,async_rendering,graphics_jobs,"
                  "command_groups,command_lists,command_submits,fence_signals,record_batches,recording_sum_ms,submission_sum_ms,"
                  "batch_sum_ms,batch_max_ms,batch_queue_sum_ms,batch_queue_max_ms,record_wait_ms,record_wait_help_ms,"
                  "first_record_begin_ms,first_submit_ms,seal_ms,end_frame_ms,submit_before_seal_count,"
                  "peak_ingress_queue_depth,peak_in_flight_batches,head_of_line_wait_count,draw_count,scene_draw_count,dispatch_count,"
                  "pso_miss_count,pso_skip_count,gpu_latency_legacy_ms,working_set_bytes,peak_working_set_bytes,private_commit_bytes,"
                  "build_configuration,vsync,entity_count,render_width,render_height,view_count,visible_primitive_count,"
                  "draw_sort_item_count,draw_state_bucket_count,"
                  "draw_batch_count,draw_instanced_batch_count,draw_instanced_primitive_count\r\n";
        output << std::setprecision(9);
        for (const auto &frame : frames)
        {
            const auto &stats = frame._stats;
            output << frame._observed_main_frame_id << ',' << frame._snapshot_frame_id << ',' << frame._frame_interval_ms << ','
                   << frame._async_rendering << ',' << frame._graphics_jobs << ',' << stats.CommandGroupCount << ',' << stats.CommandListCount << ','
                   << stats.CommandSubmitCount << ',' << stats.CommandFenceSignalCount << ',' << stats._record_batch_count << ','
                   << stats.CommandRecordingTimeMs << ',' << stats.CommandSubmissionTimeMs << ',' << stats._record_batch_time_ms << ','
                   << stats._record_batch_max_ms << ',' << stats._record_batch_queue_ms << ',' << stats._record_batch_queue_max_ms << ','
                   << stats._record_wait_ms << ',' << stats._record_wait_help_ms << ',' << stats._first_record_begin_ms << ',' << stats._first_submit_ms << ','
                   << stats._seal_ms << ',' << stats._end_frame_ms << ',' << stats._submit_before_seal_count << ',' << stats._peak_ingress_queue_depth << ','
                   << stats._peak_in_flight_batches << ',' << stats._head_of_line_wait_count << ',' << stats.DrawCall << ',' << stats.SceneDrawCount << ','
                   << stats.DispatchCall << ',' << stats.PsoCacheMissCount << ',' << stats.PsoDrawSkippedCount << ',' << stats.GpuLatency << ',';
            if (frame._memory_available)
                output << frame._working_set_bytes << ',' << frame._peak_working_set_bytes << ',' << frame._private_commit_bytes;
            else
                output << ",,";
            output << ',' << QuoteCsv(GetEngineBuildIdentity()._configuration) << ',' << frame._vsync << ',' << frame._entity_count << ','
                   << frame._render_width << ',' << frame._render_height << ',' << frame._view_count << ',' << frame._visible_primitive_count << ','
                   << stats.DrawSortItemCount << ',' << stats.DrawStateBucketCount << ','
                   << stats.DrawBatchCount << ',' << stats.DrawInstancedBatchCount << ',' << stats.DrawInstancedPrimitiveCount << "\r\n";
        }
        output.flush();
        return output.good();
    }

    const char *SubmissionPhaseName(Render::ESubmissionTracePhase phase)
    {
        constexpr const char *kNames[]{"FrontendSetup", "PrepareViews", "Graph", "Views", "UI", "WorkerRecord", "WorkerSubmit", "Terminal",
            "FrameCreditWait", "SlotCpuWait", "SlotGpuWait", "GroupCreditWait", "SpecialDrain"};
        const auto index = static_cast<u32>(phase);
        return index < std::size(kNames) ? kNames[index] : "Unknown";
    }

    void WriteSubmissionJsonString(std::ostream &out, const String &value)
    {
        out << '"';
        for (const auto character : value)
        {
            if (character == '"' || character == '\\')
                out << '\\' << character;
            else if (character == '\n')
                out << "\\n";
            else if (character == '\r')
                out << "\\r";
            else if (static_cast<unsigned char>(character) < 32u)
                out << '?';
            else
                out << character;
        }
        out << '"';
    }

    class SubmissionProfileCapture
    {
    public:
        SubmissionProfileCapture(ProfileCaptureOptions options, bool trace, bool gpu, bool ui_only)
            : _options(std::move(options)), _trace(trace), _gpu(gpu), _ui_only(ui_only)
        {
            _frames.reserve(_options._sample_frames);
            _pending.reserve(16u);
            _ids.reserve(_options._sample_frames);
            _gpu_samples.reserve(_options._sample_frames);
            _gpu_seen.resize(_options._sample_frames, 0u);
            _cpu_batch.reserve(16u);
            _gpu_batch.reserve(16u);
            _memory_samples.reserve(_options._sample_frames / 64u + 2u);
            if (_trace)
            {
                _event_limit = std::min<u64>(1000000u, std::max<u64>(32768u, u64(_options._sample_frames) * 256u));
                _events.reserve(_event_limit);
                _event_batch.reserve(32768u);
            }
            Render::RenderingStates::ConfigureSubmissionCapture(true, 16u, _trace ? 32768u : 0u);
            Render::GraphicsContext::Get().SetSubmissionGpuTimingEnabled(_gpu);
            _previous_time = std::chrono::steady_clock::now();
        }

        void BeginTick(Editor::EditorApp &app) { _logic_frame_id = app.GetFrameCount(); }

        void Observe(Editor::EditorApp &app)
        {
            const auto now = std::chrono::steady_clock::now();
            const double interval = std::chrono::duration<double, std::milli>(now - _previous_time).count();
            _previous_time = now;
            try
            {
                Drain(); // Warmup also drains every completed source ID; never rely on latest-only DisplayData.
            }
            catch (const std::exception &error)
            {
                Fail(String("Submission observation failed: ") + error.what());
                Close(app);
                return;
            }
            auto &context = Render::GraphicsContext::Get();
            if (!_valid || (_ids.size() == _options._sample_frames && _frames.size() == _options._sample_frames))
            {
                Close(app);
                return;
            }
            if (!context.HasProducingFrame())
                return;
            if (_warmup < _options._warmup_frames)
            {
                ++_warmup;
                return;
            }
            if (_ids.size() == _options._sample_frames)
                return;
            SubmissionProfileFrame row;
            row._observed_main_frame_id = _logic_frame_id;
            row._snapshot_frame_id = context.GetProducingFrameId();
            if (!_ids.empty() && row._snapshot_frame_id <= _ids.back())
            {
                Fail("Submission profile observed a duplicate/nonmonotonic admitted source ID");
                Close(app);
                return;
            }
            row._frame_interval_ms = interval;
            row._async_rendering = app._is_multi_thread_rendering.load();
            row._graphics_jobs = g_engine_config.enable_graphics_job;
            row._vsync = g_engine_config._enable_vsync;
            auto *scene = _ui_only ? nullptr : SceneManagement::SceneMgr::Get().ActiveScene();
            row._entity_count = scene ? scene->GetRegister().EntityNum() : 0u;
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *target = pipeline ? pipeline->GetTarget(0u) : nullptr;
            row._render_width = target ? target->Width() : 0u;
            row._render_height = target ? target->Height() : 0u;
            const auto *renderer = pipeline ? pipeline->GetRenderer() : nullptr;
            if (scene != nullptr && renderer != nullptr)
            {
                // Snapshot Main-owned views for this producer; completed command counters join by the exact source ID below.
                for (const auto &view : renderer->FrameViews())
                {
                    if (view._scene_id != scene->ID() || view._frame_index != row._snapshot_frame_id)
                        continue;
                    ++row._view_count;
                    for (const auto &[queue, objects] : view._cull_result)
                    {
                        (void) queue;
                        row._visible_primitive_count += static_cast<u32>(objects.size());
                    }
                }
            }
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            row._memory_available = GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory));
            if (row._memory_available)
            {
                row._working_set_bytes = memory.WorkingSetSize;
                row._peak_working_set_bytes = memory.PeakWorkingSetSize;
                row._private_commit_bytes = memory.PrivateUsage;
            }
            if (_pending.size() == 16u)
            {
                Fail("Submission profile pending metadata exceeded its bounded capacity");
                Close(app);
                return;
            }
            _ids.push_back(row._snapshot_frame_id);
            _pending.push_back(std::move(row));
            const auto ordinal = _ids.size();
            if (ordinal == 1u || ordinal % 64u == 0u || ordinal == _options._sample_frames)
            {
                try
                {
                    SampleMemory(_ids.back());
                }
                catch (const std::exception &error)
                {
                    Fail(String("Submission memory observation failed: ") + error.what());
                    Close(app);
                }
            }
        }

        bool Finish()
        {
            auto &context = Render::GraphicsContext::Get();
            if (context.HasProducingFrame())
                Fail("Submission profile exited the loop with an unsealed producer; no tail GPU wait was attempted");
            else
            {
                try
                {
                    auto begin = Render::RenderingStates::SubmissionClockNs();
                    context.DrainSubmissionFrames();
                    _cpu_tail_ns = Render::RenderingStates::SubmissionClockNs() - begin;
                    if (_gpu)
                    {
                        begin = Render::RenderingStates::SubmissionClockNs();
                        context.CollectSubmissionGpuTimings(true);
                        _gpu_tail_ns = Render::RenderingStates::SubmissionClockNs() - begin;
                    }
                    Drain();
                }
                catch (const std::exception &error)
                {
                    Fail(String("Submission tail collection failed: ") + error.what());
                }
            }
            _status = Render::RenderingStates::CaptureSubmissionCaptureStatus();
            if (_status._frame_overflow || _status._event_overflow || _status._gpu_overflow)
                Fail("Submission diagnostic ring overflowed; completeness cannot be certified");
            if (_ids.size() != _options._sample_frames || _frames.size() != _options._sample_frames || !_pending.empty())
                Fail("Submission profile is missing requested CPU-complete samples");
            if (_gpu && _gpu_samples.size() != _options._sample_frames)
                Fail("Submission profile is missing requested GPU query samples");
            if (_trace && std::none_of(_events.begin(), _events.end(), [&](const auto &event)
                { return Measured(event._frame_id) && event._phase <= Render::ESubmissionTracePhase::kUI; }))
                Fail("Submission trace has no measured frontend work spans");
            // Preserve every independently writable raw artifact, including incomplete/invalid captures.
            const bool frame_csv_ok = WriteSubmissionProfileCsv(_options._output_path, _frames);
            const bool telemetry_ok = WriteTelemetry();
            const bool gpu_ok = WriteGpu();
            const bool trace_ok = !_trace || WriteTrace();
            const bool memory_ok = WriteMemory();
            if (!frame_csv_ok || !telemetry_ok || !gpu_ok || !trace_ok || !memory_ok)
                Fail("Submission diagnostic output was incomplete");
            try
            {
                context.SetSubmissionGpuTimingEnabled(false);
            }
            catch (const std::exception &error)
            {
                Fail(String("Submission GPU collector shutdown failed: ") + error.what());
            }
            const bool status_ok = WriteStatus();
            Render::RenderingStates::ConfigureSubmissionCapture(false);
            return _valid && status_ok;
        }

    private:
        void Fail(const String &reason)
        {
            if (_valid)
            {
                _reason = reason;
                LogEditorStartupError(ToWChar(reason));
            }
            _valid = false;
        }
        void Close(Editor::EditorApp &app)
        {
            if (_close_requested)
                return;
            _close_requested = true;
            if (app.GetWindowPtr() != nullptr)
                PostMessageW(static_cast<HWND>(app.GetWindowPtr()->GetNativeWindowPtr()), WM_CLOSE, 0, 0);
            else
                app.RequestExit();
        }
        bool Measured(u64 frame_id) const { return std::binary_search(_ids.begin(), _ids.end(), frame_id); }
        std::filesystem::path Path(const wchar_t *suffix) const
        {
            auto path = std::filesystem::path(_options._output_path);
            path.replace_extension(suffix);
            return path;
        }
        void Drain()
        {
            _cpu_batch.clear();
            Render::RenderingStates::DrainCompletedSubmissions(_cpu_batch);
            for (const auto &stats : _cpu_batch)
            {
                auto row = std::find_if(_pending.begin(), _pending.end(), [&](const auto &candidate)
                { return candidate._snapshot_frame_id == stats._frame_id; });
                if (row == _pending.end())
                {
                    if (Measured(stats._frame_id))
                        Fail("Submission completion was published more than once");
                    continue; // Drained warmup and intentionally unmeasured tail frames still retire normally.
                }
                if (row != _pending.begin())
                    Fail("Submission completion reordered admitted frame metadata");
                const auto &timing = stats._submission;
                if (!timing._explicit_frame || timing._logic_frame_id != row->_observed_main_frame_id ||
                    timing._slot_index == ~u32(0) || timing._slot_epoch == 0u || timing._final_fence == 0u || timing._final_fence == ~u64(0) ||
                    timing._logic_begin_ns <= 0 || timing._frontend_begin_ns < timing._logic_begin_ns ||
                    timing._frontend_end_ns < timing._frontend_begin_ns || timing._worker_begin_ns <= 0 ||
                    timing._cpu_complete_ns < timing._worker_begin_ns || timing._cpu_complete_ns < timing._frontend_end_ns ||
                    timing._terminal_return_ns <= 0 || timing._terminal_return_ns > timing._cpu_complete_ns ||
                    timing._requested_capacity < 1u || timing._requested_capacity > 2u ||
                    timing._effective_capacity < 1u || timing._effective_capacity > 2u || timing._peak_cpu_occupied == 0u ||
                    timing._peak_cpu_occupied > timing._effective_capacity || timing._terminal_kind < 1u || timing._terminal_kind > 2u ||
                    (timing._requested_capacity != timing._effective_capacity && timing._compatibility_reason == 0u))
                    Fail("CPU-complete submission telemetry is missing or has inconsistent source/slot/time/depth metadata");
                row->_stats = stats;
                _frames.push_back(std::move(*row));
                _pending.erase(row);
            }
            if (_gpu)
                Render::GraphicsContext::Get().CollectSubmissionGpuTimings(false);
            _gpu_batch.clear();
            Render::RenderingStates::DrainSubmissionGpuSamples(_gpu_batch);
            for (const auto &sample : _gpu_batch)
            {
                if (!Measured(sample._frame_id))
                    continue;
                const auto sample_index = static_cast<size_t>(std::distance(_ids.begin(), std::lower_bound(_ids.begin(), _ids.end(), sample._frame_id)));
                if (_gpu_samples.size() == _options._sample_frames || _gpu_seen[sample_index] != 0u)
                {
                    Fail("GPU submission sample was duplicated or exceeded its bounded capture capacity");
                    continue;
                }
                if (!sample._valid || !sample._frequency || !sample._begin_tick || sample._end_tick < sample._begin_tick ||
                    !sample._fence || sample._fence == ~u64(0) || sample._completed_fence == ~u64(0) || sample._completed_fence < sample._fence)
                    Fail("GPU submission query was invalid, missing, reversed or not proven complete by its exact fence");
                _gpu_seen[sample_index] = 1u;
                _gpu_samples.push_back(sample);
            }
            _event_batch.clear();
            Render::RenderingStates::DrainSubmissionTrace(_event_batch);
            if (_trace && _warmup >= _options._warmup_frames)
            {
                for (const auto &event : _event_batch)
                {
                    if (_events.size() == _event_limit)
                    {
                        Fail("Submission trace exceeded its preallocated export capacity");
                        break;
                    }
                    if (event._begin_ns <= 0 || event._end_ns < event._begin_ns || event._thread_id == 0u)
                        Fail("Submission trace has an invalid clock interval or missing OS thread ID");
                    _events.push_back(event);
                }
            }
            const auto status = Render::RenderingStates::CaptureSubmissionCaptureStatus();
            if (status._frame_overflow || status._event_overflow || status._gpu_overflow)
                Fail("Submission capture overflowed; no dropped records may be accepted as evidence");
        }

        struct MemorySample
        {
            u64 _source_frame_id = Render::kInvalidRenderingFrameId;
            i64 _begin_ns = 0, _end_ns = 0;
            DxgiVideoMemoryStats _dxgi;
            Vector<MemoryPoolStats> _pools;
        };
        void SampleMemory(u64 source_frame_id)
        {
            MemorySample sample;
            sample._source_frame_id = source_frame_id;
            sample._pools.reserve(64u);
            sample._begin_ns = Render::RenderingStates::SubmissionClockNs();
            auto &context = Render::GraphicsContext::Get();
            sample._dxgi = context.QueryDxgiVideoMemoryStats();
            Render::FrameResourceManager::Get().CapturePoolStats(sample._pools);
            context.QueryBackendPoolStats(sample._pools);
            sample._end_ns = Render::RenderingStates::SubmissionClockNs();
            _memory_samples.push_back(std::move(sample));
        }
        bool WriteMemory() const
        {
            std::ofstream out(Path(L".submission-memory.csv"));
            out << "source_frame_id,query_begin_ns,query_end_ns,query_ns,kind,domain,name,slot_index,used_bytes,capacity_bytes,retired_bytes,"
                   "in_use_count,pending_count,cached_count,total_count,shares_backing,backing_group,pending_fence,completed_fence,"
                   "dxgi_available,dxgi_local_usage_bytes,dxgi_local_budget_bytes,dxgi_unavailable_reason\n";
            for (const auto &sample : _memory_samples)
            {
                const auto prefix = [&]
                {
                    out << sample._source_frame_id << ',' << sample._begin_ns << ',' << sample._end_ns << ','
                        << sample._end_ns - sample._begin_ns << ',';
                };
                for (const auto &pool : sample._pools)
                {
                    prefix();
                    out << "pool," << MemoryPoolDomainToCString(pool._domain) << ',' << QuoteCsv(pool._name) << ',' << pool._slot_index
                        << ',' << pool._used_bytes << ',' << pool._capacity_bytes << ',' << pool._retired_bytes << ',' << pool._in_use_count
                        << ',' << pool._pending_fence_count << ',' << pool._cached_count << ',' << pool._total_count << ',' << pool._shares_backing
                        << ',' << QuoteCsv(pool._backing_group) << ',' << pool._pending_fence_value << ',' << pool._completed_fence_value << ",,,,\n";
                }
                // DXGI residency is an independent observation, never added to logical pools or physical backing totals.
                prefix();
                out << "dxgi,dxgi_local,DXGI.Local,,,,,,,,,,,,," << sample._dxgi._available << ',';
                if (sample._dxgi._available)
                    out << sample._dxgi._local_current_usage_bytes << ',' << sample._dxgi._local_budget_bytes;
                else
                    out << ',';
                out << ',' << QuoteCsv(sample._dxgi._unavailable_reason) << '\n';
            }
            return out.good();
        }
        bool WriteTelemetry() const
        {
            std::ofstream out(Path(L".submission-telemetry.csv"));
            out << "source_frame_id,logic_frame_id,logic_begin_ns,frontend_begin_ns,frontend_end_ns,worker_begin_ns,cpu_complete_ns,terminal_return_ns,"
                   "frame_credit_wait_ns,slot_cpu_wait_ns,slot_gpu_wait_ns,group_credit_wait_ns,slot_index,slot_epoch,final_fence,requested_capacity,"
                   "effective_capacity,peak_cpu_occupied,compatibility_reason,special_drain_count,special_drain_ns,terminal_kind,explicit_frame,"
                   "logic_to_terminal_return_ms\n";
            out << std::setprecision(12);
            for (const auto &frame : _frames)
            {
                const auto &value = frame._stats._submission;
                out << frame._snapshot_frame_id << ',';
                if (value._logic_frame_id != Render::kInvalidRenderingFrameId)
                    out << value._logic_frame_id;
                const auto stamp = [&](i64 time)
                {
                    out << ',';
                    if (time > 0)
                        out << time;
                };
                stamp(value._logic_begin_ns); stamp(value._frontend_begin_ns); stamp(value._frontend_end_ns); stamp(value._worker_begin_ns);
                stamp(value._cpu_complete_ns); stamp(value._terminal_return_ns);
                out << ',' << value._frame_credit_wait_ns << ',' << value._slot_cpu_wait_ns << ',' << value._slot_gpu_wait_ns
                    << ',' << value._group_credit_wait_ns << ',';
                if (value._slot_index != ~u32(0))
                    out << value._slot_index;
                out << ',' << value._slot_epoch << ',';
                if (value._final_fence != 0u)
                    out << value._final_fence;
                out << ',' << value._requested_capacity << ',' << value._effective_capacity << ',' << value._peak_cpu_occupied
                    << ',' << value._compatibility_reason << ',' << value._special_drain_count << ',' << value._special_drain_ns
                    << ',' << value._terminal_kind << ',' << value._explicit_frame << ',';
                if (value._logic_begin_ns > 0 && value._terminal_return_ns >= value._logic_begin_ns)
                    out << double(value._terminal_return_ns - value._logic_begin_ns) / 1000000.0;
                out << '\n';
            }
            return out.good();
        }

        bool WriteGpu()
        {
            std::ofstream out(Path(L".submission-gpu.csv"));
            out << "source_frame_id,slot_index,slot_epoch,query_pair,frequency,begin_tick,end_tick,final_fence,completed_fence,external_wait_count,"
                   "valid,reason,availability,gpu_direct_interval_ms\n" << std::setprecision(12);
            for (const auto &frame : _frames)
            {
                const auto found = std::find_if(_gpu_samples.begin(), _gpu_samples.end(), [&](const auto &sample)
                { return sample._frame_id == frame._snapshot_frame_id; });
                out << frame._snapshot_frame_id << ',';
                if (found == _gpu_samples.end())
                {
                    out << ",,,,,,,,,0,," << (_gpu ? "missing" : "not_requested") << ",\n";
                    continue;
                }
                const auto &sample = *found;
                const auto &cpu = frame._stats._submission;
                if (sample._slot_index != cpu._slot_index || sample._slot_epoch != cpu._slot_epoch || sample._fence != cpu._final_fence)
                    Fail("CPU and GPU samples disagree on source ticket or exact terminal fence");
                if (sample._slot_index != ~u32(0))
                    out << sample._slot_index;
                const auto optional = [&](u64 value)
                {
                    out << ',';
                    if (value != 0u && value != ~u64(0))
                        out << value;
                };
                optional(sample._slot_epoch);
                out << ',';
                if (sample._slot_index != ~u32(0))
                    out << sample._query_pair;
                optional(sample._frequency); optional(sample._begin_tick); optional(sample._end_tick);
                optional(sample._fence); optional(sample._completed_fence);
                out << ',' << sample._external_wait_count << ',' << sample._valid << ',' << sample._reason << ','
                    << (sample._valid ? "available" : "invalid") << ',';
                if (sample._valid && sample._frequency && sample._end_tick >= sample._begin_tick)
                    out << double(sample._end_tick - sample._begin_tick) * 1000.0 / double(sample._frequency);
                out << '\n';
            }
            return out.good();
        }

        bool IncludeTrace(const Render::SubmissionTraceEvent &event) const
        {
            if (Measured(event._frame_id) || Measured(event._target_frame_id))
                return true;
            if (event._phase != Render::ESubmissionTracePhase::kSpecialDrain || _frames.empty())
                return false;
            const auto begin = _frames.front()._stats._submission._logic_begin_ns;
            const auto end = _frames.back()._stats._submission._cpu_complete_ns;
            return event._end_ns >= begin && event._begin_ns <= end;
        }        bool WriteTrace() const
        {
            std::ofstream raw(Path(L".submission-trace.csv")), chrome(Path(L".submission-trace.json"));
            raw << "source_frame_id,target_frame_id,fence,begin_ns,end_ns,os_thread_id,phase,reason\n";
            i64 origin = 0;
            for (const auto &event : _events)
            {
                if (IncludeTrace(event))
                    origin = origin == 0 ? event._begin_ns : std::min(origin, event._begin_ns);
            }
            chrome << "{\"displayTimeUnit\":\"ms\",\"clock_domain\":\"steady_clock_ns\",\"origin_ns\":\"" << origin << "\",\"traceEvents\":[";
            bool first = true;
            chrome << std::setprecision(15);
            for (const auto &event : _events)
            {
                if (!IncludeTrace(event))
                    continue;
                raw << event._frame_id << ',' << event._target_frame_id << ',' << event._fence << ',' << event._begin_ns << ',' << event._end_ns
                    << ',' << event._thread_id << ',' << SubmissionPhaseName(event._phase) << ',' << event._reason << '\n';
                if (event._begin_ns <= 0 || event._end_ns < event._begin_ns)
                    continue;
                if (!first)
                    chrome << ',';
                first = false;
                chrome << "{\"ph\":\"X\",\"pid\":" << GetCurrentProcessId() << ",\"tid\":" << event._thread_id
                       << ",\"name\":\"" << SubmissionPhaseName(event._phase) << "\",\"ts\":" << double(event._begin_ns - origin) / 1000.0
                       << ",\"dur\":" << double(event._end_ns - event._begin_ns) / 1000.0 << ",\"args\":{\"source_frame_id\":\"" << event._frame_id
                       << "\",\"target_frame_id\":\"" << event._target_frame_id << "\",\"fence\":\"" << event._fence
                       << "\",\"reason\":" << event._reason << "}}";
            }
            chrome << "]}\n";
            return raw.good() && chrome.good();
        }

        bool WriteStatus() const
        {
            std::ofstream out(Path(L".submission-status.json"));
            out << "{\"valid\":" << (_valid ? "true" : "false") << ",\"reason\":";
            WriteSubmissionJsonString(out, _reason);
            out << ",\"requested_frames\":" << _options._sample_frames << ",\"completed_frames\":" << _frames.size()
                << ",\"pending_frames\":" << _pending.size() << ",\"frame_overflow\":" << _status._frame_overflow
                << ",\"event_overflow\":" << _status._event_overflow << ",\"gpu_overflow\":" << _status._gpu_overflow
                << ",\"trace_requested\":" << (_trace ? "true" : "false") << ",\"gpu_requested\":" << (_gpu ? "true" : "false")
                << ",\"memory_sample_points\":" << _memory_samples.size() << ",\"memory_query_scope\":\"Main observation; not frontend work\""
                << ",\"gpu_samples\":" << _gpu_samples.size() << ",\"trace_events\":" << _events.size() << ",\"cpu_tail_drain_ns\":" << _cpu_tail_ns
                << ",\"gpu_tail_collect_ns\":";
            if (_gpu)
                out << _gpu_tail_ns;
            else
                out << "null";
            out << ",\"clock_domain\":\"steady_clock_ns\",\"gpu_scope\":\"DIRECT interval; not GPU busy; GPU ticks are not CPU-clock aligned\","
                   "\"latency_scope\":\"logic tick to terminal CPU return proxy; not motion-to-photon\"}\n";
            return out.good();
        }

        ProfileCaptureOptions _options;
        bool _trace = false, _gpu = false, _ui_only = false, _valid = true, _close_requested = false;
        u32 _warmup = 0u;
        u64 _logic_frame_id = Render::kInvalidRenderingFrameId;
        u64 _event_limit = 0u, _cpu_tail_ns = 0u, _gpu_tail_ns = 0u;
        String _reason;
        Render::SubmissionCaptureStatus _status;
        std::chrono::steady_clock::time_point _previous_time;
        Vector<SubmissionProfileFrame> _frames, _pending;
        Vector<u64> _ids;
        Vector<u8> _gpu_seen;
        Vector<Render::RenderingStatesData> _cpu_batch;
        Vector<Render::SubmissionGpuSample> _gpu_samples, _gpu_batch;
        Vector<Render::SubmissionTraceEvent> _events, _event_batch;
        Vector<MemorySample> _memory_samples;
    };
    bool WriteUIWidgetDrawStatsCsv(const WString &output_path,
                                  const Vector<Vector<UI::UIWidgetDrawStats>> &stats)
    {
        if (stats.empty())
            return false;

        std::filesystem::path path(output_path);
        path.replace_extension(L".ui-widgets.csv");
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output)
            return false;

        output << "sample_index,widget_name,draw_node_count\r\n";
        for (size_t sample_index = 0u; sample_index < stats.size(); ++sample_index)
        {
            for (const auto &widget_stats : stats[sample_index])
                output << sample_index << ',' << QuoteCsv(widget_stats._widget_name) << ','
                       << widget_stats._draw_node_count << "\r\n";
        }
        output.flush();
        return output.good();
    }

    bool WriteUIRenderStatsCsv(const WString &output_path, const Vector<UI::UIRenderStats> &stats)
    {
        if (stats.empty())
            return false;

        std::filesystem::path path(output_path);
        path.replace_extension(L".ui-stats.csv");
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output)
            return false;

        output << "sample_index,ui_widget_update_executed_count,ui_widget_update_skipped_count,"
                  "ui_texture_cache_hit_count,ui_texture_cache_miss_count,ui_texture_cache_dirty_count,"
                  "ui_texture_cache_composite_draw_count,ui_texture_cache_resident_bytes,ui_texture_cache_repaint_time_ms,"
                  "ui_cache_hit_count,ui_cache_miss_count,ui_draw_call_count,ui_uploaded_bytes\r\n";
        for (size_t sample_index = 0u; sample_index < stats.size(); ++sample_index)
        {
            const auto &frame_stats = stats[sample_index];
            output << sample_index << ',' << frame_stats._ui_widget_update_executed_count << ','
                   << frame_stats._ui_widget_update_skipped_count << ',' << frame_stats._ui_texture_cache_hit_count << ','
                   << frame_stats._ui_texture_cache_miss_count << ',' << frame_stats._ui_texture_cache_dirty_count << ','
                   << frame_stats._ui_texture_cache_composite_draw_count << ',' << frame_stats._ui_texture_cache_resident_bytes << ','
                   << frame_stats._ui_texture_cache_repaint_time << ',' << frame_stats._ui_cache_hit_count << ','
                   << frame_stats._ui_cache_miss_count << ',' << frame_stats._ui_draw_call_count << ','
                   << frame_stats._ui_uploaded_bytes << "\r\n";
        }
        output.flush();
        return output.good();
    }

    void PrintBatchError(const WString &message)
    {
        std::wcerr << L"[AiluBatch] " << message << L"\n";
        LogEditorStartupError(message);
    }

    WString MakeBatchRunId()
    {
        return std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    }

    bool ParseGraphicsMode(const WString &value, EApplicationGraphicsMode &mode)
    {
        if (value == L"windowed")
            mode = EApplicationGraphicsMode::kWindowed;
        else if (value == L"hidden-compat")
            mode = EApplicationGraphicsMode::kHiddenCompat;
        else if (value == L"offscreen")
            mode = EApplicationGraphicsMode::kOffscreen;
        else if (value == L"none")
            mode = EApplicationGraphicsMode::kNone;
        else
            return false;
        return true;
    }

    bool ParseRenderSize(const WString &value, u32 &width, u32 &height)
    {
        const size_t separator = value.find_first_of(L"xX");
        if (separator == WString::npos || separator == 0u || separator + 1u >= value.size())
            return false;
        size_t width_consumed = 0u;
        size_t height_consumed = 0u;
        const u32 parsed_width = static_cast<u32>(std::stoul(value.substr(0u, separator), &width_consumed));
        const u32 parsed_height = static_cast<u32>(std::stoul(value.substr(separator + 1u), &height_consumed));
        if (width_consumed != separator || height_consumed != value.size() - separator - 1u ||
            parsed_width == 0u || parsed_height == 0u || parsed_width > 65535u || parsed_height > 65535u)
            return false;
        width = parsed_width;
        height = parsed_height;
        return true;
    }

    struct StartupBatchInfo
    {
        WString _run_id;
        WString _report_path;
        String _requested_tests = "list";
        String _graphics_mode = "hidden-compat";
    };

    StartupBatchInfo BuildStartupBatchInfo(const Vector<WString> &arguments, bool requested_batch)
    {
        StartupBatchInfo info;
        if (!requested_batch)
            return info;

        info._run_id = MakeBatchRunId();
        for (size_t index = 2u; index + 1u < arguments.size(); ++index)
        {
            if (arguments[index] == L"--report")
            {
                info._report_path = std::filesystem::absolute(arguments[index + 1]).lexically_normal().wstring();
                ++index;
            }
            else if (arguments[index] == L"--run-tests")
            {
                info._requested_tests = ToChar(arguments[index + 1]);
                ++index;
            }
            else if (arguments[index] == L"--graphics")
            {
                info._graphics_mode = ToChar(arguments[index + 1]);
                ++index;
            }
        }
        if (info._report_path.empty())
            info._report_path = (std::filesystem::temp_directory_path() / L"AiluEngine" / L"batch" /
                                 info._run_id / L"result.json").wstring();
        return info;
    }

    void WriteStartupFailureReport(const StartupBatchInfo &info,
                                   const String &error_code,
                                   const String &error_message)
    {
        if (info._run_id.empty())
            return;
        Editor::AutomationBatchReport::WriteStartupFailure(info._report_path, info._run_id,
                                                            info._requested_tests, info._graphics_mode,
                                                            error_code, error_message);
    }
}

int WINAPI WinMain(
    _In_ HINSTANCE instance,
    _In_opt_ HINSTANCE previous_instance,
    _In_ PSTR command_line,
    _In_ int command_show) try
{
#ifdef _DEBUG_MEM_LEAK
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
    // _CrtSetBreakAlloc(4627010);
#endif

    pow2::Assert::SetLoggingHandler();
    InstallCrashHandler();
    int argument_count = 0;
    LPWSTR *arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    if (arguments == nullptr)
    {
        LogEditorStartupError(L"Failed to parse command line.");
        MessageBoxW(nullptr, L"Failed to parse command line.", L"Ailu Editor", MB_OK | MB_ICONERROR);
        return 1;
    }

    ApplicationInitContext context;
    for (int i = 0; i < argument_count; ++i)
        context._arguments.emplace_back(arguments[i]);

    LocalFree(arguments);
    arguments = nullptr;

    if (context._arguments.size() == 2u && (context._arguments[1] == L"--version" || context._arguments[1] == L"--version-json"))
    {
        const bool json = context._arguments[1] == L"--version-json";
        const auto &component = GetEditorBuildIdentity();
        const auto &engine = GetEngineBuildIdentity();
        const std::string text = json
            ? std::string("{\"componentIdentity\":") + component._identity_json + ",\"engineIdentity\":" + engine._identity_json + "}\n"
            : DescribeBuildIdentity(component, false) + "\nLoaded " + DescribeBuildIdentity(engine, false) + "\n";
        HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((output == nullptr || output == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS))
            output = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD written = 0u;
        return WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size() ? 0 : 1;
    }

    const bool requested_batch = std::find(context._arguments.begin(), context._arguments.end(), L"--batch") !=
                                 context._arguments.end();
    const bool launcher_shell = context._arguments.size() == 1u ||
        std::find(context._arguments.begin(), context._arguments.end(), L"--launcher-shell") != context._arguments.end();
    const StartupBatchInfo startup_batch = BuildStartupBatchInfo(context._arguments, requested_batch);
    if (!launcher_shell && (context._arguments.size() <= 1 || context._arguments[1].starts_with(L"--")))
    {
        WriteStartupFailureReport(startup_batch, "missing_project", "No project file specified.");
        PrintBatchError(L"No project file specified.");
        return requested_batch ? 2 : 1;
    }

    if (launcher_shell)
    {
        context._ui_only = true;
        context._require_project = false;
    }
    else
    {
        context._project_file_path = std::filesystem::absolute(context._arguments[1]).lexically_normal().wstring();
        context._require_project = true;
    }

    // Explicit, bounded lifecycle verification; normal discovery/autoload stays in EditorApp.
    WString smoke_plugin_path;
    bool expect_smoke_autoload = false;
    u32 exit_after_frames = 0;
    std::optional<ProfileCaptureOptions> profile_capture;
    std::optional<ProfileCaptureOptions> submission_profile_capture;
    bool submission_trace = false, submission_gpu_timing = false;
    std::optional<ProfileCaptureOptions> benchmark_capture;
    std::optional<ProfileCaptureOptions> e2e_capture;
    std::optional<std::filesystem::path> e2e_render_cpu_config;
    std::optional<std::filesystem::path> physics_validation;
    std::optional<std::filesystem::path> vfx_preview_lifecycle;
    std::optional<std::filesystem::path> vfx_editor_lifecycle;
    std::optional<std::filesystem::path> vfx_editor_project;
    std::optional<std::filesystem::path> animation_editor_lifecycle;
    std::optional<std::filesystem::path> animation_editor_project;
    std::optional<std::filesystem::path> widget_editor_lifecycle;
    std::optional<std::filesystem::path> widget_editor_project;
    std::optional<std::filesystem::path> startup_dock_layout;
    Editor::AutomationPermissionSet automation_grant;
    bool automation_grant_specified = false;
    WString startup_plugin_path;
    bool e2e_dynamic = false;
    bool e2e_background = false;
    bool rhi_baseline = false, rhi_statistics = true;
    bool is_batch = false;
    bool list_tests = false;
    bool run_tests = false;
    String test_filter;
    WString report_path;
    WString launcher_capture_directory;
    WString launcher_recent_file_path;
    WString launcher_config_dir;
    WString editor_user_dir;
    WString scene_path;
    f32 fixed_delta_seconds = 0.0f;
    u32 render_width = 0u;
    u32 render_height = 0u;
    WString run_id;
    u32 timeout_seconds = 60u;
    EApplicationGraphicsMode graphics_mode = EApplicationGraphicsMode::kWindowed;
    bool graphics_mode_specified = false;
    try
    {
        for (size_t argument_index = launcher_shell ? 1u : 2u; argument_index < context._arguments.size(); ++argument_index)
        {
            const auto& argument = context._arguments[argument_index];
            if (argument == L"--launcher-shell") continue;
            if (argument == L"--launcher-capture-dir")
            {
                if (!launcher_shell || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("launcher-capture-dir requires launcher-shell and a directory");
                launcher_capture_directory = std::filesystem::absolute(context._arguments[argument_index])
                                                 .lexically_normal().wstring();
                continue;
            }
            if (argument == L"--launcher-recent-file")
            {
                if (!launcher_shell || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("launcher-recent-file requires launcher-shell and a file path");
                launcher_recent_file_path = std::filesystem::absolute(context._arguments[argument_index])
                                                .lexically_normal().wstring();
                continue;
            }
            if (argument == L"--editor-user-dir")
            {
                if (++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("editor-user-dir requires a directory");
                editor_user_dir = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal().wstring();
                continue;
            }
            if (argument == L"--launcher-config-dir")
            {
                if (!launcher_shell || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("launcher-config-dir requires launcher-shell and a directory");
                launcher_config_dir = std::filesystem::absolute(context._arguments[argument_index])
                                          .lexically_normal().wstring();
                if (!std::filesystem::is_directory(launcher_config_dir))
                    throw std::invalid_argument("launcher-config-dir directory does not exist");
                continue;
            }
            if (argument == L"--launcher-template-close-smoke")
            {
#ifndef _DEBUG
                throw std::invalid_argument("launcher-template-close-smoke is only available in Debug builds");
#else
                if (!launcher_shell || argument_index + 2u >= context._arguments.size() ||
                    context._arguments[argument_index + 1u].empty() || context._arguments[argument_index + 2u].empty())
                    throw std::invalid_argument("launcher-template-close-smoke requires launcher-shell, a parent, and a template root");
                context._ui_only_template_close_smoke = true;
                context._ui_only_template_create_parent = std::filesystem::absolute(context._arguments[++argument_index])
                                                             .lexically_normal().wstring();
                context._ui_only_template_root = std::filesystem::absolute(context._arguments[++argument_index])
                                                     .lexically_normal().wstring();
                if (!std::filesystem::is_directory(context._ui_only_template_create_parent) ||
                    !std::filesystem::is_regular_file(std::filesystem::path(context._ui_only_template_root) / L"templates.json"))
                    throw std::invalid_argument("launcher-template-close-smoke parent or template root is invalid");
#endif
                continue;
            }
            if (argument == L"--launcher-theme")
            {
                if (!launcher_shell || ++argument_index == context._arguments.size() ||
                    (context._arguments[argument_index] != L"Dark" && context._arguments[argument_index] != L"Light"))
                    throw std::invalid_argument("launcher-theme requires launcher-shell and Dark or Light");
                context._ui_only_theme_preset = ToChar(context._arguments[argument_index]);
                continue;
            }
            if (argument == L"--rhi-baseline") { rhi_baseline = true; continue; }
            if (argument == L"--rhi-statistics-off") { rhi_statistics = false; continue; }
            if (argument == L"--batch")
            {
                is_batch = true;
                continue;
            }
            if (argument == L"--graphics")
            {
                if (++argument_index == context._arguments.size() ||
                    !ParseGraphicsMode(context._arguments[argument_index], graphics_mode))
                    throw std::invalid_argument("Invalid graphics mode");
                graphics_mode_specified = true;
                continue;
            }
            if (argument == L"--engine-res-root")
            {
                if (++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Missing engine resource root");
                context._runtime_engine_root = std::filesystem::absolute(context._arguments[argument_index])
                                                   .lexically_normal().wstring();
                continue;
            }
            if (argument == L"--run-tests")
            {
                if (++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Missing test filter");
                run_tests = true;
                test_filter = ToChar(context._arguments[argument_index]);
                continue;
            }
            if (argument == L"--list-tests")
            {
                list_tests = true;
                continue;
            }
            if (argument == L"--report")
            {
                if (++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Missing report path");
                report_path = std::filesystem::absolute(context._arguments[argument_index])
                                  .lexically_normal().wstring();
                continue;
            }
            if (argument == L"--scene")
            {
                if (++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Missing scene path");
                scene_path = context._arguments[argument_index];
                continue;
            }
            if (argument == L"--automation-grant" || argument.rfind(L"--automation-grant=", 0u) == 0u)
            {
                // External automation stays read-only unless the host explicitly widens the pipe policy.
                // Both "--automation-grant=all" and "--automation-grant all" are accepted.
                constexpr std::wstring_view grant_prefix = L"--automation-grant=";
                WString grant_text = argument.size() > grant_prefix.size()
                                         ? argument.substr(grant_prefix.size())
                                         : WString{};
                if (grant_text.empty())
                {
                    if (++argument_index == context._arguments.size())
                        throw std::invalid_argument("Missing automation grant value");
                    grant_text = context._arguments[argument_index];
                }
                String parse_error;
                if (!Editor::AutomationPermissionSet::Parse(ToChar(grant_text), automation_grant, parse_error))
                    throw std::invalid_argument(parse_error.empty() ? "Invalid automation grant" : parse_error.c_str());
                automation_grant_specified = true;
                continue;
            }
            if (argument == L"--plugin")
            {
                if (++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Missing plugin path");
                startup_plugin_path = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal().wstring();
                continue;
            }
            if (argument == L"--timeout-seconds")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing timeout");
                size_t consumed = 0u;
                const auto value = std::stoul(context._arguments[argument_index], &consumed);
                if (consumed != context._arguments[argument_index].size() || value == 0u || value > 86400u)
                    throw std::invalid_argument("Invalid timeout");
                timeout_seconds = static_cast<u32>(value);
                continue;
            }
            if (argument == L"--fixed-delta")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing fixed delta");
                size_t consumed = 0u;
                const f32 value = std::stof(context._arguments[argument_index], &consumed);
                if (consumed != context._arguments[argument_index].size() || value <= 0.0f || value > 1.0f)
                    throw std::invalid_argument("Invalid fixed delta");
                fixed_delta_seconds = value;
                continue;
            }
            if (argument == L"--render-size")
            {
                if (++argument_index == context._arguments.size() ||
                    !ParseRenderSize(context._arguments[argument_index], render_width, render_height))
                    throw std::invalid_argument("Invalid render size");
                continue;
            }
            if (argument == L"--dock-layout")
            {
                if (++argument_index == context._arguments.size()) throw std::invalid_argument("Missing dock layout path");
                const std::filesystem::path path(context._arguments[argument_index]);
                if (!path.is_absolute()) throw std::invalid_argument("dock-layout requires an absolute path");
                startup_dock_layout = path;
                continue;
            }
            if (argument == L"--widget-editor-project")
            {
                if (widget_editor_project || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Expected one widget editor project directory");
                widget_editor_project = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal();
                continue;
            }
            if (argument == L"--widget-editor-lifecycle")
            {
                if (widget_editor_lifecycle || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                    throw std::invalid_argument("Expected one widget editor lifecycle output directory");
                widget_editor_lifecycle = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal();
                if (std::filesystem::exists(*widget_editor_lifecycle))
                    throw std::invalid_argument("Widget lifecycle output must be a fresh directory");
                Application::SetAppCachePath((widget_editor_lifecycle->parent_path() / "widget-lifecycle-cache").wstring());
                continue;
            }
            if (argument == L"--animation-editor-project")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing expected animation editor project directory");
                animation_editor_project = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal();
                continue;
            }
            if (argument == L"--animation-editor-lifecycle")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing animation editor lifecycle output directory");
                animation_editor_lifecycle = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal();
                if (std::filesystem::exists(*animation_editor_lifecycle))
                    throw std::invalid_argument("Animation lifecycle output must be a fresh directory");
                Application::SetAppCachePath((animation_editor_lifecycle->parent_path() / "animation-lifecycle-cache").wstring());
                continue;
            }
            if (argument == L"--vfx-editor-lifecycle-output")
            {
                if (vfx_editor_lifecycle || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                {
                    throw std::invalid_argument("Expected one fresh VFX editor lifecycle output directory");
                }
                const auto path = std::filesystem::weakly_canonical(std::filesystem::absolute(context._arguments[argument_index]));
                const auto allowed = std::filesystem::weakly_canonical(L"F:/AiluEngine/TestArtifacts");
                const auto relative = path.lexically_relative(allowed);
                if (relative.empty() || relative.is_absolute() || *relative.begin() == L".." || path == allowed || std::filesystem::exists(path))
                {
                    throw std::invalid_argument("VFX editor output must be a fresh directory under F:/AiluEngine/TestArtifacts");
                }
                vfx_editor_lifecycle = path;
                Application::SetAppCachePath((path.parent_path() / L"vfx-editor-cache").wstring());
                continue;
            }
            if (argument == L"--vfx-editor-lifecycle-project")
            {
                if (vfx_editor_project || ++argument_index == context._arguments.size() || context._arguments[argument_index].empty())
                {
                    throw std::invalid_argument("Expected one isolated VFX editor project directory");
                }
                vfx_editor_project = std::filesystem::weakly_canonical(std::filesystem::absolute(context._arguments[argument_index]));
                continue;
            }
            if (argument == L"--vfx-preview-lifecycle")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing VFX lifecycle validation output directory");
                vfx_preview_lifecycle = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal();
                std::filesystem::create_directories(*vfx_preview_lifecycle);
                Application::SetAppCachePath((*vfx_preview_lifecycle / "cache").wstring());
                continue;
            }
            if (argument == L"--physics-validation")
            {
                if (++argument_index == context._arguments.size()) throw std::invalid_argument("Missing physics validation output directory");
                physics_validation = std::filesystem::absolute(context._arguments[argument_index]);
                std::filesystem::create_directories(*physics_validation);
                Application::SetAppCachePath((*physics_validation / "cache").wstring());
                continue;
            }
            if (argument == L"--e2e-dynamic") { e2e_dynamic = true; continue; }
            if (argument == L"--e2e-background") { e2e_background = true; continue; }
            if (argument == L"--e2e-render-cpu-config")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing CPU renderer fixture manifest path");
                const auto path = std::filesystem::absolute(context._arguments[argument_index]).lexically_normal();
                if (!std::filesystem::is_regular_file(path))
                    throw std::invalid_argument("CPU renderer fixture manifest does not exist");
                e2e_render_cpu_config = path;
                continue;
            }
            if (argument == L"--submission-trace")
            {
                submission_trace = true;
                continue;
            }
            if (argument == L"--submission-gpu-timing")
            {
                submission_gpu_timing = true;
                continue;
            }
            if (argument == L"--profile-capture" || argument == L"--submission-profile-capture" ||
                argument == L"--benchmark-frame-capture" || argument == L"--e2e-capture")
            {
                if (argument_index + 3 >= context._arguments.size())
                    throw std::invalid_argument("Missing profile-capture option values");
                auto parse_frame_count = [](const WString &value, u32 minimum, u32 maximum)
                {
                    size_t consumed = 0;
                    const auto count = std::stoul(value, &consumed);
                    if (consumed != value.size() || count < minimum || count > maximum)
                        throw std::invalid_argument("Invalid profile-capture frame count");
                    return static_cast<u32>(count);
                };
                ProfileCaptureOptions options;
                options._warmup_frames = parse_frame_count(context._arguments[argument_index + 1], 0, 100000);
                options._sample_frames = parse_frame_count(context._arguments[argument_index + 2], 1,
                    argument == L"--profile-capture" ? Profiler::kMaxCacheDataNum : argument == L"--submission-profile-capture" ? 10000u : 100000u);
                options._output_path = std::filesystem::absolute(context._arguments[argument_index + 3])
                                           .lexically_normal().wstring();
                argument_index += 3;
                if (argument == L"--profile-capture")
                    profile_capture = std::move(options);
                else if (argument == L"--submission-profile-capture")
                    submission_profile_capture = std::move(options);
                else if (argument == L"--e2e-capture")
                    e2e_capture = std::move(options);
                else
                    benchmark_capture = std::move(options);
                continue;
            }
            if (argument == L"--plugin-smoke" || argument == L"--plugin-smoke-autoload"
                || argument == L"--exit-after-frames")
            {
                if (++argument_index == context._arguments.size())
                    throw std::invalid_argument("Missing lifecycle test option value");
                const auto& value = context._arguments[argument_index];
                if (argument == L"--plugin-smoke" || argument == L"--plugin-smoke-autoload")
                {
                    smoke_plugin_path = value;
                    expect_smoke_autoload = argument == L"--plugin-smoke-autoload";
                }
                else
                {
                    size_t consumed = 0;
                    const auto count = std::stoul(value, &consumed);
                    if (count == 0 || consumed != value.size() || count > 100000)
                        throw std::invalid_argument("Invalid lifecycle test frame count");
                    exit_after_frames = static_cast<u32>(count);
                }
                continue;
            }
            throw std::invalid_argument("Unknown Editor option");
        }
#if !AILU_ENABLE_EDITOR_TEST_HARNESSES
        if (is_batch || list_tests || run_tests || e2e_capture || physics_validation || vfx_preview_lifecycle ||
            animation_editor_lifecycle || widget_editor_lifecycle || vfx_editor_lifecycle)
            throw std::invalid_argument("Editor test harnesses require a Debug build with AILU_ENABLE_EDITOR_TEST_HARNESSES enabled");
#endif
        if (launcher_shell && (is_batch || list_tests || run_tests || profile_capture.has_value() ||
            benchmark_capture.has_value() || e2e_capture.has_value() || physics_validation.has_value() || vfx_preview_lifecycle.has_value() ||
            !smoke_plugin_path.empty() ||
            (graphics_mode_specified && graphics_mode != EApplicationGraphicsMode::kWindowed)))
            throw std::invalid_argument("launcher-shell cannot be combined with batch, tests, scene capture, or non-windowed options");
        if (profile_capture && exit_after_frames != 0)
            throw std::invalid_argument("profile-capture cannot be combined with exit-after-frames");
        if ((submission_trace || submission_gpu_timing) && !submission_profile_capture)
            throw std::invalid_argument("submission trace/GPU timing require submission-profile-capture");
        if (submission_profile_capture && (profile_capture || benchmark_capture || e2e_capture || physics_validation || exit_after_frames ||
            is_batch || !smoke_plugin_path.empty() || rhi_baseline))
            throw std::invalid_argument("submission-profile-capture cannot be combined with other capture/lifecycle modes");
        if (benchmark_capture && (profile_capture || exit_after_frames != 0 || is_batch || !smoke_plugin_path.empty() || rhi_baseline))
            throw std::invalid_argument("benchmark-frame-capture cannot be combined with other capture/lifecycle modes");
        if (e2e_capture && (benchmark_capture || profile_capture || exit_after_frames || is_batch || !smoke_plugin_path.empty() || rhi_baseline))
            throw std::invalid_argument("e2e-capture cannot be combined with other lifecycle modes");
        if (e2e_dynamic && !e2e_capture) throw std::invalid_argument("e2e-dynamic requires e2e-capture");
        if (e2e_render_cpu_config && !e2e_capture)
            throw std::invalid_argument("e2e-render-cpu-config requires e2e-capture");
        if (e2e_background && (!e2e_capture || !e2e_render_cpu_config))
            throw std::invalid_argument("e2e-background requires e2e-capture and e2e-render-cpu-config");
        if (e2e_background && graphics_mode_specified && graphics_mode != EApplicationGraphicsMode::kHiddenCompat)
            throw std::invalid_argument("e2e-background requires hidden-compat graphics mode");
        if (e2e_dynamic && e2e_render_cpu_config)
            throw std::invalid_argument("e2e-dynamic cannot be combined with e2e-render-cpu-config");
        if (physics_validation && (e2e_capture || benchmark_capture || profile_capture || exit_after_frames || is_batch || !smoke_plugin_path.empty()))
            throw std::invalid_argument("physics-validation cannot be combined with other lifecycle modes");
        if (vfx_preview_lifecycle && (is_batch || e2e_capture || physics_validation || benchmark_capture || profile_capture ||
                                      exit_after_frames || !smoke_plugin_path.empty() || launcher_shell))
            throw std::invalid_argument("vfx-preview-lifecycle cannot be combined with other lifecycle modes");
        if (vfx_editor_lifecycle.has_value() != vfx_editor_project.has_value())
        {
            throw std::invalid_argument("vfx-editor-lifecycle-output and vfx-editor-lifecycle-project must be supplied together");
        }
        if (vfx_editor_lifecycle && (is_batch || list_tests || run_tests || e2e_capture || physics_validation || vfx_preview_lifecycle ||
                                     animation_editor_lifecycle || widget_editor_lifecycle || benchmark_capture || profile_capture ||
                                     submission_profile_capture || exit_after_frames || !smoke_plugin_path.empty() || launcher_shell || rhi_baseline))
        {
            throw std::invalid_argument("vfx-editor-lifecycle-output cannot be combined with other lifecycle modes");
        }
        if (vfx_editor_lifecycle && graphics_mode_specified && graphics_mode != EApplicationGraphicsMode::kHiddenCompat)
        {
            throw std::invalid_argument("VFX native editor lifecycle requires hidden-compat graphics");
        }
        if (widget_editor_lifecycle.has_value() != widget_editor_project.has_value())
            throw std::invalid_argument("widget-editor-lifecycle and widget-editor-project must be supplied together");
        if (widget_editor_lifecycle && (is_batch || list_tests || run_tests || e2e_capture || physics_validation || vfx_preview_lifecycle ||
                                            benchmark_capture || profile_capture || submission_profile_capture || exit_after_frames ||
                                            !smoke_plugin_path.empty() || launcher_shell || rhi_baseline))
            throw std::invalid_argument("widget-editor-lifecycle cannot be combined with other lifecycle modes");
        if (widget_editor_lifecycle && graphics_mode_specified && graphics_mode != EApplicationGraphicsMode::kHiddenCompat)
            throw std::invalid_argument("widget-editor-lifecycle requires hidden-compat graphics");
        if (animation_editor_lifecycle && widget_editor_lifecycle)
            throw std::invalid_argument("Choose one native editor lifecycle mode");
        if (animation_editor_lifecycle.has_value() != animation_editor_project.has_value())
            throw std::invalid_argument("animation-editor-lifecycle and animation-editor-project must be supplied together");
        if (animation_editor_lifecycle && (is_batch || list_tests || run_tests || e2e_capture || physics_validation || vfx_preview_lifecycle ||
                                            benchmark_capture || profile_capture || submission_profile_capture || exit_after_frames ||
                                            !smoke_plugin_path.empty() || launcher_shell || rhi_baseline))
            throw std::invalid_argument("animation-editor-lifecycle cannot be combined with other lifecycle modes");
        if (animation_editor_lifecycle && graphics_mode_specified && graphics_mode != EApplicationGraphicsMode::kHiddenCompat)
            throw std::invalid_argument("animation-editor-lifecycle requires hidden-compat graphics");
        if (rhi_baseline && !profile_capture)
            throw std::invalid_argument("rhi-baseline requires profile-capture");
        if (list_tests && run_tests)
            throw std::invalid_argument("list-tests cannot be combined with run-tests");
        if ((list_tests || run_tests) && !is_batch)
            throw std::invalid_argument("list-tests and run-tests require --batch");
        if (is_batch && !list_tests && !run_tests)
            throw std::invalid_argument("batch requires list-tests or run-tests");
        if (is_batch && (profile_capture.has_value() || !smoke_plugin_path.empty() || exit_after_frames != 0))
            throw std::invalid_argument("batch cannot be combined with legacy lifecycle options");
        if (!smoke_plugin_path.empty())
        {
            smoke_plugin_path = std::filesystem::absolute(smoke_plugin_path).lexically_normal().wstring();
            const auto attributes = GetFileAttributesW(smoke_plugin_path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                throw std::invalid_argument("Smoke DLL path does not exist");
        }
        if (!editor_user_dir.empty() && !launcher_config_dir.empty() && editor_user_dir != launcher_config_dir)
            throw std::invalid_argument("Conflicting editor-user-dir and launcher-config-dir");
        const auto checkout_relative = std::filesystem::current_path().lexically_relative(std::filesystem::path(Application::GetAiluRoot()).lexically_normal());
        const bool inside_checkout = !checkout_relative.empty() && *checkout_relative.begin() != L"..";
        if (!editor_user_dir.empty() || inside_checkout)
        {
            const auto state_dir = !editor_user_dir.empty() ? std::filesystem::path(editor_user_dir)
                : !launcher_config_dir.empty() ? std::filesystem::path(launcher_config_dir) : Editor::RecentProjectStore::DefaultPath().parent_path() / L"Editor";
            std::filesystem::create_directories(state_dir);
            std::filesystem::current_path(state_dir);
        }
        if (!editor_user_dir.empty())
        {
            launcher_config_dir = editor_user_dir;
            if (launcher_recent_file_path.empty())
                launcher_recent_file_path = (std::filesystem::path(editor_user_dir) / L"Launcher.json").wstring();
        }
    }
    catch (const std::exception &error)
    {
        if (is_batch || requested_batch || list_tests || run_tests)
            WriteStartupFailureReport(startup_batch, "invalid_arguments", error.what());
        PrintBatchError(L"Invalid Editor options: " + ToWChar(error.what()));
        return is_batch || requested_batch || list_tests || run_tests ? 2 : 1;
    }

    // Explicit launch options apply to interactive and submission collectors as well as batch tests.
    if (graphics_mode_specified)
        context._graphics_mode = graphics_mode;
    if (render_width != 0u && render_height != 0u)
    {
        context._render_width = render_width;
        context._render_height = render_height;
    }

    if (is_batch)
    {
        if (!graphics_mode_specified)
            graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        context._batch = true;
        run_id = startup_batch._run_id;
        if (report_path.empty())
            report_path = startup_batch._report_path;
    }
    context._graphics_mode = graphics_mode;
    context._fixed_delta_seconds = fixed_delta_seconds;
    context._render_width = render_width;
    context._render_height = render_height;
    if (vfx_editor_lifecycle)
    {
        // Native editor acceptance needs EditorLayer, Dock ownership and the real Automation pipe; batch mode omits them.
        context._batch = false;
        context._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        context._fixed_delta_seconds = 1.0f / 60.0f;
    }
    if (animation_editor_lifecycle)
    {
        context._batch = true;
        context._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    }
    if (widget_editor_lifecycle)
    {
        context._batch = true;
        context._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    }
    if (vfx_preview_lifecycle)
    {
        context._batch = true;
        context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        context._fixed_delta_seconds = 1.0f / 60.0f;
    }
    if (e2e_background)
        context._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    if (!scene_path.empty())
        context._scene_path = ToChar(scene_path);
    context._ui_only_capture_directory = launcher_capture_directory;
    context._launcher_recent_file_path = launcher_recent_file_path;
    context._launcher_config_dir = launcher_config_dir;

    if (profile_capture && !Profiler::IsEngineProfilerEnabled())
    {
        LogEditorStartupError(L"Profile capture requires AILU_ENABLE_ENGINE_PROFILER=ON.");
        return 1;
    }
    Editor::EditorApp app;
    if (startup_dock_layout) app.SetStartupDockLayoutPath(startup_dock_layout->wstring());
    else if (vfx_editor_lifecycle)
        app.SetStartupDockLayoutPath((vfx_editor_lifecycle->parent_path() /
            (vfx_editor_lifecycle->filename().wstring() + L"-dock.json")).wstring());
    else if (physics_validation) app.SetStartupDockLayoutPath((*physics_validation / "dock_layout.json").wstring());
    else if (e2e_capture && editor_user_dir.empty()) app.SetStartupDockLayoutPath(Application::GetWorkingPath() + L"dock_layout.json");
    if (automation_grant_specified)
        app.SetAutomationHostPolicy(automation_grant);
    if (!startup_plugin_path.empty())
        app.SetStartupPluginPath(startup_plugin_path);
    const auto initialize_started = std::chrono::steady_clock::now();
    if (app.Initialize(context) != 0)
    {
        const String error_code = app.InitializationErrorCode().empty() ? "initialization_failed" :
            app.InitializationErrorCode();
        const String error_message = app.InitializationErrorMessage().empty() ? "Editor initialization failed." :
            app.InitializationErrorMessage();
        WriteStartupFailureReport(startup_batch, error_code, error_message);
        PrintBatchError(ToWChar(error_message));
        return is_batch ? 2 : 1;
    }
    EditorApplicationFinalizer app_finalizer(app);

    if (is_batch)
    {
        const auto initialize_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - initialize_started).count();
        LOG_INFO("[PsoValidation] ApplicationInitialize ms={}", initialize_ms);
    }
#if AILU_ENABLE_EDITOR_TEST_HARNESSES
    Scope<Editor::AutomationBatchRunner> batch_runner;
    Delegate<>::Handle batch_runner_handle = Delegate<>::kInvalidHandle;
    if (is_batch)
    {
        Editor::AutomationBatchOptions options;
        options._list_tests = list_tests;
        options._test_filter = test_filter;
        options._graphics_mode = graphics_mode == EApplicationGraphicsMode::kWindowed ? "windowed" :
            (graphics_mode == EApplicationGraphicsMode::kOffscreen ? "offscreen" :
             (graphics_mode == EApplicationGraphicsMode::kNone ? "none" : "hidden-compat"));
        options._report_path = report_path;
        options._run_id = run_id;
        options._timeout_seconds = timeout_seconds;
        batch_runner = MakeScope<Editor::AutomationBatchRunner>(app, std::move(options));
        batch_runner_handle = app._before_update.Subscribe([&]
        {
            batch_runner->Tick();
        });
    }

#endif

    if (!smoke_plugin_path.empty() && (expect_smoke_autoload
        ? !app.GetPluginManager()->IsLoaded("com.ailu.test.smoke")
        : !app.GetPluginManager()->LoadPlugin(smoke_plugin_path)))
    {
        app_finalizer.Finalize();
        return 1;
    }
    PluginRegistrationHandle smoke_registration;
    if (!smoke_plugin_path.empty())
    {
        const auto owner = app.GetPluginManager()->GetPluginToken("com.ailu.test.smoke");
        smoke_registration = app.GetPluginManager()->RegisterHostRecord(owner, "Editor lifecycle acceptance");
        LOG_INFO("[Plugin] Editor smoke registration: owner={} handle={}", owner._value, smoke_registration._value);
    }
    Delegate<>::Handle exit_handle = Delegate<>::kInvalidHandle;
    Delegate<>::Handle profile_capture_handle = Delegate<>::kInvalidHandle;
    Delegate<>::Handle benchmark_handle = Delegate<>::kInvalidHandle;
    Scope<Editor::BenchmarkFrameCapture> benchmark_frames;
#if AILU_ENABLE_EDITOR_TEST_HARNESSES
    Editor::EditorTestHarness::Options test_options;
    if (e2e_capture)
    {
        test_options._e2e_output = e2e_capture->_output_path;
        test_options._warmup_frames = e2e_capture->_warmup_frames;
        test_options._sample_frames = e2e_capture->_sample_frames;
    }
    test_options._render_cpu_config = e2e_render_cpu_config;
    test_options._physics_output = physics_validation;
    test_options._vfx_preview_lifecycle_output = vfx_preview_lifecycle;
    test_options._vfx_editor_lifecycle_output = vfx_editor_lifecycle;
    test_options._vfx_editor_project = vfx_editor_project;
    test_options._animation_editor_lifecycle_output = animation_editor_lifecycle;
    test_options._animation_editor_project = animation_editor_project;
    test_options._widget_editor_lifecycle_output = widget_editor_lifecycle;
    test_options._widget_editor_project = widget_editor_project;
    test_options._dynamic = e2e_dynamic;
    test_options._background = e2e_background;
    Editor::EditorTestHarness test_harness(app, std::move(test_options));
#endif
    struct BenchmarkCallbackGuard
    {
        Application &_app;
        Delegate<>::Handle &_handle;
        ~BenchmarkCallbackGuard() { if (_handle != Delegate<>::kInvalidHandle) _app._before_update.Unsubscribe(_handle); }
    } benchmark_guard{app, benchmark_handle};
    if (benchmark_capture)
    {
        if (app._is_multi_thread_rendering.load())
            throw std::invalid_argument("benchmark-frame-capture requires serialized rendering");
        // A static benchmark camera must not drift through dt-dependent floating-point interpolation.
        auto &camera_controller = app.GetSceneCameraController();
        const auto &editor_config = app.GetEditorConfig();
        camera_controller.SnapTo(editor_config._position, editor_config._rotation);
        camera_controller._lerp_speed_multifactor = 0.0f;
        camera_controller._is_receive_input = false;
        benchmark_frames = MakeScope<Editor::BenchmarkFrameCapture>(benchmark_capture->_warmup_frames, benchmark_capture->_sample_frames);
        benchmark_handle = app._before_update.Subscribe([&]
        {
            const auto &stats = Render::RenderingStates::DisplayData();
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *target = pipeline ? pipeline->GetTarget(0u) : nullptr;
            if (benchmark_frames->Observe(app.GetFrameCount(), stats.DrawCall, stats.SceneDrawCount,
                                          target ? target->Width() : 0u, target ? target->Height() : 0u))
                PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
        });
    }
    Delegate<>::Handle rhi_begin_handle = Delegate<>::kInvalidHandle, rhi_end_handle = Delegate<>::kInvalidHandle;
#if defined(_DEBUG)
    Scope<RHI::DX12::D3DValidationFrame> rhi_capture;
    u32 rhi_frame_index = 0u;
    bool rhi_frame_open = false;
    if (rhi_baseline)
    {
        if (app._is_multi_thread_rendering.load())
        {
            LogEditorStartupError(L"RHI baseline requires isMultiThreadRender=false in the isolated runtime config.");
            app_finalizer.Finalize();
            return 1;
        }
        auto rhi_path = std::filesystem::path(profile_capture->_output_path);
        rhi_path.replace_extension(L".rhi.csv");
        rhi_capture = MakeScope<RHI::DX12::D3DValidationFrame>(rhi_path, rhi_statistics);
        rhi_begin_handle = app._before_update.Subscribe([&]
        {
            if (rhi_frame_index < profile_capture->_warmup_frames + profile_capture->_sample_frames)
            {
                rhi_capture->Begin(rhi_frame_index, rhi_frame_index < profile_capture->_warmup_frames);
                rhi_frame_open = true;
            }
        });
        rhi_end_handle = app._after_update.Subscribe([&]
        {
            if (rhi_frame_open) { rhi_capture->End(); rhi_frame_open = false; }
            ++rhi_frame_index;
        });
    }
#else
    if (rhi_baseline) { LogEditorStartupError(L"RHI baseline requires a Debug build."); app_finalizer.Finalize(); return 1; }
#endif
    u32 observed_frames = 0;
    bool profile_capture_passed = !profile_capture.has_value() && !submission_profile_capture.has_value();
    if (exit_after_frames != 0)
    {
        exit_handle = app._before_update.Subscribe([&]
        {
            if (++observed_frames == exit_after_frames)
            {
                if (app.GetWindowPtr() != nullptr)
                    PostMessageW(static_cast<HWND>(app.GetWindowPtr()->GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                else
                    app.RequestExit();
            }
        });
    }

    u32 warmup_frames = 0;
    u32 recorded_frames = 0;
    bool recording_started = false;
    const auto *cpu_capture = profile_capture ? &*profile_capture : submission_profile_capture ? &*submission_profile_capture : nullptr;
    if (cpu_capture && cpu_capture->_warmup_frames == 0u)
    {
        if (profile_capture)
            Profiler::Get().StartRecord();
        recording_started = true;
    }
    bool drain_frame_pending = false;
    Vector<UI::UIRenderStats> ui_stats;
    Vector<SubmissionProfileFrame> submission_stats;
    Vector<SubmissionProfileFrame> pending_submission_stats;
    u32 queued_profile_frames = 0u;
    auto previous_profile_frame = std::chrono::steady_clock::now();
    u64 observed_profile_frame_id = 0u;
    Delegate<>::Handle submission_frame_handle = Delegate<>::kInvalidHandle;
    Vector<Vector<UI::UIWidgetDrawStats>> widget_draw_stats;
    if (profile_capture)
    {
        auto &camera_controller = app.GetSceneCameraController();
        const auto &editor_config = app.GetEditorConfig();
        camera_controller.SnapTo(editor_config._position, editor_config._rotation);
        camera_controller._lerp_speed_multifactor = 0.0f;
        camera_controller._is_receive_input = false;
        if (profile_capture)
        {
            ui_stats.reserve(cpu_capture->_sample_frames);
            widget_draw_stats.reserve(cpu_capture->_sample_frames);
        }
        submission_stats.reserve(cpu_capture->_sample_frames);
        pending_submission_stats.reserve(2u);
        submission_frame_handle = app._before_update.Subscribe([&] { observed_profile_frame_id = app.GetFrameCount(); });
        profile_capture_handle = app._after_update.Subscribe([&]
        {
            const auto profile_frame_time = std::chrono::steady_clock::now();
            const double frame_interval_ms = std::chrono::duration<double, std::milli>(profile_frame_time - previous_profile_frame).count();
            previous_profile_frame = profile_frame_time;
            if (!recording_started)
            {
                if (++warmup_frames >= cpu_capture->_warmup_frames)
                {
                    if (profile_capture)
                        Profiler::Get().StartRecord();
                    recording_started = true;
                }
                return;
            }

            const auto completed_stats = Render::RenderingStates::DisplayData();
            if (completed_stats._frame_id != Render::kInvalidRenderingFrameId)
            {
                auto completed = std::find_if(pending_submission_stats.begin(), pending_submission_stats.end(),
                    [&](const SubmissionProfileFrame &sample)
                    {
                        return sample._snapshot_frame_id == completed_stats._frame_id;
                    });
                if (completed != pending_submission_stats.end())
                {
                    if (completed != pending_submission_stats.begin())
                    {
                        profile_capture_passed = false;
                        LogEditorStartupError(L"Submission profile completed Main frames out of order.");
                        PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                        return;
                    }
                    completed->_snapshot_frame_id = completed_stats._frame_id;
                    completed->_stats = completed_stats;
                    submission_stats.push_back(std::move(*completed));
                    pending_submission_stats.erase(completed);
                    ++recorded_frames;
                }
                else if (!pending_submission_stats.empty() &&
                         completed_stats._frame_id > pending_submission_stats.front()._snapshot_frame_id)
                {
                    profile_capture_passed = false;
                    LogEditorStartupError(L"Submission profile skipped a pending Main frame while pairing completion statistics.");
                    PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                    return;
                }
            }

            if (recorded_frames == cpu_capture->_sample_frames && drain_frame_pending)
            {
                drain_frame_pending = false;
                if (submission_profile_capture)
                {
                    profile_capture_passed = submission_stats.size() == cpu_capture->_sample_frames &&
                        WriteSubmissionProfileCsv(cpu_capture->_output_path, submission_stats);
                    LOG_INFO("[SubmissionProfile] Capture completed: requested_frames={} stored_frames={} result={}",
                             cpu_capture->_sample_frames, submission_stats.size(), profile_capture_passed ? "PASS" : "FAIL");
                    if (!profile_capture_passed)
                        LogEditorStartupError(L"Submission profile capture produced incomplete CPU submission statistics.");
                    PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                    return;
                }
                Profiler::Get().StopRecord();
                const auto &frames = Profiler::Get().GetFrameData();
                profile_capture_passed = WriteProfileCaptureCsv(profile_capture->_output_path, frames,
                                                                profile_capture->_sample_frames) &&
                                         ui_stats.size() == profile_capture->_sample_frames &&
                                         WriteUIRenderStatsCsv(profile_capture->_output_path, ui_stats) &&
                                         widget_draw_stats.size() == profile_capture->_sample_frames &&
                                         WriteUIWidgetDrawStatsCsv(profile_capture->_output_path, widget_draw_stats) &&
                                         submission_stats.size() == profile_capture->_sample_frames &&
                                         WriteSubmissionProfileCsv(profile_capture->_output_path, submission_stats);
#if defined(_DEBUG)
                if (rhi_baseline)
                {
                    const bool rhi_passed = CaptureRhiProfileScene(std::filesystem::path(profile_capture->_output_path)) && rhi_capture->ErrorCount() == 0u;
                    if (!rhi_passed) LogEditorStartupError(L"RHI baseline scene capture or D3D12 validation failed.");
                    profile_capture_passed &= rhi_passed;
                }
#endif
                LOG_INFO("[Profiler] Capture completed: requested_frames={} stored_frames={} result={}",
                         cpu_capture->_sample_frames, frames.size(), profile_capture_passed ? "PASS" : "FAIL");
                if (!profile_capture_passed)
                    LogEditorStartupError(L"Profile capture produced incomplete CPU blocks or UI render stats.");
                PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                return;
            }

            if (queued_profile_frames < cpu_capture->_sample_frames && Render::GraphicsContext::Get().HasProducingFrame())
            {
                SubmissionProfileFrame submission;
                submission._observed_main_frame_id = observed_profile_frame_id;
                submission._snapshot_frame_id = Render::GraphicsContext::Get().GetProducingFrameId();
                const bool duplicate_frame = std::any_of(pending_submission_stats.begin(), pending_submission_stats.end(),
                    [&](const SubmissionProfileFrame &sample)
                    {
                        return sample._snapshot_frame_id == submission._snapshot_frame_id;
                    }) || std::any_of(submission_stats.begin(), submission_stats.end(),
                    [&](const SubmissionProfileFrame &sample)
                    {
                        return sample._snapshot_frame_id == submission._snapshot_frame_id;
                    });
                if (duplicate_frame)
                {
                    profile_capture_passed = false;
                    LogEditorStartupError(L"Submission profile observed the same render frame more than once.");
                    PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                    return;
                }
                submission._async_rendering = app._is_multi_thread_rendering.load();
                submission._graphics_jobs = g_engine_config.enable_graphics_job;
                submission._vsync = g_engine_config._enable_vsync;
                auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                submission._entity_count = scene ? scene->GetRegister().EntityNum() : 0u;
                auto *pipeline = Render::RenderPipeline::Instance();
                auto *target = pipeline ? pipeline->GetTarget(0u) : nullptr;
                submission._render_width = target ? target->Width() : 0u;
                submission._render_height = target ? target->Height() : 0u;
                submission._frame_interval_ms = frame_interval_ms;
                PROCESS_MEMORY_COUNTERS_EX memory{};
                memory.cb = sizeof(memory);
                submission._memory_available = GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory));
                if (submission._memory_available)
                {
                    submission._working_set_bytes = memory.WorkingSetSize;
                    submission._peak_working_set_bytes = memory.PeakWorkingSetSize;
                    submission._private_commit_bytes = memory.PrivateUsage;
                }
                if (pending_submission_stats.size() >= 2u)
                {
                    profile_capture_passed = false;
                    LogEditorStartupError(L"Submission profile could not pair completed render statistics with Main frames.");
                    PostMessageW(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), WM_CLOSE, 0, 0);
                    return;
                }
                pending_submission_stats.push_back(std::move(submission));
                if (++queued_profile_frames == cpu_capture->_sample_frames)
                    drain_frame_pending = true;
                if (auto *ui_renderer = profile_capture ? UI::UIRenderer::Get() : nullptr; ui_renderer != nullptr)
                {
                    ui_stats.push_back(ui_renderer->GetFrameStats());
                    widget_draw_stats.push_back(ui_renderer->GetWidgetDrawStats());
                }
            }
        });
    }

    Scope<SubmissionProfileCapture> submission_capture_session;
    if (submission_profile_capture)
    {
        if (!launcher_shell)
        {
            auto &camera_controller = app.GetSceneCameraController();
            const auto &editor_config = app.GetEditorConfig();
            camera_controller.SnapTo(editor_config._position, editor_config._rotation);
            camera_controller._lerp_speed_multifactor = 0.0f;
            camera_controller._is_receive_input = false;
        }
        submission_capture_session = MakeScope<SubmissionProfileCapture>(*submission_profile_capture, submission_trace, submission_gpu_timing, launcher_shell);
        submission_frame_handle = app._before_update.Subscribe([&] { submission_capture_session->BeginTick(app); });
        profile_capture_handle = app._after_update.Subscribe([&] { submission_capture_session->Observe(app); });
    }
    app.Tick(16.6f);
    if (submission_capture_session)
        profile_capture_passed = submission_capture_session->Finish();
    const bool launcher_template_close_smoke_passed = !context._ui_only_template_close_smoke ||
        app.LauncherTemplateCloseSmokePassed();
    bool launcher_capture_passed = true;
    if (app.UIOnlyCaptureSession() != 0u)
    {
        Render::GraphicsContext::Get().WaitForGpu();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        Render::ImageCaptureStatus status;
        do
        {
            Render::ImageCaptureService::Tick();
            status = Render::ImageCaptureService::GetStatus(app.UIOnlyCaptureSession());
            if (status._state == Render::EImageCaptureState::kCompleted ||
                status._state == Render::EImageCaptureState::kFailed ||
                status._state == Render::EImageCaptureState::kCancelled)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now() < deadline);
        launcher_capture_passed = status._state == Render::EImageCaptureState::kCompleted;
        LOG_INFO("[LauncherShell] backbuffer_capture={} session={} error={}",
                 launcher_capture_passed ? "PASS" : "FAIL", status._session_id, status._error);
    }
#if AILU_ENABLE_EDITOR_TEST_HARNESSES
    test_harness.FinishCapture();
#endif
    app._before_update.Unsubscribe(benchmark_handle);
    benchmark_handle = Delegate<>::kInvalidHandle;
    const bool benchmark_passed = !benchmark_capture ||
        (benchmark_frames->Write(benchmark_capture->_output_path) && CaptureRhiProfileScene(benchmark_capture->_output_path));
    app._before_update.Unsubscribe(exit_handle);
    app._after_update.Unsubscribe(profile_capture_handle);
    app._before_update.Unsubscribe(submission_frame_handle);
    app._before_update.Unsubscribe(rhi_begin_handle);
    app._after_update.Unsubscribe(rhi_end_handle);
#if defined(_DEBUG)
    rhi_capture.reset();
#endif
    int batch_exit_code = 0;
#if AILU_ENABLE_EDITOR_TEST_HARNESSES
    if (batch_runner)
    {
        app._before_update.Unsubscribe(batch_runner_handle);
        batch_exit_code = batch_runner->ExitCode();
    }
#endif
    bool smoke_passed = true;
    if (!smoke_plugin_path.empty())
    {
        const auto module = GetModuleHandleW(smoke_plugin_path.c_str());
        using CounterFn = u64 (AILU_PLUGIN_CALL*)() noexcept;
        const auto ticks = module ? reinterpret_cast<CounterFn>(GetProcAddress(module,
            "AiluPluginTestGetTickCount")) : nullptr;
        const auto workers = module ? reinterpret_cast<CounterFn>(GetProcAddress(module,
            "AiluPluginTestGetWorkerCount")) : nullptr;
        smoke_passed = ticks && workers && ticks() > 0 && workers() > 0
            && app.GetPluginManager()->HasRegistration(smoke_registration);
        LOG_INFO("[Plugin] Editor smoke activity: ticks={} workers={}", ticks ? ticks() : 0, workers ? workers() : 0);
    }
    app_finalizer.Finalize();
#if AILU_ENABLE_EDITOR_TEST_HARNESSES
    const bool test_harness_passed = test_harness.FinishShutdown();
#else
    const bool test_harness_passed = true;
#endif
    if (!smoke_plugin_path.empty())
        smoke_passed = smoke_passed && GetModuleHandleW(smoke_plugin_path.c_str()) == nullptr;
    UninstallCrashHandler();

#ifdef _DEBUG_MEM_LEAK
    _CrtDumpMemoryLeaks();
#endif

    if (!smoke_passed)
    {
        LogEditorStartupError(L"[Plugin] Editor smoke failed: no activity or module still resident after Finalize.");
        return 1;
    }
    if (cpu_capture && !profile_capture_passed)
        return 1;
    if (!benchmark_passed) return 1;
    if (!test_harness_passed) return 1;
    if (!launcher_capture_passed) return 1;
    if (!launcher_template_close_smoke_passed) return 1;
    if (is_batch)
        return batch_exit_code;
    if (exit_after_frames != 0)
    {
        FileAppender file_appender;
        const WString message = app.IsUIOnlyMode()
            ? std::format(L"[LauncherShell] lifecycle PASS: frames={} normal_exit=true", observed_frames)
            : L"[Plugin] Editor lifecycle validation PASS: normal exit; module absent after Finalize.";
        file_appender.Print(LogMessage(ELogLevel::kInfo, message, __FILE__, __LINE__, __FUNCTION__));
    }
    return 0;
}
catch (const std::exception &error)
{
    LogEditorStartupError(L"Editor execution failed: " + ToWChar(error.what()));
    UninstallCrashHandler();
    return 1;
}
catch (...)
{
    LogEditorStartupError(L"Editor execution failed with an unknown exception.");
    UninstallCrashHandler();
    return 1;
}
