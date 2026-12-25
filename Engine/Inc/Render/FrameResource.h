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
#include "ResourcePool.h"
#include "RenderFrameTicket.h"
#include "Render/FrameResourceConstants.h"
#include <atomic>
#include <condition_variable>
#include <thread>

namespace Ailu
{
    struct MemoryPoolStats;
}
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
        AILU_API FrameResource();
        AILU_API ~FrameResource() override;
        // Called after the frame-slot fence wait; retires idle CPU/GPU cache owners safely.
        void BeginFrame(u64 frame_index);
        // Owner extraction only, before recording jobs. Concrete versions retire with this existing fenced frame slot.
        void RetainAssetSnapshot(const Ref<Object> &snapshot);
        void SetFrameSlot(u32 frame_slot) { _frame_slot = frame_slot; }
        ConstantBuffer * GetMatCB(u32 index);
        ConstantBuffer * GetCameraCB(u64 hash);
        ConstantBuffer * GetSceneCB(u64 hash);
        ConstantBuffer *GetViewSceneCB(u64 scene_hash, u64 view_hash);
        GPUBuffer *GetScenePrimitiveBuffer(u64 hash, u32 required_count);
        GPUBuffer *GetAreaLightBuffer(u64 scene_hash, u64 view_hash, u32 count);
        GPUBuffer *GetScenePrimitiveGIDataBuffer(u64 hash, u32 required_count);
        GPUBuffer *GetStaticDiffuseProbeGroupBuffer(u64 hash, u32 required_count);
        GPUBuffer *GetStaticDiffuseProbeDataBuffer(u64 hash, u32 required_count);
        PrimitiveIndexAllocation AllocatePrimitiveIndices(u32 count);
        void ResetPrimitiveIndices();
        void UploadPrimitiveIndices();
        GPUBuffer *GetPrimitiveIndexBuffer() const { return _primitive_index_buffer.get(); }
        static AILU_API FrameResource *Active();
        static AILU_API void SetActive(FrameResource *frame_resource);
        AILU_API GPUBuffer *GetMaterialBuffer(u64 scene_hash, u32 required_count = 0u);
    private:
        Map<ObjectId, Ref<Object>> _asset_snapshots;
        Vector<ConstantBuffer *> _mat_cbs;
        Vector<Ref<ConstantBuffer>> _mat_cb_refs;
        Vector<u32> _primitive_indices;
        Ref<GPUBuffer> _primitive_index_buffer;
        struct AreaLightBuffer
        {
            Ref<GPUBuffer> _buffer;
            u32 _capacity = 0u;
        };
        struct ConstantBufferEntry
        {
            Ref<ConstantBuffer> _buffer;
            u64 _last_used_frame = 0u;
        };
        struct SceneBuffers
        {
            Ref<GPUBuffer> _materials;
            Ref<GPUBuffer> _primitives;
            Ref<GPUBuffer> _primitive_gi;
            Ref<GPUBuffer> _probe_groups;
            Ref<GPUBuffer> _probe_data;
            u64 _last_used_frame = 0u;
        };
        struct ViewBuffers
        {
            Ref<ConstantBuffer> _scene_cbuf;
            AreaLightBuffer _area_lights;
            u64 _last_used_frame = 0u;
        };
        Map<u64, ConstantBufferEntry> _camera_cbs;
        Map<u64, ConstantBufferEntry> _scene_cbs;
        Map<u64, SceneBuffers> _scene_buffers;
        Map<u64, Map<u64, ViewBuffers>> _view_buffers;
        u64 _frame_index = 0u;
        u32 _frame_slot = 0u;
        static FrameResource *s_active;
    };
    class FrameAllocator;
    struct FrameSlotState
    {
        FrameTicket _ticket{};
        bool _occupied = false;
        bool _upload_closed = true;
        bool _sealed = false;
        bool _cpu_complete = false;
        bool _failed = false;
        bool _gpu_complete = false;
        u64 _terminal_sequence = 0u;
        u64 _submitted_fence = 0u;
    };

    class AILU_API FrameResourceManager
    {
    public:
        using TexturePool = THashableResourcePool<TexturePoolKey, Texture, TexturePoolKeyHash, TexturePoolKeyEqual>;
        using BufferPool = THashableResourcePool<BufferCreateDesc, GPUBuffer, BufferCreateDescHash, BufferCreateDescEqual>;
        using TextureHandle = TexturePool::PoolResourceHandle;
        using BufferHandle = BufferPool::PoolResourceHandle;
        inline static constexpr u32 kMaxResourceStaleFrame = 15u;
        inline static constexpr u32 kFrameResourceSlotCount = FrameConstants::kFrameResourceSlotCount;
    public:
        static FrameResourceManager &Get();
        static FrameResourceManager *TryGet();
        static void Init();
        static void Shutdown();
        FrameResourceManager();
        ~FrameResourceManager();
        void NewFrame(u64 frame_id);
        u64 LastSlotCpuWaitNs() const { return _slot_cpu_wait_ns; }
        u64 LastSlotGpuWaitNs() const { return _slot_gpu_wait_ns; }
        // NewFrame opens the slot after reset. Main closes it before enqueueing the frame terminal, after frontend jobs have joined.
        void CloseFrontendUploadPhase();
        void CloseFrontendUploadPhase(const FrameTicket &ticket);
        FrameTicket GetActiveFrameTicket() const;
        FrameTicket TryCaptureActiveProducingTicket() const;
        void SealFrameResources(const FrameTicket &ticket);
        void PublishFrameCompletion(const FrameTicket &ticket, u64 terminal_sequence, u64 submitted_fence);
        void FailFrameResources(const FrameTicket &ticket) noexcept;
        FrameSlotState CaptureSlotState(const FrameTicket &ticket) const;
        bool IsFrameUploadPhaseOpen(const FrameTicket &ticket) const;
        [[nodiscard]] static bool IsFrontendUploadPhaseOpen();
        void FrameCleanup();
        TextureHandle AllocTexture(TextureDesc desc);
        BufferHandle AllocBuffer(BufferDesc desc);
        TextureHandle AllocTexture(const TextureCreateDesc &desc);
        BufferHandle AllocBuffer(const BufferCreateDesc &desc);
        void FreeTexture(TextureHandle handle);
        void FreeBuffer(BufferHandle handle);
        void CleanupStaleResources();
        FrameAllocator *GetActiveFrameAllocator() const;
        u32 GetActiveFrameSlot() const;
        u64 GetActiveFrameId() const;
        u32 GetPreviousFrameSlot() const;
        /// @brief 仅在NewFrame与frontend terminal之间分配；调用方必须保证所有消费者属于该slot的提交阶段。
        FrameUploadAllocation AllocFrameUpload(u32 size, u32 alignment = 256u);
        FrameUploadAllocation AllocFrameUpload(const FrameTicket &ticket, u32 size, u32 alignment = 256u);
        void CapturePoolStats(Vector<MemoryPoolStats> &out) const;
    private:
        struct TextureLease
        {
            TextureHandle _handle{};
            FrameTicket _allocation_ticket{};
        };
        struct BufferLease
        {
            BufferHandle _handle{};
            FrameTicket _allocation_ticket{};
        };
        void RequireFrontendOwner() const;
        FrameTicket RequireProducingTicket() const;
        void ResetFrameUpload(u32 frame_slot);
        void ReleaseUploadWriter(const FrameTicket &ticket) noexcept;
        TextureHandle RegisterTextureLease(const FrameTicket &ticket, TextureHandle handle);
        BufferHandle RegisterBufferLease(const FrameTicket &ticket, BufferHandle handle);
        TexturePool _texture_pool;
        BufferPool _buffer_pool;
        Array<Scope<FrameAllocator>, kFrameResourceSlotCount> _frame_allocators{};
        Array<FrameSlotState, kFrameResourceSlotCount> _slot_states{};
        Array<u32, kFrameResourceSlotCount> _upload_writers{};
        Vector<TextureLease> _texture_leases;
        Vector<BufferLease> _buffer_leases;
        u64 _next_pool_lease_id = 1u;
        mutable std::mutex _slot_mutex;
        std::condition_variable _slot_cv;
        std::thread::id _frontend_owner = std::this_thread::get_id();
        bool _acquiring_slot = false;
        std::atomic<bool> _cleanup_requested{false};
        Array<Vector<TextureHandle>, kFrameResourceSlotCount> _retired_texture_frees;
        Array<Vector<BufferHandle>, kFrameResourceSlotCount> _retired_buffer_frees;
        // 帧作用域的GPU上传缓冲区，按帧槽位双/三缓冲，随槽位fence复用
        Array<Ref<GpuResource>, kFrameResourceSlotCount> _frame_upload_buffers{};
        mutable std::mutex _frame_upload_mutex;
        FrameAllocator* _active_allocator = nullptr;
        u64 _active_frame_id = ~u64(0);
        u32 _active_slot = 0u;
        u32 _prev_slot = 0u;
        bool _has_active_slot = false;
        u64 _slot_cpu_wait_ns = 0u, _slot_gpu_wait_ns = 0u; // Main-only last acquisition measurements.
        std::atomic<bool> _frontend_upload_phase_open{false};
    };

}// namespace Ailu

#endif//AILU_FRAMERESOURCE_H
