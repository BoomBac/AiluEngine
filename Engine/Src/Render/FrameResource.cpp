//
// Created by 22292 on 2024/11/7.
//

#include "Inc/Render/FrameResource.h"
#include "Inc/Render/GraphicsContext.h"
#include "Inc/Render/FrameAllocator.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/CommandBuffer.h"
#include "RHI/DX12/UploadBuffer.h"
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

    GPUBuffer *FrameResource::GetMaterialBuffer(u64 hash)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        if (entry._materials == nullptr)
        {
            BufferDesc desc{};
            desc._element_num = RenderConstants::kMaxMaterialDataCount;
            desc._element_size = sizeof(MaterialData);
            desc._size = desc._element_num * desc._element_size;
            desc._target = EGPUBufferTarget::kStructured;
            entry._materials = GPUBuffer::CreateSync(desc, std::format("GetMaterialBuffer_{}_Frame{}", hash, _frame_slot));
        }
        return entry._materials.get();
    }

    GPUBuffer *FrameResource::GetScenePrimitiveBuffer(u64 hash)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        if (entry._primitives == nullptr)
        {
            BufferDesc desc{};
            desc._element_num = RenderConstants::kMaxScenePrimitiveCount;
            desc._element_size = sizeof(PrimitiveData);
            desc._size = desc._element_num * desc._element_size;
            desc._target = EGPUBufferTarget::kStructured;
            entry._primitives = GPUBuffer::CreateSync(desc, std::format("GetScenePrimitiveBuffer_{}_Frame{}", hash, _frame_slot));
        }
        return entry._primitives.get();
    }

    GPUBuffer *FrameResource::GetScenePrimitiveGIDataBuffer(u64 hash)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        if (entry._primitive_gi == nullptr)
        {
            BufferDesc desc{};
            desc._element_num = RenderConstants::kMaxScenePrimitiveCount;
            desc._element_size = sizeof(PrimitiveGIData);
            desc._size = desc._element_num * desc._element_size;
            desc._target = EGPUBufferTarget::kStructured;
            entry._primitive_gi = GPUBuffer::CreateSync(desc, std::format("GetScenePrimitiveGIDataBuffer_{}_Frame{}", hash, _frame_slot));
        }
        return entry._primitive_gi.get();
    }

    GPUBuffer *FrameResource::GetStaticDiffuseProbeGroupBuffer(u64 hash)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        if (entry._probe_groups == nullptr)
        {
            BufferDesc desc{};
            desc._element_num = RenderConstants::kMaxStaticDiffuseProbeGroupCount;
            desc._element_size = sizeof(StaticDiffuseProbeGroupData);
            desc._size = desc._element_num * desc._element_size;
            desc._target = EGPUBufferTarget::kStructured;
            entry._probe_groups = GPUBuffer::CreateSync(desc, std::format("GetStaticDiffuseProbeGroupBuffer_{}_Frame{}", hash, _frame_slot));
        }
        return entry._probe_groups.get();
    }

    GPUBuffer *FrameResource::GetStaticDiffuseProbeDataBuffer(u64 hash)
    {
        auto &entry = _scene_buffers[hash];
        entry._last_used_frame = _frame_index;
        if (entry._probe_data == nullptr)
        {
            BufferDesc desc{};
            desc._element_num = RenderConstants::kMaxStaticDiffuseProbeCount;
            desc._element_size = sizeof(StaticDiffuseProbeSHData);
            desc._size = desc._element_num * desc._element_size;
            desc._target = EGPUBufferTarget::kStructured;
            entry._probe_data = GPUBuffer::CreateSync(desc, std::format("GetStaticDiffuseProbeDataBuffer_{}_Frame{}", hash, _frame_slot));
        }
        return entry._probe_data.get();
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
    FrameResourceManager::FrameResourceManager()
    {
        for (u32 i = 0; i < kFrameResourceSlotCount; ++i)
        {
            _frame_allocators[i] = MakeScope<FrameAllocator>();
            _frame_slot_fence_values[i] = 0u;
        }
    }
    FrameResourceManager::~FrameResourceManager()
    {
    }
    void FrameResourceManager::NewFrame(u64 frame_id)
    {
        if (frame_id == ~u64(0))
            throw std::invalid_argument("Frame allocator epoch requires a valid explicit frame ID");
        CloseFrontendUploadPhase();
        auto &gfx = GraphicsContext::Get();
        if (_has_active_slot)
        {
            auto &retired_textures = _retired_texture_frees[_active_slot];
            retired_textures.insert(retired_textures.end(), _pending_texture_frees.begin(),
                                    _pending_texture_frees.end());
            _pending_texture_frees.clear();
            auto &retired_buffers = _retired_buffer_frees[_active_slot];
            retired_buffers.insert(retired_buffers.end(), _pending_buffer_frees.begin(), _pending_buffer_frees.end());
            _pending_buffer_frees.clear();
            // 槽位fence必须记录该槽位“最后一次使用”之后提交的fence：上一帧的所有命令在上一帧
            // 结束时已提交完毕，此刻取到的值才能覆盖该槽位上传缓冲区里被引用的内容。
            // 若在这里提前记录帧起始值，等待会落在已经穿越的fence上，槽位复用可能发生在
            // 上一轮GPU工作仍在执行时（表现为大页被使用中释放）。
            _frame_slot_fence_values[_active_slot] = gfx.GetFenceValueCPU();
            _prev_slot = _active_slot;
            _active_slot = (_active_slot + 1u) % kFrameResourceSlotCount;
        }
        else
        {
            _active_slot = 0u;
            _prev_slot = 0u;
            _has_active_slot = true;
        }

        // 该槽位上一轮的工作尚未执行完时，必须先等待，之后才能重置它的上传缓冲区
        const u64 slot_fence = _frame_slot_fence_values[_active_slot];
        if (slot_fence != 0u && gfx.GetFenceValueGPU() < slot_fence)
        {
            gfx.WaitForFence(slot_fence);
        }

        // Release completed native geometry readers once at the frame boundary, never from each SetData call.
        RHICommandBufferPool::ReleaseCompletedTrackedResources();

        for (const auto &handle: _retired_texture_frees[_active_slot])
            _texture_pool.Release(handle);
        _retired_texture_frees[_active_slot].clear();
        for (const auto &handle: _retired_buffer_frees[_active_slot])
            _buffer_pool.Release(handle);
        _retired_buffer_frees[_active_slot].clear();
        ConstBufferPool::ResetFrameSlot(_active_slot);

        _active_frame_id = frame_id;
        _active_allocator = _frame_allocators[_active_slot].get();
        _active_allocator->NewFrame(frame_id);
        // 帧上传缓冲区随帧槽位复用：此时该槽位的上一帧GPU工作已完成，可安全重置
        ResetFrameUpload(_active_slot);
        _frontend_upload_phase_open.store(true, std::memory_order_release);
    }
    void FrameResourceManager::CloseFrontendUploadPhase()
    {
        _frontend_upload_phase_open.store(false, std::memory_order_release);
    }
    bool FrameResourceManager::IsFrontendUploadPhaseOpen()
    {
        return g_frame_resource_manager != nullptr && g_frame_resource_manager->_frontend_upload_phase_open.load(std::memory_order_acquire);
    }
    FrameUploadAllocation FrameResourceManager::AllocFrameUpload(u32 size, u32 alignment)
    {
        std::lock_guard lock(_frame_upload_mutex);
        if (_frame_upload_buffers[_active_slot] == nullptr)
            _frame_upload_buffers[_active_slot] = PublishGpuResource(AdoptGpuResource(
                    new RHI::DX12::UploadBuffer(std::format("FrameUploadBuffer_{}", _active_slot))));
        auto *upload_buf = static_cast<RHI::DX12::UploadBuffer *>(_frame_upload_buffers[_active_slot].get());
        auto alloc = upload_buf->Allocate(size, alignment);
        FrameUploadAllocation out;
        out._owner = upload_buf;
        out._cpu_ptr = alloc.CPU;
        out._gpu_handle = alloc.GPU;
        out._native_page = {RendererAPI::ERenderAPI::kDirectX12, alloc._page_res};
        out._offset = alloc._offset;
        out._size = static_cast<u32>(alloc._size);
        out._frame_slot = _active_slot;
        return out;
    }

    void FrameResourceManager::ResetFrameUpload(u32 frame_slot)
    {
        std::lock_guard lock(_frame_upload_mutex);
        if (_frame_upload_buffers[frame_slot])
            static_cast<RHI::DX12::UploadBuffer *>(_frame_upload_buffers[frame_slot].get())->Reset();
    }

    void FrameResourceManager::FrameCleanup()
    {
        const u64 cur_frame = GraphicsContext::Get().GetFrameCount();
        if (cur_frame % 1000 == 0)
        {
            CleanupStaleResources();
        }
    }

    FrameResourceManager::TextureHandle FrameResourceManager::AllocTexture(TextureDesc desc)
    {
        return AllocTexture(MakeTextureCreateDesc(desc));
    }
    FrameResourceManager::BufferHandle FrameResourceManager::AllocBuffer(BufferDesc desc)
    {
        return AllocBuffer(MakeBufferCreateDesc(desc));
    }

    FrameResourceManager::TextureHandle FrameResourceManager::AllocTexture(const TextureCreateDesc &desc)
    {
        if (const auto *error = ValidateTextureCreateDesc(desc)) throw std::invalid_argument(error);
        const auto key = NormalizeTexturePoolKey(desc._key);
        if (auto cached = _texture_pool.Get(key))
        {
            cached->_res->ApplyLease(desc._lease);
            return *cached;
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
            // Publish only a fully created native version; pool textures have no initial CPU upload payload.
            if (texture) texture->ApplySync();
        }
        if (!texture) return {0u, nullptr};
        texture->ApplyLease(desc._lease);
        return _texture_pool.Add(key, std::move(texture));
    }

    FrameResourceManager::BufferHandle FrameResourceManager::AllocBuffer(const BufferCreateDesc &desc)
    {
        if (const auto *error = ValidateBufferCreateDesc(desc)) throw std::invalid_argument(error);
        auto it = _buffer_pool.Get(desc);
        if (it.has_value())
        {
            return it.value();
        }
        else
        {
            Ref<GPUBuffer> new_buf = GPUBuffer::Create(desc);
            return _buffer_pool.Add(desc, new_buf);
        }
    }
    void FrameResourceManager::FreeTexture(TextureHandle handle)
    {
        if (handle._res != nullptr)
            _pending_texture_frees.emplace_back(handle);
    }
    void FrameResourceManager::FreeBuffer(BufferHandle handle)
    {
        if (handle._res != nullptr)
            _pending_buffer_frees.emplace_back(handle);
    }
    void FrameResourceManager::CleanupStaleResources()
    {
        _texture_pool.ReleaseUnused();
        _buffer_pool.ReleaseUnused();
    }

    void FrameResourceManager::CapturePoolStats(Vector<MemoryPoolStats> &out) const
    {
        const u64 completed_fence = GraphicsContext::Get().GetFenceValueGPU();
        const u64 cpu_fence = GraphicsContext::Get().GetFenceValueCPU();
        (void) cpu_fence;

        for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
        {
            const u64 slot_fence = _frame_slot_fence_values[slot];
            const bool slot_fence_pending = (slot != _active_slot) && (slot_fence > completed_fence);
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
                pool._in_use_count = (slot == _active_slot) ? page_count : 0u;
                pool._pending_fence_count = slot_fence_pending ? page_count : 0u;
                pool._cached_count = (!slot_fence_pending && slot != _active_slot) ? page_count : 0u;
                pool._total_count = page_count;
                pool._used_bytes = used_bytes;
                pool._capacity_bytes = capacity_bytes;
                pool._pending_fence_value = slot_fence;
                pool._completed_fence_value = completed_fence;
                pool._fence_pending = slot_fence_pending;
                pool._notes = std::format("last_frame={}; active_slot={}; consumed_bytes={}; peak_requested_bytes={}; backing=Allocator",
                                          last_frame, slot == _active_slot, consumed_bytes, peak_bytes);
                out.push_back(std::move(pool));
            }
        }

        {
            std::lock_guard lock(_frame_upload_mutex);
            for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            {
                const u64 slot_fence = _frame_slot_fence_values[slot];
                const bool slot_fence_pending = (slot != _active_slot) && (slot_fence > completed_fence);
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
                page_pool._notes = "Unique backing across PagePool (AvailablePages share same Page objects)";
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
            for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            {
                pending_retired_tex += static_cast<u64>(_retired_texture_frees[slot].size());
                if (!_retired_texture_frees[slot].empty())
                    max_tex_fence = std::max(max_tex_fence, _frame_slot_fence_values[slot]);
                for (const auto &h : _retired_texture_frees[slot])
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
            pool._fence_pending = pending_retired_tex > 0u && max_tex_fence > completed_fence;
            out.push_back(std::move(pool));
        }

        {
            const auto buf_stats = _buffer_pool.CaptureStats();
            u64 pending_retired_buf = 0u;
            u64 pending_retired_buf_bytes = 0u;
            u64 max_buf_fence = 0u;
            for (u32 slot = 0u; slot < kFrameResourceSlotCount; ++slot)
            {
                pending_retired_buf += static_cast<u64>(_retired_buffer_frees[slot].size());
                if (!_retired_buffer_frees[slot].empty())
                    max_buf_fence = std::max(max_buf_fence, _frame_slot_fence_values[slot]);
                for (const auto &h : _retired_buffer_frees[slot])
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
            pool._fence_pending = pending_retired_buf > 0u && max_buf_fence > completed_fence;
            out.push_back(std::move(pool));
        }
    }
#pragma endregion

}// namespace Ailu::Render
