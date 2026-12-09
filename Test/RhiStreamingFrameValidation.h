#pragma once

#include "RhiFramePoolValidation.h"

namespace Ailu::Tests
{
    inline void RunStreamingFrameValidation(Application &app, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        const bool multi_thread_was_enabled = app._is_multi_thread_rendering.load(std::memory_order_acquire);
        const bool graphics_jobs_were_enabled = g_engine_config.enable_graphics_job;
        app.SetMultiThreadRendering(false);
        context.EndFrame();
        context.WaitForGpu();

        struct RestoreSettings
        {
            Application &_app;
            bool _multi_thread;
            bool _jobs;
            ~RestoreSettings()
            {
                _app.SetMultiThreadRendering(_multi_thread);
                g_engine_config.enable_graphics_job = _jobs;
            }
        } restore{app, multi_thread_was_enabled, graphics_jobs_were_enabled};
        g_engine_config.enable_graphics_job = true;

        constexpr u32 kFirstSeed = 0x34a1u;
        constexpr u32 kSecondSeed = 0x89c2u;
        auto first_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto first_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        auto second_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto second_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        FillUpload(first_upload.Get(), kFirstSeed);
        FillUpload(second_upload.Get(), kSecondSeed);
        auto prelude_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
        auto prelude_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
        constexpr u32 kPreludeSeed = 0x73e5u;
        FillUpload(prelude_upload.Get(), kPreludeSeed);
        std::atomic<bool> prelude_recorded{false};

        QueueGate queue_gate(device, native_context.GetValidationQueue());
        const u64 frame_before = context.GetFrameCount();
        const u64 fence_before = context.GetFenceValueCPU();
        u64 first_fence = 0u;
        u64 second_fence = 0u;
        app.SetMultiThreadRendering(true);
        try
        {
            context.BeginSubmissionFrame(frame_before);
            auto first = CommandBufferPool::Get("CMD-STREAMING first admitted group");
            first->RecordNativeCallback([first_upload, first_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(first_upload.Get());
                native->RetainResource(first_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(first_readback.Get(), 0u, first_upload.Get(), 0u, 256u);
            });
            context.ExecuteCommandBuffer(first);
            CommandBufferPool::Release(first);

            // Main does not admit the next group until the worker publishes a real successful queue-submit fence for A.
            const auto first_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (context.GetFenceValueCPU() == fence_before && std::chrono::steady_clock::now() < first_deadline)
                std::this_thread::yield();
            first_fence = context.GetFenceValueCPU();
            RequirePool(first_fence > fence_before, "Worker did not submit the first group before Main produced the second");
            RequirePool(context.GetFenceValueGPU() < first_fence && !queue_gate.Expired(),
                        "Streaming submission waited for GPU completion or its queue gate expired");
            RequirePool(context.IsSubmissionFrameOpen() && context.GetFrameCount() == frame_before,
                        "First streaming submit completed the frame before terminal admission");

            auto second = CommandBufferPool::Get("CMD-STREAMING second admitted group");
            second->RecordNativeCallback([second_upload, second_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(second_upload.Get());
                native->RetainResource(second_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(second_readback.Get(), 0u, second_upload.Get(), 0u, 256u);
            });
            context.ExecuteCommandBuffer(second);
            CommandBufferPool::Release(second);
            context.EndFrame();

            const auto terminal_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!context.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < terminal_deadline)
                std::this_thread::yield();
            RequirePool(context.IsSubmissionFrameWaitingForSeal(), "Worker did not reach the unsealed terminal after draining its prefix");
            second_fence = context.GetFenceValueCPU();
            RequirePool(second_fence > first_fence && context.GetFrameCount() == frame_before,
                        "The second group was not submitted before Seal or the terminal completed early");

            auto prelude = CommandBufferPool::Get("CMD-STREAMING terminal-following resource prelude");
            prelude->RecordNativeCallback([&prelude_recorded, prelude_upload, prelude_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(prelude_upload.Get());
                native->RetainResource(prelude_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(prelude_readback.Get(), 0u, prelude_upload.Get(), 0u, 256u);
                prelude_recorded.store(true, std::memory_order_release);
            });
            context.ExecuteCommandBuffer(prelude);
            CommandBufferPool::Release(prelude);

            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame();
            RequirePool(!context.IsSubmissionFrameOpen() && context.GetFrameCount() == frame_before + 1u,
                        "Sealed streaming frame did not complete exactly once");
            const u64 terminal_fence = context.GetFenceValueCPU();
            RequirePool(terminal_fence >= second_fence, "Terminal submission fence preceded an earlier group");
            RequirePool(!prelude_recorded.load(std::memory_order_acquire), "Future prelude was recorded before its frame Begin");
            context.BeginSubmissionFrame(context.GetFrameCount());
            context.EndFrame();
            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame();
            const u64 prelude_fence = context.GetFenceValueCPU();
            RequirePool(prelude_recorded.load(std::memory_order_acquire) && prelude_fence > terminal_fence &&
                            context.GetFrameCount() == frame_before + 2u, "Next frame did not admit and submit its deferred prelude exactly once");

            queue_gate.Release();
            context.WaitForFence(prelude_fence);
            RequirePool(!queue_gate.Expired(), "Streaming validation queue gate watchdog expired");
            CheckReadback(first_readback.Get(), kFirstSeed);
            CheckReadback(second_readback.Get(), kSecondSeed);
            CheckReadback(prelude_readback.Get(), kPreludeSeed);

            auto immediate_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            auto immediate_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            auto before_immediate_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            auto before_immediate_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            auto after_immediate_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD);
            auto after_immediate_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK);
            constexpr u32 kBeforeImmediateSeed = 0x15b3u;
            constexpr u32 kImmediateSeed = 0x47d5u;
            constexpr u32 kAfterImmediateSeed = 0xa6e7u;
            FillUpload(before_immediate_upload.Get(), kBeforeImmediateSeed);
            FillUpload(immediate_upload.Get(), kImmediateSeed);
            FillUpload(after_immediate_upload.Get(), kAfterImmediateSeed);
            QueueGate immediate_gate(device, native_context.GetValidationQueue());
            const u64 immediate_frame = context.GetFrameCount();
            const u64 immediate_fence_before = context.GetFenceValueCPU();
            std::atomic<bool> after_immediate_recorded{false};
            context.BeginSubmissionFrame(immediate_frame);
            auto before_immediate = CommandBufferPool::Get("CMD-STREAMING pause prefix");
            before_immediate->RecordNativeCallback([before_immediate_upload, before_immediate_readback](RHICommandBuffer *recording)
            {
                auto *native = static_cast<D3DCommandBuffer *>(recording);
                native->RetainResource(before_immediate_upload.Get());
                native->RetainResource(before_immediate_readback.Get());
                native->NativeCmdList()->CopyBufferRegion(before_immediate_readback.Get(), 0u, before_immediate_upload.Get(), 0u, 256u);
            });
            context.ExecuteCommandBuffer(before_immediate);
            CommandBufferPool::Release(before_immediate);
            const auto immediate_prefix_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (context.GetFenceValueCPU() == immediate_fence_before && std::chrono::steady_clock::now() < immediate_prefix_deadline)
                std::this_thread::yield();
            const u64 before_immediate_fence = context.GetFenceValueCPU();
            RequirePool(before_immediate_fence > immediate_fence_before && context.GetFenceValueGPU() < before_immediate_fence &&
                        !immediate_gate.Expired(), "Pause fixture did not submit its prefix while the GPU queue was gated");

            u64 immediate_submit_fence = 0u;
            {
                auto pause = context.PauseSubmission();
                auto after_immediate = CommandBufferPool::Get("CMD-STREAMING deferred after pause");
                after_immediate->RecordNativeCallback([&after_immediate_recorded, after_immediate_upload, after_immediate_readback]
                                                      (RHICommandBuffer *recording)
                {
                    auto *native = static_cast<D3DCommandBuffer *>(recording);
                    native->RetainResource(after_immediate_upload.Get());
                    native->RetainResource(after_immediate_readback.Get());
                    native->NativeCmdList()->CopyBufferRegion(after_immediate_readback.Get(), 0u,
                                                              after_immediate_upload.Get(), 0u, 256u);
                    after_immediate_recorded.store(true, std::memory_order_release);
                });
                context.ExecuteCommandBuffer(after_immediate);
                CommandBufferPool::Release(after_immediate);

                auto immediate = CommandBufferPool::Get("CMD-STREAMING immediate during pause");
                immediate->RecordNativeCallback([immediate_upload, immediate_readback](RHICommandBuffer *recording)
                {
                    auto *native = static_cast<D3DCommandBuffer *>(recording);
                    native->RetainResource(immediate_upload.Get());
                    native->RetainResource(immediate_readback.Get());
                    native->NativeCmdList()->CopyBufferRegion(immediate_readback.Get(), 0u, immediate_upload.Get(), 0u, 256u);
                });
                context.ExecuteCommandBufferSync(immediate);
                CommandBufferPool::Release(immediate);
                immediate_submit_fence = context.GetFenceValueCPU();
                RequirePool(immediate_submit_fence > before_immediate_fence && context.GetFenceValueGPU() < immediate_submit_fence &&
                            !after_immediate_recorded.load(std::memory_order_acquire),
                            "Immediate recording during Pause consumed deferred ingress or waited for GPU completion");
            }

            context.EndFrame();
            const auto immediate_terminal_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
            while (!context.IsSubmissionFrameWaitingForSeal() && std::chrono::steady_clock::now() < immediate_terminal_deadline)
                std::this_thread::yield();
            RequirePool(context.IsSubmissionFrameWaitingForSeal() && after_immediate_recorded.load(std::memory_order_acquire),
                        "Deferred ingress did not resume after the Main owner released Pause");
            const u64 after_immediate_fence = context.GetFenceValueCPU();
            RequirePool(after_immediate_fence > immediate_submit_fence && context.GetFrameCount() == immediate_frame,
                        "Deferred ingress did not submit after the immediate command or terminal completed before Seal");
            context.SealSubmissionFrame();
            context.WaitForSubmissionFrame();
            const u64 immediate_terminal_fence = context.GetFenceValueCPU();
            immediate_gate.Release();
            context.WaitForFence(immediate_terminal_fence);
            RequirePool(!immediate_gate.Expired(), "Pause fixture GPU queue gate watchdog expired");
            CheckReadback(before_immediate_readback.Get(), kBeforeImmediateSeed);
            CheckReadback(immediate_readback.Get(), kImmediateSeed);
            CheckReadback(after_immediate_readback.Get(), kAfterImmediateSeed);

            std::ofstream(directory / "streaming-frame.json")
                << "{\"passed\":true,\"actual_dx12_submit_before_seal\":true,\"first_group_fence\":" << first_fence
                << ",\"second_group_fence\":" << second_fence << ",\"terminal_fence\":" << terminal_fence
                << ",\"prelude_fence\":" << prelude_fence << ",\"next_frame_prelude_readback\":true"
                << ",\"first_readback\":true,\"second_readback\":true,\"pause_immediate_fence\":" << immediate_submit_fence
                << ",\"deferred_after_pause_fence\":" << after_immediate_fence
                << ",\"pause_immediate_readbacks\":true,\"gpu_wait_deferred_until_after_submit_checks\":true}\n";
        }
        catch (...)
        {
            queue_gate.Release();
            if (context.IsSubmissionFrameOpen())
                StopRenderWorkerForValidation(app, context);
            else
                app.SetMultiThreadRendering(false);
            context.WaitForGpu();
            throw;
        }
        app.SetMultiThreadRendering(false);
#else
        (void) app;
        (void) directory;
#endif
    }
}
