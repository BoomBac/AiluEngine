#pragma once
#include "Render/RenderFrameTicket.h"
#include "RHI/DX12/DescriptorManager.h"
#ifndef __D3D_COMMAND_BUF_H__
#define __D3D_COMMAND_BUF_H__

#include "D3DResource.h"
#include "D3DResourceStateTracker.h"
#include "Framework/Common/Log.h"
#include "RHI/Types/CommandTypes.h"
#include "Render/CommandBuffer.h"
#include "Render/GpuResource.h"
#include "Render/RenderingStates.h"
#include "Render/RenderConstants.h"
#include "UploadBuffer.h"
#include <array>
#include <atomic>
#include <memory>
#include <unordered_set>
#include <d3dx12.h>
#include <wrl/client.h>

namespace Ailu
{
    namespace Render
    {
        struct CommandProfiler;
        struct GeometryNativeBindings;
    }

    using Microsoft::WRL::ComPtr;
    using Render::RHICommandBuffer;
    using Render::ECommandBufferType;
    using Render::GpuResource;
    using Render::GpuResourceHandle;
    using Render::BufferDataVersion;

    namespace RHI::DX12
    {
        class D3DCommandBuffer : public Render::RHICommandBuffer
        {
            friend class D3DContext;

            struct CommandBufferStatistics
            {
                u32 _vertex_num = 0u;
                u32 _triangle_num = 0u;
                u32 _draw_call = 0u;
                u32 _dispatch_call = 0u;
                u64 _draw_command_count = 0u;
                u64 _vb_bind_cache_hit_count = 0u;
                u64 _vb_bind_cache_miss_count = 0u;

                void Reset()
                {
                    _vertex_num = 0u;
                    _triangle_num = 0u;
                    _draw_call = 0u;
                    _dispatch_call = 0u;
                    _draw_command_count = 0u;
                    _vb_bind_cache_hit_count = 0u;
                    _vb_bind_cache_miss_count = 0u;
                }

                void MergeTo(Render::RenderingStatesData &data) const
                {
                    data.VertexNum += _vertex_num;
                    data.TriangleNum += _triangle_num;
                    data.DrawCall += _draw_call;
                    data.DispatchCall += _dispatch_call;
                    data.DrawCommandCount += _draw_command_count;
                    data.VbBindCacheHitCount += _vb_bind_cache_hit_count;
                    data.VbBindCacheMissCount += _vb_bind_cache_miss_count;
                }
            };

            struct GraphicsStateCache
            {
                struct VertexBufferState
                {
                    D3D12_GPU_VIRTUAL_ADDRESS _location = 0u;
                    u32 _size = 0u;
                    u32 _stride = 0u;
                };

                struct IndexBufferState
                {
                    D3D12_GPU_VIRTUAL_ADDRESS _location = 0u;
                    u32 _size = 0u;
                    DXGI_FORMAT _format = DXGI_FORMAT_UNKNOWN;
                    bool _valid = false;
                };

                struct GraphicsRootSlotState
                {
                    const void *_resource = nullptr;
                    const void *_native_resource = nullptr;
                    u64 _gpu_handle = 0u;
                    u32 _resource_type = 0u;
                    u16 _view_index = 0u;
                    u32 _sub_resource = UINT32_MAX;
                    bool _is_compute = false;
                };

                struct RenderTargetState
                {
                    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, Render::RenderConstants::kMaxMRTNum> _rtvs{};
                    D3D12_CPU_DESCRIPTOR_HANDLE _dsv{};
                    u8 _rt_count = 0u;
                    bool _has_dsv = false;
                    bool _valid = false;
                };

                struct ViewportState
                {
                    std::array<D3D12_VIEWPORT, Render::RenderConstants::kMaxMRTNum> _viewports{};
                    u8 _count = 0u;
                    bool _valid = false;
                };

                struct ScissorState
                {
                    std::array<D3D12_RECT, Render::RenderConstants::kMaxMRTNum> _scissors{};
                    u8 _count = 0u;
                    bool _valid = false;
                };

                const void *_pso = nullptr;
                ID3D12RootSignature *_root_signature = nullptr;
                D3D12_PRIMITIVE_TOPOLOGY _primitive_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
                u32 _stencil_reference = UINT32_MAX;
                IndexBufferState _index_buffer;
                std::array<VertexBufferState, 32> _vertex_buffers{};
                u32 _vertex_buffer_valid_mask = 0u;
                std::array<GraphicsRootSlotState, 32> _root_slots{};
                u64 _graphics_root_valid_mask = 0u;
                u64 _graphics_descriptor_table_mask = 0u;
                ID3D12DescriptorHeap *_cbv_srv_uav_heap = nullptr;
                std::array<u8, 32> _native_root_slot_types{};
                std::array<u64, 32> _native_root_slot_values{};
                u64 _native_root_valid_mask = 0u;
                u64 _native_descriptor_table_mask = 0u;
                RenderTargetState _render_targets;
                ViewportState _viewport;
                ScissorState _scissor;

                void Reset()
                {
                    *this = GraphicsStateCache{};
                }
            };

        public:
            D3DCommandBuffer(String name, ECommandBufferType type);
            ~D3DCommandBuffer() override;
            void CancelRecording() final;
            Ref<DescriptorRecording> GetDescriptorRecording(GPUVisibleDescriptorAllocator &allocator)
            {
                for (auto &[existing, recording] : _descriptor_recordings)
                    if (existing == &allocator) return recording;
                auto recording = allocator.BeginRecording();
                _descriptor_recordings.emplace_back(&allocator, recording);
                return recording;
            }
            void MarkSubmissionStarted();
            // Layout is immutable shader metadata; the set is borrowed only during this call. Native references use the existing recording/Fence owners.
            AILU_API void BindBindingSet(const Render::ShaderBindingLayout &layout, const BindingSetDesc &set, bool compute);
            bool IsReady() const final;
            u64 GetCompletionFenceValue() const final { return _is_submitted ? _fence_value : 0u; }
            void UavBarrier() final;
            AILU_API void UavBarrier(const D3DResource &resource);
            AILU_API void AliasingBarrier(const D3DResource &before, const D3DResource &after);
            void ActivatePlacedResource(ID3D12Resource *resource);
            AILU_API void RequireState(const D3DResource &resource, Render::EResourceState state,
                              u32 sub_res = Render::kTotalSubRes);
            AILU_API void RequireAccess(Render::GpuResource *resource, const ResourceAccessDesc &access);
            // Backend bridge for retained native snapshots; wrapper callers use the descriptor/range-validating overload above.
            AILU_API void RequireAccess(const D3DResource &resource, const ResourceAccessDesc &access, u32 sub_res = Render::kTotalSubRes);
            AILU_API void RecordQueueTransition(const D3DResource &resource, Render::EResourceState before_state,
                                        Render::EResourceState after_state, u32 sub_res);
            const D3DResourceStateTracker &StateTracker() const { return _state_tracker; }
#if defined(_DEBUG)
            void CaptureValidationBarriers(bool enabled) { _capture_validation_barriers = enabled; _validation_barriers.clear(); }
            const Vector<D3D12_RESOURCE_BARRIER> &ValidationBarriers() const { return _validation_barriers; }
            const std::array<u64, 3> &ValidationBarrierCounts() const { return _validation_barrier_counts; }
            void FinishValidationRecording() { Close(); }
#endif
            /// @brief 仅在命令缓冲完成后丢弃录制期间的资源引用。
            void ReleaseTrackedResources() final;
            /// @brief While a batch is open, barrier recording only appends to the internal cache.
            void BeginResourceBarrierBatch() { _is_batching_barriers = true; }
            void EndResourceBarrierBatch()
            {
                _is_batching_barriers = false;
                FlushResourceBarriers();
            }
            ID3D12GraphicsCommandList4 *NativeCmdList() { return _p_cmd.Get(); };
            void SetSubmissionGpuFrame(const Render::FrameTicket &ticket, bool terminal)
            {
                if (_submission_gpu_explicit && _submission_gpu_ticket != ticket)
                {
                    _submission_gpu_ticket._slot_index = ~u32(0);
                    _submission_gpu_ticket._slot_epoch = 0u;
                }
                else
                    _submission_gpu_ticket = ticket;
                _submission_gpu_explicit = true;
                _submission_gpu_terminal |= terminal;
            }
            bool HasSubmissionGpuFrame() const { return _submission_gpu_explicit; }
            bool IsSubmissionGpuTerminal() const { return _submission_gpu_terminal; }
            const Render::FrameTicket &SubmissionGpuTicket() const { return _submission_gpu_ticket; }
            bool IsClosedForSubmission() const { return _is_cmd_closed; }
            void BeginRecordingGroup(const String& name, u32 submission_index)
            {
                if (!_has_recorded_group)
                {
                    _first_recording_group_name = name;
                    _first_group_submission_index = submission_index;
                    _has_recorded_group = true;
                }
                _recording_group_name = name;
                _last_group_submission_index = submission_index;
            }
            const String &RecordingGroupName() const
            {
                return _recording_group_name.empty() ? Name() : _recording_group_name;
            }
            u32 FirstGroupSubmissionIndex() const { return _first_group_submission_index; }
            u32 LastGroupSubmissionIndex() const { return _last_group_submission_index; }
            void AllocConstBuffer(const String &name, u32 size, u8 *data);
            UploadBuffer::Allocation AllocConstBuffer(const u8* data, u32 size);
            void Clear() final;
            void ResetRenderTarget();
            void SetActiveRenderTarget(Render::GpuResource *resource) { if (resource != nullptr) _active_render_targets.insert(resource); }
            bool IsActiveRenderTarget(Render::GpuResource *resource) const { return _active_render_targets.contains(resource); }
            u16 GetDescriptorHeapId() const { return _cur_cbv_heap_id; }
            void SetDescriptorHeapId(u16 id) { _cur_cbv_heap_id = id; };
            void Finalize();
            void AddPostSubmitCallback(std::function<void(u64)> callback) { _post_submit_callbacks.emplace_back(std::move(callback)); }
            void AdoptTempRTLeases(Vector<Render::RTHandle> &leases);
            void RunPostSubmitCallbacks(u64 fence_value);
            struct ExternalGpuSignalRequest
            {
                ComPtr<ID3D12Fence> _fence;
                u64 _value = 0u;
            };
            void AddExternalGpuSignal(ID3D12Fence *fence, u64 value)
            {
                _external_gpu_signals.push_back({fence, value});
            }
            const Vector<ExternalGpuSignalRequest> &ExternalGpuSignals() const { return _external_gpu_signals; }
            void AddCompletedExternalGpuWait(ID3D12Fence *fence, u64 value)
            {
                AL_ASSERT(fence != nullptr && fence->GetCompletedValue() >= value);
                _external_gpu_waits.push_back({fence, value});
            }
            const Vector<ExternalGpuSignalRequest> &ExternalGpuWaits() const { return _external_gpu_waits; }
            AILU_API void UploadDataToBuffer(void *src, u64 src_size, const D3DResource &resource, const String &source_owner = {});
            AILU_API UploadBuffer::Stats CaptureUploadStats() const;
            void InitializeBufferVersion(class D3DGPUBuffer *buffer, const Render::BufferDataVersion &version);
            // Per-resource upload result, reset before every Upload call; unclassified backends conservatively require submission.
            void BeginResourceUpload() { _resource_upload_has_gpu_work = true; }
            void MarkResourceUploadCpuOnly() { _resource_upload_has_gpu_work = false; }
            [[nodiscard]] bool ResourceUploadHasGpuWork() const { return _resource_upload_has_gpu_work; }
            AILU_API bool EnsureBufferVersion(class D3DGPUBuffer *buffer, const BufferDataVersion &version);
            AILU_API void ApplyBufferVersion(class D3DGPUBuffer *buffer, const BufferDataVersion &version);
            AILU_API bool HasBufferVersion(const class D3DGPUBuffer *buffer) const;
            AILU_API const D3DResource &ResolveBufferResource(const class D3DGPUBuffer *buffer) const;
            bool IsGraphicsPSOActive(const void *pso) const { return _graphics_state_cache._pso == pso; }
            void RetainPipelineObject(IUnknown *object)
            {
                if (object != nullptr && (_pipeline_objects.empty() || _pipeline_objects.back().Get() != object))
                    _pipeline_objects.emplace_back(object);
            }
            // Raw native callbacks must retain every exact native version they access; queue activation also consumes these uses.
            void RetainResource(ID3D12Resource *resource)
            {
                if (resource) _barrier_resources.emplace_back(resource);
            }
            // Native submission payloads may own PSOs, font resources or upload-ring cancellation state.
            void RetainSubmissionOwner(Ref<void> owner)
            {
                if (owner != nullptr)
                    _submission_owners.push_back(std::move(owner));
            }
            void RetainConstantBufferSlice(std::shared_ptr<void> slice)
            {
                if (slice && (_constant_buffer_slices.empty() || _constant_buffer_slices.back() != slice))
                    _constant_buffer_slices.emplace_back(std::move(slice));
            }
            void RetainGeometryBindings(const Ref<const Render::GeometryNativeBindings> &bindings, bool index_buffer = false)
            {
                auto &last_binding = _last_geometry_bindings[index_buffer ? 1u : 0u];
                if (bindings && last_binding != bindings.get())
                {
                    _geometry_bindings.push_back(bindings);
                    last_binding = bindings.get();
                }
            }
            void SetRayTracingPipelineState(ID3D12StateObject *state_object)
            {
                // DXR replaces the native PSO too; the next draw must rebind its graphics PSO.
                _graphics_state_cache._pso = nullptr;
                RetainPipelineObject(state_object);
                _p_cmd->SetPipelineState1(state_object);
            }
            void SetComputePipelineState(ID3D12PipelineState *native_pso)
            {
                // Graphics and compute share the native PSO slot on a command list.
                _graphics_state_cache._pso = nullptr;
                RetainPipelineObject(native_pso);
                _p_cmd->SetPipelineState(native_pso);
            }
            bool SetGraphicsPipelineState(const void *pso, ID3D12PipelineState *native_pso)
            {
                if (_graphics_state_cache._pso == pso)
                    return false;
                _graphics_state_cache._pso = pso;
                RetainPipelineObject(native_pso);
                _p_cmd->SetPipelineState(native_pso);
                return true;
            }
            bool SetGraphicsRootSignature(ID3D12RootSignature *root_signature)
            {
                if (_graphics_state_cache._root_signature == root_signature)
                    return false;
                _graphics_state_cache._root_signature = root_signature;
                _graphics_state_cache._graphics_root_valid_mask = 0u;
                _graphics_state_cache._graphics_descriptor_table_mask = 0u;
                _graphics_state_cache._native_root_valid_mask = 0u;
                _graphics_state_cache._native_descriptor_table_mask = 0u;
                _p_cmd->SetGraphicsRootSignature(root_signature);
                return true;
            }
            bool SetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY topology)
            {
                if (_graphics_state_cache._primitive_topology == topology)
                    return false;
                _graphics_state_cache._primitive_topology = topology;
                _p_cmd->IASetPrimitiveTopology(topology);
                return true;
            }
            bool SetStencilReference(u8 reference)
            {
                if (_graphics_state_cache._stencil_reference == reference) return false;
                _graphics_state_cache._stencil_reference = reference;
                _p_cmd->OMSetStencilRef(reference);
                return true;
            }
            bool SetDescriptorHeap(ID3D12DescriptorHeap *heap, i16 heap_id)
            {
                if (_graphics_state_cache._cbv_srv_uav_heap == heap)
                {
                    _cur_cbv_heap_id = heap_id;
                    return false;
                }
                _graphics_state_cache._cbv_srv_uav_heap = heap;
                _graphics_state_cache._graphics_root_valid_mask &=
                    ~_graphics_state_cache._graphics_descriptor_table_mask;
                _graphics_state_cache._native_root_valid_mask &=
                    ~_graphics_state_cache._native_descriptor_table_mask;
                _cur_cbv_heap_id = heap_id;
                ID3D12DescriptorHeap *heaps[]{heap, D3DDescriptorMgr::Get().GetSamplerHeap()};
                _p_cmd->SetDescriptorHeaps(2u, heaps);
                return true;
            }
            /// @brief 根CBV只能接受真实存在的GPU虚拟地址。0/调试填充值（未初始化内存）会让
            /// 调试层报 SET_ROOT_CONSTANT_BUFFER_VIEW_INVALID 并中断，这里提前挡掉并留下线索。
            static bool IsRootViewAddressValid(D3D12_GPU_VIRTUAL_ADDRESS address)
            {
                constexpr u64 kMaxPlausibleGpuAddress = 0x0000'FFFF'FFFF'FFFFull;
                return address != 0u && address <= kMaxPlausibleGpuAddress;
            }
            bool SetGraphicsRootConstantBufferView(u16 slot, D3D12_GPU_VIRTUAL_ADDRESS address)
            {
                if (slot >= 32u)
                    return false;
                if (!IsRootViewAddressValid(address))
                {
                    LOG_ERROR("[DX12] SetGraphicsRootConstantBufferView rejected slot {} address {:#x}", slot, address);
                    return false;
                }
                const u64 slot_bit = 1ull << slot;
                if ((_graphics_state_cache._native_root_valid_mask & slot_bit) != 0u &&
                    _graphics_state_cache._native_root_slot_types[slot] == 1u &&
                    _graphics_state_cache._native_root_slot_values[slot] == address)
                {
                    return false;
                }
                _graphics_state_cache._native_root_slot_types[slot] = 1u;
                _graphics_state_cache._native_root_slot_values[slot] = address;
                _graphics_state_cache._native_root_valid_mask |= slot_bit;
                _graphics_state_cache._native_descriptor_table_mask &= ~slot_bit;
                _p_cmd->SetGraphicsRootConstantBufferView(slot, address);
                return true;
            }
            bool SetGraphicsRootDescriptorTable(u16 slot, D3D12_GPU_DESCRIPTOR_HANDLE handle)
            {
                if (slot >= 32u)
                    return false;
                const u64 slot_bit = 1ull << slot;
                if ((_graphics_state_cache._native_root_valid_mask & slot_bit) != 0u &&
                    _graphics_state_cache._native_root_slot_types[slot] == 2u &&
                    _graphics_state_cache._native_root_slot_values[slot] == handle.ptr)
                {
                    return false;
                }
                _graphics_state_cache._native_root_slot_types[slot] = 2u;
                _graphics_state_cache._native_root_slot_values[slot] = handle.ptr;
                _graphics_state_cache._native_root_valid_mask |= slot_bit;
                _graphics_state_cache._native_descriptor_table_mask |= slot_bit;
                _p_cmd->SetGraphicsRootDescriptorTable(slot, handle);
                return true;
            }
            bool IsVertexBufferActive(const void *vb, const void *layout, u64 view_version) const
            {
                return _active_vb == vb && _active_vb_layout == layout && _active_vb_view_version == view_version;
            }
            void SetVertexBufferActive(const void *vb, const void *layout, u64 view_version)
            {
                _active_vb = vb;
                _active_vb_layout = layout;
                _active_vb_view_version = view_version;
            }
            bool IsIndexBufferActive(const void *ib, u64 view_version) const
            {
                return _active_ib == ib && _active_ib_view_version == view_version;
            }
            void SetIndexBufferActive(const void *ib, u64 view_version)
            {
                _active_ib = ib;
                _active_ib_view_version = view_version;
            }
            u64 GraphicsSlotMask() const { return _graphics_state_cache._graphics_root_valid_mask; }
            bool IsGraphicsSlotUpToDate(u16 slot, const Render::ResolvedPipelineBinding &resource) const
            {
                if (slot >= 32u)
                    return false;
                const auto &state = _graphics_state_cache._root_slots[slot];
                const u64 slot_bit = 1ull << slot;
                return (_graphics_state_cache._graphics_root_valid_mask & slot_bit) != 0u &&
                       state._resource == resource._p_resource &&
                       state._native_resource == resource._addi_info._native_res_ptr &&
                       state._gpu_handle == resource._addi_info._gpu_handle &&
                       state._resource_type == static_cast<u32>(resource._res_type) &&
                       state._view_index == resource._addi_info._view_index &&
                       state._sub_resource == resource._addi_info._sub_res &&
                       !state._is_compute;
            }
            void UpdateGraphicsSlot(u16 slot, const Render::ResolvedPipelineBinding &resource, bool is_descriptor_table)
            {
                if (slot >= 32u)
                    return;
                auto &state = _graphics_state_cache._root_slots[slot];
                state._resource = resource._p_resource;
                state._native_resource = resource._addi_info._native_res_ptr;
                state._gpu_handle = resource._addi_info._gpu_handle;
                state._resource_type = static_cast<u32>(resource._res_type);
                state._view_index = resource._addi_info._view_index;
                state._sub_resource = resource._addi_info._sub_res;
                state._is_compute = false;
                const u64 slot_bit = 1ull << slot;
                _graphics_state_cache._graphics_root_valid_mask |= slot_bit;
                if (is_descriptor_table)
                    _graphics_state_cache._graphics_descriptor_table_mask |= slot_bit;
                else
                    _graphics_state_cache._graphics_descriptor_table_mask &= ~slot_bit;
            }
            u32 SetVertexBuffers(u32 first_slot, u32 count, const D3D12_VERTEX_BUFFER_VIEW *views)
            {
                if (count == 0u || views == nullptr || first_slot >= 32u || first_slot + count > 32u)
                    return 0u;
                u32 dirty_mask = 0u;
                for (u32 i = 0u; i < count; ++i)
                {
                    const u32 slot = first_slot + i;
                    const auto &view = views[i];
                    const auto &cached = _graphics_state_cache._vertex_buffers[slot];
                    if ((_graphics_state_cache._vertex_buffer_valid_mask & (1u << slot)) == 0u ||
                        cached._location != view.BufferLocation || cached._size != view.SizeInBytes ||
                        cached._stride != view.StrideInBytes)
                    {
                        dirty_mask |= 1u << slot;
                    }
                }
                if (dirty_mask == 0u)
                    return 0u;
                u32 native_call_count = 0u;
                u32 i = 0u;
                while (i < count)
                {
                    const u32 slot = first_slot + i;
                    if ((dirty_mask & (1u << slot)) == 0u)
                    {
                        ++i;
                        continue;
                    }
                    const u32 run_start = i++;
                    while (i < count && (dirty_mask & (1u << (first_slot + i))) != 0u)
                        ++i;
                    _p_cmd->IASetVertexBuffers(first_slot + run_start, i - run_start, views + run_start);
                    ++native_call_count;
                }
                for (u32 j = 0u; j < count; ++j)
                {
                    const u32 slot = first_slot + j;
                    if ((dirty_mask & (1u << slot)) == 0u)
                        continue;
                    const auto &view = views[j];
                    auto &cached = _graphics_state_cache._vertex_buffers[slot];
                    cached._location = view.BufferLocation;
                    cached._size = view.SizeInBytes;
                    cached._stride = view.StrideInBytes;
                    _graphics_state_cache._vertex_buffer_valid_mask |= 1u << slot;
                }
                return native_call_count;
            }
            bool SetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW &view)
            {
                const auto &cached = _graphics_state_cache._index_buffer;
                if (cached._location == view.BufferLocation && cached._size == view.SizeInBytes &&
                    cached._format == view.Format && cached._valid)
                {
                    return false;
                }
                _graphics_state_cache._index_buffer._location = view.BufferLocation;
                _graphics_state_cache._index_buffer._size = view.SizeInBytes;
                _graphics_state_cache._index_buffer._format = view.Format;
                _graphics_state_cache._index_buffer._valid = true;
                _p_cmd->IASetIndexBuffer(&view);
                return true;
            }
            bool SetRenderTargets(u32 color_count, const D3D12_CPU_DESCRIPTOR_HANDLE *rtvs,
                                  const D3D12_CPU_DESCRIPTOR_HANDLE *dsv)
            {
                if (color_count > Render::RenderConstants::kMaxMRTNum)
                    return false;
                if (color_count != 0u && rtvs == nullptr)
                    return false;
                auto &state = _graphics_state_cache._render_targets;
                bool is_same = state._valid && state._rt_count == color_count && state._has_dsv == (dsv != nullptr);
                if (is_same)
                {
                    for (u32 i = 0u; i < color_count; ++i)
                        is_same = is_same && state._rtvs[i].ptr == rtvs[i].ptr;
                    if (is_same && dsv != nullptr)
                        is_same = state._dsv.ptr == dsv->ptr;
                }
                if (is_same)
                    return false;
                state._valid = true;
                state._rt_count = static_cast<u8>(color_count);
                state._has_dsv = dsv != nullptr;
                state._dsv = dsv != nullptr ? *dsv : D3D12_CPU_DESCRIPTOR_HANDLE{};
                for (u32 i = 0u; i < color_count; ++i)
                    state._rtvs[i] = rtvs[i];
                _p_cmd->OMSetRenderTargets(color_count, color_count == 0u ? nullptr : state._rtvs.data(), FALSE,
                                            state._has_dsv ? &state._dsv : nullptr);
                return true;
            }
            bool SetViewports(u32 count, const D3D12_VIEWPORT *viewports)
            {
                if (count > Render::RenderConstants::kMaxMRTNum || (count != 0u && viewports == nullptr))
                    return false;
                auto &state = _graphics_state_cache._viewport;
                bool is_same = state._valid && state._count == count;
                if (is_same)
                {
                    for (u32 i = 0u; i < count; ++i)
                    {
                        const auto &a = state._viewports[i];
                        const auto &b = viewports[i];
                        is_same = is_same && a.TopLeftX == b.TopLeftX && a.TopLeftY == b.TopLeftY &&
                                  a.Width == b.Width && a.Height == b.Height && a.MinDepth == b.MinDepth &&
                                  a.MaxDepth == b.MaxDepth;
                    }
                }
                if (is_same)
                    return false;
                state._valid = true;
                state._count = static_cast<u8>(count);
                for (u32 i = 0u; i < count; ++i)
                    state._viewports[i] = viewports[i];
                _p_cmd->RSSetViewports(count, count == 0u ? nullptr : state._viewports.data());
                return true;
            }
            bool SetScissors(u32 count, const D3D12_RECT *scissors)
            {
                if (count > Render::RenderConstants::kMaxMRTNum || (count != 0u && scissors == nullptr))
                    return false;
                auto &state = _graphics_state_cache._scissor;
                bool is_same = state._valid && state._count == count;
                if (is_same)
                {
                    for (u32 i = 0u; i < count; ++i)
                    {
                        const auto &a = state._scissors[i];
                        const auto &b = scissors[i];
                        is_same = is_same && a.left == b.left && a.top == b.top && a.right == b.right &&
                                  a.bottom == b.bottom;
                    }
                }
                if (is_same)
                    return false;
                state._valid = true;
                state._count = static_cast<u8>(count);
                for (u32 i = 0u; i < count; ++i)
                    state._scissors[i] = scissors[i];
                _p_cmd->RSSetScissorRects(count, count == 0u ? nullptr : state._scissors.data());
                return true;
            }
            void ResetGraphicsStateCache()
            {
                _graphics_state_cache.Reset();
                _active_vb = nullptr;
                _active_vb_layout = nullptr;
                _active_vb_view_version = 0u;
                _active_ib = nullptr;
                _active_ib_view_version = 0u;
            }
            CommandBufferStatistics &Statistics() { return _statistics; }
            void PushProfiler(Render::CommandProfiler *profiler) { _profiler_stack.emplace_back(profiler); }
            Render::CommandProfiler *TopProfiler()
            {
                return _profiler_stack.empty() ? nullptr : _profiler_stack.back();
            }
            void PopProfiler()
            {
                if (!_profiler_stack.empty())
                    _profiler_stack.pop_back();
            }
            bool ProfilerStackEmpty() const { return _profiler_stack.empty(); }

        private:
            AILU_API void Close();
            void MarkSubmitted(u64 fence_value);
            AILU_API void FlushResourceBarriers();

        private:
            D3D12_COMMAND_LIST_TYPE _dx_cmd_type;
            ComPtr<ID3D12GraphicsCommandList4> _p_cmd;
            ComPtr<ID3D12CommandAllocator> _p_alloc;
            Scope<UploadBuffer> _upload_buf;
            bool _recording_abandoned = false;
            //存储用于管线资源的uploadbuffer，需要名字来绑定
            HashMap<String, UploadBuffer::Allocation> _allocations;
            //存储临时buffer，不需要名称，即刻返回
            Vector<UploadBuffer::Allocation> _temp_allocs;
            Array<D3D12_CPU_DESCRIPTOR_HANDLE *, Render::RenderConstants::kMaxMRTNum> _colors;
            u16 _color_count;
            D3D12_CPU_DESCRIPTOR_HANDLE *_depth;
            Array<D3D12_VIEWPORT, Render::RenderConstants::kMaxMRTNum> _viewports;
            Array<D3D12_RECT, Render::RenderConstants::kMaxMRTNum> _scissors;
            String _first_recording_group_name;
            String _recording_group_name;
            u32 _first_group_submission_index = 0u;
            u32 _last_group_submission_index = 0u;
            bool _has_recorded_group = false;
            bool _is_cmd_closed;
            Render::FrameTicket _submission_gpu_ticket;
            bool _submission_gpu_explicit = false;
            bool _submission_gpu_terminal = false;
            bool _is_submitted;
            bool _submission_started = false;
            Ref<DescriptorRecording> _default_descriptor_recording;
            Vector<std::pair<GPUVisibleDescriptorAllocator *, Ref<DescriptorRecording>>> _descriptor_recordings;
            i16 _cur_cbv_heap_id;
            u64 _fence_value;
            GraphicsStateCache _graphics_state_cache;
            const void *_active_vb = nullptr;
            const void *_active_vb_layout = nullptr;
            u64 _active_vb_view_version = 0u;
            const void *_active_ib = nullptr;
            u64 _active_ib_view_version = 0u;
            CommandBufferStatistics _statistics;
            Vector<Render::CommandProfiler *> _profiler_stack;
            Vector<std::pair<GpuResourceHandle, u64>> _uploaded_buffer_versions;
            struct UploadVersionResource
            {
                GpuResourceHandle _handle;
                u64 _generation = 0;
                D3DResource _resource;
                bool _selected = false;
            };
            // Recording-local immutable CPU-upload versions, retained until cancellation or this list's exact completion Fence.
            Vector<UploadVersionResource> _upload_version_resources;
            std::unordered_set<Render::GpuResource *> _active_render_targets;
            D3DResourceStateTracker _state_tracker;
            Vector<std::function<void(u64)>> _post_submit_callbacks;
            Vector<Render::RTHandle> _released_temp_rts;
            Vector<ExternalGpuSignalRequest> _external_gpu_signals;
            Vector<ExternalGpuSignalRequest> _external_gpu_waits;
            // Reusable native barrier scratch buffer. Reserved up front so a batched submission never allocates.
            Vector<D3D12_RESOURCE_BARRIER> _barrier_cache;
#if defined(_DEBUG)
            bool _capture_validation_barriers = false;
            Vector<D3D12_RESOURCE_BARRIER> _validation_barriers;
            bool _validation_statistics_enabled = false;
            std::array<u64, 3> _validation_barrier_counts{};
#endif
            // UAV barriers may be the only reference when a dispatch is skipped; retain them until this buffer's fence completes.
            Vector<ComPtr<ID3D12Resource>> _barrier_resources;
            // Exact Upload slice leases; canceled recordings or completed submitted lists release them with other tracked resources.
            Vector<std::shared_ptr<void>> _constant_buffer_slices;
            Vector<Ref<const Render::GeometryNativeBindings>> _geometry_bindings;
            Array<const Render::GeometryNativeBindings *, 2u> _last_geometry_bindings{};
            Vector<ComPtr<IUnknown>> _pipeline_objects;
            Vector<Ref<void>> _submission_owners;
            bool _is_batching_barriers = false;
            bool _resource_upload_has_gpu_work = true;
        };
    }// namespace ::RHI::DX12
}// namespace Ailu


#endif// !D3D_COMMAND_BUF_H__
