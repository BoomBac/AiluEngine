#include "RHI/DX12/D3DCommandBuffer.h"
#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
#include "Framework/Common/RenderDebugConfig.h"
#include "Framework/Common/ResourceMgr.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/RenderQueue.h"
#include "Render/RenderingData.h"
#include "pch.h"

namespace Ailu::RHI::DX12
{
    D3DCommandBuffer::D3DCommandBuffer(String name,ECommandBufferType type) : RHICommandBuffer(name,type)
    {
        _dx_cmd_type = (D3D12_COMMAND_LIST_TYPE)type;
        auto dev = dynamic_cast<D3DContext*>(g_pGfxContext)->GetDevice();
        ThrowIfFailed(dev->CreateCommandAllocator(_dx_cmd_type, IID_PPV_ARGS(_p_alloc.GetAddressOf())));
        ThrowIfFailed(dev->CreateCommandList(0, _dx_cmd_type, _p_alloc.Get(), nullptr,
                                             IID_PPV_ARGS(_p_cmd.GetAddressOf())));
        ThrowIfFailed(_p_cmd->Close());
        _is_cmd_closed = true;
        _is_submitted = false;
        _upload_buf = MakeScope<UploadBuffer>(std::format("CmdUploadBuffer_{}", _id));
        _cur_cbv_heap_id = -1;
        _fence_value = 0u;
        _barrier_cache.reserve(64u);
        _is_executed = false;
    }

    void D3DCommandBuffer::Clear()
    {
        AL_ASSERT(IsReady());
        ReleaseTrackedResources();
        RHICommandBuffer::Clear();
        ThrowIfFailed(_p_alloc->Reset());
        ThrowIfFailed(_p_cmd->Reset(_p_alloc.Get(), nullptr));
        _cur_cbv_heap_id = -1;
        _is_cmd_closed = false;
        _allocations.clear();
        _temp_allocs.clear();
        _upload_buf->Reset();
        _state_tracker.Clear();
        _first_recording_group_name.clear();
        _recording_group_name.clear();
        _first_group_submission_index = 0u;
        _last_group_submission_index = 0u;
        _has_recorded_group = false;
        _fence_value = 0u;
        _is_submitted = false;
        _submission_started = false;
        _is_executed = false;
        _barrier_cache.clear();
        _is_batching_barriers = false;
#if defined(_DEBUG)
        _capture_validation_barriers = false;
        _validation_barriers.clear();
        _validation_statistics_enabled = static_cast<D3DContext &>(GraphicsContext::Get()).ValidationStatisticsEnabled();
        _validation_barrier_counts = {};
#endif
#if AILU_ENABLE_FRAME_DEBUGGER
        SetCaptureWriter(nullptr);
#endif
        ResetGraphicsStateCache();
        _recording_context.Clear();
        _statistics.Reset();
        _profiler_stack.clear();
        _uploaded_buffer_versions.clear();
        _post_submit_callbacks.clear();
        _external_gpu_signals.clear();
        _external_gpu_waits.clear();
        auto &allocator = D3DDescriptorMgr::Get().GpuAllocator();
        _default_descriptor_recording = allocator.BeginRecording(std::move(_default_descriptor_recording));
        _descriptor_recordings.emplace_back(&allocator, _default_descriptor_recording);
    }

    D3DCommandBuffer::~D3DCommandBuffer()
    {
        // Context teardown drains the GPU before the command pool and descriptor manager are destroyed.
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->CancelRecording(recording);
        for (auto handle: _released_temp_rts) RenderTexture::ReleaseTempRT(handle);
    }

    void D3DCommandBuffer::CancelRecording()
    {
        if (_submission_started || _is_submitted)
        {
            if (IsReady()) _descriptor_recordings.clear();
            return;
        }
        Close();
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->CancelRecording(recording);
        _descriptor_recordings.clear();
        for (auto handle: _released_temp_rts) RenderTexture::ReleaseTempRT(handle);
        _released_temp_rts.clear();
        _post_submit_callbacks.clear();
        _external_gpu_signals.clear();
        _external_gpu_waits.clear();
        ReleaseTrackedResources();
    }

    void D3DCommandBuffer::MarkSubmissionStarted()
    {
        if (_submission_started) throw std::logic_error("Command list has already entered queue execution");
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->MarkExecuting(recording);
        _submission_started = true;
    }

    void D3DCommandBuffer::ReleaseTrackedResources()
    {
        if (!IsReady()) return;
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->CancelRecording(recording);
        _descriptor_recordings.clear();
        if (_default_descriptor_recording) _default_descriptor_recording->_resources.clear();
        _state_tracker.ReleaseRecordedResources();
        _barrier_resources.clear();
        _pipeline_objects.clear();
        _upload_version_resources.clear();
        _uploaded_buffer_versions.clear();
    }

    void D3DCommandBuffer::Close()
    {
        if (!_is_cmd_closed)
        {
            ThrowIfFailed(_p_cmd->Close());
            _is_cmd_closed = true;
        }
    }
    void D3DCommandBuffer::AllocConstBuffer(const String& name,u32 size, u8 *data)
    {
//        if (_allocations.contains(name) && _allocations[name]._size >= size)
//        {
//            _allocations[name].SetData(data, size);
//        }
//        else
//        {
//            auto alloc = _upload_buf->Allocate(size,256);
//            alloc.SetData(data,size);
//            _allocations[name] = alloc;
//        }
        auto alloc = _upload_buf->Allocate(size,256);
        alloc.SetData(data,size);
        _allocations[name] = alloc;
    }

    UploadBuffer::Allocation D3DCommandBuffer::AllocConstBuffer(const u8* data, u32 size)
    {
        auto alloc = _upload_buf->Allocate(size,256);
        alloc.SetData(data,size);
        _temp_allocs.emplace_back(alloc);
        return _temp_allocs.back();
    }

    void D3DCommandBuffer::Finalize()
    {
        _recording_context.RenderingStatesData().MergeTo(Render::RenderingStates::RenderData());
        _statistics.MergeTo(Render::RenderingStates::RenderData());
        _is_executed = true;
    }

    void D3DCommandBuffer::AdoptTempRTLeases(Vector<Render::RTHandle> &leases)
    {
        if (_released_temp_rts.empty())
        {
            _released_temp_rts.swap(leases);
            return;
        }
        // A failed append leaves the source group owning its original leases for cancellation.
        _released_temp_rts.insert(_released_temp_rts.end(), leases.begin(), leases.end());
        leases.clear();
    }

    void D3DCommandBuffer::RunPostSubmitCallbacks(u64 fence_value)
    {
        // Pool lease release permits future recording; native resource references remain pinned to this list's fence.
        for (auto handle: _released_temp_rts) RenderTexture::ReleaseTempRT(handle);
        _released_temp_rts.clear();
        std::exception_ptr failure;
        for (auto &callback: _post_submit_callbacks)
        {
            try { callback(fence_value); }
            catch (...) { if (!failure) failure = std::current_exception(); }
        }
        _post_submit_callbacks.clear();
        if (failure) std::rethrow_exception(failure);
    }

    void D3DCommandBuffer::MarkSubmitted(u64 fence_value)
    {
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->SubmitRecording(recording, fence_value);
        _fence_value = fence_value;
        _is_submitted = true;
    }

    void D3DCommandBuffer::UavBarrier()
    {
        _barrier_cache.emplace_back(CD3DX12_RESOURCE_BARRIER::UAV(nullptr));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::UavBarrier(const D3DResource &resource)
    {
        if (!resource)
            return;
        _barrier_resources.emplace_back(resource._resource);
        _barrier_cache.emplace_back(CD3DX12_RESOURCE_BARRIER::UAV(resource.Get()));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::FlushResourceBarriers()
    {
        if (_barrier_cache.empty())
            return;

        // A batch can legitimately hold several transitions for the same subresource, e.g. a pass that reads a
        // resource and then writes it.  Nothing is recorded between them, so the intermediate state is never
        // observable and the chain collapses to its endpoints.  D3D12 additionally flags a repeated subresource
        // inside one ResourceBarrier call, so collapsing both satisfies the debug layer and removes driver work.
        u32 write_index = 0u;
        for (u32 read_index = 0u; read_index < _barrier_cache.size(); ++read_index)
        {
            const D3D12_RESOURCE_BARRIER incoming = _barrier_cache[read_index];
            if (incoming.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
            {
                bool merged = false;
                for (u32 probe = write_index; probe-- > 0u;)
                {
                    D3D12_RESOURCE_BARRIER &existing = _barrier_cache[probe];
                    // UAV/aliasing barriers are ordering boundaries, even when they name another resource.
                    if (existing.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
                        break;
                    if (existing.Transition.pResource != incoming.Transition.pResource)
                        continue;
                    // Whole-resource transitions overlap every mip/array slice; never merge across one.
                    if (existing.Transition.Subresource != incoming.Transition.Subresource)
                    {
                        if (existing.Transition.Subresource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES ||
                            incoming.Transition.Subresource == D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES)
                            break;
                        continue;
                    }
                    // The chain has to be contiguous, otherwise the two transitions describe different timelines.
                    if (existing.Transition.StateAfter != incoming.Transition.StateBefore)
                        break;
                    existing.Transition.StateAfter = incoming.Transition.StateAfter;
                    merged = true;
                    break;
                }
                if (merged)
                    continue;
            }
            _barrier_cache[write_index++] = incoming;
        }
        _barrier_cache.resize(write_index);

        // A chain that folds back onto its own source state carries no information at all.
        _barrier_cache.erase(std::remove_if(_barrier_cache.begin(), _barrier_cache.end(),
                                            [](const D3D12_RESOURCE_BARRIER &barrier)
                                            {
                                                return barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                                                       barrier.Transition.StateBefore == barrier.Transition.StateAfter;
                                            }),
                              _barrier_cache.end());
        if (_barrier_cache.empty())
            return;

        // Surviving entries keep their recording order; D3D12 executes the array in order.
#if defined(_DEBUG)
        if (_capture_validation_barriers)
            _validation_barriers.insert(_validation_barriers.end(), _barrier_cache.begin(), _barrier_cache.end());
        if (_validation_statistics_enabled)
            for (const auto &barrier : _barrier_cache)
                ++_validation_barrier_counts[barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION ? 0u :
                                            barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV ? 1u : 2u];
#endif
        _p_cmd->ResourceBarrier(static_cast<UINT>(_barrier_cache.size()), _barrier_cache.data());
        _barrier_cache.clear();
    }

    void D3DCommandBuffer::AliasingBarrier(const D3DResource &before, const D3DResource &after)
    {
        if (before) _barrier_resources.emplace_back(before._resource);
        if (after) _barrier_resources.emplace_back(after._resource);
        _barrier_cache.emplace_back(CD3DX12_RESOURCE_BARRIER::Aliasing(before.Get(), after.Get()));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::RecordQueueTransition(const D3DResource &resource, Render::EResourceState before_state,
                                                  Render::EResourceState after_state, u32 sub_res)
    {
        if (!resource)
            return;
        if (before_state == after_state)
            return;
        _barrier_cache.emplace_back(CD3DX12_RESOURCE_BARRIER::Transition(
            resource.Get(), D3DConvertUtils::FromALResState(before_state),
            D3DConvertUtils::FromALResState(after_state), sub_res));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::RequireState(const D3DResource &resource, Render::EResourceState state, u32 sub_res)
    {
        if (!resource)
            return;
        _state_tracker.RequireState(resource, state, sub_res);
        BeginResourceBarrierBatch();
        for (const auto &transition: _state_tracker.Transitions())
            RecordQueueTransition(resource, transition._before, transition._after, transition._subresource);
        EndResourceBarrierBatch();
    }

    void D3DCommandBuffer::UploadDataToBuffer(void *src, u64 src_size, const D3DResource &resource)
    {
        if (src == nullptr || src_size == 0u || !resource)
            return;
        D3D12_HEAP_PROPERTIES heap{};
        ThrowIfFailed(resource->GetHeapProperties(&heap, nullptr));
        if (resource->GetDesc().Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || src_size > resource->GetDesc().Width ||
            heap.Type != D3D12_HEAP_TYPE_DEFAULT)
            throw std::invalid_argument("Buffer copy upload requires a GPUOnly destination and an in-bounds byte range");
        auto alloc = _upload_buf->Allocate(src_size,256);
        alloc.SetData(src,src_size);
        RequireState(resource, Render::EResourceState::kCopyDest);
        _p_cmd->CopyBufferRegion(resource.Get(), 0u, alloc._page_res, alloc._offset, src_size);
    }

    bool D3DCommandBuffer::EnsureBufferVersion(D3DGPUBuffer *buffer, const BufferDataVersion &version)
    {
        if (buffer == nullptr || !version.IsValid())
            return true;
        if (buffer->GetResourceDesc()._memory == RHI::EMemoryUsage::kCpuUpload)
        {
            bool found = false;
            for (auto &entry : _upload_version_resources)
            {
                if (entry._handle == buffer->Handle() && entry._generation == version._generation)
                {
                    if (entry._selected) return true;
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                auto resource = buffer->ApplyUploadVersion(version);
                _upload_version_resources.push_back({buffer->Handle(), version._generation, std::move(resource), true});
            }
            for (auto &entry : _upload_version_resources)
                if (entry._handle == buffer->Handle()) entry._selected = entry._generation == version._generation;
            // A GPU-backed vertex stream may now resolve to a different native address without changing its shared wrapper.
            _active_vb = nullptr;
            return true;
        }
        for (auto &[handle, generation] : _uploaded_buffer_versions)
        {
            if (handle != buffer->Handle()) continue;
            if (generation != version._generation)
            {
                ApplyBufferVersion(buffer, version);
                generation = version._generation;
            }
            return true;
        }
        ApplyBufferVersion(buffer, version);
        _uploaded_buffer_versions.emplace_back(buffer->Handle(), version._generation);
        return true;
    }

    bool D3DCommandBuffer::HasBufferVersion(const D3DGPUBuffer *buffer) const
    {
        if (buffer == nullptr) return false;
        for (const auto &entry : _upload_version_resources)
            if (entry._handle == buffer->Handle() && entry._selected) return true;
        for (const auto &[handle, generation] : _uploaded_buffer_versions)
            if (handle == buffer->Handle()) return true;
        return false;
    }

    const D3DResource &D3DCommandBuffer::ResolveBufferResource(const D3DGPUBuffer *buffer) const
    {
        if (buffer == nullptr) throw std::invalid_argument("Buffer resource resolution requires an owner");
        for (const auto &entry : _upload_version_resources)
            if (entry._handle == buffer->Handle() && entry._selected) return entry._resource;
        return buffer->Resource();
    }

    void D3DCommandBuffer::ApplyBufferVersion(D3DGPUBuffer *buffer, const BufferDataVersion &version)
    {
        if (buffer == nullptr || !version.IsValid())
            return;
        auto *upload_page = version._upload._native_page.As<ID3D12Resource>();
        if (upload_page == nullptr || !buffer->Resource())
            return;
        if (const auto *error = RHI::ValidateBufferRange(buffer->GetResourceDesc(), 0, version._size)) throw std::invalid_argument(error);
        if (buffer->GetResourceDesc()._memory == RHI::EMemoryUsage::kCpuUpload)
        {
            EnsureBufferVersion(buffer, version);
            return;
        }
        if (!RHI::HasAnyFlags(buffer->GetResourceDesc()._usage, RHI::EBufferUsage::kCopyDestination) ||
            buffer->GetResourceDesc()._memory != RHI::EMemoryUsage::kGpuOnly)
            throw std::invalid_argument("Buffer data version requires copy destination usage");
        RequireState(buffer->Resource(), Render::EResourceState::kCopyDest);
        RetainResource(upload_page);
        _p_cmd->CopyBufferRegion(buffer->Resource().Get(), 0u, upload_page, version._upload._offset, version._size);
    }

    void D3DCommandBuffer::ResetRenderTarget()
    {
        _recording_context.ResetRenderTargetState();
        _active_render_targets.clear();
        for(u16 i = 0; i < RenderConstants::kMaxMRTNum; i++)
        {
            _colors[i] = nullptr;
        }
        _depth = nullptr;
        _color_count = 0u;
    }
    bool D3DCommandBuffer::IsReady() const
    {
        if (!_is_submitted)
            return !_submission_started;
        return GraphicsContext::Get().GetFenceValueGPU() >= _fence_value;
    }
}// namespace Ailu::RHI::DX12
