//
// Created by 22292 on 2024/11/7.
//

#ifndef AILU_FRAMERESOURCE_H
#define AILU_FRAMERESOURCE_H
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Array.h"
#include "Objects/Object.h"
#include "Buffer.h"
#include "Texture.h"
#include "LegacyTexture.h"
#include "LegacyBuffer.h"
#include "ResourcePool.h"

namespace Ailu::Render
{
    /// @brief 录制线程可用的帧作用域上传内存。数据在录制阶段写入GPU upload heap，GPU地址可在录制阶段获取。
    struct PrimitiveIndexAllocation
    {
        u32 *_cpu_ptr = nullptr;
        u32 _offset = 0u;
        u32 _count = 0u;
    };
    class FrameResource : public Object, public NonCopyable
    {
    public:
        FrameResource();
        ~FrameResource() override;
        void SetFrameSlot(u32 frame_slot) { _frame_slot = frame_slot; }
        ConstantBuffer * GetMatCB(u32 index);
        ConstantBuffer * GetCameraCB(u64 hash);
        ConstantBuffer * GetSceneCB(u64 hash);
        GPUBuffer *GetScenePrimitiveBuffer(u64 hash);
        GPUBuffer *GetAreaLightBuffer(u64 scene_hash, u64 view_hash, u32 count);
        GPUBuffer *GetScenePrimitiveGIDataBuffer(u64 hash);
        GPUBuffer *GetStaticDiffuseProbeGroupBuffer(u64 hash);
        GPUBuffer *GetStaticDiffuseProbeDataBuffer(u64 hash);
        PrimitiveIndexAllocation AllocatePrimitiveIndices(u32 count);
        void ResetPrimitiveIndices();
        void UploadPrimitiveIndices();
        GPUBuffer *GetPrimitiveIndexBuffer() const { return _primitive_index_buffer.get(); }
        static FrameResource *Active() { return s_active; }
        static void SetActive(FrameResource *frame_resource) { s_active = frame_resource; }
        GPUBuffer *GetMaterialBuffer() {return _material_buffer ? _material_buffer.get() : nullptr; };
    private:
        Vector<ConstantBuffer *> _mat_cbs;
        Vector<ConstantBuffer *> _camera_cbs;
        Vector<ConstantBuffer *> _scene_cbs;
        Vector<Ref<ConstantBuffer>> _mat_cb_refs;
        Vector<Ref<ConstantBuffer>> _camera_cb_refs;
        Vector<Ref<ConstantBuffer>> _scene_cb_refs;
        Vector<Ref<GPUBuffer>> _scene_primitive_buffers;
        Vector<Ref<GPUBuffer>> _scene_primitive_gi_buffers;
        Vector<Ref<GPUBuffer>> _static_diffuse_probe_group_buffers;
        Vector<Ref<GPUBuffer>> _static_diffuse_probe_data_buffers;
        Vector<u32> _primitive_indices;
        Ref<GPUBuffer> _primitive_index_buffer;
        struct AreaLightBuffer
        {
            Ref<GPUBuffer> _buffer;
            u32 _capacity = 0u;
        };
        Map<u64, Map<u64, AreaLightBuffer>> _area_light_buffers;
        Ref<GPUBuffer> _material_buffer;//for ray tracing material data
        Map<u64,u64> _camera_cb_lut;
        Map<u64,u64> _scene_cb_lut;
        Map<u64, u64> _scene_primitive_buffer_lut;
        Map<u64, u64> _scene_primitive_gi_buffer_lut;
        Map<u64, u64> _static_diffuse_probe_group_buffer_lut;
        Map<u64, u64> _static_diffuse_probe_data_buffer_lut;
        u32 _frame_slot = 0u;
        inline static FrameResource *s_active = nullptr;
    };
    class FrameAllocator;
    class AILU_API FrameResourceManager
    {
    public:
        using TexturePool = THashableResourcePool<TextureDesc, Texture, LegacyTexturePoolHasher, LegacyTexturePoolEqual>;
        using BufferPool = THashableResourcePool<BufferDesc,GPUBuffer>;
        using TextureHandle = TexturePool::PoolResourceHandle;
        using BufferHandle = BufferPool::PoolResourceHandle;
        inline static constexpr u32 kMaxResourceStaleFrame = 15u;
        inline static constexpr u32 kFrameResourceSlotCount = RenderConstants::kFrameCount + 1u;
    public:
        static FrameResourceManager &Get();
        static void Init();
        static void Shutdown();
        FrameResourceManager();
        ~FrameResourceManager();
        void NewFrame();
        void FrameCleanup();
        TextureHandle AllocTexture(TextureDesc desc);
        BufferHandle AllocBuffer(BufferDesc desc);
        void FreeTexture(TextureHandle handle);
        void FreeBuffer(BufferHandle handle);
        void CleanupStaleResources();
        FrameAllocator* GetActiveFrameAllocator() const { return _active_allocator; }
        u32 GetActiveFrameSlot() const { return _active_slot; }
        u32 GetPreviousFrameSlot() const { return _prev_slot; }
        /// @brief 录制线程从当前帧槽位的上传缓冲区分配内存，返回CPU/GPU地址（可在录制阶段使用GPU句柄）
        FrameUploadAllocation AllocFrameUpload(u32 size, u32 alignment = 256u);
        /// @brief 在帧槽位(fence等待后)重置该槽位的上传缓冲区
        void ResetFrameUpload(u32 frame_slot);
    private:
        TexturePool _texture_pool;
        BufferPool _buffer_pool;
        Array<Scope<FrameAllocator>, kFrameResourceSlotCount> _frame_allocators{};
        Array<u64, kFrameResourceSlotCount> _frame_slot_fence_values{};
        Vector<TextureHandle> _pending_texture_frees;
        Vector<BufferHandle> _pending_buffer_frees;
        Array<Vector<TextureHandle>, kFrameResourceSlotCount> _retired_texture_frees;
        Array<Vector<BufferHandle>, kFrameResourceSlotCount> _retired_buffer_frees;
        // 帧作用域的GPU上传缓冲区，按帧槽位双/三缓冲，随槽位fence复用
        Array<Ref<GpuResource>, kFrameResourceSlotCount> _frame_upload_buffers{};
        mutable std::mutex _frame_upload_mutex;
        FrameAllocator* _active_allocator = nullptr;
        u32 _active_slot = 0u;
        u32 _prev_slot = 0u;
        bool _has_active_slot = false;
    };

}// namespace Ailu

#endif//AILU_FRAMERESOURCE_H
