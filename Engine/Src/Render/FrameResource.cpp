#include "Framework/Common/Log.h"
#include <thread>
#include "Render/RenderingStates.h"
//
// Created by 22292 on 2024/11/7.
//

#include "Inc/Render/FrameResource.h"
#include "Inc/Render/GraphicsContext.h"
#include "Inc/Render/FrameAllocator.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Framework/Common/Profiler.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/CommandBuffer.h"
#include "RHI/DX12/UploadBuffer.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace Ailu::Render
{
#pragma region FrameResource
    FrameResource *FrameResource::s_active = nullptr;

    FrameResource *FrameResource::Active()
    {
        return s_active;
    }

    void FrameResource::SetActive(FrameResource *frame_resource)
    {
        s_active = frame_resource;
    }

    FrameResource::FrameResource() : Object("FrameResource")
    {
        BufferDesc desc;
        desc._element_num = RenderConstants::kMaxScenePrimitiveCount;
        desc._element_size = sizeof(u32);
        desc._is_random_write = false;
        desc._size = desc._element_num * desc._element_size;
        // The CPU data is uploaded through the frame-slot upload allocator.  Keep the
        // actual shader resource on the default heap so the version upload can transition
        // it to COPY_DEST before CopyBufferRegion.
        desc._target = EGPUBufferTarget::kStructured;
        // Frame uploads may be consumed on this view's first graph; allocate the physical buffer before SetData snapshots it.
        _primitive_index_buffer = GPUBuffer::CreateSync(desc);
        _primitive_index_buffer->Name("FramePrimitiveIndexBuffer");
        _primitive_indices.reserve(RenderConstants::kMaxScenePrimitiveCount);
    }
    FrameResource::~FrameResource()
    {
        if (s_active == this)
            s_active = nullptr;
    }
    GPUBuffer *FrameResource::GetAreaLightBuffer(u64 scene_hash, u64 view_hash, u32 count)
    {
        static_assert(sizeof(ShaderArealLightData) == 160u);
        auto &view = _view_buffers[scene_hash][view_hash];
        view._last_used_frame = _frame_index;
        auto &entry = view._area_lights;
        constexpr u32 kMaxCapacity = std::numeric_limits<u32>::max() / sizeof(ShaderArealLightData);
        const u32 required = std::max(1u, count);
        if (required > kMaxCapacity)
            throw std::length_error("Raster area-light buffer exceeds the buffer byte-size limit");
        if (entry._capacity < required)
        {
            u32 capacity = std::max(1u, entry._capacity);
            while (capacity < required)
                capacity = std::min(capacity * 2u, kMaxCapacity);
            BufferDesc desc{};
            desc._element_size = sizeof(ShaderArealLightData);
            desc._element_num = capacity;
            desc._size = desc._element_size * capacity;
            desc._target = EGPUBufferTarget::kStructured;
            entry._buffer = GPUBuffer::CreateSync(desc, std::format("RasterAreaLights_{}_{}", scene_hash, view_hash));
            entry._capacity = capacity;
        }
        return entry._buffer.get();
    }

    void FrameResource::RetainAssetSnapshot(const Ref<Object> &snapshot)
    {
        if (snapshot)
            _asset_snapshots.try_emplace(snapshot->ID(), snapshot);
    }

    void FrameResource::BeginFrame(u64 frame_index)
    {
        _asset_snapshots.clear();
        _frame_index = frame_index;
        const auto is_idle = [frame_index](const auto &entry)
        {
            return frame_index > entry.second._last_used_frame && frame_index - entry.second._last_used_frame > 120u;
        };
        std::erase_if(_camera_cbs, is_idle);
        std::erase_if(_scene_cbs, is_idle);
        std::erase_if(_scene_buffers, is_idle);
        for (auto it = _view_buffers.begin(); it != _view_buffers.end();)
        {
            std::erase_if(it->second, is_idle);
            if (it->second.empty())
                it = _view_buffers.erase(it);
            else
                ++it;
        }
    }

    ConstantBuffer *FrameResource::GetViewSceneCB(u64 scene_hash, u64 view_hash)
    {
        auto &entry = _view_buffers[scene_hash][view_hash];
        entry._last_used_frame = _frame_index;
        if (entry._scene_cbuf == nullptr)
            entry._scene_cbuf = ConstantBuffer::Create(sizeof(CBufferPerSceneData), std::format("ViewSceneCB_{}_{}", scene_hash, view_hash));
        return entry._scene_cbuf.get();
    }

    ConstantBuffer *FrameResource::GetMatCB(u32 index)
    {
        AL_ASSERT(index < _mat_cbs.size());
        return _mat_cbs[index];
    }
    ConstantBuffer *FrameResource::GetCameraCB(u64 hash)
    {
        auto &entry = _camera_cbs[hash];
        entry._last_used_frame = _frame_index;
        if (entry._buffer == nullptr)
            entry._buffer = ConstantBuffer::Create(sizeof(CBufferPerCameraData), std::format("GetCameraCB_{}", hash));
        return entry._buffer.get();
    }

    ConstantBuffer *FrameResource::GetSceneCB(u64 hash)
    {
        auto &entry = _scene_cbs[hash];
        entry._last_used_frame = _frame_index;
        if (entry._buffer == nullptr)
            entry._buffer = ConstantBuffer::Create(sizeof(CBufferPerSceneData), std::format("GetSceneCB_{}", hash));
        return entry._buffer.get();
    }

    GPUBuffer *FrameResource::GetMaterialBuffer(u64 hash, u32 required_count)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        constexpr u32 kMaxCapacity = std::numeric_limits<u32>::max() / sizeof(MaterialData);
        const u32 required = std::max(static_cast<u32>(RenderConstants::kMaxMaterialDataCount), required_count);
        if (required > kMaxCapacity)
            throw std::length_error("Material buffer exceeds the frontend upload byte-size limit");
        const u32 previous_capacity = entry._materials ? static_cast<u32>(entry._materials->GetRequestedSize() / sizeof(MaterialData)) : 0u;
        if (previous_capacity < required)
        {
            u32 capacity = std::max(static_cast<u32>(RenderConstants::kMaxMaterialDataCount), previous_capacity);
            while (capacity < required)
                capacity = std::min(capacity * 2u, kMaxCapacity);
            BufferDesc desc{};
            desc._element_num = capacity;
            desc._element_size = sizeof(MaterialData);
            desc._size = desc._element_num * desc._element_size;
            desc._target = EGPUBufferTarget::kStructured;
            // Extraction precedes this slot's recording. Replace the owner, never resize a native captured by older work.
            entry._materials = GPUBuffer::CreateSync(desc, std::format("GetMaterialBuffer_{}_Frame{}", hash, _frame_slot));
        }
        return entry._materials.get();
    }

    namespace
    {
        template <typename T>
        GPUBuffer *EnsureSceneBuffer(FrameResource &frame, Ref<GPUBuffer> &buffer,
                                     u32 required_count, u32 max_count, const String &name)
        {
            const u32 required = std::max(1u, required_count);
            if (required > max_count)
                throw std::length_error("Scene structured buffer exceeds its supported element count");
            const u32 previous = buffer ? static_cast<u32>(buffer->GetRequestedSize() / sizeof(T)) : 0u;
            if (previous < required)
            {
                u32 capacity = std::max(1u, previous);
                while (capacity < required)
                    capacity = std::min(capacity * 2u, max_count);
                BufferDesc desc{};
                desc._element_num = capacity;
                desc._element_size = sizeof(T);
                desc._size = desc._element_num * desc._element_size;
                desc._target = EGPUBufferTarget::kStructured;
                auto replacement = GPUBuffer::CreateSync(desc, name);
                // Work in this slot may already reference the old owner.
                frame.RetainAssetSnapshot(buffer);
                buffer = std::move(replacement);
            }
            return buffer.get();
        }
    }

    GPUBuffer *FrameResource::GetScenePrimitiveBuffer(u64 hash, u32 required_count)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        return EnsureSceneBuffer<PrimitiveData>(*this, entry._primitives, required_count,
            RenderConstants::kMaxScenePrimitiveCount, std::format("GetScenePrimitiveBuffer_{}_Frame{}", hash, _frame_slot));
    }

    GPUBuffer *FrameResource::GetScenePrimitiveGIDataBuffer(u64 hash, u32 required_count)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        return EnsureSceneBuffer<PrimitiveGIData>(*this, entry._primitive_gi, required_count,
            RenderConstants::kMaxScenePrimitiveCount, std::format("GetScenePrimitiveGIDataBuffer_{}_Frame{}", hash, _frame_slot));
    }

    GPUBuffer *FrameResource::GetStaticDiffuseProbeGroupBuffer(u64 hash, u32 required_count)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        return EnsureSceneBuffer<StaticDiffuseProbeGroupData>(*this, entry._probe_groups, required_count,
            RenderConstants::kMaxStaticDiffuseProbeGroupCount, std::format("GetStaticDiffuseProbeGroupBuffer_{}_Frame{}", hash, _frame_slot));
    }

    GPUBuffer *FrameResource::GetStaticDiffuseProbeDataBuffer(u64 hash, u32 required_count)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        return EnsureSceneBuffer<StaticDiffuseProbeSHData>(*this, entry._probe_data, required_count,
            RenderConstants::kMaxStaticDiffuseProbeCount, std::format("GetStaticDiffuseProbeDataBuffer_{}_Frame{}", hash, _frame_slot));
    }

    PrimitiveIndexAllocation FrameResource::AllocatePrimitiveIndices(u32 count)
    {
        AL_ASSERT(_primitive_indices.size() + count <= RenderConstants::kMaxScenePrimitiveCount);
        const u32 offset = static_cast<u32>(_primitive_indices.size());
        _primitive_indices.resize(offset + count);
        return PrimitiveIndexAllocation{_primitive_indices.data() + offset, offset, count};
    }
    void FrameResource::ResetPrimitiveIndices()
    {
        _primitive_indices.clear();
    }
    void FrameResource::UploadPrimitiveIndices()
    {
        if (!_primitive_indices.empty())
            _primitive_index_buffer->SetData(_primitive_indices);
    }
#pragma endregion

#pragma region FrameResourceManager
    static FrameResourceManager* g_frame_resource_manager = nullptr;
    void FrameResourceManager::Init()
    {
        AL_ASSERT(g_frame_resource_manager == nullptr);
        g_frame_resource_manager = AL_NEW(FrameResourceManager);
        LOG_INFO("FrameResourceManager initialized.");
    }
    void FrameResourceManager::Shutdown()
    {
        if (g_frame_resource_manager != nullptr)
            g_frame_resource_manager->CloseFrontendUploadPhase();
        AL_DELETE(g_frame_resource_manager);
        LOG_INFO("FrameResourceManager shutdown.");
    }
    FrameResourceManager& FrameResourceManager::Get()
    {
        return *g_frame_resource_manager;
    }
    FrameResourceManager *FrameResourceManager::TryGet()
    {
        return g_frame_resource_manager;
    }
    namespace
    {
        bool IsSlotGpuComplete(const FrameSlotState &state, u64 completed_fence)
        {
            return state._occupied && state._cpu_complete && !state._failed && state._submitted_fence != 0u &&
                   state._submitted_fence != ~u64(0) && completed_fence != ~u64(0) && completed_fence >= state._submitted_fence;
        }
    }

    FrameResourceManager::FrameResourceManager()
    {
        for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            _frame_allocators[slot] = MakeScope<FrameAllocator>();
    }

    FrameResourceManager::~FrameResourceManager() = default;

    void FrameResourceManager::RequireFrontendOwner() const
    {
        if (std::this_thread::get_id() != _frontend_owner)
            throw std::logic_error("Active frame resources require their frontend owner or an explicit frame ticket");
    }

    FrameTicket FrameResourceManager::GetActiveFrameTicket() const
    {
        std::lock_guard lock(_slot_mutex);
        return _has_active_slot ? _slot_states[_active_slot]._ticket : FrameTicket{};
    }

    FrameTicket FrameResourceManager::TryCaptureActiveProducingTicket() const
    {
        std::lock_guard lock(_slot_mutex);
        if (!_has_active_slot)
            return {};
        const auto &state = _slot_states[_active_slot];
        return state._occupied && !state._sealed && !state._failed && !state._cpu_complete ? state._ticket : FrameTicket{};
    }

    FrameSlotState FrameResourceManager::CaptureSlotState(const FrameTicket &ticket) const
    {
        FrameSlotState snapshot;
        {
            std::lock_guard lock(_slot_mutex);
            if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount || _slot_states[ticket._slot_index]._ticket != ticket)
                throw std::logic_error("Frame slot snapshot requires the matching occupied generation");
            snapshot = _slot_states[ticket._slot_index];
        }
        const u64 completed_fence = g_pGfxContext != nullptr ? g_pGfxContext->GetFenceValueGPU() : 0u;
        snapshot._gpu_complete = IsSlotGpuComplete(snapshot, completed_fence);
        return snapshot;
    }

    FrameTicket FrameResourceManager::RequireProducingTicket() const
    {
        RequireFrontendOwner();
        const auto ticket = GetActiveFrameTicket();
        if (!IsFrameUploadPhaseOpen(ticket))
            throw std::logic_error("Frame allocation requires an open producing slot");
        return ticket;
    }

    FrameAllocator *FrameResourceManager::GetActiveFrameAllocator() const
    {
        RequireFrontendOwner();
        return _active_allocator;
    }

    u32 FrameResourceManager::GetActiveFrameSlot() const
    {
        RequireFrontendOwner();
        return _active_slot;
    }

    u64 FrameResourceManager::GetActiveFrameId() const
    {
        RequireFrontendOwner();
        return _active_frame_id;
    }

    u32 FrameResourceManager::GetPreviousFrameSlot() const
    {
        RequireFrontendOwner();
        return _prev_slot;
    }

    void FrameResourceManager::NewFrame(u64 frame_id)
    {
        RequireFrontendOwner();
        if (frame_id == ~u64(0) || (_has_active_slot && frame_id <= _active_frame_id))
            throw std::invalid_argument("Frame allocation identities must be valid and strictly increasing");
        if (_acquiring_slot)
            throw std::logic_error("Frame slot acquisition cannot be reentered");
        _acquiring_slot = true;
        _slot_cpu_wait_ns = _slot_gpu_wait_ns = 0u;
        const bool capture = RenderingStates::IsSubmissionCaptureEnabled();
        struct AcquisitionGuard
        {
            bool &_active;
            ~AcquisitionGuard() { _active = false; }
        } acquisition_guard{_acquiring_slot};
        CloseFrontendUploadPhase();
        const u32 target_slot = _has_active_slot ? (_active_slot + 1u) % kFrameResourceSlotCount : 0u;
        FrameSlotState previous;
        {
            std::unique_lock lock(_slot_mutex);
            previous = _slot_states[target_slot];
            if (previous._occupied)
            {
                if (previous._failed)
                    throw std::runtime_error("A failed frame slot remains pinned until device/runtime teardown");
                if (!previous._sealed)
                    throw std::logic_error("Cannot reuse a slot whose previous frame was never sealed");
                const i64 cpu_wait_begin = capture ? RenderingStates::SubmissionClockNs() : 0;
                SubmissionTraceScope cpu_wait_trace(frame_id, ESubmissionTracePhase::kSlotCpuWait, 0u, previous._ticket._frame_id);
                _slot_cv.wait(lock, [&]()
                {
                    const auto &state = _slot_states[target_slot];
                    return state._ticket != previous._ticket || state._cpu_complete || state._failed;
                });
                if (capture)
                    _slot_cpu_wait_ns = static_cast<u64>(RenderingStates::SubmissionClockNs() - cpu_wait_begin);
                const auto &state = _slot_states[target_slot];
                if (state._ticket != previous._ticket)
                    throw std::logic_error("Frame slot generation changed while waiting for CPU completion");
                if (state._failed)
                    throw std::runtime_error("Frame slot CPU completion failed; storage remains pinned");
                previous = state;
                if (previous._terminal_sequence == 0u || previous._submitted_fence == 0u || previous._submitted_fence == ~u64(0))
                    throw std::logic_error("CPU-complete slot has no successful terminal submission");
            }
        }
        auto &gfx = GraphicsContext::Get();
        u64 verified_completed_fence = 0u;
        if (previous._occupied)
        {
            try
            {
                u64 completed_fence = gfx.GetFenceValueGPU();
                if (completed_fence == ~u64(0))
                    throw std::runtime_error("Device removal is not frame slot GPU completion");
                if (completed_fence < previous._submitted_fence)
                {
                    const i64 gpu_wait_begin = capture ? RenderingStates::SubmissionClockNs() : 0;
                    SubmissionTraceScope gpu_wait_trace(frame_id, ESubmissionTracePhase::kSlotGpuWait, 0u,
                                                         previous._ticket._frame_id, previous._submitted_fence);
                    gfx.WaitForFence(previous._submitted_fence);
                    if (capture)
                        _slot_gpu_wait_ns = static_cast<u64>(RenderingStates::SubmissionClockNs() - gpu_wait_begin);
                }
                completed_fence = gfx.GetFenceValueGPU();
                if (completed_fence == ~u64(0) || completed_fence < previous._submitted_fence)
                    throw std::runtime_error("Frame slot fence wait did not prove GPU completion");
                verified_completed_fence = completed_fence;
            }
            catch (...)
            {
                {
                    std::lock_guard lock(_slot_mutex);
                    auto &state = _slot_states[target_slot];
                    if (state._ticket == previous._ticket)
                        state._failed = true;
                }
                _slot_cv.notify_all();
                throw;
            }
        }
        {
            std::lock_guard lock(_slot_mutex);
            if (_slot_states[target_slot]._ticket != previous._ticket || _slot_states[target_slot]._failed)
                throw std::logic_error("Frame slot changed or failed during the unlocked GPU wait");
            if (previous._ticket._slot_epoch == ~u64(0))
                throw std::overflow_error("Frame slot epoch exhausted");
        }
        PROFILE_BLOCK_CPU(std::format(
            "Frame_{}_Slot_{}_Epoch_{}_ResetAfterFence_{}_GPU_{}_PriorFrame_{}_PriorEpoch_{}_CPUComplete_{}_Empty_{}",
            frame_id, target_slot, previous._ticket._slot_epoch + 1u, previous._submitted_fence, verified_completed_fence,
            previous._ticket._frame_id, previous._ticket._slot_epoch, previous._cpu_complete, !previous._occupied));
        // CPU readers and the exact queue fence have retired. No slot lock spans external resource operations.
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        for (const auto &handle : _retired_texture_frees[target_slot])
            _texture_pool.Release(handle);
        for (const auto &handle : _retired_buffer_frees[target_slot])
            _buffer_pool.Release(handle);
        _retired_texture_frees[target_slot].clear();
        _retired_buffer_frees[target_slot].clear();
        ConstBufferPool::ResetFrameSlot(target_slot);
        _frame_allocators[target_slot]->NewFrame(frame_id);
        ResetFrameUpload(target_slot);
        {
            std::lock_guard lock(_slot_mutex);
            _prev_slot = _has_active_slot ? _active_slot : target_slot;
            _active_slot = target_slot;
            _active_frame_id = frame_id;
            _active_allocator = _frame_allocators[target_slot].get();
            _has_active_slot = true;
            auto &state = _slot_states[target_slot];
            state = {};
            state._ticket = {frame_id, target_slot, previous._ticket._slot_epoch + 1u};
            state._occupied = true;
            state._upload_closed = false;
            _frontend_upload_phase_open.store(true, std::memory_order_release);
        }
        if (_cleanup_requested.exchange(false, std::memory_order_acq_rel) && frame_id % 1000u == 0u)
            CleanupStaleResources();
    }

    void FrameResourceManager::CloseFrontendUploadPhase()
    {
        RequireFrontendOwner();
        const auto ticket = GetActiveFrameTicket();
        if (ticket.IsValid())
            CloseFrontendUploadPhase(ticket);
    }

    void FrameResourceManager::CloseFrontendUploadPhase(const FrameTicket &ticket)
    {
        RequireFrontendOwner();
        std::lock_guard lock(_slot_mutex);
        if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount || _slot_states[ticket._slot_index]._ticket != ticket)
            throw std::logic_error("Upload close requires the matching frame ticket");
        auto &state = _slot_states[ticket._slot_index];
        if (_upload_writers[ticket._slot_index] != 0u)
            throw std::logic_error("All frontend upload jobs must join before upload close");
        state._upload_closed = true;
        if (_has_active_slot && _active_slot == ticket._slot_index)
            _frontend_upload_phase_open.store(false, std::memory_order_release);
    }

    bool FrameResourceManager::IsFrontendUploadPhaseOpen()
    {
        return g_frame_resource_manager != nullptr && std::this_thread::get_id() == g_frame_resource_manager->_frontend_owner &&
               g_frame_resource_manager->_frontend_upload_phase_open.load(std::memory_order_acquire);
    }

    bool FrameResourceManager::IsFrameUploadPhaseOpen(const FrameTicket &ticket) const
    {
        std::lock_guard lock(_slot_mutex);
        if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount)
            return false;
        const auto &state = _slot_states[ticket._slot_index];
        return state._ticket == ticket && state._occupied && !state._upload_closed && !state._sealed && !state._cpu_complete && !state._failed;
    }

    void FrameResourceManager::SealFrameResources(const FrameTicket &ticket)
    {
        RequireFrontendOwner();
        std::lock_guard lock(_slot_mutex);
        if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount || _slot_states[ticket._slot_index]._ticket != ticket)
            throw std::logic_error("Frame resource seal requires the matching ticket");
        auto &state = _slot_states[ticket._slot_index];
        if (state._failed || state._sealed || state._cpu_complete || !state._upload_closed || _upload_writers[ticket._slot_index] != 0u)
            throw std::logic_error("Frame resources require one seal after joined frontend upload close");
        state._sealed = true;
    }

    void FrameResourceManager::PublishFrameCompletion(const FrameTicket &ticket, u64 terminal_sequence, u64 submitted_fence)
    {
        std::unique_lock lock(_slot_mutex);
        if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount || _slot_states[ticket._slot_index]._ticket != ticket)
            throw std::logic_error("Frame completion does not match its slot generation");
        auto &state = _slot_states[ticket._slot_index];
        if (state._cpu_complete || state._failed)
            throw std::logic_error("Frame completion must publish exactly once and cannot revive a failed slot");
        if (!state._sealed || !state._upload_closed || terminal_sequence == 0u || submitted_fence == 0u || submitted_fence == ~u64(0))
        {
            state._failed = true;
            state._upload_closed = true;
            if (_has_active_slot && _active_slot == ticket._slot_index)
                _frontend_upload_phase_open.store(false, std::memory_order_release);
            lock.unlock();
            _slot_cv.notify_all();
            throw std::logic_error("Frame completion requires sealed resources and a real successful terminal fence");
        }
        state._terminal_sequence = terminal_sequence;
        state._submitted_fence = submitted_fence;
        state._cpu_complete = true;
        lock.unlock();
        _slot_cv.notify_all();
    }

    void FrameResourceManager::FailFrameResources(const FrameTicket &ticket) noexcept
    {
        {
            std::lock_guard lock(_slot_mutex);
            if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount)
                return;
            auto &state = _slot_states[ticket._slot_index];
            if (state._ticket != ticket || state._cpu_complete || state._failed)
                return;
            state._failed = true;
            state._upload_closed = true;
            if (_has_active_slot && _active_slot == ticket._slot_index)
                _frontend_upload_phase_open.store(false, std::memory_order_release);
        }
        _slot_cv.notify_all();
    }

    FrameUploadAllocation FrameResourceManager::AllocFrameUpload(u32 size, u32 alignment)
    {
        return AllocFrameUpload(RequireProducingTicket(), size, alignment);
    }

    FrameUploadAllocation FrameResourceManager::AllocFrameUpload(const FrameTicket &ticket, u32 size, u32 alignment)
    {
        {
            std::lock_guard lock(_slot_mutex);
            if (!ticket.IsValid() || ticket._slot_index >= kFrameResourceSlotCount)
                throw std::logic_error("Frame upload requires a valid explicit ticket");
            const auto &state = _slot_states[ticket._slot_index];
            if (state._ticket != ticket || !state._occupied || state._upload_closed || state._sealed || state._cpu_complete || state._failed)
                throw std::logic_error("Frame upload cannot append to a closed, stale or failed slot");
            ++_upload_writers[ticket._slot_index];
        }
        struct UploadWriterGuard
        {
            FrameResourceManager &_manager;
            FrameTicket _ticket;
            ~UploadWriterGuard() { _manager.ReleaseUploadWriter(_ticket); }
        } writer_guard{*this, ticket};
        std::lock_guard lock(_frame_upload_mutex);
        auto &buffer = _frame_upload_buffers[ticket._slot_index];
        if (buffer == nullptr)
            buffer = PublishGpuResource(AdoptGpuResource(new RHI::DX12::UploadBuffer(std::format("FrameUploadBuffer_{}", ticket._slot_index))));
        auto *upload_buf = static_cast<RHI::DX12::UploadBuffer *>(buffer.get());
        const auto alloc = upload_buf->Allocate(size, alignment);
        FrameUploadAllocation result;
        result._owner = upload_buf;
        result._cpu_ptr = alloc.CPU;
        result._gpu_handle = alloc.GPU;
        result._native_page = {RendererAPI::ERenderAPI::kDirectX12, alloc._page_res};
        result._offset = alloc._offset;
        result._size = static_cast<u32>(alloc._size);
        result._frame_slot = ticket._slot_index;
        return result;
    }

    void FrameResourceManager::ReleaseUploadWriter(const FrameTicket &ticket) noexcept
    {
        std::lock_guard lock(_slot_mutex);
        if (ticket.IsValid() && ticket._slot_index < kFrameResourceSlotCount && _slot_states[ticket._slot_index]._ticket == ticket &&
            _upload_writers[ticket._slot_index] != 0u)
            --_upload_writers[ticket._slot_index];
    }

    void FrameResourceManager::ResetFrameUpload(u32 frame_slot)
    {
        std::lock_guard lock(_frame_upload_mutex);
        if (_frame_upload_buffers[frame_slot])
            static_cast<RHI::DX12::UploadBuffer *>(_frame_upload_buffers[frame_slot].get())->Reset();
    }

    void FrameResourceManager::FrameCleanup()
    {
        // Worker cleanup cannot mutate the frontend-owned transient pools.
        _cleanup_requested.store(true, std::memory_order_release);
    }

    FrameResourceManager::TextureHandle FrameResourceManager::AllocTexture(TextureDesc desc)
    {
        return AllocTexture(MakeTextureCreateDesc(desc));
    }
    FrameResourceManager::BufferHandle FrameResourceManager::AllocBuffer(BufferDesc desc)
    {
        return AllocBuffer(MakeBufferCreateDesc(desc));
    }

    FrameResourceManager::TextureHandle FrameResourceManager::RegisterTextureLease(const FrameTicket &ticket, TextureHandle handle)
    {
        if (handle._res == nullptr)
            return handle;
        std::lock_guard lock(_slot_mutex);
        const auto &state = _slot_states[ticket._slot_index];
        if (state._ticket != ticket || state._upload_closed || state._sealed || state._failed)
            throw std::logic_error("Texture lease acquisition crossed its producing frame boundary");
        if (std::any_of(_texture_leases.begin(), _texture_leases.end(), [handle](const TextureLease &lease)
            { return lease._handle._res == handle._res; }))
            throw std::logic_error("Texture pool returned a handle that is still leased");
        if (_next_pool_lease_id == 0u || _next_pool_lease_id == ~u64(0))
            throw std::overflow_error("Frame pool lease identity exhausted");
        handle._lease_id = _next_pool_lease_id++;
        _texture_leases.push_back({handle, ticket});
        return handle;
    }

    FrameResourceManager::BufferHandle FrameResourceManager::RegisterBufferLease(const FrameTicket &ticket, BufferHandle handle)
    {
        if (handle._res == nullptr)
            return handle;
        std::lock_guard lock(_slot_mutex);
        const auto &state = _slot_states[ticket._slot_index];
        if (state._ticket != ticket || state._upload_closed || state._sealed || state._failed)
            throw std::logic_error("Buffer lease acquisition crossed its producing frame boundary");
        if (std::any_of(_buffer_leases.begin(), _buffer_leases.end(), [handle](const BufferLease &lease)
            { return lease._handle._res == handle._res; }))
            throw std::logic_error("Buffer pool returned a handle that is still leased");
        if (_next_pool_lease_id == 0u || _next_pool_lease_id == ~u64(0))
            throw std::overflow_error("Frame pool lease identity exhausted");
        handle._lease_id = _next_pool_lease_id++;
        _buffer_leases.push_back({handle, ticket});
        return handle;
    }

    FrameResourceManager::TextureHandle FrameResourceManager::AllocTexture(const TextureCreateDesc &desc)
    {
        const auto ticket = RequireProducingTicket();
        if (const auto *error = ValidateTextureCreateDesc(desc))
            throw std::invalid_argument(error);
        const auto key = NormalizeTexturePoolKey(desc._key);
        if (auto cached = _texture_pool.Get(key))
        {
            cached->_res->ApplyLease(desc._lease);
            return RegisterTextureLease(ticket, *cached);
        }
        Ref<Texture> texture;
        const auto &physical = desc._key._resource;
        if (RHI::HasAnyFlags(physical._usage, RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment))
            texture = RenderTexture::Create(desc);
        else
        {
            if (physical._dimension == RHI::ETextureDimension::k2D && physical._array_layers == 1u && !desc._key._single_group_array)
                texture = Texture2D::Create(desc);
            else if (physical._dimension == RHI::ETextureDimension::k3D)
                texture = Texture3D::Create(desc);
            else
                throw std::invalid_argument("Frame texture pool requires a supported sampled 2D/3D or attachment wrapper");
            if (texture)
                texture->ApplySync();
        }
        if (!texture)
            return {0u, nullptr};
        texture->ApplyLease(desc._lease);
        return RegisterTextureLease(ticket, _texture_pool.Add(key, std::move(texture)));
    }

    FrameResourceManager::BufferHandle FrameResourceManager::AllocBuffer(const BufferCreateDesc &desc)
    {
        const auto ticket = RequireProducingTicket();
        if (const auto *error = ValidateBufferCreateDesc(desc))
            throw std::invalid_argument(error);
        if (auto cached = _buffer_pool.Get(desc))
            return RegisterBufferLease(ticket, *cached);
        Ref<GPUBuffer> buffer = GPUBuffer::Create(desc);
        return RegisterBufferLease(ticket, _buffer_pool.Add(desc, std::move(buffer)));
    }

    void FrameResourceManager::FreeTexture(TextureHandle handle)
    {
        RequireFrontendOwner();
        if (handle._res == nullptr)
            return;
        std::lock_guard lock(_slot_mutex);
        if (!_has_active_slot)
            throw std::logic_error("Texture lease return requires its producing frame");
        const auto &state = _slot_states[_active_slot];
        if (state._sealed || state._cpu_complete || state._failed)
            throw std::logic_error("Texture lease return cannot modify a sealed or failed frame");
        auto &leases = _texture_leases;
        const auto found = std::find_if(leases.begin(), leases.end(), [handle](const TextureLease &lease)
        {
            return lease._handle._res == handle._res && lease._handle._key_hash == handle._key_hash &&
                   lease._handle._lease_id == handle._lease_id;
        });
        if (found == leases.end())
            throw std::logic_error("Texture lease return is not live or is duplicated");
        _retired_texture_frees[_active_slot].push_back(handle);
        leases.erase(found);
    }

    void FrameResourceManager::FreeBuffer(BufferHandle handle)
    {
        RequireFrontendOwner();
        if (handle._res == nullptr)
            return;
        std::lock_guard lock(_slot_mutex);
        if (!_has_active_slot)
            throw std::logic_error("Buffer lease return requires its producing frame");
        const auto &state = _slot_states[_active_slot];
        if (state._sealed || state._cpu_complete || state._failed)
            throw std::logic_error("Buffer lease return cannot modify a sealed or failed frame");
        auto &leases = _buffer_leases;
        const auto found = std::find_if(leases.begin(), leases.end(), [handle](const BufferLease &lease)
        {
            return lease._handle._res == handle._res && lease._handle._key_hash == handle._key_hash &&
                   lease._handle._lease_id == handle._lease_id;
        });
        if (found == leases.end())
            throw std::logic_error("Buffer lease return is not live or is duplicated");
        _retired_buffer_frees[_active_slot].push_back(handle);
        leases.erase(found);
    }

    void FrameResourceManager::CleanupStaleResources()
    {
        RequireFrontendOwner();
        _texture_pool.ReleaseUnused();
        _buffer_pool.ReleaseUnused();
    }

    void FrameResourceManager::CapturePoolStats(Vector<MemoryPoolStats> &out) const
    {
        RequireFrontendOwner();
        Array<FrameSlotState, kFrameResourceSlotCount> slot_states;
        Array<Vector<TextureHandle>, kFrameResourceSlotCount> retired_texture_frees;
        Array<Vector<BufferHandle>, kFrameResourceSlotCount> retired_buffer_frees;
        {
            std::lock_guard lock(_slot_mutex);
            slot_states = _slot_states;
            retired_texture_frees = _retired_texture_frees;
            retired_buffer_frees = _retired_buffer_frees;
        }
        const u64 completed_fence = GraphicsContext::Get().GetFenceValueGPU();

        for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
        {
            const u64 slot_fence = slot_states[slot]._submitted_fence;
            const bool slot_fence_pending = slot_states[slot]._occupied && !IsSlotGpuComplete(slot_states[slot], completed_fence);
            if (_frame_allocators[slot] != nullptr)
            {
                u64 page_count = 0u;
                u64 used_bytes = 0u;
                u64 consumed_bytes = 0u;
                u64 peak_bytes = 0u;
                u64 capacity_bytes = 0u;
                u64 last_frame = 0u;
                _frame_allocators[slot]->CaptureStats(page_count, used_bytes, consumed_bytes, capacity_bytes, peak_bytes, last_frame);
                MemoryPoolStats pool;
                pool._name = std::format("FrameAllocator.Slot{}", slot);
                pool._domain = EMemoryPoolDomain::kCpuFrameAllocator;
                pool._slot_index = slot;
                const auto &state = slot_states[slot];
                const bool producing = state._occupied && !state._upload_closed && !state._sealed && !state._failed;
                pool._in_use_count = producing ? page_count : 0u;
                pool._pending_fence_count = slot_fence_pending && !producing ? page_count : 0u;
                pool._cached_count = IsSlotGpuComplete(state, completed_fence) ? page_count : 0u;
                pool._total_count = page_count;
                pool._used_bytes = used_bytes;
                pool._capacity_bytes = capacity_bytes;
                pool._pending_fence_value = slot_fence;
                pool._completed_fence_value = completed_fence;
                pool._fence_pending = slot_fence_pending;
                pool._notes = std::format(
                    "frame={}; epoch={}; occupied={}; upload_closed={}; sealed={}; cpu_complete={}; failed={}; last_frame={}; "
                    "consumed_bytes={}; peak_requested_bytes={}; backing=Allocator",
                    state._ticket._frame_id, state._ticket._slot_epoch, state._occupied, state._upload_closed, state._sealed,
                    state._cpu_complete, state._failed, last_frame, consumed_bytes, peak_bytes);
                out.push_back(std::move(pool));
            }
        }

        {
            std::lock_guard lock(_frame_upload_mutex);
            for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            {
                const u64 slot_fence = slot_states[slot]._submitted_fence;
                const bool slot_fence_pending = slot_states[slot]._occupied && !IsSlotGpuComplete(slot_states[slot], completed_fence);
                if (_frame_upload_buffers[slot] == nullptr)
                    continue;
                const auto *upload_buf = static_cast<const RHI::DX12::UploadBuffer *>(_frame_upload_buffers[slot].get());
                const auto stats = upload_buf->CaptureStats();
                const String group = std::format("FrameUploadBuffer.Slot{}", slot);

                MemoryPoolStats page_pool;
                page_pool._name = std::format("{}.PagePool", group);
                page_pool._domain = EMemoryPoolDomain::kGpuUpload;
                page_pool._slot_index = slot;
                page_pool._in_use_count = stats._in_use_page_count;
                page_pool._pending_fence_count = slot_fence_pending ? stats._in_use_page_count : 0u;
                page_pool._cached_count = stats._available_page_count;
                page_pool._total_count = stats._page_pool_count;
                page_pool._used_bytes = stats._page_pool_used_bytes;
                page_pool._capacity_bytes = stats._page_pool_capacity_bytes;
                page_pool._pending_fence_value = slot_fence;
                page_pool._completed_fence_value = completed_fence;
                page_pool._fence_pending = slot_fence_pending;
                page_pool._backing_group = group;
                const auto &state = slot_states[slot];
                page_pool._notes = std::format("frame={}; epoch={}; upload_closed={}; sealed={}; cpu_complete={}; failed={}; "
                    "unique backing; AvailablePages share PagePool objects", state._ticket._frame_id, state._ticket._slot_epoch,
                    state._upload_closed, state._sealed, state._cpu_complete, state._failed);
                out.push_back(std::move(page_pool));

                if (stats._large_page_count > 0u || stats._retire_page_count > 0u)
                {
                    MemoryPoolStats large_pool;
                    large_pool._name = std::format("{}.LargeAndRetirePages", group);
                    large_pool._domain = EMemoryPoolDomain::kGpuUpload;
                    large_pool._slot_index = slot;
                    large_pool._in_use_count = stats._large_page_count;
                    large_pool._pending_fence_count = stats._retire_page_count;
                    large_pool._total_count = stats._large_page_count + stats._retire_page_count;
                    large_pool._used_bytes = stats._large_page_used_bytes;
                    large_pool._capacity_bytes = stats._large_page_capacity_bytes + stats._retire_page_bytes;
                    large_pool._retired_bytes = stats._retire_page_bytes;
                    large_pool._pending_fence_value = slot_fence;
                    large_pool._completed_fence_value = completed_fence;
                    large_pool._fence_pending = stats._retire_page_count > 0u || slot_fence_pending;
                    large_pool._backing_group = std::format("{}.LargePages", group);
                    out.push_back(std::move(large_pool));
                }
            }
        }

        {
            const auto tex_stats = _texture_pool.CaptureStats();
            u64 pending_retired_tex = 0u;
            u64 pending_retired_tex_bytes = 0u;
            u64 max_tex_fence = 0u;
            bool texture_cpu_or_gpu_pending = false;
            for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            {
                pending_retired_tex += static_cast<u64>(retired_texture_frees[slot].size());
                if (!retired_texture_frees[slot].empty())
                {
                    max_tex_fence = std::max(max_tex_fence, slot_states[slot]._submitted_fence);
                    texture_cpu_or_gpu_pending |= !IsSlotGpuComplete(slot_states[slot], completed_fence);
                }
                for (const auto &h : retired_texture_frees[slot])
                {
                    if (h._res != nullptr)
                        pending_retired_tex_bytes += h._res->GetSize();
                }
            }
            MemoryPoolStats pool;
            pool._name = "FrameResource.TexturePool";
            pool._domain = EMemoryPoolDomain::kGpuTransientPool;
            pool._slot_index = _active_slot;
            pool._total_count = tex_stats._total_count;
            pool._pending_fence_count = pending_retired_tex;
            pool._cached_count = tex_stats._available_count;
            pool._in_use_count = tex_stats._in_use_count > pending_retired_tex ? (tex_stats._in_use_count - pending_retired_tex) : 0u;
            pool._used_bytes = tex_stats._in_use_bytes > pending_retired_tex_bytes ? (tex_stats._in_use_bytes - pending_retired_tex_bytes) : 0u;
            pool._retired_bytes = pending_retired_tex_bytes;
            pool._capacity_bytes = tex_stats._in_use_bytes + tex_stats._available_bytes;
            pool._pending_fence_value = max_tex_fence;
            pool._completed_fence_value = completed_fence;
            pool._fence_pending = texture_cpu_or_gpu_pending;
            pool._notes = "Ticket-owned returns; pending includes unsubmitted CPU frames and failed pinned slots";
            out.push_back(std::move(pool));
        }

        {
            const auto buf_stats = _buffer_pool.CaptureStats();
            u64 pending_retired_buf = 0u;
            u64 pending_retired_buf_bytes = 0u;
            u64 max_buf_fence = 0u;
            bool buffer_cpu_or_gpu_pending = false;
            for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            {
                pending_retired_buf += static_cast<u64>(retired_buffer_frees[slot].size());
                if (!retired_buffer_frees[slot].empty())
                {
                    max_buf_fence = std::max(max_buf_fence, slot_states[slot]._submitted_fence);
                    buffer_cpu_or_gpu_pending |= !IsSlotGpuComplete(slot_states[slot], completed_fence);
                }
                for (const auto &h : retired_buffer_frees[slot])
                {
                    if (h._res != nullptr)
                        pending_retired_buf_bytes += h._res->GetSize();
                }
            }
            MemoryPoolStats pool;
            pool._name = "FrameResource.BufferPool";
            pool._domain = EMemoryPoolDomain::kGpuTransientPool;
            pool._slot_index = _active_slot;
            pool._total_count = buf_stats._total_count;
            pool._pending_fence_count = pending_retired_buf;
            pool._cached_count = buf_stats._available_count;
            pool._in_use_count = buf_stats._in_use_count > pending_retired_buf ? (buf_stats._in_use_count - pending_retired_buf) : 0u;
            pool._used_bytes = buf_stats._in_use_bytes > pending_retired_buf_bytes ? (buf_stats._in_use_bytes - pending_retired_buf_bytes) : 0u;
            pool._retired_bytes = pending_retired_buf_bytes;
            pool._capacity_bytes = buf_stats._in_use_bytes + buf_stats._available_bytes;
            pool._pending_fence_value = max_buf_fence;
            pool._completed_fence_value = completed_fence;
            pool._fence_pending = buffer_cpu_or_gpu_pending;
            pool._notes = "Ticket-owned returns; pending includes unsubmitted CPU frames and failed pinned slots";
            out.push_back(std::move(pool));
        }
    }
#pragma endregion

}// namespace Ailu::Render
