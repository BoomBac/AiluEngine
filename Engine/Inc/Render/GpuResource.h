#pragma once
#ifndef __FRAME_RESOURCE_H__
#define __FRAME_RESOURCE_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Objects/Object.h"
#include "CoreType.h"
#include "RendererAPI.h"
#include <deque>
#include <memory>
#include <mutex>
#include <atomic>
#include <type_traits>
#include "generated/GpuResource.gen.h"
namespace Ailu
{
    struct GpuResourceInventoryEntry;
    struct GpuResourceInventorySummary;
}
namespace Ailu::Render
{
    inline constexpr u32 kInvalidGpuHandleIndex = UINT32_MAX;

    struct GpuResourceTag {};
    struct BufferTag {};
    struct TextureTag {};
    struct ShaderTag {};

    template<typename tag_t>
    struct GpuHandle
    {
        u32 _index = kInvalidGpuHandleIndex;
        u32 _generation = 0u;

        constexpr bool IsValid() const { return _index != kInvalidGpuHandleIndex; }
        constexpr bool operator==(const GpuHandle &) const = default;
    };

    using GpuResourceHandle = GpuHandle<GpuResourceTag>;
    using BufferHandle = GpuHandle<BufferTag>;
    using GpuTextureHandle = GpuHandle<TextureTag>;
    using ShaderHandle = GpuHandle<ShaderTag>;

    static_assert(std::is_trivially_copyable_v<GpuResourceHandle>);

    class GpuResource;
    struct BufferDataVersion;
    enum class EGpuResourceSlotState : u8
    {
        kFree,
        kAlive,
    };

    struct GpuResourceSlot
    {
        u32 _generation = 1u;
        EGpuResourceSlotState _state = EGpuResourceSlotState::kFree;
        std::unique_ptr<GpuResource> _resource;
    };

    struct RetiredGpuResource
    {
        u64 _fence = 0u;
        std::unique_ptr<GpuResource> _resource;
    };

    struct PendingGpuResourceAdd
    {
        GpuResourceHandle _handle;
        std::unique_ptr<GpuResource> _resource;
    };

    struct PendingGpuResourceRetire
    {
        GpuResourceHandle _handle;
        u64 _fence = 0u;
    };

    struct GpuResourcePendingStats
    {
        u32 _pending_add_count = 0u;
        u32 _pending_retire_count = 0u;
    };

    struct GpuResourceSyncStats
    {
        u64 _sync_count = 0u;
        u64 _applied_add_count = 0u;
        u64 _applied_retire_count = 0u;
        u64 _collected_resource_count = 0u;
        u64 _max_pending_add_count = 0u;
        u64 _max_pending_retire_count = 0u;
    };

    // 仅 Debug 启用 Resolve 诊断计数；其他配置的统计接口返回零，避免热路径中的全局 atomic RMW。
    struct GpuResourceResolveStats
    {
        u64 _total_resolve_count = 0u;
        u64 _invalid_handle_resolve_count = 0u;
        u64 _locked_resolve_count = 0u;
    };

    class AILU_API GpuResourceRegistry
    {
    public:
        GpuResourceRegistry() = default;
        GpuResourceRegistry(const GpuResourceRegistry &) = delete;
        GpuResourceRegistry &operator=(const GpuResourceRegistry &) = delete;

        static GpuResourceRegistry &Get();
        // 原子取走并清零当帧累计值，供帧边界快照使用（避免读取时与下一帧并发累加）。
        static GpuResourceResolveStats TakeResolveStats();
        static GpuResourceResolveStats GetResolveStats();
        static void ResetResolveStats();

        GpuResourceHandle Add(std::unique_ptr<GpuResource> resource);
        GpuResource *Resolve(GpuResourceHandle handle);
        const GpuResource *Resolve(GpuResourceHandle handle) const;
        template<typename tag_t>
        GpuResource *Resolve(GpuHandle<tag_t> handle)
        {
            return Resolve(GpuResourceHandle{handle._index, handle._generation});
        }
        template<typename tag_t>
        const GpuResource *Resolve(GpuHandle<tag_t> handle) const
        {
            return Resolve(GpuResourceHandle{handle._index, handle._generation});
        }
        void Retire(GpuResourceHandle handle, u64 fence);
        void Release(GpuResourceHandle handle);
        Vector<GpuResourceHandle> TakePendingReleases();
        // 只能在无 Resolve reader 的 frontend/RHI 同步点调用；两次 Sync 之间槽位完全冻结。
        void Sync(u64 completed_fence);
        GpuResourcePendingStats GetPendingStats() const;
        GpuResourceSyncStats GetSyncStats() const;
        void CaptureQuickSummary(GpuResourceInventorySummary &out_summary) const;
        void CaptureInventory(GpuResourceInventorySummary &out_summary, Vector<GpuResourceInventoryEntry> &out_entries,
                              u32 max_entries = 512u, u32 offset = 0u, bool include_retiring = true) const;
        void Clear();

    private:
        mutable std::mutex _slot_snapshot_mutex;
        std::atomic<u64> _alive_slot_count{0u};
        std::atomic<u64> _retiring_slot_count{0u};
#if defined(_DEBUG)
        std::atomic<bool> _is_syncing{false};
        std::atomic<u64> _sync_count{0u};
        std::atomic<u64> _applied_add_count{0u};
        std::atomic<u64> _applied_retire_count{0u};
        std::atomic<u64> _collected_resource_count{0u};
        std::atomic<u64> _max_pending_add_count{0u};
        std::atomic<u64> _max_pending_retire_count{0u};
#endif
        Vector<GpuResourceSlot> _slots;
        // Sync 发布的只读视图，避免 /Od 热路径重复展开 Vector 的 size/operator[]。
        GpuResourceSlot *_published_slots = nullptr;
        u32 _published_slot_count = 0u;
        std::deque<RetiredGpuResource> _retired_resources;
        mutable std::mutex _pending_mutation_mutex;
        Vector<PendingGpuResourceAdd> _pending_adds;
        Vector<PendingGpuResourceRetire> _pending_retires;
        Vector<GpuResourceHandle> _available_handles;
        u32 _next_slot_index = 0u;
        std::mutex _pending_release_mutex;
        Vector<GpuResourceHandle> _pending_releases;
    };


    struct NativeHandle
    {
        RendererAPI::ERenderAPI _type = RendererAPI::ERenderAPI::kNone;
        void* _res = nullptr;

        template<typename T>
        T* As() const
        {
            return reinterpret_cast<T*>(_res);
        }

        explicit operator bool() const
        {
            return _res != nullptr;
        }
    };

    class VertexBufferLayout;
    struct BindParams
    {
        u16 _slot = 0u;
        u16 _register = 0u;
        bool _is_compute_pipeline = false;
        bool _is_random_access = false;
        union
        {
            struct
            {
                u32 _view_idx;
                u32 _sub_res;
            } _texture_binder;
            struct
            {
                const VertexBufferLayout* _layout;
            } _vb_binder;
            struct
            {
                u64 _gpu_ptr;
            } _ub_binder;
            struct
            {
                u64 _is_uav;
            } _buffer_binder;
        } _params;
    };
    // 热路径上按值传递，且 _ub_binder._gpu_ptr 直接当作根CBV地址使用：
    // 一旦被意外的 pack 指令改变布局，两者都会静默出错。
    static_assert(sizeof(BindParams) == 16u, "BindParams layout must stay packed-free");
    struct UploadParams
    {
        virtual ~UploadParams() = default;
    };

    struct BuildParams
    {
        virtual ~BuildParams() = default;
        bool _is_update = false;
    };

    class RHICommandBuffer;

    class GraphicsContext;
    ACLASS()
    class AILU_API GpuResource : public Object
    {
        GENERATED_BODY()
    public:
        static u64 TotalMemSize() { return s_total_mem_size; }
    public:
        GpuResource();
        virtual ~GpuResource() override;
        [[nodiscard]] ObjectId AllocationOwnerId() const noexcept;
        bool SetAllocationOwnerId(ObjectId owner_id) noexcept;
        void FreezeAllocationOwner() const noexcept;
        virtual void RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res = kTotalSubRes)
        {
            AL_ASSERT(rhi_cmd != nullptr);
        }
        virtual void UavBarrier(RHICommandBuffer *rhi_cmd)
        {
            AL_ASSERT(rhi_cmd != nullptr);
        }
        virtual NativeHandle NativeResource() {AL_ASSERT(true); return {};}
        void Apply();
        void ApplySync();
        void Upload(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params);
        void Bind(RHICommandBuffer* rhi_cmd, const BindParams& params);
        u64 GetSize() const {return _mem_size;}
        u64 UploadRevision() const { return _upload_revision.load(std::memory_order_acquire); }
        // 热路径按绑定逐项查询物化数据版本；用虚函数替代 dynamic_cast<GPUBuffer*>。
        virtual const BufferDataVersion *CurrentBufferDataVersion() const { return nullptr; }
        GpuResourceHandle Handle() const { return _handle; }
        template<typename tag_t>
        GpuHandle<tag_t> TypedHandle() const { return {_handle._index, _handle._generation}; }
        void SetHandle(GpuResourceHandle handle) { _handle = handle; }
        void SetCreatedFence(u64 fence)
        {
            _created_fence = fence;
            _is_ready_for_rendering = false;
        }
        EGpuResType GetResourceType() const {return _res_type;}
        bool IsReady();
        u64 CreateFrame() const { return _create_frame; }
        u64 LastUsedFrame() const { return _last_used_frame.load(std::memory_order_relaxed); }
        void TouchUsageFrame(u64 frame)
        {
            if (_last_used_frame.load(std::memory_order_relaxed) != frame)
                _last_used_frame.store(frame, std::memory_order_relaxed);
        }
    public:
        //GpuResUsageTrack _usage_track;
    protected:
        virtual void BindImpl(RHICommandBuffer* rhi_cmd, const BindParams& params){};
        virtual void UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params);
    protected:
        inline static u64 s_total_mem_size = 0u;
        u64 _mem_size = 0u;
        u64 _created_fence = ~u64(0);
        u64 _create_frame = 0u;
        std::atomic<u64> _last_used_frame{0u};
        GpuResourceHandle _handle;
        // 必须显式初始化：未初始化时 GetResourceType() 会返回调试填充值，
        // 依赖资源类型分派的逻辑（例如常量缓冲绑定）会随之走错分支。
        EGpuResType _res_type = EGpuResType::kBuffer;
        bool _is_ready_for_rendering = false;
        std::atomic<u64> _upload_revision{0u};
        mutable std::mutex _allocation_owner_mutex;
        ObjectId _allocation_owner_override = kInvalidObjectId;
        mutable bool _allocation_owner_frozen = false;
    };

    template<typename resource_t>
    Ref<resource_t> AdoptGpuResource(resource_t *resource)
    {
        static_assert(std::is_base_of_v<GpuResource, resource_t>);
        if (resource == nullptr)
            return nullptr;

        const GpuResourceHandle handle = GpuResourceRegistry::Get().Add(std::unique_ptr<GpuResource>(resource));
        return Ref<resource_t>(resource, [handle](resource_t *)
        {
            GpuResourceRegistry::Get().Release(handle);
        });
    }
}// namespace Ailu

#endif// !FRAME_RESOURCE_H__
