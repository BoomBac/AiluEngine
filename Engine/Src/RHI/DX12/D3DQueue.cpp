#include "Render/RenderFrameContext.h"
#include "RHI/DX12/D3DContext.h"
#include "Framework/Common/MemoryDebugService.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/D3DGPUTimer.h"
#include "RHI/DX12/dxhelper.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Profiler.h"
#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
#include <chrono>
#include <exception>
#include <limits>
#include <stdexcept>

using namespace Ailu::Render;

namespace Ailu::RHI
{
    std::uint64_t RHIQueue::Submit(std::span<Render::RHICommandBuffer *const> commands)
    {
        _context.RequireActiveDevice();
        return _context.SubmitCommandBuffersImpl(commands);
    }
    std::uint64_t RHIQueue::SubmittedValue() const { return _context.GetFenceValueCPU(); }
    std::uint64_t RHIQueue::CompletedValue() const
    {
        _context.RequireActiveDevice();
        const auto value = _context.GetFenceValueGPU();
        if (value == std::numeric_limits<std::uint64_t>::max()) throw std::runtime_error("Queue device was removed");
        return value;
    }
    bool RHIQueue::IsComplete(std::uint64_t value) const { return CompletedValue() >= value; }
    void RHIQueue::Wait(std::uint64_t value)
    {
        _context.RequireActiveDevice();
        if (value > SubmittedValue()) throw std::invalid_argument("Cannot wait for a fence value this queue has not submitted");
        _context.WaitForFenceImpl(value);
        if (!IsComplete(value)) throw std::runtime_error("Queue wait did not complete");
    }
    void RHIQueue::WaitIdle() { _context.WaitForGpuImpl(); }
}

namespace Ailu::RHI::DX12
{
    using Render::RHICommandBufferPool;

    u64 D3DContext::ExecuteRHICommandBuffers(const Vector<RHICommandBuffer *> &cmds) { return _queue_service.Submit(cmds); }
    void D3DContext::WaitForGpu() { _queue_service.WaitIdle(); }
    void D3DContext::WaitForFence(u64 value) { WaitForFenceImpl(value); }

    u64 D3DContext::SubmitCommandBuffersImpl(std::span<RHICommandBuffer *const> cmds)
    {
        const bool submission_timing = _submission_gpu_timing_enabled.load(std::memory_order_acquire);
        auto *submission_timer = submission_timing ? static_cast<D3DGPUTimer *>(_p_gpu_timer.get()) : nullptr;
        Vector<ID3D12CommandList *> native_cmds;
        Vector<D3DCommandBuffer *> d3d_cmds;
        native_cmds.reserve(cmds.size() * 2u);
        d3d_cmds.reserve(cmds.size());
        for (u32 cmd_ordinal = 0u; cmd_ordinal < cmds.size(); ++cmd_ordinal)
        {
            RHICommandBuffer *cmd = cmds[cmd_ordinal];
            if (cmd == nullptr || cmd->IsExecuted())
                continue;
            auto d3dcmd = static_cast<D3DCommandBuffer *>(cmd);
            if (submission_timing && !d3dcmd->HasSubmissionGpuFrame() && IsFrontendOwnerThread() && HasProducingFrame())
            {
                // Main immediate copies can precede Worker recording. Attribute timing only, never resource/allocator ownership.
                const auto &frontend = GetProducingFrameContext();
                const Render::FrameTicket ticket{frontend._frame_index, frontend._frame_slot, frontend._slot_epoch};
                if (ticket.IsValid() && ticket._slot_index < 3u)
                    d3dcmd->SetSubmissionGpuFrame(ticket, false);
            }
            {
                PROFILE_BLOCK_CPU("CloseCommandLists");
                try
                {
                    if (submission_timing && d3dcmd->HasSubmissionGpuFrame() && d3dcmd->IsSubmissionGpuTerminal())
                    {
                        if (d3dcmd->IsClosedForSubmission())
                            submission_timer->SubmissionTimingFailed(d3dcmd->SubmissionGpuTicket());
                        else
                            submission_timer->RecordSubmissionEnd(d3dcmd->NativeCmdList(), d3dcmd->SubmissionGpuTicket(), GetFenceValueGPU());
                    }
                    d3dcmd->Close();
                }
                catch (...)
                {
                    if (submission_timing && d3dcmd->HasSubmissionGpuFrame())
                        submission_timer->SubmissionTimingFailed(d3dcmd->SubmissionGpuTicket());
                    throw;
                }
                d3d_cmds.emplace_back(d3dcmd);
            }
        }
        if (d3d_cmds.empty())
        {
            std::lock_guard submit_lock(_command_submit_mtx);
            if (_submission_failed) throw std::runtime_error("Queue submission stopped after an unfenced execution");
            return _fence_value;
        }

        Vector<Ref<RHICommandBuffer>> queue_state_cmds;
        queue_state_cmds.reserve(d3d_cmds.size());
        u64 submitted_fence = 0u;
        auto submit_begin_time = std::chrono::high_resolution_clock::now();
        {
            PROFILE_BLOCK_CPU("QueueResourceState")
            std::lock_guard submit_lock(_command_submit_mtx);
            if (_submission_failed) throw std::runtime_error("Queue submission stopped after an unfenced execution");
            bool execution_started = false;
            try
            {
#if defined(_DEBUG)
                const auto validation_resolve_begin = ValidationStatisticsEnabled() ? std::chrono::steady_clock::now() :
                    std::chrono::steady_clock::time_point{};
#endif
                const u64 completed_fence = _p_cmd_buffer_fence->GetCompletedValue();
                if (completed_fence == UINT64_MAX)
                {
                    _submission_failed = true;
                    _gpu_memory_allocator->MarkSubmissionFailed();
                    ReportDeviceRemoved(m_device->GetDeviceRemovedReason(), "Queue submission observed device-removal fence sentinel");
                    throw std::runtime_error("GPU device removal is not allocation completion");
                }
                _queue_state_tracker.CollectRetiredStates(completed_fence, _fence_value);
                _gpu_memory_allocator->Collect(completed_fence, _fence_value);

                // Walk only the closed lists' exact native owners. Deduplicate before any native tag/allocator lookup.
                _submit_memory_uses.clear();
                _submit_seen_native_resources.Reset();
                if (_gpu_memory_allocator->HasPendingActivations())
                {
                    for (u32 list_index = 0u; list_index < d3d_cmds.size(); ++list_index)
                    {
                        auto *recording = d3d_cmds[list_index];
                        const auto append_use = [&](ID3D12Resource *resource)
                        {
                            if (_submit_seen_native_resources.Insert(resource))
                                _submit_memory_uses.push_back({list_index, resource});
                        };
                        recording->StateTracker().ForEachState([&](const ResourceStateId &, const LocalResourceState &state)
                        {
                            append_use(state._resource.Get());
                        });
                        for (const auto &resource : recording->_barrier_resources) append_use(resource.Get());
                        for (const auto &[allocator, descriptor_recording] : recording->_descriptor_recordings)
                            if (descriptor_recording)
                                for (const auto &resource : descriptor_recording->_resources) append_use(resource.Get());
                    }
                }
                GpuActivationPlan activation_plan;
                _gpu_memory_allocator->PrepareActivationPlan(_submit_memory_uses, activation_plan);
                size_t activation_cursor = 0u;
#if defined(_DEBUG)
                Vector<GpuActivationTraceEntry> pending_activation_trace;
#endif
                auto planned_queue_states = _queue_state_tracker.CreateOverlay();
                for (u32 list_index = 0u; list_index < d3d_cmds.size(); ++list_index)
                {
                    auto *d3dcmd = d3d_cmds[list_index];
                    Ref<RHICommandBuffer> queue_state_cmd;
                    D3DCommandBuffer *queue_state_d3dcmd = nullptr;
                    const auto ensure_queue_state_cmd = [&]() -> D3DCommandBuffer &
                    {
                        if (queue_state_d3dcmd == nullptr)
                        {
                            queue_state_cmd = RHICommandBufferPool::Get("QueueResourceState");
                            queue_state_d3dcmd = static_cast<D3DCommandBuffer *>(queue_state_cmd.get());
#if defined(_DEBUG)
                            if (_gpu_activation_trace_enabled)
                                queue_state_d3dcmd->CaptureValidationBarriers(true);
#endif
                            queue_state_d3dcmd->BeginResourceBarrierBatch();
                        }
                        return *queue_state_d3dcmd;
                    };
                    try
                    {
                        // The interval starts before this frame's first queue prologue transition/activation, even if it is otherwise empty.
                        const bool has_timing_begin = submission_timing && d3dcmd->HasSubmissionGpuFrame() &&
                            submission_timer->RecordSubmissionBegin(ensure_queue_state_cmd().NativeCmdList(),
                                                                    d3dcmd->SubmissionGpuTicket(), completed_fence);
                        const size_t first_activation = activation_cursor;
                        while (activation_cursor < activation_plan.Entries().size() &&
                               activation_plan.Entries()[activation_cursor]._list_index == list_index)
                        {
                            ensure_queue_state_cmd().ActivatePlacedResource(activation_plan.Entries()[activation_cursor]._resource);
                            ++activation_cursor;
                        }
                        const bool has_initial_transitions =
                            planned_queue_states.ResolveInitialBarriersLazy(ensure_queue_state_cmd, d3dcmd->StateTracker());
                        const bool has_queue_barriers = has_initial_transitions || activation_cursor != first_activation;
                        if (queue_state_d3dcmd != nullptr)
                        {
                            queue_state_d3dcmd->EndResourceBarrierBatch();
#if defined(_DEBUG)
                            if (_gpu_activation_trace_enabled)
                            {
                                const auto &barriers = queue_state_d3dcmd->ValidationBarriers();
                                for (u32 barrier_index = 0u; barrier_index < barriers.size(); ++barrier_index)
                                {
                                    const auto &barrier = barriers[barrier_index];
                                    GpuActivationTraceEntry trace;
                                    trace._list_index = list_index;
                                    trace._barrier_index = barrier_index;
                                    trace._barrier_type = static_cast<u32>(barrier.Type);
                                    ID3D12Resource *resource = nullptr;
                                    if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING)
                                    {
                                        resource = barrier.Aliasing.pResourceAfter;
                                        trace._before_native_resource = reinterpret_cast<u64>(barrier.Aliasing.pResourceBefore);
                                        trace._is_activation = std::any_of(activation_plan.Entries().begin() + first_activation,
                                                                           activation_plan.Entries().begin() + activation_cursor,
                                                                           [&](const auto &entry) { return entry._resource == resource; });
                                    }
                                    else if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
                                    {
                                        resource = barrier.Transition.pResource;
                                        trace._state_before = static_cast<u32>(barrier.Transition.StateBefore);
                                        trace._state_after = static_cast<u32>(barrier.Transition.StateAfter);
                                    }
                                    else if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV)
                                        resource = barrier.UAV.pResource;
                                    trace._native_resource = reinterpret_cast<u64>(resource);
                                    GpuAllocationInfo allocation;
                                    if (resource && _gpu_memory_allocator->TryGetAllocationInfo(resource, allocation))
                                        trace._allocation_id = allocation._allocation_id;
                                    pending_activation_trace.emplace_back(trace);
                                }
                            }
#endif
                        }
                        planned_queue_states.CommitFinalStates(d3dcmd->StateTracker());
                        if (queue_state_d3dcmd != nullptr)
                        {
                            queue_state_d3dcmd->Close();
                            if (has_queue_barriers || has_timing_begin)
                            {
                                native_cmds.emplace_back(queue_state_d3dcmd->NativeCmdList());
                                queue_state_cmds.emplace_back(std::move(queue_state_cmd));
                            }
                            else
                            {
                                RHICommandBufferPool::Release(queue_state_cmd);
                            }
                        }
                        native_cmds.emplace_back(d3dcmd->NativeCmdList());
                    }
                    catch (...)
                    {
                        if (queue_state_cmd)
                            RHICommandBufferPool::Release(queue_state_cmd);
                        throw;
                    }
                }
                planned_queue_states.PrepareCommit();
#if defined(_DEBUG)
                if (_gpu_activation_trace_enabled)
                    _gpu_activation_trace.reserve(_gpu_activation_trace.size() + pending_activation_trace.size());
                if (ValidationStatisticsEnabled())
                {
                    ++_validation_statistics._submits;
                    _validation_statistics._gpu_memory_unique_native_uses += _submit_memory_uses.size();
                    _validation_statistics._gpu_memory_activations += activation_plan.Entries().size();
                    _validation_statistics._submitted_lists += native_cmds.size();
                    _validation_statistics._touched_states += planned_queue_states.States().size();
                    _validation_statistics._new_state_entries += planned_queue_states.NewStateCount();
                    _validation_statistics._resolve_cpu_ms += std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - validation_resolve_begin).count();
                    const auto accumulate_validation = [&](const D3DCommandBuffer *recording)
                    {
                        const auto &counts = recording->ValidationBarrierCounts();
                        _validation_statistics._transition_count += counts[0];
                        _validation_statistics._uav_count += counts[1];
                        _validation_statistics._aliasing_count += counts[2];
                    };
                    for (const auto *recording : d3d_cmds)
                    {
                        _validation_statistics._resource_list_touches += recording->StateTracker().Size();
                        accumulate_validation(recording);
                    }
                    for (const auto &recording : queue_state_cmds)
                        accumulate_validation(static_cast<D3DCommandBuffer *>(recording.get()));
                }
#endif
                if (g_engine_config._enable_pix)
                    PIXBeginEvent(m_commandQueue.Get(), 0u, L"RHICommandBufferBatch");
                {
                    PROFILE_BLOCK_CPU("ExecuteCommandLists")
#if defined(_DEBUG)
                    if (_validation_submission_fault == EValidationSubmissionFault::kBeforeExecute)
                    {
                        _validation_submission_fault = EValidationSubmissionFault::kNone;
                        throw std::runtime_error("Validation failure before queue execution");
                    }
#endif
                    for (D3DCommandBuffer *submitted_cmd : d3d_cmds)
                        for (const auto &wait : submitted_cmd->ExternalGpuWaits())
                            ThrowIfFailed(m_commandQueue->Wait(wait._fence.Get(), wait._value));
                    execution_started = true;
                    for (D3DCommandBuffer *submitted_cmd : d3d_cmds) submitted_cmd->MarkSubmissionStarted();
                    for (const auto &queue_state_cmd : queue_state_cmds)
                        static_cast<D3DCommandBuffer *>(queue_state_cmd.get())->MarkSubmissionStarted();
                    m_commandQueue->ExecuteCommandLists(static_cast<UINT>(native_cmds.size()), native_cmds.data());
#if defined(_DEBUG)
                    if (_validation_submission_fault == EValidationSubmissionFault::kAfterExecute)
                    {
                        _validation_submission_fault = EValidationSubmissionFault::kNone;
                        throw std::runtime_error("Validation completion signal failure after queue execution");
                    }
#endif
                    for (D3DCommandBuffer *submitted_cmd : d3d_cmds)
                        for (const auto &signal : submitted_cmd->ExternalGpuSignals())
                            ThrowIfFailed(m_commandQueue->Signal(signal._fence.Get(), signal._value));
                    {
                        std::lock_guard lock(_cmd_fence_mtx);
                        submitted_fence = ++_fence_value;
                        const HRESULT signal_hr = m_commandQueue->Signal(_p_cmd_buffer_fence.Get(), submitted_fence);
                        ThrowIfFailed(signal_hr);
                    }
                }
                planned_queue_states.CommitPrepared();
                _gpu_memory_allocator->CommitActivationPlan(activation_plan);
#if defined(_DEBUG)
                if (_gpu_activation_trace_enabled)
                    for (auto trace : pending_activation_trace)
                    {
                        trace._submitted_fence = submitted_fence;
                        _gpu_activation_trace.emplace_back(trace); // Capacity was reserved before ExecuteCommandLists.
                    }
#endif
                if (g_engine_config._enable_pix)
                    PIXEndEvent(m_commandQueue.Get());
#if defined(_DEBUG)
                if (ValidationStatisticsEnabled())
                {
                    _validation_statistics._peak_state_entries = std::max<u64>(_validation_statistics._peak_state_entries, _queue_state_tracker.States().size());
                    _validation_statistics._submit_cpu_ms += std::chrono::duration<double, std::milli>(
                        std::chrono::high_resolution_clock::now() - submit_begin_time).count();
                }
#endif
            }
            catch (...)
            {
                if (submission_timing)
                {
                    for (const auto *recording : d3d_cmds)
                    {
                        if (recording->HasSubmissionGpuFrame())
                            submission_timer->SubmissionTimingFailed(recording->SubmissionGpuTicket());
                    }
                }
                if (execution_started)
                {
                    _submission_failed = true; // Executing owners keep native resources pinned until explicit shutdown/drain.
                    _gpu_memory_allocator->MarkSubmissionFailed();
                }
                else
                    for (auto &queue_state_cmd : queue_state_cmds) RHICommandBufferPool::Release(queue_state_cmd);
                throw;
            }
        }
        auto submit_end_time = std::chrono::high_resolution_clock::now();
        auto &stats = d3d_cmds.front()->RecordingContext().RenderingStatesData();
        stats.CommandListCount += static_cast<u32>(native_cmds.size());
        ++stats.CommandSubmitCount;
        ++stats.CommandFenceSignalCount;
        stats.CommandSubmissionTimeMs += std::chrono::duration<f32, std::milli>(submit_end_time - submit_begin_time).count();
        try
        {
            {
                PROFILE_BLOCK_CPU("PostExecuteCommandLists")
                for (D3DCommandBuffer *d3dcmd: d3d_cmds)
                {
                    d3dcmd->MarkSubmitted(submitted_fence);
                    d3dcmd->Finalize();
                }
            }
            for (auto &queue_state_cmd: queue_state_cmds)
            {
                auto *queue_state_d3dcmd = static_cast<D3DCommandBuffer *>(queue_state_cmd.get());
                queue_state_d3dcmd->MarkSubmitted(submitted_fence);
                queue_state_d3dcmd->Finalize();
                RHICommandBufferPool::Release(queue_state_cmd);
            }
        }
        catch (...)
        {
            std::lock_guard submit_lock(_command_submit_mtx);
            _submission_failed = true;
            _gpu_memory_allocator->MarkSubmissionFailed();
            if (submission_timing)
            {
                for (const auto *recording : d3d_cmds)
                {
                    if (recording->HasSubmissionGpuFrame())
                        submission_timer->SubmissionTimingFailed(recording->SubmissionGpuTicket(), submitted_fence);
                }
            }
            throw;
        }
        // Callback errors must not prevent other submitted owners from receiving their known fence.
        std::exception_ptr callback_failure;
        for (D3DCommandBuffer *d3dcmd: d3d_cmds)
        {
            try { d3dcmd->RunPostSubmitCallbacks(submitted_fence); }
            catch (...) { if (!callback_failure) callback_failure = std::current_exception(); }
        }
        if (submission_timing)
        {
            for (const auto *recording : d3d_cmds)
            {
                if (!recording->HasSubmissionGpuFrame())
                    continue;
                submission_timer->SubmissionTimingSubmitted(recording->SubmissionGpuTicket(), recording->IsSubmissionGpuTerminal(),
                    static_cast<u32>(recording->ExternalGpuWaits().size()), submitted_fence);
                if (callback_failure)
                    submission_timer->SubmissionTimingFailed(recording->SubmissionGpuTicket(), submitted_fence);
            }
        }
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        CollectRetiredResourceStates();
        if (callback_failure) std::rethrow_exception(callback_failure);
        return submitted_fence;
    }

    void D3DContext::WaitForGpuImpl()
    {
        std::lock_guard submit_lock(_command_submit_mtx);
        std::lock_guard lock(_cmd_fence_mtx);
        ++_fence_value;
        const HRESULT signal_hr = m_commandQueue->Signal(_p_cmd_buffer_fence.Get(), _fence_value);
        if (FAILED(signal_hr))
        {
            _submission_failed = true;
            if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
            ThrowIfFailed(signal_hr);
        }
        const auto completed_value = [&]()
        {
            const u64 completed = _p_cmd_buffer_fence->GetCompletedValue();
            if (completed == UINT64_MAX)
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                throw std::runtime_error("GPU device removal is not queue completion");
            }
            return completed;
        };
        if (completed_value() < _fence_value)
        {
            const HRESULT event_hr = _p_cmd_buffer_fence->SetEventOnCompletion(_fence_value, _p_cmd_buffer_fence_event);
            if (FAILED(event_hr))
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                ThrowIfFailed(event_hr);
            }
            const DWORD wait_result = WaitForSingleObjectEx(_p_cmd_buffer_fence_event, INFINITE, FALSE);
            if (wait_result != WAIT_OBJECT_0 || completed_value() < _fence_value)
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                throw std::runtime_error("GPU completion wait did not complete");
            }
        }
        MemoryDebugService::Get().RecordLifecycleMarker("gpu_idle", std::format("fence={}", _fence_value.load()));
    }

    void D3DContext::WaitForFenceImpl(u64 fence_value)
    {
        std::lock_guard lock(_cmd_fence_mtx);
        const auto completed_value = [&]()
        {
            const u64 completed = _p_cmd_buffer_fence->GetCompletedValue();
            if (completed == UINT64_MAX)
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                throw std::runtime_error("GPU device removal is not fence completion");
            }
            return completed;
        };
        if (completed_value() < fence_value)
        {
            const HRESULT event_hr = _p_cmd_buffer_fence->SetEventOnCompletion(fence_value, _p_cmd_buffer_fence_event);
            if (FAILED(event_hr))
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                ThrowIfFailed(event_hr);
            }
            const DWORD wait_result = WaitForSingleObjectEx(_p_cmd_buffer_fence_event, INFINITE, FALSE);
            if (wait_result != WAIT_OBJECT_0 || completed_value() < fence_value)
            {
                _submission_failed = true;
                if (_gpu_memory_allocator) _gpu_memory_allocator->MarkSubmissionFailed();
                throw std::runtime_error("GPU fence wait did not complete");
            }
        }
    }
}
