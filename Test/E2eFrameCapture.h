#pragma once
#include "BenchmarkGpuQueries.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingStates.h"
#include "Scene/Scene.h"
#include "UI/UIRenderer.h"
#include <psapi.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>

#pragma comment(lib, "psapi.lib")

namespace Ailu::Tests
{
    // Entry-point owned; only serialized rendering is supported. Detach and drain before Application teardown.
    class E2eFrameCapture final
    {
    public:
        E2eFrameCapture(Application &app, u32 warmup, u32 samples, std::function<void(u32)> camera_step = {}) :
            _app(app), _context(static_cast<RHI::DX12::D3DContext &>(Render::GraphicsContext::Get())),
            _queries(_context.GetDevice(), _context.GetValidationQueue(), kRingSize), _warmup(warmup),
            _frames(warmup + samples), _camera_step(std::move(camera_step))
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
            _begin_handle = app._before_update.Subscribe([this] { Begin(); });
            _render_handle = app._before_render.Subscribe([this] { _render_begin = Clock::now(); });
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
                   << "frame_id,gpu_frame_id,warmup,cpu_frame_wall_ms,frame_interval_ms,cpu_main_work_ms,cpu_render_work_ms,"
                      "cpu_wait_ms,cpu_render_frontend_ms,ui_prepare_record_ms,draw_count,scene_draw_count,dispatch_count,"
                      "pso_misses,pso_skips,entity_count,pass_count,render_width,render_height,camera_x,camera_y,camera_z,foreground,"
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
                       << frame._stats.GpuLatency << ',' << frame._frontend << ',' << frame._ui << ',' << frame._stats.DrawCall << ','
                       << frame._stats.SceneDrawCount << ',' << frame._stats.DispatchCall << ',' << frame._stats.PsoCacheMissCount << ','
                       << frame._stats.PsoDrawSkippedCount << ',' << frame._entities << ',' << frame._passes << ','
                       << frame._width << ',' << frame._height << ','
                       << frame._camera.x << ',' << frame._camera.y << ',' << frame._camera.z << ',' << frame._foreground << ','
                       << frame._working_set << ',' << frame._private_commit << ',' << frame._texture_bytes << ','
                       << gpu._submit_id << ',' << gpu._fence_value << ',' << gpu._completed_value << ',' << gpu._frequency;
                for (const auto tick: gpu._ticks) output << ',' << tick;
                output << ',' << frame._production_fence << ',' << gpu._slot << ',' << adapter_luid << '\n';
            }
            return output.good();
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
            u32 _entities = 0, _passes = 0, _width = 0, _height = 0;
            double _wall = 0, _interval = 0, _main = 0, _frontend = 0, _ui = 0;
            bool _foreground = false;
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
            _begin = Clock::now();
            auto &frame = _frames[_count];
            frame._frame_id = _app.GetFrameCount();
            frame._interval = _count ? Milliseconds(_previous_begin, _begin) : 0;
            _previous_begin = _begin;
            if (_camera_step) _camera_step(_count);
            const u32 index = _count % kRingSize;
            if (_slots[index]._pending) Collect(index); // Reject rather than wait if the ring unexpectedly fills.
            auto *command = ResetMarker(index, 0);
            _queries.Begin(command, index, _context.GetFrameCount());
            SubmitMarker(command);
            frame._foreground = GetForegroundWindow() == _app.GetWindow().GetNativeWindowPtr();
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
            frame._passes = renderer ? renderer->GetRenderGraph().GetCompileStats()._compiled_pass_count : 0;
            auto *target = Render::RenderPipeline::Get().GetTarget(0);
            frame._width = target ? target->Width() : 0;
            frame._height = target ? target->Height() : 0;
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
        Clock::time_point _begin, _previous_begin, _render_begin;
        Delegate<>::Handle _begin_handle = Delegate<>::kInvalidHandle, _render_handle = Delegate<>::kInvalidHandle;
        Delegate<>::Handle _end_handle = Delegate<>::kInvalidHandle;
    };
}
