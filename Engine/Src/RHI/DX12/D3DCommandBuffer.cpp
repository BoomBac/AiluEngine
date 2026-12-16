#include "Framework/Common/Log.h"
#include <algorithm>
#include "Render/ShaderBindingLayout.h"
#include "Render/GpuResourceRegistry.h"
#include "Render/RenderTexturePool.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
#include "Framework/Common/RenderDebugConfig.h"
#include "Framework/Common/AssetSystem.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DCommandAccess.h"
#include "RHI/DX12/D3DContext.h"
#include <d3dx12.h>
#include "RHI/DX12/D3DTexture.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/RenderingData.h"
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#endif
#include "pch.h"
#include <cstdlib>
#include <string_view>
#include <stdexcept>

using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    void D3DCommandBuffer::BindBindingSet(const Render::ShaderBindingLayout &layout, const BindingSetDesc &set, bool compute)
    {
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        if (const auto *error = ValidateBindingSet(layout.ResourceLayout(), set)) throw std::invalid_argument(error);
        auto &manager = D3DDescriptorMgr::Get();
        auto &allocator = manager.GpuAllocator();
        // Establish the owner before resolving publications so a concurrent release cannot retire past this recording.
        GetDescriptorRecording(allocator);
        const auto resolve_resource = [&](const BindingValue &value) -> GpuResource *
        {
            auto *resource = Render::GpuResourceRegistry::Get().Resolve(
                Render::GpuResourceHandle{value._view._resource_index, value._view._resource_generation});
            if (!resource) throw std::invalid_argument("Binding set contains a stale resource handle");
            if (value._type == EBindingType::kSampledTexture || value._type == EBindingType::kStorageTexture)
            {
                auto *texture = dynamic_cast<Render::Texture *>(resource);
                TextureViewDesc desc;
                if (!texture || !texture->TryGetTextureViewDesc(value._view, desc) ||
                    desc._type != (value._type == EBindingType::kStorageTexture ? EViewType::kStorage : EViewType::kSampled))
                    throw std::invalid_argument("Binding set contains a stale or mistyped texture view");
            }
            else
            {
                auto *buffer = dynamic_cast<D3DGPUBuffer *>(resource);
                BufferViewDesc desc;
                if (!buffer || !buffer->TryGetBufferViewDesc(value._view, desc))
                    throw std::invalid_argument("Binding set contains a stale or foreign buffer view");
                const auto type = desc._type == EBufferViewType::kConstant ? EBindingType::kConstantBuffer :
                    desc._type == EBufferViewType::kStorage ? EBindingType::kStorageBuffer :
                    desc._mode == EBufferViewMode::kAccelerationStructure ? EBindingType::kAccelerationStructure : EBindingType::kReadOnlyBuffer;
                if (type != value._type) throw std::invalid_argument("Binding set buffer view type does not match layout");
            }
            return resource;
        };
        // Validate the entire set before changing native root bindings. No per-draw set copies or new root signatures are created here.
        for (const auto &value : set._bindings)
        {
            bool mapped = false;
            for (const auto &mapping : layout.NativeBindings())
            {
                const auto &binding = mapping._binding;
                if (binding._set != value._set || binding._binding != value._binding || binding._type != value._type) continue;
                mapped = true;
                if (mapping._root_slot >= 32u) throw std::invalid_argument("Binding set native root slot exceeds current command capacity");
                if (mapping._kind == Render::EShaderNativeBindingKind::kRootConstantBuffer && value._type != EBindingType::kConstantBuffer)
                    throw std::invalid_argument("Native root CBV mapping has a nonconstant binding type");
                if (binding._count != 1u && !HasBindingFlag(binding._flags, EBindingFlags::kBindless))
                    throw std::invalid_argument("Bounded descriptor arrays require a contiguous table adapter");
            }
            if (!mapped) throw std::invalid_argument("Binding set is missing its shader native mapping");
            if (value._type == EBindingType::kSampler) manager.ResolveSamplerIndex(value._sampler);
            else if (value._bindless.IsValid()) allocator.ResolveBindlessIndex(value._bindless);
            else resolve_resource(value);
        }
        SetDescriptorHeap(manager.GetBindHeap(), 1024u);
        for (const auto &value : set._bindings)
        {
            for (const auto &mapping : layout.NativeBindings())
            {
                const auto &binding = mapping._binding;
                if (binding._set != value._set || binding._binding != value._binding || binding._type != value._type) continue;
                const auto slot = static_cast<u16>(mapping._root_slot);
                if (value._type == EBindingType::kSampler || value._bindless.IsValid())
                {
                    D3D12_GPU_DESCRIPTOR_HANDLE table;
                    if (value._type == EBindingType::kSampler)
                    {
                        table = manager.GetSamplerTable();
                        if (!HasBindingFlag(binding._flags, EBindingFlags::kBindless))
                            table.ptr += static_cast<u64>(manager.ResolveSamplerIndex(value._sampler)) *
                                static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    }
                    else table = BindingRegisterNamespace(value._type) == 2u ? manager.GetBindlessUAVBaseGpuHandle() : manager.GetBindlessSRVBaseGpuHandle();
                    if (compute) _p_cmd->SetComputeRootDescriptorTable(slot, table);
                    else SetGraphicsRootDescriptorTable(slot, table);
                }
                else
                {
                    auto *resource = resolve_resource(value);
                    if (auto *texture = dynamic_cast<Render::Texture *>(resource))
                    {
                        if (!texture->BindTextureView(this, value._view, slot, compute))
                            throw std::invalid_argument("Binding set texture view became invalid during recording");
                    }
                    else
                    {
                        auto *buffer = static_cast<D3DGPUBuffer *>(resource);
                        Render::BindParams params{};
                        params._slot = slot;
                        params._is_compute_pipeline = compute;
                        if (mapping._kind == Render::EShaderNativeBindingKind::kRootConstantBuffer)
                            buffer->BindRootConstantBufferView(this, value._view, params);
                        else buffer->BindBufferView(this, value._view, params);
                    }
                }
            }
        }
    }

    D3DCommandBuffer::D3DCommandBuffer(String name,ECommandBufferType type) : RHICommandBuffer(name,type)
    {
        _dx_cmd_type = (D3D12_COMMAND_LIST_TYPE)type;
        auto &context = *static_cast<D3DContext *>(g_pGfxContext);
        auto *dev = context.GetDevice();
        const char *diagnostics = std::getenv("AILU_DX12_UPLOAD_DIAGNOSTICS");
        const bool diagnostics_enabled = diagnostics != nullptr && std::string_view(diagnostics) == "1";
        const auto before_create = [&](const char *operation)
        {
            if (!diagnostics_enabled)
                return;
            const auto budget = context.QueryDxgiVideoMemoryStats();
            auto *fence = context.SubmissionFence();
            LOG_INFO("[DX12CommandCreate] operation={} owner='{}' command_id={} type={} fence_available={} completed_fence={} cpu_fence={} "
                     "removed_reason=0x{:08X} dxgi_available={} local_usage={} local_budget={} nonlocal_usage={} nonlocal_budget={}",
                     operation, name, ID(), static_cast<u32>(type), fence != nullptr, fence ? fence->GetCompletedValue() : 0u,
                     context.GetFenceValueCPU(), static_cast<u32>(dev->GetDeviceRemovedReason()), budget._available,
                     budget._local_current_usage_bytes, budget._local_budget_bytes,
                     budget._non_local_current_usage_bytes, budget._non_local_budget_bytes);
        };
        const auto check_creation = [&](HRESULT result, const char *operation)
        {
            if (FAILED(result))
            {
                // Pool creation may hold its mutex. Capture the reason now; the pool reports DRED only after unlocking.
                LOG_ERROR("[DX12CommandCreateFailed] operation={} owner='{}' command_id={} hr=0x{:08X} removed_reason=0x{:08X}",
                          operation, name, ID(), static_cast<u32>(result), static_cast<u32>(dev->GetDeviceRemovedReason()));
                ThrowIfFailed(result);
            }
        };
        before_create("CreateCommandAllocator");
        check_creation(dev->CreateCommandAllocator(_dx_cmd_type, IID_PPV_ARGS(_p_alloc.GetAddressOf())), "CreateCommandAllocator");
        before_create("CreateCommandList");
        check_creation(dev->CreateCommandList(0, _dx_cmd_type, _p_alloc.Get(), nullptr, IID_PPV_ARGS(_p_cmd.GetAddressOf())), "CreateCommandList");
        ThrowIfFailed(_p_cmd->Close());
        _is_cmd_closed = true;
        _is_submitted = false;
        _upload_buf = MakeScope<UploadBuffer>(std::format("CmdUploadBuffer_{}", ID()));
        _cur_cbv_heap_id = -1;
        _fence_value = 0u;
        _barrier_cache.reserve(64u);
        _is_executed = false;
    }

    void D3DCommandBuffer::Clear()
    {
        AL_ASSERT(IsReady());
        if (!_is_submitted)
        {
            Close();
            _recording_abandoned = true;
        }
        ReleaseTrackedResources();
        RHICommandBuffer::Clear();
        ThrowIfFailed(_p_alloc->Reset());
        ThrowIfFailed(_p_cmd->Reset(_p_alloc.Get(), nullptr));
        _cur_cbv_heap_id = -1;
        _is_cmd_closed = false;
        _recording_abandoned = false;
        _submission_gpu_ticket = {};
        _submission_gpu_explicit = false;
        _submission_gpu_terminal = false;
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
        for (auto handle: _released_temp_rts) g_pRenderTexturePool->CancelUnsubmittedRT(handle);
    }

    void D3DCommandBuffer::CancelRecording()
    {
        if (_submission_started || _is_submitted)
        {
            if (IsReady()) _descriptor_recordings.clear();
            return;
        }
        Close();
        _recording_abandoned = true;
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->CancelRecording(recording);
        _descriptor_recordings.clear();
        for (auto handle: _released_temp_rts) g_pRenderTexturePool->CancelUnsubmittedRT(handle);
        _released_temp_rts.clear();
        _post_submit_callbacks.clear();
        _external_gpu_signals.clear();
        _external_gpu_waits.clear();
        ReleaseTrackedResources();
    }

    void D3DCommandBuffer::MarkSubmissionStarted()
    {
        if (_recording_abandoned)
            throw std::logic_error("Cannot submit an explicitly abandoned command recording");
        if (_submission_started) throw std::logic_error("Command list has already entered queue execution");
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->MarkExecuting(recording);
        for (auto handle : _released_temp_rts)
            g_pRenderTexturePool->MarkRTSubmissionStarted(handle);
        _submission_started = true;
    }

    void D3DCommandBuffer::ReleaseTrackedResources()
    {
        if (!IsReady() || (!_is_submitted && !_recording_abandoned))
            return;
        for (auto &[allocator, recording] : _descriptor_recordings) allocator->CancelRecording(recording);
        _descriptor_recordings.clear();
        if (_default_descriptor_recording) _default_descriptor_recording->_resources.clear();
        _state_tracker.ReleaseRecordedResources();
        _barrier_resources.clear();
        _constant_buffer_slices.clear();
        _geometry_bindings.clear();
        _last_geometry_bindings.fill(nullptr);
        _pipeline_objects.clear();
        _submission_owners.clear();
        _upload_version_resources.clear();
        _uploaded_buffer_versions.clear();
        if (_is_submitted || _recording_abandoned)
        {
            _allocations.clear();
            _temp_allocs.clear();
            _upload_buf->ReleaseCompletedPages();
        }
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
        for (auto &[allocator, recording] : _descriptor_recordings)
        {
            (void) allocator;
            recording->_statistics.MergeTo(Render::RenderingStates::RenderData());
            recording->_statistics.Reset();
        }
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
        for (auto handle : _released_temp_rts)
            g_pRenderTexturePool->ReleaseSubmittedRT(handle, fence_value);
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
        const ResourceAccessDesc access{EAccessType::kStorageWrite, EPipelineStage::kAllShaders};
        _barrier_cache.emplace_back(BuildD3DOrderingBarrier({EResourceBarrierType::kUavOrdering, access, access}, nullptr, nullptr));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::UavBarrier(const D3DResource &resource)
    {
        if (!resource)
            return;
        _barrier_resources.emplace_back(resource._resource);
        const ResourceAccessDesc access{EAccessType::kStorageWrite, EPipelineStage::kAllShaders};
        _barrier_cache.emplace_back(BuildD3DOrderingBarrier({EResourceBarrierType::kUavOrdering, access, access}, resource.Get(), resource.Get()));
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
#if AILU_ENABLE_FRAME_DEBUGGER
        if (auto *writer = CaptureWriter(); writer != nullptr)
            for (const auto &barrier : _barrier_cache)
            {
                if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING)
                    continue;
                Render::FrameDebugger::ResourceBarrierCapture capture;
                ID3D12Resource *resource = nullptr;
                capture._is_uav = barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV;
                if (capture._is_uav)
                    resource = barrier.UAV.pResource;
                else
                {
                    resource = barrier.Transition.pResource;
                    capture._before = static_cast<u32>(barrier.Transition.StateBefore);
                    capture._after = static_cast<u32>(barrier.Transition.StateAfter);
                    capture._sub_resource = barrier.Transition.Subresource;
                }
                // Native identity is diagnostic only; no live resource pointer is retained by the capture.
                const auto type = resource != nullptr && resource->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_BUFFER
                    ? Render::FrameDebugger::ECaptureObjectType::kBuffer : Render::FrameDebugger::ECaptureObjectType::kTexture;
                capture._resource_id = resource != nullptr ? writer->RegisterObject(resource, type, 0u) : 0u;
                const u32 event_id = writer->RecordBarrierEvent(capture);
                writer->SetEventResult(event_id, Render::FrameDebugger::EFrameEventExecutionResult::kExecuted);
            }
#endif
        _barrier_cache.clear();
    }

    void D3DCommandBuffer::ActivatePlacedResource(ID3D12Resource *resource)
    {
        if (resource == nullptr) throw std::invalid_argument("Placed activation requires an exact native resource");
        RetainResource(resource);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        barrier.Aliasing.pResourceAfter = resource;
        _barrier_cache.emplace_back(barrier);
        if (!_is_batching_barriers) FlushResourceBarriers();
    }

    void D3DCommandBuffer::AliasingBarrier(const D3DResource &before, const D3DResource &after)
    {
        if (before) _barrier_resources.emplace_back(before._resource);
        if (after) _barrier_resources.emplace_back(after._resource);
        _barrier_cache.emplace_back(BuildD3DOrderingBarrier({EResourceBarrierType::kAliasing, {}, {}}, before.Get(), after.Get()));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::RecordQueueTransition(const D3DResource &resource, Render::EResourceState before_state,
                                                  Render::EResourceState after_state, u32 sub_res)
    {
        if (!resource)
            return;
        const auto before_native = D3DConvertUtils::FromALResState(before_state);
        const auto after_native = D3DConvertUtils::FromALResState(after_state);
        if (before_native == after_native)
            return;
        _barrier_cache.emplace_back(CD3DX12_RESOURCE_BARRIER::Transition(
            resource.Get(), before_native, after_native, sub_res));
        if (!_is_batching_barriers)
            FlushResourceBarriers();
    }

    void D3DCommandBuffer::RequireState(const D3DResource &resource, Render::EResourceState state, u32 sub_res)
    {
        if (!resource)
            return;
        // Validation is still required on no-op/first-use requests; native mapping is only needed when emitting a transition.
        if (!Render::IsValidResourceState(state))
            throw std::invalid_argument("Invalid public resource state mask");
        _state_tracker.RequireState(resource, state, sub_res);
        if (_state_tracker.Transitions().empty())
            return;
        const bool was_batching = _is_batching_barriers;
        if (!was_batching)
            BeginResourceBarrierBatch();
        for (const auto &transition: _state_tracker.Transitions())
            RecordQueueTransition(resource, transition._before, transition._after, transition._subresource);
        if (!was_batching)
            EndResourceBarrierBatch();
    }

    void D3DCommandBuffer::RequireAccess(GpuResource *resource, const ResourceAccessDesc &access)
    {
        if (!resource) throw std::invalid_argument("Resource access requires a live resource");
        if (access._queue != EQueueType::kGraphics)
            throw std::invalid_argument("This context records on the graphics queue; other queues require an explicit native interop owner");
        const auto state = ToTrackedResourceState(access);
        if (auto *buffer = dynamic_cast<Render::GPUBuffer *>(resource))
        {
            if (const auto *error = ValidateAccess(access, buffer->GetResourceDesc())) throw std::invalid_argument(error);
            // The wrapper selects command-local Upload snapshots and preserves fixed Upload/Readback heap states.
            buffer->RequireState(this, state);
        }
        else if (auto *texture = dynamic_cast<Render::Texture *>(resource))
        {
            const auto physical = texture->GetPhysicalTextureDesc();
            if (const auto *error = ValidateAccess(access, physical)) throw std::invalid_argument(error);
            if (access._access == EAccessType::kPresent)
            {
                const auto *target = dynamic_cast<Render::RenderTexture *>(texture);
                if (!target || !target->IsSwapChain()) throw std::invalid_argument("Present access requires a context-owned swapchain backbuffer");
            }
            const auto &range = access._texture_range;
            const auto aspects = GetFormatInfo(physical._format)._aspects;
            const bool stencil = HasAnyFlags(aspects, EFormatAspect::kStencil);
            for (u32 plane = 0; plane < (stencil ? 2u : 1u); ++plane)
            {
                const auto aspect = stencil ? (plane == 0 ? EFormatAspect::kDepth : EFormatAspect::kStencil) : aspects;
                if (!HasAnyFlags(range._aspect, aspect)) continue;
                for (u32 layer = range._base_layer; layer < range._base_layer + range._layer_count; ++layer)
                    for (u32 mip = range._base_mip; mip < range._base_mip + range._mip_count; ++mip)
                        texture->RequireState(this, state, mip + layer * physical._mip_levels + plane * physical._mip_levels * physical._array_layers);
            }
        }
        else throw std::invalid_argument("Typed access requires a texture or buffer wrapper");
    }

    void D3DCommandBuffer::RequireAccess(const D3DResource &resource, const ResourceAccessDesc &access, u32 sub_res)
    {
        if (!resource || (sub_res != Render::kTotalSubRes && sub_res >= resource._subresource_count))
            throw std::invalid_argument("Native access requires a live resource and an in-bounds subresource");
        if (access._queue != EQueueType::kGraphics) throw std::invalid_argument("Native recording belongs to the graphics queue");
        const auto state = ToTrackedResourceState(access);
        const auto native = resource->GetDesc();
        if ((HasAnyFlags(access._access, EAccessType::kStorageWrite | EAccessType::kStorageRead) &&
             !(native.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) ||
            (HasAnyFlags(access._access, EAccessType::kColorAttachmentRead | EAccessType::kColorAttachmentWrite) &&
             !(native.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) ||
            (HasAnyFlags(access._access, EAccessType::kDepthStencilRead | EAccessType::kDepthStencilWrite) &&
             !(native.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) ||
            (HasAnyFlags(access._access, EAccessType::kShaderRead) && !HasAnyFlags(access._access, EAccessType::kStorageWrite) &&
             (native.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE)))
            throw std::invalid_argument("Native creation flags do not authorize access");
        D3D12_HEAP_PROPERTIES heap{};
        ThrowIfFailed(resource->GetHeapProperties(&heap, nullptr));
        if (heap.Type == D3D12_HEAP_TYPE_UPLOAD || heap.Type == D3D12_HEAP_TYPE_READBACK)
        {
            const auto requested = D3DConvertUtils::FromALResState(state);
            if ((heap.Type == D3D12_HEAP_TYPE_UPLOAD && (requested & D3D12_RESOURCE_STATE_GENERIC_READ) != requested) ||
                (heap.Type == D3D12_HEAP_TYPE_READBACK && requested != D3D12_RESOURCE_STATE_COPY_DEST))
                throw std::invalid_argument("Access is incompatible with the native heap's fixed resource state");
            RetainResource(resource.Get());
            return;
        }
        RequireState(resource, state, sub_res);
    }

    UploadBuffer::Stats D3DCommandBuffer::CaptureUploadStats() const
    {
        return _upload_buf->CaptureStats();
    }

    void D3DCommandBuffer::UploadDataToBuffer(void *src, u64 src_size, const D3DResource &resource, const String &source_owner)
    {
        if (src == nullptr || src_size == 0u || !resource)
            return;
        D3D12_HEAP_PROPERTIES heap{};
        ThrowIfFailed(resource->GetHeapProperties(&heap, nullptr));
        if (resource->GetDesc().Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || src_size > resource->GetDesc().Width ||
            heap.Type != D3D12_HEAP_TYPE_DEFAULT)
            throw std::invalid_argument("Buffer copy upload requires a GPUOnly destination and an in-bounds byte range");
        const char *diagnostics = std::getenv("AILU_DX12_UPLOAD_DIAGNOSTICS");
        if (diagnostics != nullptr && std::string_view(diagnostics) == "1" && src_size > _upload_buf->GetPageSize())
        {
            const auto stats = CaptureUploadStats();
            LOG_INFO("[DX12BufferCopyUpload] owner='{}' command='{}' command_id={} requested_bytes={} destination_bytes={} "
                     "completion_fence={} completed_fence={} small_pages={} small_bytes={} large_pages={} large_bytes={} retire_pages={} retire_bytes={}",
                     source_owner, Name(), ID(), src_size, resource->GetDesc().Width, GetCompletionFenceValue(),
                     GraphicsContext::Get().GetFenceValueGPU(), stats._page_pool_count, stats._page_pool_capacity_bytes,
                     stats._large_page_count, stats._large_page_capacity_bytes, stats._retire_page_count, stats._retire_page_bytes);
        }
        auto alloc = _upload_buf->Allocate(src_size,256);
        alloc.SetData(src,src_size);
        RequireAccess(resource, {EAccessType::kCopyWrite, EPipelineStage::kCopy});
        _p_cmd->CopyBufferRegion(resource.Get(), 0u, alloc._page_res, alloc._offset, src_size);
    }

    void D3DCommandBuffer::InitializeBufferVersion(D3DGPUBuffer *buffer, const BufferDataVersion &version)
    {
        if (buffer == nullptr)
            throw std::invalid_argument("Buffer initialization requires its owner");
        // Native recreation changes the destination even when the handle and source generation did not change.
        std::erase_if(_uploaded_buffer_versions, [buffer](const auto &entry) { return entry.first == buffer->Handle(); });
        _active_vb = nullptr;
        EnsureBufferVersion(buffer, version);
    }

    bool D3DCommandBuffer::EnsureBufferVersion(D3DGPUBuffer *buffer, const BufferDataVersion &version)
    {
        if (buffer == nullptr)
            return true;
        if (!version.IsValid())
        {
            // An explicit base snapshot must not inherit the preceding command's upload selection.
            for (auto &entry : _upload_version_resources)
            {
                if (entry._handle == buffer->Handle())
                    entry._selected = false;
            }
            _active_vb = nullptr;
            return true;
        }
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
        RequireAccess(buffer->Resource(), {EAccessType::kCopyWrite, EPipelineStage::kCopy});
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
        const u64 completed_fence = GraphicsContext::Get().GetFenceValueGPU();
        return completed_fence != UINT64_MAX && completed_fence >= _fence_value;
    }
}// namespace Ailu::RHI::DX12
