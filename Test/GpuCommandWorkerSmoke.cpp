#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "RHI/Types/Sampler.h"
#include "Render/CommandBuffer.h"
#include "Render/GfxCommand.h"
#include "Render/GpuCommandWorker.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderingStates.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <sstream>
#include <thread>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    class FlushGate
    {
    public:
        void Open()
        {
            std::lock_guard lock(_mutex);
            _open = true;
            _condition.notify_all();
        }

        void Wait()
        {
            std::unique_lock lock(_mutex);
            Require(_condition.wait_for(lock, std::chrono::seconds(10), [this] { return _open; }), "Ordered flush gate timed out");
        }

    private:
        std::mutex _mutex;
        std::condition_variable _condition;
        bool _open = false;
    };

    class MockRHICommandBuffer final : public RHICommandBuffer
    {
    public:
        explicit MockRHICommandBuffer(String name) : RHICommandBuffer(std::move(name)) {}

        void CancelRecording() override
        {
            if (!_submitted.load(std::memory_order_acquire))
                _canceled.store(true, std::memory_order_release);
        }

        void MarkExecuted()
        {
            _is_executed = true;
            _submitted.store(true, std::memory_order_release);
        }

        Vector<u64> _tokens;
        Vector<u64> _sequences;
        Vector<u64> _frame_ids;
        Vector<u32> _frame_submission_indices;
        std::atomic<bool> _submitted{false};
        std::atomic<bool> _canceled{false};
    };

    class MockGraphicsContext final : public GraphicsContext
    {
    public:
        MockGraphicsContext() = default;
        ~MockGraphicsContext() override { ShutdownCommandWorker(); }

        RHI::RHIDevice &Device() override { throw std::logic_error("Unused in CPU smoke"); }
        RHI::RHIQueue &Queue() override { throw std::logic_error("Unused in CPU smoke"); }
        RHI::RHISwapchain &Swapchains() override { throw std::logic_error("Unused in CPU smoke"); }
        GraphicsServices &Services() override { throw std::logic_error("Unused in CPU smoke"); }
        u32 GetSamplerIndex(const SamplerDesc &) override { return 0u; }
        RHI::SamplerHandle GetOrCreateSampler(const RHI::SamplerDesc &) override { return {}; }
        const RHI::SamplerCapabilities &GetSamplerCapabilities() const override { return _sampler_caps; }
        u32 GetSamplerIndex(RHI::SamplerHandle) const override { return 0u; }
        void Init() override {}
        void Present() override {}
        void EndFrame() override
        {
            Vector<GfxCommand *> cmds{CommandPool::Get().Alloc<CommandEndFrame>()};
            SubmitWorkerCommands(std::move(cmds), SubmitParams{"EndFrame", true});
            RunWorkerSyncIfSingleThread();
        }
        u64 GetPresentCount() const override { return 0u; }
        u32 GetSwapchainCount() const override { return 0u; }
        void RegisterWindow(Window *) override {}
        void UnRegisterWindow(Window *) override {}
        u64 GetFenceValueGPU() override { return _fence_cpu.load(std::memory_order_acquire); }
        u64 GetFenceValueCPU() const override { return _fence_cpu.load(std::memory_order_acquire); }
        void ExecuteCommandBufferSync(Ref<CommandBuffer> &commands) override
        {
            auto pause = PauseSubmission();
            MockRHICommandBuffer recording{commands->Name()};
            recording.RecordingContext().AccumulateRenderingStatesData(commands->TakeRenderingStatesData());
            for (auto *command : commands->GetCommands())
            {
                ProcessGpuCommand(command, &recording);
            }
            ExecuteRHICommandBuffer(&recording);
            ++_immediate_submission_count;
        }
        void WaitForGpu() override {}
        void WaitForFence(u64) override {}
        u64 GetFrameCount() const override { return _frame_count.load(std::memory_order_acquire); }
        void CreateResource(GpuResource *) override {}
        void CreateResource(GpuResource *, UploadParams *) override {}
        void CreateResourceSync(GpuResource *) override {}
        void CreateResourceSync(GpuResource *, UploadParams *) override {}
        void ReadBack(GpuResource *, u8 *, u32) override {}
        void ReadBackAsync(GpuResource *, std::function<void(u8 *)>) override {}
        void SubmitGpuCommandSync(GfxCommand *) override {}
        void CompileShaderAsync(Shader *) override {}
        void CompileShaderAsync(ComputeShader *) override {}
        void CompileShaderAsync(RayTracingShader *) override {}
        void TakePixCapture(bool) override {}
        void TakeRenderDocCapture() override {}
        void ResizeSwapChain(void *, const u32, const u32) override {}
        IGPUTimer *GetTimer() override { return nullptr; }
        const u32 CurBackbufIndex() const override { return 0u; }
        bool IsHardwareRayTracingSupported() const override { return false; }
        bool IsInlineRayTracingSupported() const override { return false; }

        void ProcessGpuCommand(GfxCommand *cmd, RHICommandBuffer *cmd_buffer) override
        {
            auto *mock = static_cast<MockRHICommandBuffer *>(cmd_buffer);
            if (cmd->GetCmdType() == EGpuCommandType::kCustom)
            {
                static_cast<CommandCustom *>(cmd)->_func(cmd_buffer);
            }
            else if (cmd->GetCmdType() == EGpuCommandType::kDraw)
            {
                auto *draw = static_cast<CommandDraw *>(cmd);
                mock->_tokens.push_back(draw->_instance_count);
            }
            else if (cmd->GetCmdType() == EGpuCommandType::kResourceUpload)
            {
                mock->_tokens.push_back(_upload_token);
            }
            else if (cmd->GetCmdType() == EGpuCommandType::kEndFrame)
            {
                ExecuteRHICommandBuffer(cmd_buffer);
                if (const auto completion = static_cast<CommandEndFrame *>(cmd)->_frame_completion)
                    completion->PublishSubmittedFence(GetFenceValueCPU());
                ++_terminal_executed_count;
            }
        }

        void ExecuteRHICommandBuffer(RHICommandBuffer *cmd) override
        {
            Vector<RHICommandBuffer *> cmds{cmd};
            ExecuteRHICommandBuffers(cmds);
        }

        u64 ExecuteRHICommandBuffers(const Vector<RHICommandBuffer *> &cmds) override
        {
            if (_inject_submit_failure.exchange(false, std::memory_order_acq_rel))
                throw std::runtime_error("Injected mock submit failure");
            std::lock_guard lock(_submit_mutex);
            size_t list_count = 0u;
            for (RHICommandBuffer *raw : cmds)
            {
                if (raw == nullptr || raw->IsExecuted())
                    continue;
                auto *mock = static_cast<MockRHICommandBuffer *>(raw);
                mock->MarkExecuted();
                _submitted_tokens.insert(_submitted_tokens.end(), mock->_tokens.begin(), mock->_tokens.end());
                for (u64 seq : mock->_sequences)
                {
                    Require(_submitted_sequences.empty() || seq > _submitted_sequences.back(),
                            "Submitted sequence order was not strictly increasing");
                    _submitted_sequences.push_back(seq);
                }
                _submitted_frame_ids.insert(_submitted_frame_ids.end(), mock->_frame_ids.begin(), mock->_frame_ids.end());
                _submitted_frame_submission_indices.insert(_submitted_frame_submission_indices.end(), mock->_frame_submission_indices.begin(),
                                                           mock->_frame_submission_indices.end());
                mock->RecordingContext().RenderingStatesData().MergeTo(RenderingStates::RenderData());
                ++list_count;
            }
            if (list_count > 0u)
            {
                _submit_batch_sizes.push_back(list_count);
                _fence_cpu.fetch_add(1u, std::memory_order_acq_rel);
                _submit_cv.notify_all();
            }
            return _fence_cpu.load(std::memory_order_acquire);
        }

        u64 PushGroup(Vector<GfxCommand *> &&cmds, SubmitParams &&params)
        {
            return SubmitWorkerCommands(std::move(cmds), std::move(params));
        }

        Ref<FrameSubmissionCompletion> PushTerminalForTest(const String &name = "M4 terminal")
        {
            auto completion = MakeRef<FrameSubmissionCompletion>(FrameTicket{});
            auto *terminal = CommandPool::Get().Alloc<CommandEndFrame>();
            terminal->_frame_completion = completion;
            SubmitParams params{name, true};
            params._frame_completion = completion;
            PushGroup({terminal}, std::move(params));
            return completion;
        }

        void AbortForTest()
        {
            std::lock_guard lock(_abort_mutex);
            _cmd_worker->Stop();
        }
        void SealFrameForTest(u64 frame_id) { _cmd_worker->SealFrame(frame_id); }

        Vector<RenderingStatesData> SnapshotCompletedStats()
        {
            std::lock_guard lock(_submit_mutex);
            return _completed_stats;
        }

        void RunSyncForTest()
        {
            RunWorkerSyncIfSingleThread();
        }

        void SignalFrameStart()
        {
            NotifyLegacyWorkerFrame();
        }

        void WaitForFrameComplete()
        {
            std::unique_lock lock(_sync_mutex);
            const bool ok = _main_wait.wait_for(lock, std::chrono::seconds(10), [&]()
            {
                return _render_finished || _abort_count.load(std::memory_order_acquire) > 0u;
            });
            Require(ok, "Timed out waiting for MockGraphicsContext frame completion");
            _render_finished = false;
        }

        bool WaitForSubmittedCount(size_t count, std::chrono::milliseconds timeout)
        {
            std::unique_lock lock(_submit_mutex);
            return _submit_cv.wait_for(lock, timeout, [&]() { return _submitted_tokens.size() >= count; });
        }

        Vector<u64> SnapshotSubmittedTokens()
        {
            std::lock_guard lock(_submit_mutex);
            return _submitted_tokens;
        }

        Vector<u64> SnapshotSubmittedFrameIds()
        {
            std::lock_guard lock(_submit_mutex);
            return _submitted_frame_ids;
        }

        Vector<u32> SnapshotFrameSubmissionIndices()
        {
            std::lock_guard lock(_submit_mutex);
            return _submitted_frame_submission_indices;
        }

        Vector<u64> SnapshotBegunFrameIds()
        {
            std::lock_guard lock(_submit_mutex);
            return _begun_frame_ids;
        }

        void ResetObservations()
        {
            std::lock_guard lock(_submit_mutex);
            _submitted_tokens.clear();
            _submitted_sequences.clear();
            _submitted_frame_ids.clear();
            _submitted_frame_submission_indices.clear();
            _begun_frame_ids.clear();
            _submit_batch_sizes.clear();
            _completed_stats.clear();
            _terminal_executed_count.store(0u, std::memory_order_release);
            _notify_complete_count.store(0u, std::memory_order_release);
            _end_frame_hook_count.store(0u, std::memory_order_release);
            _abort_count.store(0u, std::memory_order_release);
            _begin_frame_sync_count.store(0u, std::memory_order_release);
            _created_command_buffers.clear();
            _on_worker_wake = {};
            _on_worker_complete = {};
            RenderingStates::RenderData() = {};
            RenderingStates::DiscardFrontendData();
            {
                std::lock_guard sync_lock(_sync_mutex);
                _render_finished = false;
            }
        }

        Vector<Ref<MockRHICommandBuffer>> SnapshotCreatedCommandBuffers()
        {
            std::lock_guard lock(_pool_mutex);
            return _created_command_buffers;
        }

    protected:
        Ref<RHICommandBuffer> AcquireWorkerCommandBuffer(const String &name) override
        {
            auto cmd = MakeRef<MockRHICommandBuffer>(name);
            std::lock_guard lock(_pool_mutex);
            _created_command_buffers.push_back(cmd);
            return cmd;
        }

        void ReleaseWorkerCommandBuffer(Ref<RHICommandBuffer> &cmd) override
        {
            if (cmd)
                cmd->CancelRecording();
            cmd.reset();
        }

        void BeginCommandGroupRecording(RHICommandBuffer *cmd_buffer, SubmitParams &params, u64 submission_index) override
        {
            auto *mock = static_cast<MockRHICommandBuffer *>(cmd_buffer);
            mock->_sequences.push_back(submission_index);
            mock->_frame_ids.push_back(params._frame_id);
            mock->_frame_submission_indices.push_back(params._frame_submission_index);
        }

        bool IsWorkerGraphicsJobsEnabled() const override { return _graphics_jobs.load(std::memory_order_acquire); }
        bool IsWorkerMultiThreadRendering() const override { return _multi_thread.load(std::memory_order_acquire); }
        bool IsWorkerExitRequested() const override { return _exit_requested.load(std::memory_order_acquire); }


        void NotifyWorkerWake() override
        {
            if (_on_worker_wake)
                _on_worker_wake();
            NotifyLegacyWorkerFrame();
        }

        void NotifyWorkerFrameComplete() override
        {
            {
                std::lock_guard lock(_submit_mutex);
                _completed_stats.push_back(RenderingStates::DisplayData());
            }
            _notify_complete_count.fetch_add(1u, std::memory_order_acq_rel);
            if (_multi_thread.load(std::memory_order_acquire))
            {
                {
                    std::lock_guard lock(_sync_mutex);
                    _render_finished = true;
                }
                _main_wait.notify_one();
            }
            if (_on_worker_complete)
                _on_worker_complete();
        }

        void OnWorkerBeginFrame(bool, u64 frame_id) override
        {
            RenderingStates::BeginBackendFrame(frame_id);
            {
                std::lock_guard lock(_submit_mutex);
                _begun_frame_ids.push_back(frame_id);
            }
            _begin_frame_sync_count.fetch_add(1u, std::memory_order_relaxed);
        }

        void OnWorkerEndFrame(bool) override
        {
            ++_frame_count;
            _end_frame_hook_count.fetch_add(1u, std::memory_order_relaxed);
        }

        void OnWorkerAbortFrame(bool is_async_error, const char *) override
        {
            _abort_count.fetch_add(1u, std::memory_order_release);
            if (is_async_error)
            {
                std::lock_guard lock(_sync_mutex);
                _render_finished = true;
                _main_wait.notify_all();
            }
        }

    public:
        static constexpr u64 _upload_token = 999999ull;
        RHI::SamplerCapabilities _sampler_caps{};
        std::atomic<bool> _graphics_jobs{true};
        std::atomic<bool> _multi_thread{false};
        std::atomic<bool> _exit_requested{false};
        std::atomic<bool> _inject_submit_failure{false};
        std::atomic<u32> _immediate_submission_count{0u};
        std::atomic<u64> _fence_cpu{0u};
        std::atomic<u64> _frame_count{0u};
        std::atomic<u32> _terminal_executed_count{0u};
        std::atomic<u32> _notify_complete_count{0u};
        std::atomic<u32> _end_frame_hook_count{0u};
        std::atomic<u32> _abort_count{0u};
        std::atomic<u32> _begin_frame_sync_count{0u};
        std::function<void()> _on_worker_wake;
        std::function<void()> _on_worker_complete;
        std::mutex _submit_mutex;
        std::condition_variable _submit_cv;
        Vector<u64> _submitted_tokens;
        Vector<u64> _submitted_sequences;
        Vector<u64> _submitted_frame_ids;
        Vector<u32> _submitted_frame_submission_indices;
        Vector<u64> _begun_frame_ids;
        Vector<size_t> _submit_batch_sizes;
        Vector<RenderingStatesData> _completed_stats;
        std::mutex _abort_mutex;
        std::mutex _pool_mutex;
        Vector<Ref<MockRHICommandBuffer>> _created_command_buffers;
        std::mutex _sync_mutex;
        std::condition_variable _main_wait;
        bool _render_finished = false;
    };

    CommandCustom *MakeTokenCmd(u64 token)
    {
        auto *cmd = CommandPool::Get().Alloc<CommandCustom>();
        cmd->_func = [token](RHICommandBuffer *rhi)
        {
            static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(token);
        };
        return cmd;
    }

    void TestExplicitFrameIdentity()
    {
        MockGraphicsContext ctx;
        constexpr u64 kBackendOffset = 41u;
        ctx._frame_count.store(kBackendOffset, std::memory_order_release);
        Require(!ctx.HasProducingFrame() && ctx.LastSubmissionFrameId() == kInvalidRenderingFrameId,
                "A new context reported a producing or submitted frame");
        for (u32 skipped_tick = 0u; skipped_tick < 64u; ++skipped_tick)
        {
            Require(!ctx.HasProducingFrame() && ctx.LastSubmissionFrameId() == kInvalidRenderingFrameId,
                    "Idle owner queries admitted a render frame");
        }

        u64 next_frame_id = 0u;
        for (const bool async_mode : {false, true})
        {
            ctx._multi_thread.store(async_mode, std::memory_order_release);
            ctx._graphics_jobs.store(true, std::memory_order_release);
            ctx.SetMultiThreadRendering(async_mode);
            for (u32 frame_index = 0u; frame_index < 100u; ++frame_index)
            {
                ctx.ResetObservations();
                const u64 backend_before = ctx.GetFrameCount();
                const u64 prelude_token = next_frame_id * 2u + 1u;
                ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"IdentityPrelude"});
                const u64 frame_id = ctx.ReserveSubmissionFrame();
                Require(frame_id == next_frame_id++ && frame_id != backend_before && ctx.HasProducingFrame() &&
                            ctx.GetProducingFrameId() == frame_id,
                        "Render admission reused an ID, consumed an idle tick or selected the backend progress counter");
                if (frame_id == 0u)
                {
                    std::atomic<u32> rejected_queries{0u};
                    std::jthread wrong_owner([&]
                    {
                        try
                        {
                            (void) ctx.GetProducingFrameId();
                        }
                        catch (const std::logic_error &)
                        {
                            ++rejected_queries;
                        }
                        try
                        {
                            (void) ctx.ReserveSubmissionFrame();
                        }
                        catch (const std::logic_error &)
                        {
                            ++rejected_queries;
                        }
                    });
                    wrong_owner.join();
                    Require(rejected_queries.load() == 2u && ctx.GetProducingFrameId() == 0u,
                            "A foreign thread read or changed the frontend frame identity");
                }

                ctx.BeginSubmissionFrame(frame_id);
                ctx.PushGroup({MakeTokenCmd(prelude_token + 1u)}, SubmitParams{"IdentityBody"});
                RenderingStates::FrontendData(frame_id).CpuRenderRecordingTimeMs = 1000.0f + static_cast<f32>(frame_id);
                ctx.EndFrame();
                Require(ctx.HasProducingFrame() && ctx.GetProducingFrameId() == frame_id &&
                            ctx.GetFrameCount() == backend_before && ctx._terminal_executed_count.load() == 0u,
                        "Terminal admission changed the producing identity or completed an unsealed frame");
                ctx.SealSubmissionFrame();
                Require(!ctx.HasProducingFrame() && ctx.LastSubmissionFrameId() == frame_id,
                        "Seal did not publish and clear the producing identity");
                ctx.WaitForSubmissionFrame();

                const auto completed = RenderingStates::DisplayData();
                Require(!ctx.IsSubmissionFrameOpen() && ctx.GetFrameCount() == backend_before + 1u &&
                            ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u &&
                            ctx._begin_frame_sync_count.load() == 1u && completed._frame_id == frame_id &&
                            completed.CommandGroupCount == 3u &&
                            completed.CpuRenderRecordingTimeMs == 1000.0f + static_cast<f32>(frame_id),
                        "An admitted ID did not map to one backend Begin, terminal, CPU completion and matching statistics");
                Require(ctx.SnapshotBegunFrameIds() == Vector<u64>{frame_id} &&
                            ctx.SnapshotSubmittedFrameIds() == Vector<u64>{frame_id, frame_id, frame_id} &&
                            ctx.SnapshotFrameSubmissionIndices() == Vector<u32>{1u, 2u, 3u} &&
                            ctx.SnapshotSubmittedTokens() == Vector<u64>{MockGraphicsContext::_upload_token, prelude_token + 1u},
                        "Prelude, body and terminal did not retain their consuming ID and ordered frame-local indices");
                if (frame_index == 0u)
                {
                    bool duplicate_seal_rejected = false;
                    try
                    {
                        ctx.SealSubmissionFrame();
                    }
                    catch (const std::logic_error &)
                    {
                        duplicate_seal_rejected = true;
                    }
                    Require(duplicate_seal_rejected && ctx.GetFrameCount() == backend_before + 1u,
                            "A frame accepted duplicate Seal or completed more than once");
                }
            }
            ctx.SetMultiThreadRendering(false);
        }

        ctx.ResetObservations();
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        const u64 backend_before_abort = ctx.GetFrameCount();
        const u64 last_submitted = ctx.LastSubmissionFrameId();
        const u64 aborted_id = ctx.ReserveSubmissionFrame();
        Require(aborted_id == next_frame_id++, "Mode changes reset the render identity generator");
        ctx.BeginSubmissionFrame(aborted_id);
        ctx.EndFrame();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ctx.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
        }
        Require(ctx.IsSubmissionFrameWaitingForSeal(), "Identity abort fixture did not reach its unsealed terminal");
        ctx.SetMultiThreadRendering(false);
        Require(!ctx.HasProducingFrame() && !ctx.IsSubmissionFrameOpen() && ctx.GetFrameCount() == backend_before_abort &&
                    ctx._terminal_executed_count.load() == 0u && ctx.LastSubmissionFrameId() == last_submitted,
                "Abort published a normal completion or retained a producing context");
        bool reused_id_rejected = false;
        try
        {
            ctx.BeginSubmissionFrame(aborted_id);
        }
        catch (const std::invalid_argument &)
        {
            reused_id_rejected = true;
        }
        Require(reused_id_rejected && !ctx.HasProducingFrame(), "An aborted ID was accepted for a second admission");

        ctx.ResetObservations();
        ctx._multi_thread.store(false, std::memory_order_release);
        ctx.SetMultiThreadRendering(false);
        const u64 restarted_id = ctx.ReserveSubmissionFrame();
        Require(restarted_id == next_frame_id && restarted_id > aborted_id, "Restart reused an aborted submission identity");
        ctx.BeginSubmissionFrame(restarted_id);
        ctx.EndFrame();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame();
        Require(RenderingStates::DisplayData()._frame_id == restarted_id && ctx.GetFrameCount() == backend_before_abort + 1u,
                "Restart paired completion statistics with backend progress instead of the new submission ID");
        std::cout << "PASS explicit frame identity: frame zero, idle queries, 100 sync + 100 async frames, "
                     "owner guard, abort/restart and group/stat matching\n";
    }

    void TestMpscOrderingAndBatching(MockGraphicsContext &ctx)
    {
        for (const bool jobs_enabled : {false, true})
        {
            for (const bool async_mode : {false, true})
            {
                ctx.ResetObservations();
                ctx._graphics_jobs.store(jobs_enabled, std::memory_order_release);
                ctx._multi_thread.store(async_mode, std::memory_order_release);
                ctx.SetMultiThreadRendering(async_mode);

                constexpr u32 kThreads = 4u;
                constexpr u32 kPerThread = 10u;
                std::atomic<u32> ready{0u};
                Vector<std::thread> producers;
                for (u32 t = 0u; t < kThreads; ++t)
                {
                    producers.emplace_back([&, t]()
                    {
                        ++ready;
                        while (ready.load(std::memory_order_acquire) < kThreads)
                            std::this_thread::yield();
                        for (u32 i = 0u; i < kPerThread; ++i)
                        {
                            const u64 token = static_cast<u64>(t) * 100u + i + 1u;
                            auto *cmd = CommandPool::Get().Alloc<CommandCustom>();
                            // Capture the sequence assigned by Push? Here we verify monotonic execution matches ingress order
                            // via sequence attached inside another test; here verify zero loss/duplication.
                            cmd->_func = [token](RHICommandBuffer *rhi)
                            {
                                static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(token);
                            };
                            ctx.PushGroup({cmd}, SubmitParams{"MPSC_" + std::to_string(token)});
                        }
                    });
                }
                for (auto &p : producers)
                    p.join();

                ctx.EndFrame();
                if (async_mode)
                {
                    ctx.SignalFrameStart();
                    ctx.WaitForFrameComplete();
                }
                ctx.SetMultiThreadRendering(false);

                const auto tokens = ctx.SnapshotSubmittedTokens();
                Require(tokens.size() == kThreads * kPerThread, "MPSC dropped or duplicated command groups");
                Require(ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u,
                        "Frame terminal must execute exactly once");
                const auto &stats = RenderingStates::DisplayData();
                Require(stats._end_frame_ms >= 0.0f && stats._peak_ingress_queue_depth >= kThreads * kPerThread,
                        "Telemetry was not populated during MPSC test");
            }
        }

        // Dynamic batching on normal kDraw groups: 20 groups (each 1 draw, cost 16) should coalesce into <= 3 batches.
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        for (u32 i = 0u; i < 20u; ++i)
        {
            auto *draw = CommandPool::Get().Alloc<CommandDraw>();
            draw->_instance_count = i + 1u;
            ctx.PushGroup({draw}, SubmitParams{"DrawGroup_" + std::to_string(i)});
        }
        ctx.EndFrame();
        ctx.SignalFrameStart();
        ctx.WaitForFrameComplete();
        ctx.SetMultiThreadRendering(false);
        const auto tokens = ctx.SnapshotSubmittedTokens();
        Require(tokens.size() == 20u, "Dynamic batching lost draw groups");
        for (u32 i = 0u; i < 20u; ++i)
            Require(tokens[i] == i + 1u, "Dynamic batching reordered draw groups");
        const auto &batch_stats = RenderingStates::DisplayData();
        Require(batch_stats._record_batch_count >= 1u && batch_stats._record_batch_count <= 3u,
                "20 small draw groups did not coalesce into <= 3 recording batches");
        Require(ctx.SnapshotCreatedCommandBuffers().size() <= 4u,
                "20 small draw groups + EndFrame exceeded expected command buffer count (<= 4)");
    }

    void TestStreamingFrameProtocol(MockGraphicsContext &ctx)
    {
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);

        const u64 backend_before = ctx.GetFrameCount();
        const u64 first_frame = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(first_frame);
        ctx.PushGroup({MakeTokenCmd(901u)}, SubmitParams{"StreamingPrefix"});
        Require(ctx.WaitForSubmittedCount(1u, std::chrono::seconds(5)), "Streaming worker did not submit the open-frame prefix");
        Require(ctx.GetFrameCount() == backend_before && ctx._end_frame_hook_count.load() == 0u,
                "Streaming prefix submission completed the active frame");

        ctx.EndFrame();
        const auto seal_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ctx.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < seal_deadline)
            std::this_thread::yield();
        Require(ctx.IsSubmissionFrameWaitingForSeal(), "Worker did not park at the unsealed terminal");
        Require(ctx.GetFrameCount() == backend_before && ctx._terminal_executed_count.load() == 0u &&
                    ctx._end_frame_hook_count.load() == 0u,
                "Worker executed an unsealed terminal");

        ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"NextFrameResourcePrelude"});

        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame();
        Require(!ctx.IsSubmissionFrameOpen() && ctx.GetFrameCount() == backend_before + 1u &&
                    ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u,
                "Sealed streaming frame did not complete exactly once");
        Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{901u}), "Streaming frame payload mismatch");
        Require(ctx.SnapshotSubmittedTokens() == Vector<u64>{901u}, "Terminal-following prelude was recorded in the preceding frame");
        ctx.BeginSubmissionFrame(ctx.ReserveSubmissionFrame());
        ctx.EndFrame();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame();
        Require(ctx.GetFrameCount() == backend_before + 2u &&
                    (ctx.SnapshotSubmittedTokens() == Vector<u64>{901u, MockGraphicsContext::_upload_token}),
                "Next Begin lost or misattributed its resource prelude");
        ctx.SetMultiThreadRendering(false);

        // Stop while the worker is waiting for Seal must fail this generation and permit a clean restart.
        ctx.ResetObservations();
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        const u64 aborted_backend_before = ctx.GetFrameCount();
        const u64 aborted_frame = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(aborted_frame);
        ctx.PushGroup({MakeTokenCmd(902u)}, SubmitParams{"StreamingStopPrefix"});
        Require(ctx.WaitForSubmittedCount(1u, std::chrono::seconds(5)), "Stop test prefix was not submitted");
        ctx.EndFrame();
        const auto stop_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ctx.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < stop_deadline)
            std::this_thread::yield();
        Require(ctx.IsSubmissionFrameWaitingForSeal(), "Stop test worker did not reach the unsealed terminal");
        ctx.SetMultiThreadRendering(false);
        Require(!ctx.IsSubmissionFrameOpen() && ctx.GetFrameCount() == aborted_backend_before &&
                    ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u,
                "Stopping an unsealed frame reported normal completion");
        bool stopped_wait_failed = false;
        try
        {
            ctx.WaitForSubmissionFrame();
        }
        catch (const std::runtime_error &)
        {
            stopped_wait_failed = true;
        }
        Require(stopped_wait_failed, "WaitForSubmissionFrame hid the stopped frame result");

        ctx.ResetObservations();
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        ctx.BeginSubmissionFrame(ctx.ReserveSubmissionFrame());
        ctx.PushGroup({MakeTokenCmd(903u)}, SubmitParams{"StreamingRestart"});
        ctx.EndFrame();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame();
        Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{903u}) && ctx._terminal_executed_count.load() == 1u &&
                    ctx._end_frame_hook_count.load() == 1u,
                "Restart after an aborted streaming frame reused stale state");
        ctx.SetMultiThreadRendering(false);
    }

    void TestStreamingSyncAndJobsOff(MockGraphicsContext &ctx)
    {
        for (const bool jobs_enabled : {false, true})
        {
            ctx.ResetObservations();
            ctx._graphics_jobs.store(jobs_enabled, std::memory_order_release);
            ctx._multi_thread.store(false, std::memory_order_release);
            ctx.SetMultiThreadRendering(false);
            const u64 backend_before = ctx.GetFrameCount();
            const u64 frame_id = ctx.ReserveSubmissionFrame();
            ctx.BeginSubmissionFrame(frame_id);
            ctx.PushGroup({MakeTokenCmd(911u)}, SubmitParams{"StreamingSyncPrefix"});
            ctx.EndFrame();
            Require(ctx.IsSubmissionFrameOpen() && ctx.GetFrameCount() == backend_before &&
                        ctx.SnapshotSubmittedTokens().empty() && ctx._terminal_executed_count.load() == 0u,
                    "Synchronous explicit frame ran before Seal");
            ctx.SealSubmissionFrame();
            ctx.WaitForSubmissionFrame();
            Require(!ctx.IsSubmissionFrameOpen() && ctx.GetFrameCount() == backend_before + 1u &&
                        (ctx.SnapshotSubmittedTokens() == Vector<u64>{911u}) &&
                        ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u,
                    "Synchronous sealed frame did not drain its prefix and terminal exactly once");
        }

        ctx.ResetObservations();
        ctx._graphics_jobs.store(false, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        const u64 backend_before = ctx.GetFrameCount();
        const u64 frame_id = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(frame_id);
        ctx.PushGroup({MakeTokenCmd(912u)}, SubmitParams{"StreamingAsyncJobsOff"});
        Require(ctx.WaitForSubmittedCount(1u, std::chrono::seconds(5)), "Async Jobs-off worker did not stream an open-frame prefix");
        Require(ctx.GetFrameCount() == backend_before && ctx._terminal_executed_count.load() == 0u,
                "Async Jobs-off prefix submission completed its frame");
        ctx.EndFrame();
        const auto terminal_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ctx.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < terminal_deadline)
            std::this_thread::yield();
        Require(ctx.IsSubmissionFrameWaitingForSeal(), "Async Jobs-off worker did not wait at its unsealed terminal");
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame();
        Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{912u}) && ctx._terminal_executed_count.load() == 1u,
                "Async Jobs-off frame failed to complete after Seal");
        ctx.SetMultiThreadRendering(false);
    }

    void TestStreamingSyncAdmissionAndPause(MockGraphicsContext &ctx)
    {
        for (const bool jobs_enabled : {false, true})
        {
            ctx.ResetObservations();
            ctx._graphics_jobs.store(jobs_enabled, std::memory_order_release);
            ctx._multi_thread.store(false, std::memory_order_release);
            ctx.SetMultiThreadRendering(false);
            const u64 backend_before = ctx.GetFrameCount();
            const u64 frame_id = ctx.ReserveSubmissionFrame();
            ctx.BeginSubmissionFrame(frame_id);
            constexpr u32 kGroupCount = 1025u;
            for (u32 index = 0u; index < kGroupCount; ++index)
            {
                ctx.PushGroup({MakeTokenCmd(index + 1u)}, SubmitParams{"SyncAdmission"});
            }
            Require(!ctx.SnapshotSubmittedTokens().empty() && ctx.GetFrameCount() == backend_before &&
                        ctx._terminal_executed_count.load() == 0u, "Synchronous admission did not drain its bounded prefix before Seal");
            ctx.EndFrame();
            ctx.SealSubmissionFrame();
            ctx.WaitForSubmissionFrame();
            const auto tokens = ctx.SnapshotSubmittedTokens();
            Require(tokens.size() == kGroupCount, "Synchronous admission lost or duplicated groups across credit drains");
            for (u32 index = 0u; index < kGroupCount; ++index)
            {
                Require(tokens[index] == index + 1u, "Synchronous admission changed group order");
            }
            Require(ctx.GetFrameCount() == backend_before + 1u && ctx._terminal_executed_count.load() == 1u,
                    "Synchronous admission completed its frame more than once");
        }

        for (const bool async_mode : {false, true})
        {
            ctx.ResetObservations();
            ctx._multi_thread.store(async_mode, std::memory_order_release);
            ctx.SetMultiThreadRendering(async_mode);
            ctx.BeginSubmissionFrame(ctx.ReserveSubmissionFrame());
            ctx.PushGroup({MakeTokenCmd(921u)}, SubmitParams{"PausePrefix"});
            {
                auto pause = ctx.PauseSubmission();
                Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{921u}), "Pause did not drain its admitted prefix");
                ctx.PushGroup({MakeTokenCmd(922u)}, SubmitParams{"PauseDeferred"});
                {
                    auto nested_pause = ctx.PauseSubmission();
                    ctx.FlushPendingCommands();
                }
                Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{921u}), "Nested immediate flush crossed the fixed Pause sequence");
            }
            ctx.EndFrame();
            ctx.SealSubmissionFrame();
            ctx.WaitForSubmissionFrame();
            ctx.SetMultiThreadRendering(false);
            Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{921u, 922u}), "Pause deferred group was lost after Resume");
        }
    }

    void TestDeferredConsumption(MockGraphicsContext &ctx)
    {
        ctx.ResetObservations();
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        ctx.BeginSubmissionFrame(ctx.ReserveSubmissionFrame());
        ctx.PushGroup({MakeTokenCmd(1u)}, SubmitParams{"DeferredDiagnostic"});
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!ctx.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
        }
        Require(ctx.IsSubmissionFrameWaitingForSeal() && ctx.SnapshotSubmittedTokens().empty(), "Deferred diagnostic consumed before Seal/Pause");
        // Crossing the bounded ingress capacity must drain via ordered Pause, without changing group order or sealing.
        for (u32 index = 2u; index <= 1025u; ++index)
        {
            ctx.PushGroup({MakeTokenCmd(index)}, SubmitParams{"DeferredCapacity"});
        }
        Require(ctx.IsSubmissionFrameOpen() && !ctx.IsSubmissionFrameSealed() && !ctx.SnapshotSubmittedTokens().empty(),
                "Deferred diagnostic did not free bounded admission credits");
        ctx.EndFrame();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame();
        const auto tokens = ctx.SnapshotSubmittedTokens();
        Require(tokens.size() == 1025u, "Deferred diagnostic lost groups");
        for (u32 index = 0u; index < tokens.size(); ++index)
        {
            Require(tokens[index] == index + 1u, "Deferred diagnostic changed group order");
        }
        ctx.BeginSubmissionFrame(ctx.ReserveSubmissionFrame());
        ctx.PushGroup({MakeTokenCmd(2048u)}, SubmitParams{"DeferredStop"});
        ctx.SetMultiThreadRendering(false);
        bool aborted = false;
        try
        {
            ctx.WaitForSubmissionFrame();
        }
        catch (const std::runtime_error &)
        {
            aborted = true;
        }
        Require(aborted && ctx.SnapshotSubmittedTokens().size() == 1025u, "Deferred Stop completed or submitted an unsealed frame");
    }

    void TestStreamingAdmissionCredits(MockGraphicsContext &ctx)
    {
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        const u64 backend_before = ctx.GetFrameCount();
        const u64 frame_id = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(frame_id);

        FlushGate recorder_entered;
        FlushGate release_recorder;
        struct ReleaseRecorder
        {
            FlushGate &_gate;
            ~ReleaseRecorder() { _gate.Open(); }
        } release_on_exit{release_recorder};
        std::atomic<u32> executed_groups{0u};
        auto *blocked = CommandPool::Get().Alloc<CommandCustom>();
        blocked->_func = [&](RHICommandBuffer *native)
        {
            recorder_entered.Open();
            release_recorder.Wait();
            static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(1u);
            ++executed_groups;
        };
        ctx.PushGroup({blocked}, SubmitParams{"StreamingCreditGate"});
        recorder_entered.Wait();

        constexpr u32 kHighWatermark = 256u;
        std::atomic<u32> admitted_groups{1u};
        std::atomic<bool> overflow_observed{false};
        std::exception_ptr producer_failure;
        std::jthread producer([&]
        {
            try
            {
                for (u32 index = 1u; index < kHighWatermark; ++index)
                {
                    auto *command = CommandPool::Get().Alloc<CommandCustom>();
                    command->_func = [&, token = index + 1u](RHICommandBuffer *native)
                    {
                        static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(token);
                        ++executed_groups;
                    };
                    ctx.PushGroup({command}, SubmitParams{"StreamingCredit" + std::to_string(index)});
                    ++admitted_groups;
                }

                auto expired_probe = std::make_shared<u32>(1u);
                std::weak_ptr<u32> expired_owner = expired_probe;
                auto *overflow = CommandPool::Get().Alloc<CommandCustom>();
                overflow->_func = [owned = std::move(expired_probe)](RHICommandBuffer *) {};
                try
                {
                    ctx.PushGroup({overflow}, SubmitParams{"StreamingCreditOverflow"});
                }
                catch (const std::overflow_error &)
                {
                    overflow_observed.store(true, std::memory_order_release);
                }
                Require(expired_owner.expired(), "Rejected overflow group retained its owned command payload");
            }
            catch (...)
            {
                producer_failure = std::current_exception();
            }
        });
        producer.join();
        if (producer_failure)
        {
            release_recorder.Open();
            std::rethrow_exception(producer_failure);
        }
        Require(admitted_groups.load() == kHighWatermark && overflow_observed.load(),
                "Streaming admission did not enforce the bounded background producer credit limit");

        // Terminal and Seal bypass full producer credits while an earlier recording job is blocked.
        ctx.EndFrame();
        ctx.SealSubmissionFrame();
        Require(ctx.IsSubmissionFrameOpen() && ctx.IsSubmissionFrameSealed() && ctx.SnapshotSubmittedTokens().empty(),
                "Full admission credits blocked Seal or submitted work beyond the gated prefix");
        release_recorder.Open();
        ctx.WaitForSubmissionFrame();
        ctx.SetMultiThreadRendering(false);
        Require(!ctx.IsSubmissionFrameOpen() && executed_groups.load() == kHighWatermark &&
                    ctx.SnapshotSubmittedTokens().size() == kHighWatermark,
                "Streaming credit release lost or duplicated admitted command groups");
    }

    void TestContiguousReadyPrefixAndBlockedMiddle(MockGraphicsContext &ctx)
    {
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);

        std::atomic<bool> b_entered{false};
        std::atomic<bool> release_b{false};
        std::atomic<bool> c_finished{false};

        ctx.PushGroup({MakeTokenCmd(1u)}, SubmitParams{"BatchA"});
        {
            auto *cmd_b = CommandPool::Get().Alloc<CommandCustom>();
            cmd_b->_func = [&](RHICommandBuffer *rhi)
            {
                b_entered.store(true, std::memory_order_release);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!release_b.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::yield();
                static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(2u);
            };
            ctx.PushGroup({cmd_b}, SubmitParams{"BatchB"});
        }
        {
            auto *cmd_c = CommandPool::Get().Alloc<CommandCustom>();
            cmd_c->_func = [&](RHICommandBuffer *rhi)
            {
                static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(3u);
                c_finished.store(true, std::memory_order_release);
            };
            ctx.PushGroup({cmd_c}, SubmitParams{"BatchC"});
        }
        ctx.EndFrame();
        ctx.SignalFrameStart();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while ((!b_entered.load(std::memory_order_acquire) || !c_finished.load(std::memory_order_acquire)) &&
               std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::yield();
        }
        Require(b_entered.load() && c_finished.load(), "B and C did not execute concurrently");
        Require(ctx.WaitForSubmittedCount(1u, std::chrono::milliseconds(500)),
                "Batch A did not submit ahead of blocked Batch B");
        {
            const auto early_tokens = ctx.SnapshotSubmittedTokens();
            Require(early_tokens.size() == 1u && early_tokens[0] == 1u,
                    "Batch C overtook blocked Batch B or A failed to submit early");
        }

        release_b.store(true, std::memory_order_release);
        ctx.WaitForFrameComplete();
        ctx.SetMultiThreadRendering(false);

        const auto final_tokens = ctx.SnapshotSubmittedTokens();
        Require((final_tokens == Vector<u64>{1u, 2u, 3u}), "Final ordered submission mismatch after releasing B");
    }

    void TestUploadBoundaryAndWindowCap(MockGraphicsContext &ctx)
    {
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);

        std::atomic<u32> entered_first_six{0u};
        std::atomic<bool> release_first_six{false};
        std::atomic<bool> post_upload_entered{false};

        for (u32 i = 0u; i < 6u; ++i)
        {
            auto *cmd = CommandPool::Get().Alloc<CommandCustom>();
            cmd->_func = [&, i](RHICommandBuffer *rhi)
            {
                entered_first_six.fetch_add(1u, std::memory_order_acq_rel);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!release_first_six.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::yield();
                static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(i + 1u);
            };
            ctx.PushGroup({cmd}, SubmitParams{"Window_" + std::to_string(i)});
        }
        auto *upload = CommandPool::Get().Alloc<CommandGpuResourceUpload>();
        ctx.PushGroup({upload}, SubmitParams{"UploadBoundary"});
        {
            auto *after = CommandPool::Get().Alloc<CommandCustom>();
            after->_func = [&](RHICommandBuffer *rhi)
            {
                post_upload_entered.store(true, std::memory_order_release);
                static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(777u);
            };
            ctx.PushGroup({after}, SubmitParams{"PostUpload"});
        }
        ctx.EndFrame();
        ctx.SignalFrameStart();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (entered_first_six.load(std::memory_order_acquire) < 6u && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        Require(entered_first_six.load() == 6u, "6-slot recording window did not saturate");
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        Require(!post_upload_entered.load(std::memory_order_acquire), "Post-upload group ran before upload boundary drained");

        release_first_six.store(true, std::memory_order_release);
        ctx.WaitForFrameComplete();
        ctx.SetMultiThreadRendering(false);

        const auto tokens = ctx.SnapshotSubmittedTokens();
        Require((tokens == Vector<u64>{1u, 2u, 3u, 4u, 5u, 6u, MockGraphicsContext::_upload_token, 777u}),
                "Upload boundary order mismatch");
    }

    void TestExceptionAndSubmitFailurePreservesPrefix(MockGraphicsContext &ctx)
    {
        std::cout << "BEGIN LEGACY submitted prefix / recording failure" << std::endl;
        // Case 1: Batch A submits, Batch B throws during recording, Batch C cancels cleanly and terminal never runs.
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);

        std::atomic<bool> release_b{false};
        std::atomic<bool> c_entered{false};
        ctx.PushGroup({MakeTokenCmd(10u)}, SubmitParams{"PrefixA"});
        {
            auto *cmd_b = CommandPool::Get().Alloc<CommandCustom>();
            cmd_b->_func = [&](RHICommandBuffer *)
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!release_b.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::yield();
                throw std::runtime_error("Injected BatchB recording exception");
            };
            ctx.PushGroup({cmd_b}, SubmitParams{"FailingB"});
        }
        {
            auto *cmd_c = CommandPool::Get().Alloc<CommandCustom>();
            cmd_c->_func = [&](RHICommandBuffer *rhi)
            {
                c_entered.store(true, std::memory_order_release);
                static_cast<MockRHICommandBuffer *>(rhi)->_tokens.push_back(30u);
            };
            ctx.PushGroup({cmd_c}, SubmitParams{"TrailingC"});
        }
        ctx.EndFrame();
        ctx.SignalFrameStart();

        Require(ctx.WaitForSubmittedCount(1u, std::chrono::seconds(2)), "PrefixA did not submit before BatchB threw");
        release_b.store(true, std::memory_order_release);
        ctx.WaitForFrameComplete();
        ctx.SetMultiThreadRendering(false);

        const auto tokens = ctx.SnapshotSubmittedTokens();
        Require((tokens == Vector<u64>{10u}), "Failed frame submitted trailing batches after exception");
        Require(ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u,
                "Failed frame executed terminal Present/EndFrame");
        Require(ctx._abort_count.load() >= 1u, "Abort hook did not run on recording exception");

        const auto created = ctx.SnapshotCreatedCommandBuffers();
        size_t canceled_count = 0u;
        for (const auto &cmd : created)
            if (cmd->_canceled.load(std::memory_order_acquire))
                ++canceled_count;
        Require(canceled_count >= 2u, "Unsubmitted BatchB/BatchC command buffers were not canceled");

        std::cout << "PASS LEGACY submitted prefix / recording failure" << std::endl;
        std::cout << "BEGIN LEGACY sync submit failure / explicit recovery" << std::endl;
        // Case 2: RunSync submit failure prevents terminal execution and remains sticky until an explicit lifecycle Stop.
        ctx.ResetObservations();
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(false, std::memory_order_release);
        ctx._inject_submit_failure.store(true, std::memory_order_release);
        ctx.PushGroup({MakeTokenCmd(55u)}, SubmitParams{"SyncFail"});
        bool threw = false;
        try
        {
            ctx.EndFrame();
        }
        catch (const std::runtime_error &)
        {
            threw = true;
        }
        Require(threw, "RunSync did not propagate submit failure");
        Require(ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u,
                "RunSync executed terminal after submit failure");

        bool sticky_rejected = false;
        try
        {
            ctx.PushGroup({MakeTokenCmd(56u)}, SubmitParams{"SyncRetryBeforeStop"});
        }
        catch (const std::runtime_error &error)
        {
            sticky_rejected = std::string(error.what()).find("Injected mock submit failure") != std::string::npos;
        }
        Require(sticky_rejected && ctx.SnapshotSubmittedTokens().empty(), "Sync failure was silently cleared before its lifecycle Stop");
        ctx.SetMultiThreadRendering(false);
        // Recovery starts only after Stop joined/drained the failed lifecycle and acknowledged its sticky error.
        ctx.ResetObservations();
        ctx.PushGroup({MakeTokenCmd(77u)}, SubmitParams{"SyncRecover"});
        ctx.EndFrame();
        Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{77u}), "Recovery frame failed after aborted RunSync");
        std::cout << "PASS LEGACY sync submit failure / explicit recovery" << std::endl;
    }

    void TestRestartCycles200(MockGraphicsContext &ctx)
    {
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        for (u32 cycle = 0u; cycle < 200u; ++cycle)
        {
            ctx.ResetObservations();
            ctx.SetMultiThreadRendering(true);
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            Require(ctx._begin_frame_sync_count.load() == 0u, "Idle worker began a phantom frame before frame signal");
            ctx.PushGroup({MakeTokenCmd(cycle + 1u)}, SubmitParams{"Cycle_" + std::to_string(cycle)});
            ctx.EndFrame();
            ctx.SignalFrameStart();
            ctx.WaitForFrameComplete();
            ctx.SetMultiThreadRendering(false);
            Require(ctx._begin_frame_sync_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u,
                    "Restart cycle frame count mismatch");
            Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{cycle + 1u}), "Restart cycle payload mismatch");
        }
    }

    void TestOrderedFlushWhileWorkerWaitsForMain(MockGraphicsContext &ctx)
    {
        for (const bool jobs_enabled : {false, true})
        {
            ctx.ResetObservations();
            ctx._graphics_jobs.store(jobs_enabled, std::memory_order_release);
            ctx._multi_thread.store(true, std::memory_order_release);
            ctx.SetMultiThreadRendering(true);
            const u64 frame_before = ctx.GetFrameCount();
            const auto display_before = RenderingStates::DisplayData();
            RenderingStates::FrontendData(frame_before).CpuRenderRecordingTimeMs = 9.5f;
            RenderingStates::FrontendData(frame_before).CpuRenderRecordingFrameCount = 2u;

            FlushGate prefix_entered;
            FlushGate release_prefix;
            std::atomic<bool> later_recorded{false}, producer_deferred{false};
            Weak<u32> deferred_owner;
            std::exception_ptr producer_failure, flush_failure;
            auto *prefix = CommandPool::Get().Alloc<CommandCustom>();
            prefix->_func = [&](RHICommandBuffer *native)
            {
                prefix_entered.Open();
                release_prefix.Wait();
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(801u);
            };
            ctx.PushGroup({prefix}, SubmitParams{"OrderedFlushBlockedPrefix"});
            std::jthread producer([&]
            {
                try
                {
                    prefix_entered.Wait();
                    auto owner = MakeRef<u32>(802u);
                    deferred_owner = owner;
                    auto *later = CommandPool::Get().Alloc<CommandCustom>();
                    later->_func = [&, owner = std::move(owner)](RHICommandBuffer *native)
                    {
                        later_recorded.store(true, std::memory_order_release);
                        static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(*owner);
                    };
                    ctx.PushGroup({later}, SubmitParams{"OrderedFlushLaterProducer"});
                }
                catch (const std::runtime_error &error)
                {
                    if (std::string(error.what()).find("paused") != std::string::npos)
                        producer_deferred.store(true);
                    else
                        producer_failure = std::current_exception();
                }
                catch (...)
                {
                    producer_failure = std::current_exception();
                }
                release_prefix.Open();
            });

            // No SignalFrameStart/terminal: a producing owner must be able to drain its captured prefix.
            try
            {
                ctx.FlushPendingCommands();
            }
            catch (...)
            {
                flush_failure = std::current_exception();
            }
            producer.join();
            if (producer_failure || flush_failure)
            {
                ctx.SetMultiThreadRendering(false);
                std::rethrow_exception(producer_failure ? producer_failure : flush_failure);
            }
            Require(producer_deferred.load() && deferred_owner.expired(), "Paused producer did not defer or release its rejected payload owner");
            // Retry only after Resume, preserving the original fixed-prefix ordering oracle.
            auto retry_owner = MakeRef<u32>(802u);
            Weak<u32> retry_weak = retry_owner;
            auto *retry = CommandPool::Get().Alloc<CommandCustom>();
            retry->_func = [&, owner = std::move(retry_owner)](RHICommandBuffer *native)
            {
                later_recorded.store(true, std::memory_order_release);
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(*owner);
            };
            ctx.PushGroup({retry}, SubmitParams{"OrderedFlushDeferredRetryAfterResume"});
            Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{801u}) && !later_recorded.load(std::memory_order_acquire),
                    "Ordered flush consumed work published after its prefix snapshot");
            Require(ctx.GetFrameCount() == frame_before && ctx._terminal_executed_count.load() == 0u &&
                        ctx._end_frame_hook_count.load() == 0u,
                    "Ordered flush completed an unsealed frame");
            const auto display_after = RenderingStates::DisplayData();
            Require(display_after._frame_id == display_before._frame_id && display_after.CommandGroupCount == display_before.CommandGroupCount &&
                        display_after.CpuRenderRecordingTimeMs == display_before.CpuRenderRecordingTimeMs &&
                        RenderingStates::FrontendData(frame_before).CpuRenderRecordingTimeMs == 9.5f,
                    "Partial drain published or cleared unsealed statistics");

            ctx.EndFrame();
            ctx.SignalFrameStart();
            ctx.WaitForFrameComplete();
            ctx.SetMultiThreadRendering(false);
            Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{801u, 802u}) && later_recorded.load() && retry_weak.expired(),
                    "Normal frame completion duplicated the drained prefix or lost later work");
            const auto completed = RenderingStates::DisplayData();
            Require(ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u &&
                        completed._frame_id == frame_before && completed.CpuRenderRecordingTimeMs == 9.5f &&
                        completed.CpuRenderRecordingFrameCount == 2u,
                    "Frame completion did not merge the preserved frontend statistics exactly once");
        }
    }

    void TestOrderedFlushFailuresAndOwner(MockGraphicsContext &ctx)
    {
        for (const bool recording_failure : {true, false})
        {
            ctx.ResetObservations();
            ctx._graphics_jobs.store(true, std::memory_order_release);
            ctx._multi_thread.store(true, std::memory_order_release);
            ctx.SetMultiThreadRendering(true);
            FlushGate prefix_entered;
            FlushGate release_prefix;
            std::atomic<bool> later_recorded{false}, producer_deferred{false};
            Weak<u32> deferred_owner;
            std::exception_ptr producer_failure;
            auto *prefix = CommandPool::Get().Alloc<CommandCustom>();
            prefix->_func = [&](RHICommandBuffer *native)
            {
                prefix_entered.Open();
                release_prefix.Wait();
                if (recording_failure)
                    throw std::runtime_error("Injected ordered flush recording failure");
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(811u);
            };
            ctx.PushGroup({prefix}, SubmitParams{"OrderedFlushFailure"});
            if (!recording_failure)
                ctx._inject_submit_failure.store(true, std::memory_order_release);
            std::jthread producer([&]
            {
                try
                {
                    prefix_entered.Wait();
                    auto owner = MakeRef<u32>(1u);
                    deferred_owner = owner;
                    auto *later = CommandPool::Get().Alloc<CommandCustom>();
                    later->_func = [&, owner = std::move(owner)](RHICommandBuffer *) { later_recorded.store(true, std::memory_order_release); };
                    ctx.PushGroup({later}, SubmitParams{"OrderedFlushAfterFailure"});
                }
                catch (const std::runtime_error &error)
                {
                    if (std::string(error.what()).find("paused") != std::string::npos)
                        producer_deferred.store(true);
                    else
                        producer_failure = std::current_exception();
                }
                catch (...)
                {
                    producer_failure = std::current_exception();
                }
                release_prefix.Open();
            });
            bool failed = false;
            try
            {
                ctx.FlushPendingCommands();
            }
            catch (const std::runtime_error &error)
            {
                const std::string expected = recording_failure ? "Injected ordered flush recording failure" : "Injected mock submit failure";
                failed = std::string(error.what()).find(expected) != std::string::npos;
            }
            producer.join();
            ctx.SetMultiThreadRendering(false);
            if (producer_failure)
                std::rethrow_exception(producer_failure);
            Require(failed && producer_deferred.load() && deferred_owner.expired() &&
                        !later_recorded.load(std::memory_order_acquire) && ctx.SnapshotSubmittedTokens().empty() &&
                        ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u,
                    "Ordered flush swallowed failure, submitted trailing work or reported frame completion");
            bool canceled_recording = false;
            for (const auto &command : ctx.SnapshotCreatedCommandBuffers())
                canceled_recording = canceled_recording || command->_canceled.load(std::memory_order_acquire);
            Require(canceled_recording, "Failed ordered flush did not cancel its unsubmitted recording owner");
        }

        ctx.ResetObservations();
        const u64 owner_frame = ctx.GetFrameCount();
        RenderingStates::FrontendData(owner_frame).CpuRenderRecordingTimeMs = 7.25f;
        std::atomic<bool> wrong_owner_rejected{false};
        std::jthread wrong_owner([&]
        {
            try
            {
                ctx.FlushPendingCommands();
            }
            catch (const std::logic_error &)
            {
                wrong_owner_rejected.store(true, std::memory_order_release);
            }
        });
        wrong_owner.join();
        Require(wrong_owner_rejected.load(std::memory_order_acquire) && ctx._begin_frame_sync_count.load() == 0u &&
                    RenderingStates::FrontendData(owner_frame).CpuRenderRecordingTimeMs == 7.25f,
                "Wrong-thread ordered flush was admitted, began a backend frame or modified the owner's frontend data");
        RenderingStates::DiscardFrontendData();
    }

    void TestStopCancelsOrderedFlush(MockGraphicsContext &ctx)
    {
        for (const bool jobs_enabled : {false, true})
        {
            ctx.ResetObservations();
            ctx._graphics_jobs.store(jobs_enabled, std::memory_order_release);
            ctx._multi_thread.store(true, std::memory_order_release);
            ctx.SetMultiThreadRendering(true);
            const u64 frame_before = ctx.GetFrameCount();
            const u64 fence_before = ctx.GetFenceValueCPU();
            const auto display_before = RenderingStates::DisplayData();
            FlushGate prefix_entered;
            FlushGate release_prefix;
            std::atomic<bool> stop_wake_seen{false};
            std::atomic<bool> later_recorded{false}, producer_deferred{false};
            Weak<u32> deferred_owner;
            std::exception_ptr stop_failure;
            ctx._on_worker_wake = [&]
            {
                stop_wake_seen.store(true, std::memory_order_release);
                release_prefix.Open();
            };
            struct RestoreWakeHook
            {
                MockGraphicsContext &_context;
                ~RestoreWakeHook() { _context._on_worker_wake = {}; }
            } restore_hook{ctx};
            auto *prefix = CommandPool::Get().Alloc<CommandCustom>();
            prefix->_func = [&](RHICommandBuffer *native)
            {
                prefix_entered.Open();
                release_prefix.Wait();
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(821u);
            };
            ctx.PushGroup({prefix}, SubmitParams{"OrderedFlushStoppedPrefix"});
            std::jthread stop([&]
            {
                try
                {
                    prefix_entered.Wait();
                    auto owner = MakeRef<u32>(1u);
                    deferred_owner = owner;
                    auto *later = CommandPool::Get().Alloc<CommandCustom>();
                    later->_func = [&, owner = std::move(owner)](RHICommandBuffer *) { later_recorded.store(true, std::memory_order_release); };
                    try
                    {
                        ctx.PushGroup({later}, SubmitParams{"OrderedFlushStoppedLater"});
                    }
                    catch (const std::runtime_error &error)
                    {
                        if (std::string(error.what()).find("paused") == std::string::npos)
                            throw;
                        producer_deferred.store(true);
                    }
                    // Stop sets its epoch/flags before NotifyWorkerWake releases the gated recording.
                    ctx.SetMultiThreadRendering(false);
                }
                catch (...)
                {
                    stop_failure = std::current_exception();
                    release_prefix.Open();
                }
            });
            bool canceled = false;
            try
            {
                ctx.FlushPendingCommands();
            }
            catch (const std::runtime_error &error)
            {
                canceled = std::string(error.what()).find("cancel") != std::string::npos;
            }
            stop.join();
            if (stop_failure)
                std::rethrow_exception(stop_failure);
            const auto display_after = RenderingStates::DisplayData();
            Require(canceled && producer_deferred.load() && deferred_owner.expired() &&
                        stop_wake_seen.load(std::memory_order_acquire) && !later_recorded.load() &&
                        ctx.SnapshotSubmittedTokens().empty() && ctx.GetFenceValueCPU() == fence_before && ctx.GetFrameCount() == frame_before &&
                        ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u &&
                        display_after._frame_id == display_before._frame_id && display_after.CommandGroupCount == display_before.CommandGroupCount,
                    "Stop allowed the gated prefix/trailing work to submit or falsely completed the flush/frame");
        }
    }

    void TestCanceledPrefixFlushAfterStop(MockGraphicsContext &ctx)
    {
        for (const bool jobs_enabled : {false, true})
        {
            ctx.SetMultiThreadRendering(false);
            ctx.ResetObservations();
            ctx._graphics_jobs.store(jobs_enabled, std::memory_order_release);
            ctx._multi_thread.store(true, std::memory_order_release);
            ctx.SetMultiThreadRendering(true);
            const u64 frame_before = ctx.GetFrameCount();
            const u64 fence_before = ctx.GetFenceValueCPU();
            std::atomic<u32> canceled_callbacks{0u};
            auto canceled_owner = MakeRef<u32>(17u);
            Weak<u32> canceled_weak = canceled_owner;
            auto *canceled = CommandPool::Get().Alloc<CommandCustom>();
            canceled->_func = [canceled_owner, &canceled_callbacks](RHICommandBuffer *) { ++canceled_callbacks; };
            const u64 canceled_sequence = ctx.PushGroup({canceled}, SubmitParams{"StoppedUnexecutedPrefix"});
            canceled_owner.reset();
            // The legacy worker is waiting for its frame signal, so Stop must cancel this unexecuted ingress group.
            ctx.SetMultiThreadRendering(false);
            ctx._multi_thread.store(false, std::memory_order_release);
            Require(canceled_weak.expired() && canceled_callbacks.load() == 0u && ctx.SnapshotSubmittedTokens().empty(),
                    "Stop did not release canceled ingress ownership or executed its old callback");
            ctx.FlushPendingCommands();
            {
                auto pause = ctx.PauseSubmission();
            }
            Require(ctx._begin_frame_sync_count.load() == 0u && ctx._terminal_executed_count.load() == 0u &&
                        ctx._end_frame_hook_count.load() == 0u && ctx._notify_complete_count.load() == 0u &&
                        ctx.GetFrameCount() == frame_before && ctx.GetFenceValueCPU() == fence_before,
                    "An empty retired prefix fabricated execution, native submission or frame completion");

            // With no executable groups, the unsealed terminal lies beyond the acknowledged canceled prefix.
            ctx.BeginSubmissionFrame(ctx.ReserveSubmissionFrame());
            ctx.EndFrame();
            ctx.FlushPendingCommands();
            {
                auto pause = ctx.PauseSubmission();
            }
            Require(ctx.IsSubmissionFrameOpen() && !ctx.IsSubmissionFrameSealed() &&
                        ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u &&
                        ctx._notify_complete_count.load() == 0u && ctx.GetFrameCount() == frame_before &&
                        ctx.GetFenceValueCPU() == fence_before && canceled_callbacks.load() == 0u,
                    "Flushing an acknowledged prefix executed or aborted its later unsealed terminal");
            ctx.SealSubmissionFrame();
            ctx.WaitForSubmissionFrame();
            Require(ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u &&
                        ctx.GetFrameCount() == frame_before + 1u && canceled_callbacks.load() == 0u,
                    "The deferred empty-frame terminal did not complete exactly once after Seal");
            ctx.SetMultiThreadRendering(false);
            ctx.ResetObservations();
            const u64 recovery_frame_before = ctx.GetFrameCount();
            const u64 recovery_fence_before = ctx.GetFenceValueCPU();

            std::atomic<u32> fresh_callbacks{0u};
            auto *fresh = CommandPool::Get().Alloc<CommandCustom>();
            fresh->_func = [&fresh_callbacks](RHICommandBuffer *native)
            {
                ++fresh_callbacks;
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(841u);
            };
            const u64 fresh_sequence = ctx.PushGroup({fresh}, SubmitParams{"FreshPrefixAfterStop"});
            Require(fresh_sequence > canceled_sequence, "Stop reused canceled submission sequence identity");
            ctx.FlushPendingCommands();
            Require(fresh_callbacks.load() == 1u && canceled_callbacks.load() == 0u &&
                        (ctx.SnapshotSubmittedTokens() == Vector<u64>{841u}) && ctx.GetFenceValueCPU() > recovery_fence_before &&
                        ctx.GetFrameCount() == recovery_frame_before && ctx._terminal_executed_count.load() == 0u,
                    "A fresh pending group was skipped as retired, duplicated, or completed the frame during prefix flush");
            ctx.EndFrame();
            Require(fresh_callbacks.load() == 1u && canceled_callbacks.load() == 0u &&
                        ctx._terminal_executed_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u &&
                        ctx.GetFrameCount() == recovery_frame_before + 1u,
                    "Recovery terminal failed after an acknowledged canceled prefix");
        }
    }

    void TestOwnerTerminalFallback()
    {
        MockGraphicsContext ctx;
        ctx._graphics_jobs.store(true, std::memory_order_release);
        ctx._multi_thread.store(true, std::memory_order_release);
        ctx.SetMultiThreadRendering(true);
        const auto owner_thread = std::this_thread::get_id();
        const char *defer = std::getenv("AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL");
        const bool deferred = defer != nullptr && defer[0] == '1' && defer[1] == '\0';
        constexpr u32 kFramePairs = 64u;
        for (u32 pair = 0u; pair < kFramePairs; ++pair)
        {
            ctx.ResetObservations();
            FlushGate next_frame_gate;
            std::atomic<bool> next_entered{false};
            std::atomic<u32> owner_callbacks{0u}, wrong_thread_callbacks{0u};
            const u64 backend_before = ctx.GetFrameCount();
            const u64 owner_token = 19000u + pair * 2u, next_token = owner_token + 1u;
            try
            {
                const u64 owner_id = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(owner_id);
                auto completion = MakeRef<FrameSubmissionCompletion>(FrameTicket{});
                auto *owner_callback = CommandPool::Get().Alloc<CommandCustom>();
                owner_callback->_func = [&](RHICommandBuffer *native)
                {
                    ++owner_callbacks;
                    if (std::this_thread::get_id() != owner_thread)
                        ++wrong_thread_callbacks;
                    static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(owner_token);
                };
                auto *owner_terminal = CommandPool::Get().Alloc<CommandEndFrame>();
                owner_terminal->_frame_completion = completion;
                SubmitParams owner_params{"OwnerThreadTerminal", true};
                owner_params._frame_completion = completion;
                owner_params._requires_owner_thread = true;
                ctx.PushGroup({owner_callback, owner_terminal}, std::move(owner_params));
                ctx.SealSubmissionFrame();
                // Admit immediately, before waiting on the older async worker's notification mailbox.
                const u64 next_id = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(next_id);
                Require(next_id == owner_id + 1u && completion->_cpu_completed.load(std::memory_order_acquire) &&
                            completion->_submitted_fence.load() != 0u && owner_callbacks.load() == 1u && wrong_thread_callbacks.load() == 0u,
                        "Owner terminal did not execute once on Main and publish its mock actual-fence CPU completion");
                ctx.WaitForFrameComplete();
                auto *next_callback = CommandPool::Get().Alloc<CommandCustom>();
                next_callback->_func = [&](RHICommandBuffer *native)
                {
                    next_entered.store(true, std::memory_order_release);
                    next_frame_gate.Wait();
                    static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(next_token);
                };
                ctx.PushGroup({next_callback}, SubmitParams{"OwnerFallbackNextFrameReader"});
                if (!deferred)
                {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (!next_entered.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                        std::this_thread::yield();
                }
                Require((deferred || next_entered.load()) && ctx.IsSubmissionFrameOpen() && !ctx.IsSubmissionFrameSealed() &&
                            ctx._notify_complete_count.load() == 1u && ctx._end_frame_hook_count.load() == 1u &&
                            ctx._terminal_executed_count.load() == 1u && ctx.GetFrameCount() == backend_before + 1u,
                        "An older async worker completed or reset the newly admitted frame after owner fallback");
                next_frame_gate.Open();
                auto next_completion = MakeRef<FrameSubmissionCompletion>(FrameTicket{});
                auto *next_terminal = CommandPool::Get().Alloc<CommandEndFrame>();
                next_terminal->_frame_completion = next_completion;
                SubmitParams next_params{"OrdinaryTerminalAfterOwnerFallback", true};
                next_params._frame_completion = next_completion;
                ctx.PushGroup({next_terminal}, std::move(next_params));
                ctx.SealSubmissionFrame();
                ctx.WaitForFrameComplete();
                ctx.WaitForSubmissionFrame();
                Require(owner_callbacks.load() == 1u && wrong_thread_callbacks.load() == 0u && next_entered.load() &&
                            next_completion->_cpu_completed.load(std::memory_order_acquire) && ctx._notify_complete_count.load() == 2u &&
                            ctx._terminal_executed_count.load() == 2u && ctx._end_frame_hook_count.load() == 2u &&
                            ctx._begin_frame_sync_count.load() == 2u && ctx.GetFrameCount() == backend_before + 2u &&
                            (ctx.SnapshotSubmittedTokens() == Vector<u64>{owner_token, next_token}) &&
                            (ctx.SnapshotBegunFrameIds() == Vector<u64>{owner_id, next_id}),
                        "Owner fallback duplicated callback/CPU completion, lost the next frame, or reordered its payload");
            }
            catch (...)
            {
                next_frame_gate.Open();
                ctx.SetMultiThreadRendering(false);
                throw;
            }
        }
        ctx.SetMultiThreadRendering(false);
    }
    template<typename predicate_t>
    SubmissionProtocolSnapshot WaitForProtocol(MockGraphicsContext &ctx, predicate_t &&predicate, const char *message)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;)
        {
            auto snapshot = ctx.CaptureSubmissionProtocolSnapshot();
            if (predicate(snapshot))
                return snapshot;
            Require(std::chrono::steady_clock::now() < deadline, message);
            std::this_thread::yield();
        }
    }

    template<typename action_t>
    void RequireRejected(action_t &&action, const char *message)
    {
        bool rejected = false;
        try
        {
            action();
        }
        catch (const std::exception &)
        {
            rejected = true;
        }
        Require(rejected, message);
    }

    void ReportProtocolHelperFailure(const char *name, const std::exception_ptr &failure)
    {
        try
        {
            std::rethrow_exception(failure);
        }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL M4 helper " << name << ": " << error.what() << std::endl;
        }
        catch (...)
        {
            std::cerr << "FAIL M4 helper " << name << ": unknown exception" << std::endl;
        }
    }
    struct ProtocolCaseTrace
    {
        inline static std::atomic<bool> s_cleanup_failed{false};
        String _name;
        int _exceptions = std::uncaught_exceptions();
        explicit ProtocolCaseTrace(String name) : _name(std::move(name))
        {
            std::cout << "BEGIN M4 " << _name << std::endl;
        }
        ~ProtocolCaseTrace()
        {
            const bool passed = std::uncaught_exceptions() == _exceptions && !s_cleanup_failed.load();
            std::cout << (passed ? "PASS M4 " : "FAIL M4 ") << _name << std::endl;
        }
    };
    // Declare gates, helper captures and default jthreads first: unwind must abort before joining helpers or destroying their state.
    struct ProtocolCleanup
    {
        MockGraphicsContext &_context;
        Vector<FlushGate *> _gates;
        ~ProtocolCleanup()
        {
            for (auto *gate : _gates)
                gate->Open();
            try
            {
                _context.AbortForTest();
            }
            catch (...)
            {
                ProtocolCaseTrace::s_cleanup_failed.store(true);
                std::cerr << "FAIL M4 fixture cleanup: Worker Stop raised an exception" << std::endl;
            }
        }
    };

    struct ProtocolWakeHookReset
    {
        MockGraphicsContext &_context;
        ~ProtocolWakeHookReset() { _context._on_worker_wake = {}; }
    };
    struct ProtocolCompletionHookReset
    {
        MockGraphicsContext &_context;
        ~ProtocolCompletionHookReset() { _context._on_worker_complete = {}; }
    };
    void RequireProtocolIdle(MockGraphicsContext &ctx)
    {
        const auto snapshot = ctx.CaptureSubmissionProtocolSnapshot();
        Require(snapshot._reserved_frames == 0u && snapshot._admitted_frames == 0u && snapshot._ordinary_groups == 0u &&
                    snapshot._prelude_groups == 0u && snapshot._terminal_groups == 0u && !ctx.HasOutstandingSubmissionFrames(),
                "Protocol completion/cancellation leaked frame, ordinary, Prelude or terminal credit");
    }

    void StartCapTwoMock(MockGraphicsContext &ctx, bool jobs_enabled = true)
    {
        ctx.ResetObservations();
        ctx._graphics_jobs.store(jobs_enabled);
        ctx._multi_thread.store(true);
        ctx.SetMultiThreadRendering(true);
        ctx.SetSubmissionFrameCapacity(2u);
        Require(ctx.SubmissionFrameCapacity() == 2u && ctx.CaptureSubmissionProtocolSnapshot()._frame_capacity == 2u,
                "Isolated async mock did not configure exactly two CPU frame credits");
    }

    void TestBoundedFrameOrderAndTelemetry()
    {
        for (const bool jobs_enabled : {false, true})
        {
            ProtocolCaseTrace trace{jobs_enabled ? "cap2 frame order/telemetry jobs-on" : "cap2 frame order/telemetry jobs-off"};
            MockGraphicsContext ctx;
            FlushGate first_entered, first_release, second_entered, second_release;
            ProtocolCleanup cleanup{ctx, {&first_release, &second_release}};
            ctx._frame_count.store(901u);
            StartCapTwoMock(ctx, jobs_enabled);
            const u64 first = ctx.ReserveSubmissionFrame();
            ctx.BeginSubmissionFrame(first);
            auto *first_body = CommandPool::Get().Alloc<CommandCustom>();
            first_body->_func = [&](RHICommandBuffer *native)
            {
                first_entered.Open();
                first_release.Wait();
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(101u);
            };
            ctx.PushGroup({first_body}, SubmitParams{"M4 first delayed reader"});
            first_entered.Wait();
            RenderingStates::FrontendData(first).CpuRenderRecordingTimeMs = 111.0f;
            auto first_completion = ctx.PushTerminalForTest();
            ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 next Prelude before Seal"});
            RequireRejected([&] { auto pause = ctx.PauseSubmission(); }, "Public Pause accepted a future suffix beyond an unsealed terminal");
            ctx.SealSubmissionFrame();
            const u64 second = ctx.ReserveSubmissionFrame();
            ctx.BeginSubmissionFrame(second);
            auto *second_body = CommandPool::Get().Alloc<CommandCustom>();
            second_body->_func = [&](RHICommandBuffer *native)
            {
                second_entered.Open();
                second_release.Wait();
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(201u);
            };
            ctx.PushGroup({second_body}, SubmitParams{"M4 second delayed reader"});
            ctx.PushGroup({MakeTokenCmd(202u)}, SubmitParams{"M4 second distinct group"});
            RenderingStates::FrontendData(second).CpuRenderRecordingTimeMs = 222.0f;
            auto second_completion = ctx.PushTerminalForTest();
            ctx.SealSubmissionFrame();
            const auto queued = ctx.CaptureSubmissionProtocolSnapshot();
            Require(first == 0u && second == 1u && queued._admitted_frames == 2u && queued._reserved_frames == 0u &&
                        queued._consumer_frame_id == first && ctx.SnapshotBegunFrameIds() == Vector<u64>{first} &&
                        ctx._terminal_executed_count.load() == 0u && ctx.SnapshotSubmittedTokens().empty(),
                    "Next producer overwrote the consumer, consumed a third credit, or crossed the first terminal");
            first_release.Open();
            ctx.WaitForSubmissionFrame(first);
            second_entered.Wait();
            Require(first_completion->_cpu_completed.load() && !second_completion->_cpu_completed.load() &&
                        ctx._terminal_executed_count.load() == 1u && ctx.IsSubmissionFrameAdmitted(second),
                    "Exact first-frame wait also waited/completed the second frame or returned before CPU publication");
            second_release.Open();
            ctx.WaitForSubmissionFrame(second);
            WaitForProtocol(ctx, [&](const auto &) { return ctx._notify_complete_count.load() == 2u; }, "Missing per-frame completion hooks");
            RequireProtocolIdle(ctx);
            const auto stats = ctx.SnapshotCompletedStats();
            Require(stats.size() == 2u && stats[0]._frame_id == first && stats[1]._frame_id == second &&
                        stats[0].CommandGroupCount == 2u && stats[1].CommandGroupCount == 4u &&
                        stats[0].CpuRenderRecordingTimeMs == 111.0f && stats[1].CpuRenderRecordingTimeMs == 222.0f &&
                        first_completion->_submitted_fence.load() > 0u &&
                        second_completion->_submitted_fence.load() > first_completion->_submitted_fence.load() && ctx.GetFrameCount() == 903u,
                    "Per-frame telemetry, source IDs or exact mock terminal fences were mixed across producers");
            Require(ctx.SnapshotSubmittedTokens() == Vector<u64>{101u, MockGraphicsContext::_upload_token, 201u, 202u} &&
                        ctx.SnapshotSubmittedFrameIds() == Vector<u64>{first, first, second, second, second, second} &&
                        ctx.SnapshotFrameSubmissionIndices() == Vector<u32>{1u, 2u, 1u, 2u, 3u, 4u},
                    "Adopted Prelude/order/frame-local submission indices differ from the two-frame protocol");
            for (const auto &commands : ctx.SnapshotCreatedCommandBuffers())
            {
                for (u64 frame_id : commands->_frame_ids)
                    Require(frame_id == commands->_frame_ids.front(), "A RecordingBatch crossed a frame boundary");
            }
        }
    }

    void TestExactFrameOutcomesAndReservation()
    {
        ProtocolCaseTrace trace{"exact frame outcomes and reservation"};
        MockGraphicsContext ctx;
        FlushGate entered, release;
        ProtocolCleanup cleanup{ctx, {&release}};
        StartCapTwoMock(ctx);
        ctx.BeginSubmissionFrame(7u);
        ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame(7u);
        RequireRejected([&] { ctx.WaitForSubmissionFrame(6u); }, "Unknown lower ID was inferred successful from the watermark");
        RequireRejected([&] { ctx.WaitForSubmissionFrame(kInvalidRenderingFrameId); }, "Invalid frame ID was accepted by exact wait");
        RequireRejected([&] { ctx.BeginSubmissionFrame(7u); }, "Completed source ID was accepted for a second admission");
        const u64 canceled = ctx.ReserveSubmissionFrame();
        ctx.CancelSubmissionFrameReservation(canceled + 1u);
        Require(ctx.HasProducingFrame() && ctx.GetProducingFrameId() == canceled, "Wrong-ID reservation cancel changed the live producer");
        const auto reserved = ctx.CaptureSubmissionProtocolSnapshot();
        Require(reserved._reserved_frames == 1u && reserved._admitted_frames == 0u && !ctx.HasOutstandingSubmissionFrames(),
                "Reservation became consumable before Begin");
        ctx.DrainSubmissionFrames();
        ctx.CancelSubmissionFrameReservation(canceled);
        Require(!ctx.HasProducingFrame(), "Canceled reservation retained Main producer ownership");
        RequireRejected([&] { ctx.WaitForSubmissionFrame(canceled); }, "Canceled reservation reported successful CPU completion");
        ctx.BeginSubmissionFrame(canceled + 3u);
        const u64 active = canceled + 3u;
        auto *body = CommandPool::Get().Alloc<CommandCustom>();
        body->_func = [&](RHICommandBuffer *) { entered.Open(); release.Wait(); };
        ctx.PushGroup({body}, SubmitParams{"M4 exact wait delayed frame"});
        entered.Wait();
        ctx.PushTerminalForTest();
        RequireRejected([&] { ctx.SealFrameForTest(active - 1u); }, "Wrong source ID sealed a different current producer");
        RequireRejected([&] { ctx.WaitForSubmissionFrame(active); }, "Main waited for its own unsealed frame");
        RequireRejected([&] { ctx.DrainSubmissionFrames(); }, "Drain silently sealed or accepted an unsealed target");
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame(7u);
        RequireRejected([&] { ctx.WaitForSubmissionFrame(canceled + 1u); }, "Skipped ID became successful after later admission");
        RequireRejected([&] { ctx.WaitForSubmissionFrame(active + 1u); }, "Future ID was accepted by exact wait");
        release.Open();
        ctx.WaitForSubmissionFrame(active);
        ctx.WaitForSubmissionFrame(7u);
        RequireRejected([&] { ctx.WaitForSubmissionFrame(canceled); }, "Success watermark hid an earlier canceled outcome");
        RequireProtocolIdle(ctx);
    }

    void TestBoundedFrameCredit()
    {
        ProtocolCaseTrace trace{"two-frame credit"};
        MockGraphicsContext ctx;
        FlushGate first_entered, first_release, second_release;
        std::exception_ptr helper_failure, owner_failure;
        std::atomic<bool> credit_wait_observed{false};
        std::jthread release_credit;
        ProtocolCleanup cleanup{ctx, {&first_release, &second_release}};
        StartCapTwoMock(ctx);
        const u64 first = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(first);
        auto *body = CommandPool::Get().Alloc<CommandCustom>();
        body->_func = [&](RHICommandBuffer *) { first_entered.Open(); first_release.Wait(); };
        ctx.PushGroup({body}, SubmitParams{"M4 frame-credit head"});
        first_entered.Wait();
        auto first_completion = ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        const u64 second = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(second);
        auto *next = CommandPool::Get().Alloc<CommandCustom>();
        next->_func = [&](RHICommandBuffer *) { second_release.Wait(); };
        ctx.PushGroup({next}, SubmitParams{"M4 frame-credit successor"});
        auto second_completion = ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        release_credit = std::jthread([&, first_completion]
        {
            try
            {
                const auto snapshot = WaitForProtocol(ctx, [](const auto &state) { return state._waiting_frame_credit > 0u; },
                                                      "Third admission did not wait for frame credit");
                Require(snapshot._admitted_frames == 2u && snapshot._reserved_frames == 0u && !first_completion->_cpu_completed.load(),
                        "CPU credit was returned before the head completed");
                credit_wait_observed.store(true);
            }
            catch (...)
            {
                helper_failure = std::current_exception();
                ReportProtocolHelperFailure("two-frame credit", helper_failure);
                first_release.Open();
                second_release.Open();
                try
                {
                    ctx.AbortForTest();
                }
                catch (...)
                {
                    ProtocolCaseTrace::s_cleanup_failed.store(true);
                }
            }
            first_release.Open();
        });
        u64 third = kInvalidRenderingFrameId;
        try
        {
            third = ctx.ReserveSubmissionFrame();
        }
        catch (...)
        {
            owner_failure = std::current_exception();
        }
        release_credit.join();
        if (helper_failure)
            std::rethrow_exception(helper_failure);
        if (owner_failure)
            std::rethrow_exception(owner_failure);
        const auto admitted = ctx.CaptureSubmissionProtocolSnapshot();
        Require(credit_wait_observed.load() && first_completion->_cpu_completed.load() && !second_completion->_cpu_completed.load() &&
                    third > second && admitted._reserved_frames == 1u && admitted._admitted_frames == 1u,
                "Frame credit did not cover producing/sealed/consuming ownership exactly");
        ctx.CancelSubmissionFrameReservation(third);
        second_release.Open();
        ctx.WaitForSubmissionFrame(second);
        RequireRejected([&] { ctx.WaitForSubmissionFrame(third); }, "Canceled third reservation was completed implicitly");
        RequireProtocolIdle(ctx);
    }
    void TestBoundedGroupHighLowWatermarks()
    {
        ProtocolCaseTrace trace{"ordinary high256 low128 watermarks"};
        MockGraphicsContext ctx;
        FlushGate first_entered, first_release, low_entered, low_release;
        bool background_rejected = false;
        std::exception_ptr background_failure, helper_failure, owner_failure;
        std::atomic<bool> admitted{false}, high_seen{false}, low_seen{false};
        std::jthread background, release_credit;
        ProtocolCleanup cleanup{ctx, {&first_release, &low_release}};
        StartCapTwoMock(ctx);
        const u64 frame_id = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(frame_id);
        for (u32 index = 0u; index < 256u; ++index)
        {
            auto *command = CommandPool::Get().Alloc<CommandCustom>();
            command->_func = [&, index](RHICommandBuffer *native)
            {
                if (index == 0u)
                {
                    first_entered.Open();
                    first_release.Wait();
                }
                if (index == 127u)
                {
                    low_entered.Open();
                    low_release.Wait();
                }
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(index + 1u);
            };
            ctx.PushGroup({command}, SubmitParams{"M4 bounded ordinary group"});
        }
        first_entered.Wait();
        Require(ctx.CaptureSubmissionProtocolSnapshot()._ordinary_groups == 256u, "Ordinary credit retired at ingress pop rather than submit");
        auto owned = MakeRef<u32>(1u);
        Weak<u32> weak = owned;
        auto *overflow = CommandPool::Get().Alloc<CommandCustom>();
        overflow->_func = [owner = std::move(owned)](RHICommandBuffer *) {};
        background = std::jthread([&, overflow]
        {
            try
            {
                ctx.PushGroup({overflow}, SubmitParams{"M4 background overflow"});
            }
            catch (const std::overflow_error &)
            {
                background_rejected = true;
            }
            catch (...)
            {
                background_failure = std::current_exception();
            }
        });
        background.join();
        if (background_failure)
            std::rethrow_exception(background_failure);
        Require(background_rejected && weak.expired(), "Background credit overflow blocked or retained rejected payload ownership");
        release_credit = std::jthread([&]
        {
            try
            {
                WaitForProtocol(ctx, [](const auto &state) { return state._waiting_group_credit == 1u; },
                                "Main did not block at the 256 ordinary-group high watermark");
                high_seen.store(true);
                first_release.Open();
                low_entered.Wait();
                // Record-job entry can run ahead of previously submitted/acknowledged batches. Wait for the actual ordered prefix.
                const auto before_low = WaitForProtocol(ctx, [&](const auto &snapshot)
                {
                    return snapshot._ordinary_groups <= 129u || snapshot._waiting_group_credit != 1u || admitted.load();
                }, "Blocked low-water recording job prevented the preceding submitted prefix from retiring");
                const String detail = "Main producer resumed above low128: ordinary=" + std::to_string(before_low._ordinary_groups) +
                    " waiters=" + std::to_string(before_low._waiting_group_credit) + " admitted=" + std::to_string(admitted.load());
                Require(before_low._ordinary_groups == 129u && before_low._waiting_group_credit == 1u && !admitted.load(), detail.c_str());
                low_seen.store(true);
            }
            catch (...)
            {
                helper_failure = std::current_exception();
                ReportProtocolHelperFailure("ordinary high/low watermarks", helper_failure);
                first_release.Open();
                low_release.Open();
                try
                {
                    ctx.AbortForTest();
                }
                catch (...)
                {
                    ProtocolCaseTrace::s_cleanup_failed.store(true);
                }
            }
            first_release.Open();
            low_release.Open();
        });
        try
        {
            ctx.PushGroup({MakeTokenCmd(257u)}, SubmitParams{"M4 producer resumes at low watermark"});
            admitted.store(true);
        }
        catch (...)
        {
            owner_failure = std::current_exception();
        }
        release_credit.join();
        if (helper_failure)
            std::rethrow_exception(helper_failure);
        if (owner_failure)
            std::rethrow_exception(owner_failure);
        Require(high_seen.load() && low_seen.load(), "High/low watermark waits were not independently observed");
        ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame(frame_id);
        RequireProtocolIdle(ctx);
        const auto tokens = ctx.SnapshotSubmittedTokens();
        Require(tokens.size() == 257u, "Backpressure lost or duplicated an ordinary group");
        for (u32 index = 0u; index < tokens.size(); ++index)
            Require(tokens[index] == index + 1u, "Backpressure changed admitted group order");
    }

    void TestBoundedPreludeAllowance()
    {
        ProtocolCaseTrace trace{"Prelude4096 adoption and strict identity"};
        MockGraphicsContext ctx;
        FlushGate entered, release;
        ProtocolCleanup cleanup{ctx, {&release}};
        StartCapTwoMock(ctx);
        const u64 first = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(first);
        auto *body = CommandPool::Get().Alloc<CommandCustom>();
        body->_func = [&](RHICommandBuffer *native)
        {
            entered.Open();
            release.Wait();
            static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(301u);
        };
        ctx.PushGroup({body}, SubmitParams{"M4 Prelude head gate"});
        entered.Wait();
        ctx.PushTerminalForTest();
        RequireRejected([&] { ctx.PushGroup({MakeTokenCmd(999u)}, SubmitParams{"M4 illegal Custom Prelude"}); },
                        "Arbitrary Custom callback escaped into the resource Prelude suffix");
        RequireRejected([&] { ctx.EndFrame(); }, "A producer admitted a second terminal");
        SubmitParams stale{"M4 stale upload identity"};
        stale._frame_id = first;
        RequireRejected([&] { ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, std::move(stale)); },
                        "Explicit old source ID was silently normalized into next-frame Prelude");
        for (u32 index = 0u; index < 4096u; ++index)
            ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 bounded Prelude"});
        Require(ctx.CaptureSubmissionProtocolSnapshot()._prelude_groups == 4096u, "Prelude allowance did not retain all unsubmitted groups");
        RequireRejected([&] { ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 Prelude overflow"}); },
                        "Full unbound Prelude allowance blocked Main or admitted an extra group");
        ctx.SealSubmissionFrame();
        const u64 second = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(second);
        Require(ctx.CaptureSubmissionProtocolSnapshot()._prelude_groups == 4096u,
                "Prelude adoption reset credit and allowed unbounded growth across frames");
        SubmitParams wrong{"M4 wrong current source"};
        wrong._frame_id = first;
        RequireRejected([&] { ctx.PushGroup({MakeTokenCmd(999u)}, std::move(wrong)); }, "Wrong-ticket normal group was attached to current producer");
        auto second_completion = ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        RequireRejected([&] { ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 adopted Prelude overflow"}); },
                        "Adopted plus unbound Prelude exceeded the total fixed allowance");
        Require(ctx.CaptureSubmissionProtocolSnapshot()._terminal_groups == 2u,
                "Full Prelude allowance prevented the bypass terminal or Seal");
        release.Open();
        ctx.WaitForSubmissionFrame(second);
        Require(second_completion->_cpu_completed.load(), "A Prelude exceeding ordinary high watermark prevented next-frame progress");
        RequireProtocolIdle(ctx);
        const auto tokens = ctx.SnapshotSubmittedTokens();
        Require(tokens.size() == 4097u && tokens.front() == 301u, "Prelude overflow or adoption lost/duplicated packets");
        for (size_t index = 1u; index < tokens.size(); ++index)
            Require(tokens[index] == MockGraphicsContext::_upload_token, "Rejected command executed or Prelude order was corrupted");
        const u64 backend_before = ctx.GetFrameCount();
        const u32 terminals_before = ctx._terminal_executed_count.load();
        ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 standalone resource-only flush"});
        ctx.FlushPendingCommands();
        RequireProtocolIdle(ctx);
        Require(ctx.GetFrameCount() == backend_before && ctx._terminal_executed_count.load() == terminals_before &&
                    ctx.SnapshotSubmittedTokens().size() == 4098u, "Standalone resource flush fabricated a render-frame completion");
    }

    void TestBoundedPauseAcrossFrames()
    {
        ProtocolCaseTrace trace{"cross-frame Pause cutoff and nesting"};
        MockGraphicsContext ctx;
        FlushGate entered, release;
        std::exception_ptr helper_failure, owner_failure;
        std::jthread release_pause;
        ProtocolCleanup cleanup{ctx, {&release}};
        StartCapTwoMock(ctx);
        const u64 first = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(first);
        auto *body = CommandPool::Get().Alloc<CommandCustom>();
        body->_func = [&](RHICommandBuffer *native)
        {
            entered.Open();
            release.Wait();
            static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(401u);
        };
        ctx.PushGroup({body}, SubmitParams{"M4 Pause older head"});
        entered.Wait();
        auto first_completion = ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        const u64 second = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(second);
        ctx.PushGroup({MakeTokenCmd(402u)}, SubmitParams{"M4 Pause current prefix"});
        auto second_completion = ctx.PushTerminalForTest();
        release_pause = std::jthread([&]
        {
            try
            {
                WaitForProtocol(ctx, [](const auto &state) { return state._pause_requested; }, "Cross-frame Pause did not request a fixed cutoff");
            }
            catch (...)
            {
                helper_failure = std::current_exception();
                ReportProtocolHelperFailure("cross-frame Pause", helper_failure);
                release.Open();
                try
                {
                    ctx.AbortForTest();
                }
                catch (...)
                {
                    ProtocolCaseTrace::s_cleanup_failed.store(true);
                }
            }
            release.Open();
        });
        try
        {
            auto pause = ctx.PauseSubmission();
            release_pause.join();
            if (helper_failure)
                std::rethrow_exception(helper_failure);
            const auto paused = ctx.CaptureSubmissionProtocolSnapshot();
            Require(paused._paused && paused._admitted_frames == 1u && first_completion->_cpu_completed.load() &&
                        !second_completion->_cpu_completed.load() && ctx._terminal_executed_count.load() == 1u &&
                        ctx.SnapshotSubmittedTokens() == Vector<u64>{401u, 402u},
                    "Pause failed to complete the old terminal and drain only the current legal prefix");
            ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 deferred future Prelude while paused"});
            {
                auto nested = ctx.PauseSubmission();
                ctx.FlushPendingCommands();
                Require(ctx.SnapshotSubmittedTokens() == Vector<u64>{401u, 402u}, "Nested Pause expanded its captured cutoff");
            }
            Require(ctx.CaptureSubmissionProtocolSnapshot()._paused && !second_completion->_cpu_completed.load(),
                    "Nested Resume completed the outer pause or unsealed frame");
        }
        catch (...)
        {
            owner_failure = std::current_exception();
        }
        if (release_pause.joinable())
            release_pause.join();
        if (helper_failure)
            std::rethrow_exception(helper_failure);
        if (owner_failure)
            std::rethrow_exception(owner_failure);
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame(second);
        const u64 third = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(third);
        ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        ctx.DrainSubmissionFrames();
        RequireProtocolIdle(ctx);
        Require(ctx.SnapshotSubmittedTokens() == Vector<u64>{401u, 402u, MockGraphicsContext::_upload_token} &&
                    ctx.SnapshotBegunFrameIds() == Vector<u64>{first, second, third} && ctx._terminal_executed_count.load() == 3u,
                "Pause/resume lost adopted work, repeated Begin, or completed the wrong terminal");
    }

    void TestBoundedFailureAndStopWaiters()
    {
        for (const bool stop_requested : {false, true})
        {
            for (u32 wait_kind = 0u; wait_kind < 3u; ++wait_kind)
            {
                constexpr std::array<const char *, 3u> kWaitNames{"frame-credit", "group-credit", "pause"};
                ProtocolCaseTrace trace{String(stop_requested ? "Stop " : "failure ") + kWaitNames[wait_kind] + " waiters/restart"};
                MockGraphicsContext ctx;
                FlushGate entered, release;
                ProtocolWakeHookReset reset_hook{ctx};
                std::atomic<u32> failed_waiters{0u};
                std::exception_ptr helper_failure;
                std::jthread first_waiter, second_waiter, cancel;
                ProtocolCleanup cleanup{ctx, {&release}};
                StartCapTwoMock(ctx);
                const u64 successful = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(successful);
                ctx.PushTerminalForTest();
                ctx.SealSubmissionFrame();
                ctx.WaitForSubmissionFrame(successful);
                const u64 first = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(first);
                ctx.PushGroup({MakeTokenCmd(801u)}, SubmitParams{"M4 successful prefix before abort"});
                auto *blocked = CommandPool::Get().Alloc<CommandCustom>();
                blocked->_func = [&](RHICommandBuffer *native)
                {
                    entered.Open();
                    release.Wait();
                    if (!stop_requested)
                        throw std::runtime_error("M4 injected recording failure");
                    static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(802u);
                };
                ctx.PushGroup({blocked}, SubmitParams{"M4 failing/stopped reader"});
                entered.Wait();
                Require(ctx.WaitForSubmittedCount(1u, std::chrono::seconds(5)), "Successful prefix was not submitted before failure");
                const u64 prefix_fence = ctx.GetFenceValueCPU();
                auto first_completion = ctx.PushTerminalForTest();
                ctx.SealSubmissionFrame();
                const u64 second = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(second);
                auto owned = MakeRef<u32>(1u);
                Weak<u32> weak = owned;
                auto later_recorded = MakeRef<std::atomic<u32>>(0u);
                auto *later = CommandPool::Get().Alloc<CommandCustom>();
                later->_func = [owner = std::move(owned), later_recorded](RHICommandBuffer *) { ++*later_recorded; };
                ctx.PushGroup({later}, SubmitParams{"M4 trailing owned group"});
                Ref<FrameSubmissionCompletion> second_completion;
                if (wait_kind == 0u)
                {
                    second_completion = ctx.PushTerminalForTest();
                    ctx.SealSubmissionFrame();
                }
                if (wait_kind == 1u)
                {
                    for (u32 index = 1u; index < 256u; ++index)
                        ctx.PushGroup({MakeTokenCmd(900u + index)}, SubmitParams{"M4 full successor ordinary credit"});
                }
                first_waiter = std::jthread([&, first]
                {
                    try
                    {
                        ctx.WaitForSubmissionFrame(first);
                    }
                    catch (const std::exception &)
                    {
                        ++failed_waiters;
                    }
                });
                second_waiter = std::jthread([&, second]
                {
                    try
                    {
                        ctx.WaitForSubmissionFrame(second);
                    }
                    catch (const std::exception &)
                    {
                        ++failed_waiters;
                    }
                });
                if (stop_requested)
                    ctx._on_worker_wake = [&] { release.Open(); };
                cancel = std::jthread([&]
                {
                    try
                    {
                        WaitForProtocol(ctx, [&](const auto &snapshot)
                        {
                            return wait_kind == 0u ? snapshot._waiting_frame_credit > 0u :
                                wait_kind == 1u ? snapshot._waiting_group_credit > 0u : snapshot._pause_requested;
                        }, "Failure/Stop fixture did not reach its actual protocol waiter");
                        if (stop_requested)
                            ctx.AbortForTest();
                    }
                    catch (...)
                    {
                        helper_failure = std::current_exception();
                        ReportProtocolHelperFailure(kWaitNames[wait_kind], helper_failure);
                        release.Open();
                        try
                        {
                            ctx.AbortForTest();
                        }
                        catch (...)
                        {
                            ProtocolCaseTrace::s_cleanup_failed.store(true);
                        }
                    }
                    release.Open();
                });
                bool owner_wait_failed = false;
                try
                {
                    if (wait_kind == 0u)
                    {
                        const u64 unexpected = ctx.ReserveSubmissionFrame();
                        ctx.CancelSubmissionFrameReservation(unexpected);
                    }
                    else if (wait_kind == 1u)
                    {
                        ctx.PushGroup({MakeTokenCmd(999u)}, SubmitParams{"M4 blocked Main group"});
                    }
                    else
                    {
                        auto pause = ctx.PauseSubmission();
                    }
                }
                catch (const std::exception &)
                {
                    owner_wait_failed = true;
                }
                cancel.join();
                first_waiter.join();
                second_waiter.join();
                ctx._on_worker_wake = {};
                if (helper_failure)
                    std::rethrow_exception(helper_failure);
                const auto error_delivered = ctx.CaptureSubmissionProtocolSnapshot();
                std::cout << "OBS M4 " << (stop_requested ? "Stop " : "failure ") << kWaitNames[wait_kind]
                          << " phase=error-delivered owner_failed=" << owner_wait_failed << " failed_waiters=" << failed_waiters.load()
                          << " weak_owners=" << weak.use_count() << " abort_hooks=" << ctx._abort_count.load()
                          << " ordinary=" << error_delivered._ordinary_groups << " prelude=" << error_delivered._prelude_groups
                          << " admitted=" << error_delivered._admitted_frames << std::endl;
                // Error delivery wakes immediately; only this hook follows canceled owners' destruction and slot-failure publication.
                WaitForProtocol(ctx, [&](const auto &) { return ctx._abort_count.load(std::memory_order_acquire) > 0u; },
                                "Failure outcome was delivered but canceled-owner cleanup never reached its abort hook");
                const auto retired = ctx.CaptureSubmissionProtocolSnapshot();
                const auto begun = ctx.SnapshotBegunFrameIds(), tokens = ctx.SnapshotSubmittedTokens();
                std::ostringstream detail;
                detail << "Failure/Stop outcome mismatch: owner_failed=" << owner_wait_failed << " waiters=" << failed_waiters.load()
                       << " later_recorded=" << later_recorded->load() << " weak_owners=" << weak.use_count()
                       << " first_cpu=" << first_completion->_cpu_completed.load() << " first_fence=" << first_completion->_submitted_fence.load()
                       << " second_present=" << bool(second_completion)
                       << " second_cpu=" << (second_completion ? second_completion->_cpu_completed.load() : false)
                       << " second_fence=" << (second_completion ? second_completion->_submitted_fence.load() : 0u)
                       << " actual_fence=" << ctx.GetFenceValueCPU() << " prefix_fence=" << prefix_fence
                       << " terminals=" << ctx._terminal_executed_count.load() << " abort_hooks=" << ctx._abort_count.load()
                       << " ordinary=" << retired._ordinary_groups << " prelude=" << retired._prelude_groups
                       << " terminal_groups=" << retired._terminal_groups << " admitted=" << retired._admitted_frames
                       << " reserved=" << retired._reserved_frames << " begun=";
                for (u64 id : begun)
                    detail << id << ',';
                detail << " tokens=";
                for (u64 token : tokens)
                    detail << token << ',';
                Require(owner_wait_failed && failed_waiters.load() == 2u && later_recorded->load() == 0u && weak.expired() &&
                            retired._ordinary_groups == 0u && retired._prelude_groups == 0u && retired._terminal_groups == 0u &&
                            retired._admitted_frames == 0u && retired._reserved_frames == 0u &&
                            !first_completion->_cpu_completed.load() && first_completion->_submitted_fence.load() == 0u &&
                            (!second_completion || (!second_completion->_cpu_completed.load() && second_completion->_submitted_fence.load() == 0u)) &&
                            begun == Vector<u64>{successful, first} &&
                            tokens == Vector<u64>{801u} && ctx.GetFenceValueCPU() == prefix_fence &&
                            ctx._terminal_executed_count.load() == 1u,
                        detail.str().c_str());
                ctx.WaitForSubmissionFrame(successful);
                RequireRejected([&] { ctx.WaitForSubmissionFrame(first); }, "Failed/stopped first-frame wait became successful");
                RequireRejected([&] { ctx.WaitForSubmissionFrame(second); }, "Failed/stopped successor wait became successful");
                ctx.SetMultiThreadRendering(false);
                ctx._multi_thread.store(false);
                RequireProtocolIdle(ctx);
                StartCapTwoMock(ctx);
                const u64 restarted = ctx.ReserveSubmissionFrame();
                Require(restarted > second, "Restart reused a failed or canceled admission identity");
                ctx.BeginSubmissionFrame(restarted);
                ctx.PushTerminalForTest();
                ctx.SealSubmissionFrame();
                ctx.WaitForSubmissionFrame(restarted);
                ctx.WaitForSubmissionFrame(successful);
                RequireRejected([&] { ctx.WaitForSubmissionFrame(first); }, "Restart success watermark hid the old failed outcome");
                RequireRejected([&] { ctx.WaitForSubmissionFrame(second); }, "Restart success watermark hid the canceled successor outcome");
                RequireProtocolIdle(ctx);
            }
        }
    }
    void TestPendingLegacyWaitAfterExplicitFrame()
    {
        ProtocolCaseTrace trace{"pending legacy priority after normal completion"};
        MockGraphicsContext ctx;
        FlushGate entered, release;
        std::atomic<bool> wait_entered{false}, wait_returned{false}, held{false};
        std::jthread release_legacy;
        ProtocolCleanup cleanup{ctx, {&release}};
        StartCapTwoMock(ctx);
        const u64 normal = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(normal);
        ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        ctx.WaitForSubmissionFrame(normal);
        auto legacy_completion = MakeRef<FrameSubmissionCompletion>(FrameTicket{});
        auto *callback = CommandPool::Get().Alloc<CommandCustom>();
        callback->_func = [&](RHICommandBuffer *) { entered.Open(); release.Wait(); };
        auto *terminal = CommandPool::Get().Alloc<CommandEndFrame>();
        terminal->_frame_completion = legacy_completion;
        SubmitParams params{"M4 legacy terminal after normal success", true};
        params._frame_completion = legacy_completion;
        ctx.PushGroup({callback, terminal}, std::move(params));
        ctx.SignalFrameStart();
        entered.Wait();
        ctx.WaitForSubmissionFrame(normal);
        Require(!legacy_completion->_cpu_completed.load() && ctx._terminal_executed_count.load() == 1u,
                "Explicit old success wait completed the pending legacy lifecycle");
        release_legacy = std::jthread([&, legacy_completion]
        {
            while (!wait_entered.load(std::memory_order_acquire))
                std::this_thread::yield();
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
            while (std::chrono::steady_clock::now() < until)
                std::this_thread::yield();
            held.store(!wait_returned.load() && !legacy_completion->_cpu_completed.load());
            release.Open();
        });
        wait_entered.store(true, std::memory_order_release);
        ctx.WaitForSubmissionFrame();
        wait_returned.store(true, std::memory_order_release);
        release_legacy.join();
        Require(held.load() && legacy_completion->_cpu_completed.load() && legacy_completion->_submitted_fence.load() != 0u &&
                    ctx._terminal_executed_count.load() == 2u && ctx.GetFrameCount() == 2u && ctx.LastSubmissionFrameId() == normal,
                "Compatibility wait returned an older explicit outcome while a legacy terminal was still pending");
        RequireProtocolIdle(ctx);
    }
    void TestNormalAdmissionDuringCompletionHook()
    {
        ProtocolCaseTrace trace{"normal admission while prior completion hook owns the consumer"};
        MockGraphicsContext ctx;
        FlushGate hook_entered, hook_release;
        std::atomic<u32> hook_calls{0u};
        ProtocolCompletionHookReset reset_hook{ctx};
        ProtocolCleanup cleanup{ctx, {&hook_release}};
        StartCapTwoMock(ctx);
        ctx._on_worker_complete = [&]
        {
            if (hook_calls.fetch_add(1u) == 0u)
            {
                hook_entered.Open();
                hook_release.Wait();
            }
        };
        const u64 first = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(first);
        auto first_completion = ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        hook_entered.Wait();
        ctx.WaitForSubmissionFrame(first);
        const auto published = ctx.CaptureSubmissionProtocolSnapshot();
        Require(first_completion->_cpu_completed.load() && published._consumer_frame_id == kInvalidRenderingFrameId &&
                    published._admitted_frames == 0u && published._reserved_frames == 0u,
                "Completion hook fixture did not reach the published outcome/returned-credit consumer window");
        const u64 second = ctx.ReserveSubmissionFrame();
        ctx.BeginSubmissionFrame(second);
        ctx.PushGroup({MakeTokenCmd(707u)}, SubmitParams{"M4 normal body behind retiring completion hook"});
        auto second_completion = ctx.PushTerminalForTest();
        ctx.SealSubmissionFrame();
        Require(ctx.IsSubmissionFrameAdmitted(second) && ctx.IsSubmissionFrameSealed(second) && !second_completion->_cpu_completed.load() &&
                    ctx.SnapshotBegunFrameIds() == Vector<u64>{first} && ctx._terminal_executed_count.load() == 1u,
                "New normal admission was misclassified as legacy or consumed before the old hook returned");
        hook_release.Open();
        ctx.WaitForSubmissionFrame(second);
        WaitForProtocol(ctx, [&](const auto &) { return hook_calls.load() == 2u; }, "Second completion hook was lost after record reuse");
        RequireProtocolIdle(ctx);
        Require(second_completion->_cpu_completed.load() && ctx.SnapshotBegunFrameIds() == Vector<u64>{first, second} &&
                    ctx.SnapshotSubmittedTokens() == Vector<u64>{707u} && ctx._terminal_executed_count.load() == 2u,
                "Retiring consumer state overwrote the next normal frame after completion-hook release");
    }

    void TestLegacyTerminalSuffixCreditRetirement()
    {
        ProtocolCaseTrace trace{"legacy terminal preserves suffix credits for standalone flush and normal adoption"};
        MockGraphicsContext ctx;
        ProtocolCleanup cleanup{ctx, {}};
        StartCapTwoMock(ctx);
        for (const bool adopt_normal : {false, true})
        {
            const u64 backend_before = ctx.GetFrameCount();
            const size_t tokens_before = ctx.SnapshotSubmittedTokens().size();
            auto legacy_completion = ctx.PushTerminalForTest("M4 legacy terminal before resource suffix");
            ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"M4 upload after legacy terminal"});
            Require(ctx.CaptureSubmissionProtocolSnapshot()._prelude_groups == 1u,
                    "Legacy terminal suffix lost credit before its notification");
            ctx.SignalFrameStart();
            ctx.WaitForSubmissionFrame();
            const auto suffix = ctx.CaptureSubmissionProtocolSnapshot();
            Require(legacy_completion->_cpu_completed.load() && suffix._prelude_groups == 1u && suffix._ordinary_groups == 0u &&
                        suffix._terminal_groups == 0u && ctx.GetFrameCount() == backend_before + 1u &&
                        ctx.SnapshotSubmittedTokens().size() == tokens_before,
                    "Legacy completion consumed, reset or incorrectly attributed its still-unbound resource suffix");
            if (adopt_normal)
            {
                const u64 frame_id = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(frame_id);
                auto completion = ctx.PushTerminalForTest("M4 normal terminal adopting legacy suffix");
                ctx.SealSubmissionFrame();
                ctx.WaitForSubmissionFrame(frame_id);
                const auto identities = ctx.SnapshotSubmittedFrameIds();
                Require(completion->_cpu_completed.load() && identities.size() >= 2u &&
                            identities[identities.size() - 2u] == frame_id && identities.back() == frame_id &&
                            ctx.GetFrameCount() == backend_before + 2u,
                        "Normal adoption retained the completed legacy record's suffix ownership");
            }
            else
            {
                ctx.FlushPendingCommands();
                Require(ctx.GetFrameCount() == backend_before + 1u, "Standalone suffix drain fabricated a second legacy completion");
            }
            RequireProtocolIdle(ctx);
            const auto tokens = ctx.SnapshotSubmittedTokens();
            Require(tokens.size() == tokens_before + 1u && tokens.back() == MockGraphicsContext::_upload_token,
                    "Legacy suffix credit retirement lost, duplicated or underflowed its upload group");
        }
        Require(ctx._terminal_executed_count.load() == 3u, "Legacy suffix test duplicated a legacy or normal terminal");
    }
    void TestSubmissionCapacityGuards(bool deferred)
    {
        ProtocolCaseTrace trace{deferred ? "deferred cap1 guards" : "sync/runtime capacity guards"};
        MockGraphicsContext ctx;
        ProtocolCleanup cleanup{ctx, {}};
        Require(ctx.SubmissionFrameCapacity() == 1u, "Production/sync CPU frame capacity changed from one");
        RequireRejected([&] { ctx.SetSubmissionFrameCapacity(0u); }, "Zero frame capacity was accepted");
        RequireRejected([&] { ctx.SetSubmissionFrameCapacity(3u); }, "Unbounded/three CPU frame capacity was accepted");
        RequireRejected([&] { ctx.SetSubmissionFrameCapacity(2u); }, "Single-thread Worker enabled two frame credits");
        ctx._multi_thread.store(true);
        ctx.SetMultiThreadRendering(true);
        if (deferred)
        {
            RequireRejected([&] { ctx.SetSubmissionFrameCapacity(2u); }, "Deferred-until-Seal diagnostic enabled cap2");
            Require(ctx.SubmissionFrameCapacity() == 1u, "Rejected cap2 request changed deferred mode capacity");
            return;
        }
        ctx.SetSubmissionFrameCapacity(2u);
        const u64 reserved = ctx.ReserveSubmissionFrame();
        RequireRejected([&] { ctx.SetSubmissionFrameCapacity(1u); }, "Capacity changed while a CPU credit reservation was live");
        ctx.CancelSubmissionFrameReservation(reserved);
        ctx.SetSubmissionFrameCapacity(1u);
        RequireProtocolIdle(ctx);
    }
    void TestOwnerPumpRejectsReentrantFlushAndRunSync(MockGraphicsContext &ctx)
    {
        for (const bool outer_flush : {false, true})
        {
            ctx.ResetObservations();
            ctx._graphics_jobs.store(false, std::memory_order_release);
            ctx._multi_thread.store(false, std::memory_order_release);
            u32 rejected_flush = 0u;
            u32 rejected_sync = 0u;
            const u64 frame_before = ctx.GetFrameCount();
            auto *prefix = CommandPool::Get().Alloc<CommandCustom>();
            prefix->_func = [&](RHICommandBuffer *native)
            {
                try
                {
                    ctx.FlushPendingCommands();
                }
                catch (const std::logic_error &)
                {
                    ++rejected_flush;
                }
                try
                {
                    ctx.RunSyncForTest();
                }
                catch (const std::logic_error &)
                {
                    ++rejected_sync;
                }
                static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(831u);
            };
            ctx.PushGroup({prefix}, SubmitParams{"OwnerPumpReentry"});
            if (outer_flush)
            {
                ctx.FlushPendingCommands();
                Require(ctx.GetFrameCount() == frame_before && ctx._end_frame_hook_count.load() == 0u,
                        "Outer prefix flush completed the frame during rejected reentry");
            }
            ctx.EndFrame();
            Require(rejected_flush == 1u && rejected_sync == 1u && ctx._terminal_executed_count.load() == 1u &&
                        ctx._end_frame_hook_count.load() == 1u && ctx.GetFrameCount() == frame_before + 1u &&
                        (ctx.SnapshotSubmittedTokens() == Vector<u64>{831u}),
                    "Reentrant Flush/RunSync was admitted, damaged the outer pump, or duplicated work");
        }
    }
    void TestCommandBufferSubmissionRouting()
    {
        for (const bool asynchronous : {false, true})
        {
            MockGraphicsContext ctx;
            struct GlobalContextRestore
            {
                GraphicsContext *_previous = g_pGfxContext;
                ~GlobalContextRestore() { g_pGfxContext = _previous; }
            } restore;
            g_pGfxContext = &ctx;
            FlushGate failure_release, stop_entered, stop_release, stop_requested;
            std::jthread stopper;
            ProtocolCleanup cleanup{ctx, {&failure_release, &stop_release}};
            ctx._multi_thread.store(asynchronous);
            if (asynchronous)
            {
                ctx.SetMultiThreadRendering(true);
            }
            auto make_commands = [](u64 token)
            {
                auto commands = MakeRef<CommandBuffer>("SubmissionRouting");
                commands->RecordNativeCallback([token](RHICommandBuffer *recording)
                {
                    static_cast<MockRHICommandBuffer *>(recording)->_tokens.push_back(token);
                });
                return commands;
            };

            auto bootstrap = make_commands(1u);
            ctx.ExecuteCommandBuffer(bootstrap);
            Require(bootstrap->GetCommands().empty() && ctx._immediate_submission_count.load() == 1u,
                    "Bootstrap standalone submission was not consumed through the immediate boundary");
            const u64 first = ctx.ReserveSubmissionFrame();
            ctx.BeginSubmissionFrame(first);
            auto body = make_commands(2u);
            auto stale = make_commands(90u);
            auto late = make_commands(91u);
            Require(body->SubmissionFrameId() == first, "Routing fixture did not capture the producing frame");
            ctx.ExecuteCommandBuffer(body);
            Require(body->GetCommands().empty() && ctx._immediate_submission_count.load() == 1u,
                    "Normal frame submission switched to immediate recording");
            ctx.PushTerminalForTest();
            RequireRejected([&] { ctx.ExecuteCommandBuffer(late); }, "Terminal-following body was accepted through automatic fallback");
            ctx.SealSubmissionFrame();
            ctx.WaitForSubmissionFrame(first);
            RequireRejected([&] { ctx.ExecuteCommandBuffer(stale); }, "Stale frame packet was accepted through automatic fallback");

            auto payload = std::make_shared<u32>(3u);
            std::weak_ptr<u32> weak = payload;
            auto standalone = MakeRef<CommandBuffer>("StandaloneOwnerRouting");
            standalone->RecordNativeCallback([payload](RHICommandBuffer *recording)
            {
                static_cast<MockRHICommandBuffer *>(recording)->_tokens.push_back(*payload);
            });
            payload.reset();
            ctx.ExecuteCommandBuffer(standalone);
            Require(weak.expired() && standalone->GetCommands().empty() && ctx._immediate_submission_count.load() == 2u &&
                        ctx.SnapshotSubmittedTokens() == Vector<u64>{1u, 2u, 3u} && ctx.GetFrameCount() == 1u,
                    "Standalone fallback lost ordering/owners, replayed commands or fabricated a frame completion");
            standalone->RecordNativeCallback([](RHICommandBuffer *recording)
            {
                static_cast<MockRHICommandBuffer *>(recording)->_tokens.push_back(4u);
            });
            ctx.ExecuteCommandBuffer(standalone);
            Require(standalone->GetCommands().empty() && ctx.SnapshotSubmittedTokens() == Vector<u64>{1u, 2u, 3u, 4u},
                    "Reusing a consumed standalone frontend replayed old commands");

            auto foreign = make_commands(92u);
            bool foreign_rejected = false;
            std::jthread producer([&]
            {
                try
                {
                    ctx.ExecuteCommandBuffer(foreign);
                }
                catch (const std::logic_error &)
                {
                    foreign_rejected = true;
                }
            });
            producer.join();
            Require(foreign_rejected && ctx._immediate_submission_count.load() == 3u,
                    "Foreign standalone producer entered owner-only immediate recording");

            auto failed_immediate = make_commands(93u);
            ctx._inject_submit_failure.store(true);
            RequireRejected([&] { ctx.ExecuteCommandBuffer(failed_immediate); }, "Immediate submission failure was swallowed");
            Require(!failed_immediate->GetCommands().empty(), "Failed immediate submission was reported as consumed success");

            const u64 reserved = ctx.ReserveSubmissionFrame();
            auto setup_draw = make_commands(94u);
            RequireRejected([&] { ctx.ExecuteCommandBuffer(setup_draw); }, "Reserved setup accepted a frame draw through fallback");
            ctx.CancelSubmissionFrameReservation(reserved);
            auto empty = MakeRef<CommandBuffer>("EmptyResourcePrelude");
            ctx.ExecuteCommandBuffer(empty);
            ctx.PushGroup({CommandPool::Get().Alloc<CommandGpuResourceUpload>()}, SubmitParams{"Routing resource Prelude"});
            ctx.FlushPendingCommands();
            Require(ctx._immediate_submission_count.load() == 3u && ctx.SnapshotSubmittedTokens().back() == MockGraphicsContext::_upload_token,
                    "Legal resource Prelude switched to immediate recording or failed to drain");

            const u64 failed_frame = ctx.ReserveSubmissionFrame();
            ctx.BeginSubmissionFrame(failed_frame);
            auto failing_body = MakeRef<CommandBuffer>("RoutingWorkerFailure");
            failing_body->RecordNativeCallback([&](RHICommandBuffer *)
            {
                if (asynchronous)
                {
                    failure_release.Wait();
                }
                throw std::runtime_error("Injected routing worker failure");
            });
            ctx.ExecuteCommandBuffer(failing_body);
            ctx.PushTerminalForTest();
            if (asynchronous)
            {
                ctx.SealSubmissionFrame();
                failure_release.Open();
            }
            else
            {
                RequireRejected([&] { ctx.SealSubmissionFrame(); }, "Synchronous Seal swallowed the Worker fixture failure");
            }
            RequireRejected([&] { ctx.WaitForSubmissionFrame(failed_frame); }, "Worker fixture failure was swallowed");
            auto after_failure = make_commands(95u);
            RequireRejected([&] { ctx.ExecuteCommandBuffer(after_failure); }, "Automatic fallback bypassed sticky Worker failure");
            Require(ctx._immediate_submission_count.load() == 3u && !after_failure->GetCommands().empty(),
                    "Worker failure executed or consumed a standalone packet");
            ctx.AbortForTest();
            ctx.ExecuteCommandBuffer(after_failure);
            Require(ctx._immediate_submission_count.load() == 4u && after_failure->GetCommands().empty(),
                    "Explicit Stop/reset did not restore legal standalone synchronous submission");
            if (asynchronous)
            {
                ctx.SetMultiThreadRendering(true);
                const u64 stopping_frame = ctx.ReserveSubmissionFrame();
                ctx.BeginSubmissionFrame(stopping_frame);
                auto blocked = MakeRef<CommandBuffer>("RoutingStopGate");
                blocked->RecordNativeCallback([&](RHICommandBuffer *)
                {
                    stop_entered.Open();
                    stop_release.Wait();
                });
                ctx.ExecuteCommandBuffer(blocked);
                ctx.PushTerminalForTest();
                ctx.SealSubmissionFrame();
                stop_entered.Wait();
                auto during_stop = make_commands(96u);
                ctx._on_worker_wake = [&] { stop_requested.Open(); };
                stopper = std::jthread([&] { ctx.AbortForTest(); });
                stop_requested.Wait();
                RequireRejected([&] { ctx.ExecuteCommandBuffer(during_stop); }, "Automatic fallback bypassed an in-progress Worker Stop");
                Require(ctx._immediate_submission_count.load() == 4u && !during_stop->GetCommands().empty(),
                        "In-progress Stop executed or consumed a standalone packet");
                stop_release.Open();
                stopper.join();
                ctx._on_worker_wake = {};
            }
        }
        Require(!ProtocolCaseTrace::s_cleanup_failed.load(), "Submission routing fixture cleanup failed");
        std::cout << "PASS CommandBuffer submission routing: standalone ordering/ownership/reuse, normal frames, resource Prelude, "
                     "terminal/stale/reserved/foreign rejection, immediate failure, Worker failure/reset and in-progress Stop (sync + async)" << std::endl;
    }
    template<typename action_t>
    void RunLegacyCase(const char *name, action_t &&action)
    {
        std::cout << "BEGIN LEGACY " << name << std::endl;
        try
        {
            action();
        }
        catch (...)
        {
            std::cerr << "FAIL LEGACY " << name << std::endl;
            throw;
        }
        std::cout << "PASS LEGACY " << name << std::endl;
    }} // namespace

int main(int argc, char **argv)
{
    Ailu::Allocator::Init();
    Ailu::TimeMgr::Init();
    Ailu::LogMgr::Init();
    Ailu::JobSystem::Init(6u);
    Ailu::Render::CommandPool::Init();

    int result = 0;
    try
    {
        TestCommandBufferSubmissionRouting();
        if (argc < 2 || String(argv[1]) != "--submission-routing-only")
        {
            RunLegacyCase("TestExplicitFrameIdentity", [&] { TestExplicitFrameIdentity(); });
            MockGraphicsContext ctx;
            RunLegacyCase("TestMpscOrderingAndBatching", [&] { TestMpscOrderingAndBatching(ctx); });
            const char *defer = std::getenv("AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL");
            const bool deferred = defer != nullptr && defer[0] == '1' && defer[1] == '\0';
            if (deferred)
            {
                RunLegacyCase("TestDeferredConsumption", [&] { TestDeferredConsumption(ctx); });
            }
            else
            {
                RunLegacyCase("TestStreamingFrameProtocol", [&] { TestStreamingFrameProtocol(ctx); });
                RunLegacyCase("TestStreamingSyncAndJobsOff", [&] { TestStreamingSyncAndJobsOff(ctx); });
                RunLegacyCase("TestStreamingAdmissionCredits", [&] { TestStreamingAdmissionCredits(ctx); });
                TestBoundedFrameOrderAndTelemetry();
                TestExactFrameOutcomesAndReservation();
                TestBoundedFrameCredit();
                TestBoundedGroupHighLowWatermarks();
                TestBoundedPreludeAllowance();
                TestBoundedPauseAcrossFrames();
                TestBoundedFailureAndStopWaiters();
                TestPendingLegacyWaitAfterExplicitFrame();
                TestNormalAdmissionDuringCompletionHook();
                TestLegacyTerminalSuffixCreditRetirement();
            }
            TestSubmissionCapacityGuards(deferred);
            RunLegacyCase("TestStreamingSyncAdmissionAndPause", [&] { TestStreamingSyncAdmissionAndPause(ctx); });
            RunLegacyCase("TestContiguousReadyPrefixAndBlockedMiddle", [&] { TestContiguousReadyPrefixAndBlockedMiddle(ctx); });
            RunLegacyCase("TestUploadBoundaryAndWindowCap", [&] { TestUploadBoundaryAndWindowCap(ctx); });
            RunLegacyCase("TestExceptionAndSubmitFailurePreservesPrefix", [&] { TestExceptionAndSubmitFailurePreservesPrefix(ctx); });
            RunLegacyCase("TestOrderedFlushWhileWorkerWaitsForMain", [&] { TestOrderedFlushWhileWorkerWaitsForMain(ctx); });
            RunLegacyCase("TestOrderedFlushFailuresAndOwner", [&] { TestOrderedFlushFailuresAndOwner(ctx); });
            RunLegacyCase("TestStopCancelsOrderedFlush", [&] { TestStopCancelsOrderedFlush(ctx); });
            RunLegacyCase("TestCanceledPrefixFlushAfterStop", [&] { TestCanceledPrefixFlushAfterStop(ctx); });
            RunLegacyCase("TestOwnerPumpRejectsReentrantFlushAndRunSync", [&] { TestOwnerPumpRejectsReentrantFlushAndRunSync(ctx); });
            RunLegacyCase("TestOwnerTerminalFallback", [&] { TestOwnerTerminalFallback(); });
            RunLegacyCase("TestRestartCycles200", [&] { TestRestartCycles200(ctx); });
            Require(!ProtocolCaseTrace::s_cleanup_failed.load(), "A protocol fixture cleanup failed; no PASS may be reported");
            std::cout << "PASS GpuCommandWorkerSmoke: MPSC, selected streaming/deferred Begin/Seal/Complete, terminal wait, stop/restart, "
                         "dynamic batching, contiguous prefix, boundaries, failures, owner-terminal fallback, bounded cap2/exact outcomes/credits, "
                         "legacy priority, 200 restarts" << std::endl;
        }
    }
    catch (const std::exception &ex)
    {
        std::cerr << "FAIL GpuCommandWorkerSmoke: " << ex.what() << std::endl;
        result = 1;
    }

    Ailu::Render::CommandPool::Shutdown();
    Ailu::JobSystem::Shutdown();
    Ailu::TimeMgr::Shutdown();
    Ailu::Allocator::Shutdown();
    Ailu::LogMgr::Shutdown();
    return result;
}
