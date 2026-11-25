//
// Created by 22292 on 2024/11/7.
//

#include "Inc/Render/FrameResource.h"
#include "Inc/Render/GraphicsContext.h"
#include "Inc/Render/FrameAllocator.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderFeatureInterop.h"
#include "RHI/DX12/UploadBuffer.h"
#include <limits>
#include <stdexcept>

namespace Ailu::Render
{
#pragma region FrameResource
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

    void FrameResource::BeginFrame(u64 frame_index)
    {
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
        AL_DELETE(g_frame_resource_manager);
        LOG_INFO("FrameResourceManager shutdown.");
    }
    FrameResourceManager& FrameResourceManager::Get()
    {
        return *g_frame_resource_manager;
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
    void FrameResourceManager::NewFrame()
    {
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

        for (const auto &handle: _retired_texture_frees[_active_slot])
            _texture_pool.Release(handle);
        _retired_texture_frees[_active_slot].clear();
        for (const auto &handle: _retired_buffer_frees[_active_slot])
            _buffer_pool.Release(handle);
        _retired_buffer_frees[_active_slot].clear();
        ConstBufferPool::ResetFrameSlot(_active_slot);

        const u64 cur_frame = gfx.GetFrameCount();
        _active_allocator = _frame_allocators[_active_slot].get();
        _active_allocator->NewFrame(cur_frame);
        // 帧上传缓冲区随帧槽位复用：此时该槽位的上一帧GPU工作已完成，可安全重置
        ResetFrameUpload(_active_slot);
    }
    FrameUploadAllocation FrameResourceManager::AllocFrameUpload(u32 size, u32 alignment)
    {
        std::lock_guard lock(_frame_upload_mutex);
        if (_frame_upload_buffers[_active_slot] == nullptr)
            _frame_upload_buffers[_active_slot] = AdoptGpuResource(
                    new RHI::DX12::UploadBuffer(std::format("FrameUploadBuffer_{}", _active_slot)));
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
        auto it = _texture_pool.Get(desc);
        Texture *out_texture = nullptr;
        if (it.has_value())
        {
            auto *texture = it->_res;
            texture->Readble(desc._is_readable);
            texture->sRGB((desc._is_color_target || desc._is_depth_target) ? RHI::GetFormatInfo(RequireRhiTextureDesc(desc)._format)._is_srgb :
                          !desc._is_linear && !desc._is_random_access);
            if (auto *target = dynamic_cast<RenderTexture *>(texture)) target->SetAttachmentDesc(ToAttachmentDesc(desc));
            return it.value();
        }
        else
        {
            Ref<Texture> new_res = nullptr;
            if (desc._is_color_target || desc._is_depth_target)
            {
                new_res = RenderTexture::Create(desc);
            }
            else
            {
                if (desc._dimension == ETextureDimension::kTex2D)
                {
                    new_res = Texture2D::Create(desc);
                }
                else if (desc._dimension == ETextureDimension::kTex3D)
                {
                    new_res = Texture3D::Create(desc);
                }
                else
                {
                    AL_ASSERT_MSG(false, "Unsupported texture dimension!");
                }
            }
            if (new_res)
            {
                return _texture_pool.Add(desc, new_res);
            }
        }
        return FrameResourceManager::TextureHandle{0, nullptr};
    }
    FrameResourceManager::BufferHandle FrameResourceManager::AllocBuffer(BufferDesc desc)
    {
        desc = NormalizeLegacyBufferDesc(desc);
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
        return FrameResourceManager::BufferHandle{0, nullptr};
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
#pragma endregion

}// namespace Ailu::Render
