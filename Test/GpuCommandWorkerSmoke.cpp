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
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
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
        void ExecuteCommandBufferSync(Ref<CommandBuffer> &) override {}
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

        void RunSyncForTest()
        {
            RunWorkerSyncIfSingleThread();
        }

        void SignalFrameStart()
        {
            {
                std::lock_guard lock(_sync_mutex);
                _main_finished = true;
            }
            _render_wait.notify_one();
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

        void ResetObservations()
        {
            std::lock_guard lock(_submit_mutex);
            _submitted_tokens.clear();
            _submitted_sequences.clear();
            _submit_batch_sizes.clear();
            _terminal_executed_count.store(0u, std::memory_order_release);
            _end_frame_hook_count.store(0u, std::memory_order_release);
            _abort_count.store(0u, std::memory_order_release);
            _begin_frame_sync_count.store(0u, std::memory_order_release);
            _created_command_buffers.clear();
            _on_worker_wake = {};
            RenderingStates::RenderData() = {};
            RenderingStates::DiscardFrontendData();
            {
                std::lock_guard sync_lock(_sync_mutex);
                _main_finished = false;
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

        void BeginCommandGroupRecording(RHICommandBuffer *cmd_buffer, SubmitParams &, u64 submission_index) override
        {
            static_cast<MockRHICommandBuffer *>(cmd_buffer)->_sequences.push_back(submission_index);
        }

        bool IsWorkerGraphicsJobsEnabled() const override { return _graphics_jobs.load(std::memory_order_acquire); }
        bool IsWorkerMultiThreadRendering() const override { return _multi_thread.load(std::memory_order_acquire); }
        bool IsWorkerExitRequested() const override { return _exit_requested.load(std::memory_order_acquire); }

        void WaitForWorkerFrameStart() override
        {
            std::unique_lock lock(_sync_mutex);
            _render_wait.wait(lock, [&]() { return _main_finished || _exit_requested.load(std::memory_order_acquire); });
            _main_finished = false;
        }

        void NotifyWorkerWake() override
        {
            if (_on_worker_wake)
                _on_worker_wake();
            {
                std::lock_guard lock(_sync_mutex);
                _main_finished = true;
            }
            _render_wait.notify_one();
        }

        void NotifyWorkerFrameComplete() override
        {
            if (_multi_thread.load(std::memory_order_acquire))
            {
                {
                    std::lock_guard lock(_sync_mutex);
                    _render_finished = true;
                }
                _main_wait.notify_one();
            }
        }

        void OnWorkerBeginFrame(bool) override
        {
            RenderingStates::BeginBackendFrame(GetFrameCount());
            _begin_frame_sync_count.fetch_add(1u, std::memory_order_relaxed);
        }

        void OnWorkerEndFrame(bool) override
        {
            ++_frame_count;
            _end_frame_hook_count.fetch_add(1u, std::memory_order_relaxed);
        }

        void OnWorkerAbortFrame(bool is_async_error, const char *) override
        {
            _abort_count.fetch_add(1u, std::memory_order_relaxed);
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
        std::atomic<u64> _fence_cpu{0u};
        std::atomic<u64> _frame_count{0u};
        std::atomic<u32> _terminal_executed_count{0u};
        std::atomic<u32> _end_frame_hook_count{0u};
        std::atomic<u32> _abort_count{0u};
        std::atomic<u32> _begin_frame_sync_count{0u};
        std::function<void()> _on_worker_wake;
        std::mutex _submit_mutex;
        std::condition_variable _submit_cv;
        Vector<u64> _submitted_tokens;
        Vector<u64> _submitted_sequences;
        Vector<size_t> _submit_batch_sizes;
        std::mutex _pool_mutex;
        Vector<Ref<MockRHICommandBuffer>> _created_command_buffers;
        std::mutex _sync_mutex;
        std::condition_variable _render_wait;
        std::condition_variable _main_wait;
        bool _main_finished = false;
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

        // Case 2: RunSync submit failure prevents terminal execution and cleans queue for next frame.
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

        // Recovery frame after failure succeeds cleanly.
        ctx.ResetObservations();
        ctx.PushGroup({MakeTokenCmd(77u)}, SubmitParams{"SyncRecover"});
        ctx.EndFrame();
        Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{77u}), "Recovery frame failed after aborted RunSync");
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
            std::atomic<bool> later_recorded{false};
            std::exception_ptr producer_failure;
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
                    auto *later = CommandPool::Get().Alloc<CommandCustom>();
                    later->_func = [&](RHICommandBuffer *native)
                    {
                        later_recorded.store(true, std::memory_order_release);
                        static_cast<MockRHICommandBuffer *>(native)->_tokens.push_back(802u);
                    };
                    ctx.PushGroup({later}, SubmitParams{"OrderedFlushLaterProducer"});
                }
                catch (...)
                {
                    producer_failure = std::current_exception();
                }
                release_prefix.Open();
            });

            // No SignalFrameStart/terminal: a producing owner must be able to drain its captured prefix.
            ctx.FlushPendingCommands();
            producer.join();
            if (producer_failure)
                std::rethrow_exception(producer_failure);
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
            Require((ctx.SnapshotSubmittedTokens() == Vector<u64>{801u, 802u}) && later_recorded.load(std::memory_order_acquire),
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
            std::atomic<bool> later_recorded{false};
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
                    auto *later = CommandPool::Get().Alloc<CommandCustom>();
                    later->_func = [&](RHICommandBuffer *) { later_recorded.store(true, std::memory_order_release); };
                    ctx.PushGroup({later}, SubmitParams{"OrderedFlushAfterFailure"});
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
            if (producer_failure)
                std::rethrow_exception(producer_failure);
            ctx.SetMultiThreadRendering(false);
            Require(failed && !later_recorded.load(std::memory_order_acquire) && ctx.SnapshotSubmittedTokens().empty() &&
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
            std::atomic<bool> later_recorded{false};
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
                    auto *later = CommandPool::Get().Alloc<CommandCustom>();
                    later->_func = [&](RHICommandBuffer *) { later_recorded.store(true, std::memory_order_release); };
                    ctx.PushGroup({later}, SubmitParams{"OrderedFlushStoppedLater"});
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
            Require(canceled && stop_wake_seen.load(std::memory_order_acquire) && !later_recorded.load(std::memory_order_acquire) &&
                        ctx.SnapshotSubmittedTokens().empty() && ctx.GetFenceValueCPU() == fence_before && ctx.GetFrameCount() == frame_before &&
                        ctx._terminal_executed_count.load() == 0u && ctx._end_frame_hook_count.load() == 0u &&
                        display_after._frame_id == display_before._frame_id && display_after.CommandGroupCount == display_before.CommandGroupCount,
                    "Stop allowed the gated prefix/trailing work to submit or falsely completed the flush/frame");
        }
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
} // namespace

int main()
{
    Ailu::Allocator::Init();
    Ailu::TimeMgr::Init();
    Ailu::LogMgr::Init();
    Ailu::JobSystem::Init(6u);
    Ailu::Render::CommandPool::Init();

    int result = 0;
    try
    {
        MockGraphicsContext ctx;
        TestMpscOrderingAndBatching(ctx);
        TestContiguousReadyPrefixAndBlockedMiddle(ctx);
        TestUploadBoundaryAndWindowCap(ctx);
        TestExceptionAndSubmitFailurePreservesPrefix(ctx);
        TestOrderedFlushWhileWorkerWaitsForMain(ctx);
        TestOrderedFlushFailuresAndOwner(ctx);
        TestStopCancelsOrderedFlush(ctx);
        TestOwnerPumpRejectsReentrantFlushAndRunSync(ctx);
        TestRestartCycles200(ctx);
        std::cout << "PASS GpuCommandWorkerSmoke: MPSC, dynamic batching, contiguous prefix, boundaries, ordered flush/stop, failures, 200 restarts"
                  << std::endl;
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
