#include "RHI/DX12/D3DContext.h"
#include "Framework/Common/MemoryDebugService.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/dxhelper.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Profiler.h"
#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
#include <chrono>
#include <exception>
#include <limits>
#include <stdexcept>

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
            {
                PROFILE_BLOCK_CPU("CloseCommandLists");
                d3dcmd->Close();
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
                _queue_state_tracker.CollectRetiredStates(_p_cmd_buffer_fence->GetCompletedValue(), _fence_value);
                auto planned_queue_states = _queue_state_tracker.CreateOverlay();
                for (D3DCommandBuffer *d3dcmd: d3d_cmds)
                {
                    auto queue_state_cmd = RHICommandBufferPool::Get("QueueResourceState");
                    try
                    {
                        auto *queue_state_d3dcmd = static_cast<D3DCommandBuffer *>(queue_state_cmd.get());
                        queue_state_d3dcmd->BeginResourceBarrierBatch();
                        const bool has_queue_barriers =
                            planned_queue_states.ResolveInitialBarriers(*queue_state_d3dcmd, d3dcmd->StateTracker());
                        queue_state_d3dcmd->EndResourceBarrierBatch();
                        planned_queue_states.CommitFinalStates(d3dcmd->StateTracker());
                        if (has_queue_barriers)
                        {
                            queue_state_d3dcmd->Close();
                            native_cmds.emplace_back(queue_state_d3dcmd->NativeCmdList());
                            queue_state_cmds.emplace_back(std::move(queue_state_cmd));
                        }
                        else
                        {
                            queue_state_d3dcmd->Close();
                            RHICommandBufferPool::Release(queue_state_cmd);
                        }
                        native_cmds.emplace_back(d3dcmd->NativeCmdList());
                    }
                    catch (...)
                    {
                        if (queue_state_cmd) RHICommandBufferPool::Release(queue_state_cmd);
                        throw;
                    }
                }
                planned_queue_states.PrepareCommit();
#if defined(_DEBUG)
                if (ValidationStatisticsEnabled())
                {
                    ++_validation_statistics._submits;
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
                        _validation_statistics._resource_list_touches += recording->StateTracker().States().size();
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
                if (execution_started)
                    _submission_failed = true; // Executing owners keep native resources pinned until explicit shutdown/drain.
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
            throw;
        }
        // Callback errors must not prevent other submitted owners from receiving their known fence.
        std::exception_ptr callback_failure;
        for (D3DCommandBuffer *d3dcmd: d3d_cmds)
        {
            try { d3dcmd->RunPostSubmitCallbacks(submitted_fence); }
            catch (...) { if (!callback_failure) callback_failure = std::current_exception(); }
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
        ThrowIfFailed(signal_hr);
        if (_p_cmd_buffer_fence->GetCompletedValue() < _fence_value)
        {
            const HRESULT event_hr = _p_cmd_buffer_fence->SetEventOnCompletion(_fence_value, _p_cmd_buffer_fence_event);
            ThrowIfFailed(event_hr);
            WaitForSingleObjectEx(_p_cmd_buffer_fence_event, INFINITE, FALSE);
        }
        MemoryDebugService::Get().RecordLifecycleMarker("gpu_idle", std::format("fence={}", _fence_value.load()));
    }

    void D3DContext::WaitForFenceImpl(u64 fence_value)
    {
        std::lock_guard lock(_cmd_fence_mtx);
        if (_p_cmd_buffer_fence->GetCompletedValue() < fence_value)
        {
            const HRESULT event_hr = _p_cmd_buffer_fence->SetEventOnCompletion(fence_value, _p_cmd_buffer_fence_event);
            ThrowIfFailed(event_hr);
            WaitForSingleObjectEx(_p_cmd_buffer_fence_event, INFINITE, FALSE);
        }
    }
}
