#pragma once
#include "RhiStateLifetimeValidation.h"
#include <random>
#include <unordered_set>

namespace Ailu::Tests
{
    inline RHI::DX12::D3DResource CreateOverlayTexture(ID3D12Device *device)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = desc.Height = 16u;
        desc.DepthOrArraySize = 25u;
        desc.MipLevels = 4u;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        desc.SampleDesc.Count = 1u;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(&resource))), "Overlay 100-subresource texture");
        RHI::DX12::D3DResource wrapped(resource, 100u);
        wrapped._state_id = {0xF0900000u, 1u};
        return wrapped;
    }

    inline void CheckOverlayBatch(const char *name, const RHI::DX12::D3DQueueResourceStateTracker::StateMap &initial,
                                  const Vector<Ref<Render::RHICommandBuffer>> &commands, std::ofstream &csv)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        D3DQueueResourceStateTracker base;
        base.SetValidationStates(initial);
        auto full = base;
        auto overlay = base.CreateOverlay();
        std::unordered_set<ResourceStateId, ResourceStateIdHash> touched;
        bool valid = true;
        size_t barriers = 0u;
        for (const auto &recording : commands)
        {
            const auto &local = static_cast<D3DCommandBuffer *>(recording.get())->StateTracker();
            for (const auto &[id, state] : local.States()) touched.insert(id);
            auto old_boundary = RHICommandBufferPool::Get(name), new_boundary = RHICommandBufferPool::Get(name);
            auto *old_cmd = static_cast<D3DCommandBuffer *>(old_boundary.get()), *new_cmd = static_cast<D3DCommandBuffer *>(new_boundary.get());
            old_cmd->CaptureValidationBarriers(true);
            new_cmd->CaptureValidationBarriers(true);
            old_cmd->BeginResourceBarrierBatch();
            new_cmd->BeginResourceBarrierBatch();
            const bool old_has = full.ResolveInitialBarriers(*old_cmd, local), new_has = overlay.ResolveInitialBarriers(*new_cmd, local);
            old_cmd->EndResourceBarrierBatch();
            new_cmd->EndResourceBarrierBatch();
            full.CommitFinalStates(local);
            overlay.CommitFinalStates(local);
            valid &= old_has == new_has && EqualQueueBarriers(old_cmd->ValidationBarriers(), new_cmd->ValidationBarriers());
            barriers += old_cmd->ValidationBarriers().size();
            old_cmd->FinishValidationRecording();
            new_cmd->FinishValidationRecording();
            RHICommandBufferPool::Release(old_boundary);
            RHICommandBufferPool::Release(new_boundary);
        }
        const auto delta_size = overlay.States().size();
        overlay.PrepareCommit();
        const auto new_states = overlay.NewStateCount();
        valid &= delta_size == touched.size() && new_states == full.States().size() - initial.size();
        valid &= EqualQueueStates(base.States(), initial); // Nothing published before native execution/signal.
        overlay.CommitPrepared();
        valid &= EqualQueueStates(base.States(), full.States()) && overlay.States().empty();
        csv << name << ',' << commands.size() << ',' << touched.size() << ',' << delta_size << ',' << new_states << ','
            << barriers << ',' << valid << std::endl;
        RequirePool(valid, name);
#endif
    }

    inline void RunStateOverlay(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        auto *device = native_context.GetDevice();
        Vector<D3DResource> resources;
        for (u32 index = 0u; index < 3u; ++index) resources.push_back(CreateBaselineResource(device, 0x800100u + index, true));
        resources.push_back(CreateOverlayTexture(device));
        std::ofstream csv(directory / "overlay-differential.csv");
        csv << "test,lists,touched,overlay_entries,new_states,barriers,passed\n";
        CheckOverlayBatch("empty", {}, {}, csv);
        const u64 empty_fence = context.GetFenceValueCPU();
        RequirePool(context.ExecuteRHICommandBuffers({}) == empty_fence, "Empty batch signaled work");
        std::mt19937 random(seed);
        constexpr EResourceState kStates[] = {EResourceState::kCommon, EResourceState::kCopySource, EResourceState::kCopyDest,
            EResourceState::kPixelShaderResource, EResourceState::kNonPixelShaderResource, EResourceState::kAllShaderResource,
            EResourceState::kUnorderedAccess};
        const auto release = [](auto &commands)
        {
            for (auto &recording : commands) RHICommandBufferPool::Release(recording);
            commands.clear();
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
        };
        for (u32 batch = 0u; batch < 128u; ++batch)
        {
            D3DQueueResourceStateTracker::StateMap initial;
            for (const auto &resource : resources)
            {
                ResourceState state;
                state._state = kStates[random() % std::size(kStates)];
                if (batch & 1u)
                {
                    state._subresource_states.resize(resource._subresource_count);
                    for (auto &value : state._subresource_states) value = kStates[random() % std::size(kStates)];
                }
                initial.emplace(resource._state_id, std::move(state));
            }
            Vector<Ref<RHICommandBuffer>> commands;
            for (u32 list = 0u; list < 4u; ++list)
            {
                auto recording = RHICommandBufferPool::Get("Overlay randomized list");
                auto *native = static_cast<D3DCommandBuffer *>(recording.get());
                for (u32 step = 0u; step < 12u; ++step)
                {
                    const auto &resource = resources[random() % resources.size()];
                    const u32 subresource = random() % 3u ? random() % resource._subresource_count : kTotalSubRes;
                    native->RequireState(resource, kStates[random() % std::size(kStates)], subresource);
                    if (step == 4u) native->UavBarrier(resource);
                    if (step == 8u) native->AliasingBarrier({}, {});
                }
                native->FinishValidationRecording();
                commands.push_back(std::move(recording));
            }
            CheckOverlayBatch("random", initial, commands, csv);
            release(commands);
        }
        for (const u32 lists : {100u, 256u})
        {
            Vector<Ref<RHICommandBuffer>> commands;
            for (u32 list = 0u; list < lists; ++list)
            {
                auto recording = RHICommandBufferPool::Get("Overlay repeated resource");
                auto *native = static_cast<D3DCommandBuffer *>(recording.get());
                native->RequireState(resources.back(), list & 1u ? EResourceState::kCopyDest : EResourceState::kAllShaderResource);
                native->FinishValidationRecording();
                commands.push_back(std::move(recording));
            }
            CheckOverlayBatch(lists == 100u ? "repeat-100" : "large-256", {}, commands, csv);
            release(commands);
        }
        {
            Vector<Ref<RHICommandBuffer>> commands(2u);
            std::barrier start(2);
            Vector<std::thread> workers;
            for (u32 worker = 0u; worker < 2u; ++worker)
                workers.emplace_back([&, worker]
                {
                    start.arrive_and_wait();
                    commands[worker] = RHICommandBufferPool::Get("Overlay worker recording");
                    auto *native = static_cast<D3DCommandBuffer *>(commands[worker].get());
                    native->RequireState(resources.back(), worker ? EResourceState::kCopySource : EResourceState::kUnorderedAccess, worker);
                    native->FinishValidationRecording();
                });
            for (auto &worker : workers) worker.join();
            std::reverse(commands.begin(), commands.end());
            CheckOverlayBatch("two-recorders", {}, commands, csv);
            release(commands);
        }
        {
            D3DQueueResourceStateTracker base;
            { auto discarded = base.CreateOverlay(); discarded.SetExternalState(resources.front(), EResourceState::kCopyDest); }
            RequirePool(base.States().empty(), "Discarded overlay polluted its base");
            csv << "discard,0,1,1,1,0,1\n";
        }
        std::ofstream timing(directory / "overlay-timing.csv");
        timing << "history,round,sample,touched,overlay_entries,new_states,full_copy_ms,full_submit_ms,overlay_submit_ms\n";
        for (u32 history : {4u, 16u, 1000u, 10000u})
            for (u32 touched : {1u, 4u})
                for (u32 round = 0u; round < 3u; ++round)
                {
                    D3DQueueResourceStateTracker reference, base;
                    D3DQueueResourceStateTracker::StateMap initial;
                    for (u32 index = 0u; index < history - resources.size(); ++index)
                        initial.emplace(ResourceStateId{0xD0000000u + index, 1u}, ResourceState{});
                    for (const auto &resource : resources) initial.emplace(resource._state_id, ResourceState{});
                    reference.SetValidationStates(initial);
                    base.SetValidationStates(std::move(initial));
                    auto recording = RHICommandBufferPool::Get("Overlay timing local");
                    auto *native = static_cast<D3DCommandBuffer *>(recording.get());
                    for (u32 index = 0u; index < touched; ++index)
                    {
                        native->RequireState(resources[index], EResourceState::kCopyDest);
                        native->RequireState(resources[index], EResourceState::kAllShaderResource);
                    }
                    native->FinishValidationRecording();
                    for (u32 sample = 0u; sample < 110u; ++sample)
                    {
                        auto old_boundary = RHICommandBufferPool::Get("Full-copy timing"), new_boundary = RHICommandBufferPool::Get("Overlay timing");
                        auto *old_cmd = static_cast<D3DCommandBuffer *>(old_boundary.get()), *new_cmd = static_cast<D3DCommandBuffer *>(new_boundary.get());
                        double copy_ms = 0.0, full_ms = 0.0, overlay_ms = 0.0;
                        size_t overlay_entries = 0u, new_states = 0u;
                        const auto measure_full = [&]
                        {
                            const auto begin = std::chrono::steady_clock::now();
                            {
                                auto planned = reference;
                                copy_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                                planned.ResolveInitialBarriers(*old_cmd, native->StateTracker());
                                planned.CommitFinalStates(native->StateTracker());
                                reference.CommitFinalStates(native->StateTracker());
                            }
                            full_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                        };
                        const auto measure_overlay = [&]
                        {
                            const auto begin = std::chrono::steady_clock::now();
                            {
                                auto planned = base.CreateOverlay();
                                planned.ResolveInitialBarriers(*new_cmd, native->StateTracker());
                                planned.CommitFinalStates(native->StateTracker());
                                planned.PrepareCommit();
                                overlay_entries = planned.States().size();
                                new_states = planned.NewStateCount();
                                planned.CommitPrepared();
                            }
                            overlay_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
                        };
                        if (sample & 1u) { measure_overlay(); measure_full(); }
                        else { measure_full(); measure_overlay(); }
                        RequirePool(EqualQueueStates(reference.States(), base.States()) && overlay_entries == touched && new_states == 0u,
                            "Timing state mismatch");
                        if (sample >= 10u)
                            timing << history << ',' << round << ',' << sample - 10u << ',' << touched << ',' << overlay_entries << ',' << new_states << ','
                                   << copy_ms << ',' << full_ms << ',' << overlay_ms << '\n';
                        old_cmd->FinishValidationRecording();
                        new_cmd->FinishValidationRecording();
                        RHICommandBufferPool::Release(old_boundary);
                        RHICommandBufferPool::Release(new_boundary);
                    }
                    RHICommandBufferPool::Release(recording);
                }
        {
            // Real concurrent submission requests use the production mutex and queue, not the pure-data differential path.
            native_context.EnableValidationStatistics(true);
            const u64 first_fence = context.GetFenceValueCPU();
            std::barrier start(2);
            Vector<std::thread> workers;
            std::atomic<u32> completed{0u};
            for (u32 worker = 0u; worker < 2u; ++worker)
                workers.emplace_back([&, worker]
                {
                    start.arrive_and_wait();
                    for (u32 list = 0u; list < 32u; ++list)
                    {
                        auto recording = RHICommandBufferPool::Get("Overlay concurrent submit");
                        static_cast<D3DCommandBuffer *>(recording.get())->RequireState(resources[0],
                            worker ? EResourceState::kCopyDest : EResourceState::kAllShaderResource);
                        context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
                        RHICommandBufferPool::Release(recording);
                        ++completed;
                    }
                });
            for (auto &worker : workers) worker.join();
            const auto stats = native_context.ReadValidationStatistics();
            RequirePool(completed.load() == 64u && stats._submits == 64u && stats._touched_states == 64u &&
                stats._resource_list_touches == 64u && stats._new_state_entries == 1u, "Concurrent submission requests incomplete");
            std::ofstream(directory / "concurrent-submit.json") << "{\"workers\":2,\"completed\":" << completed.load() << ",\"submits\":"
                << stats._submits << ",\"touches\":" << stats._touched_states << ",\"new_states\":" << stats._new_state_entries
                << ",\"first_fence\":" << first_fence << ",\"last_fence\":" << context.GetFenceValueCPU()
                << ",\"completed_fence\":" << context.GetFenceValueGPU() << ",\"transitions\":" << stats._transition_count << "}\n";
            native_context.EnableValidationStatistics(false);
        }
#endif
    }

    inline void RunSubmissionFailure(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<D3DContext &>(context);
        context.EndFrame();
        context.WaitForGpu();
        auto resource = CreateBaselineResource(native_context.GetDevice(), 0x800200u);
        const auto id = resource._state_id;
        auto recording = RHICommandBufferPool::Get("Overlay pre-execute failure");
        static_cast<D3DCommandBuffer *>(recording.get())->RequireState(resource, EResourceState::kCopyDest);
        const auto before = context.GetFenceValueCPU();
        native_context.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kBeforeExecute);
        bool rejected = false;
        try { context.ExecuteRHICommandBuffers({recording.get()}); }
        catch (const std::runtime_error &) { rejected = true; }
        RequirePool(rejected && !native_context.ValidationSubmissionStopped() && !native_context.ValidationHasResourceState(id) &&
            context.GetFenceValueCPU() == before, "Pre-execute failure published a state/Fence or stopped a healthy queue");
        context.WaitForFence(context.ExecuteRHICommandBuffers({recording.get()}));
        RequirePool(native_context.ValidationHasResourceState(id), "Retry after pre-execute failure failed");
        RHICommandBufferPool::Release(recording);
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        auto upload = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD);
        auto readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        FillUpload(upload.Get(), 123u);
        recording = RHICommandBufferPool::Get("Overlay post-execute signal failure");
        auto *native = static_cast<D3DCommandBuffer *>(recording.get());
        native->RequireState(resource, EResourceState::kCopyDest);
        native->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload.Get(), 0u, 256u);
        native->RequireState(resource, EResourceState::kCopySource);
        native->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, resource.Get(), 0u, 256u);
        native_context.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kAfterExecute);
        rejected = false;
        try { context.ExecuteRHICommandBuffers({recording.get()}); }
        catch (const std::runtime_error &) { rejected = true; }
        RequirePool(rejected && native_context.ValidationSubmissionStopped() && !recording->IsReady(), "Unfenced execution was reusable");
        resource.Reset();
        RHICommandBufferPool::Release(recording);
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        bool stopped = false;
        try { context.ExecuteRHICommandBuffers({}); }
        catch (const std::runtime_error &) { stopped = true; }
        RequirePool(stopped && !recording->IsReady(), "Stopped queue accepted more work or released unfenced resources");
        context.WaitForGpu(); // An explicit drain is allowed; no rollback or implicit wait in the failure handler.
        CheckReadback(readback.Get(), 123u);
        std::ofstream(directory / "submission-failure.json") << "{\"before_execute_rejected\":true,\"retry_passed\":true,"
            "\"after_execute_stopped\":true,\"unfenced_recording_pinned\":true,\"gpu_words_checked\":64}\n";
#endif
    }
}
