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
#include <array>
#include <stdexcept>
#include <type_traits>
#include <thread>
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
        kStaged,
        kAlive,
    };

    struct GpuResourceSlot
    {
        u32 _generation = 1u;
        std::atomic<EGpuResourceSlotState> _state{EGpuResourceSlotState::kFree};
        std::unique_ptr<GpuResource> _resource;
        u32 _pending_add_index = kInvalidGpuHandleIndex;
        u64 _pending_retire_fence = 0u;
        bool _has_pending_retire = false;
    };

    struct RetiredGpuResource
    {
        u64 _fence = 0u;
        u64 _queued_collect_attempt = 0u;
        u64 _logical_bytes = 0u;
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
        u64 _queued_collect_attempt = 0u;
        u64 _logical_bytes = 0u;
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

    // Maintenance-attempt age is deliberately independent of render IDs, logic ticks and GPU fence values.
    struct GpuResourceCollectionStats
    {
        u64 _try_attempt_count = 0u;
        u64 _try_success_count = 0u;
        u64 _try_skip_count = 0u;
        u64 _consecutive_skip_count = 0u;
        u64 _max_consecutive_skip_count = 0u;
        u64 _reader_wait_count = 0u;
        u64 _pending_release_count = 0u;
        u64 _pending_retire_count = 0u;
        u64 _pending_retire_bytes = 0u;
        u64 _retired_resource_count = 0u;
        u64 _retired_resource_bytes = 0u;
        u64 _oldest_pending_collect_age = 0u;
        u64 _available_slot_count = 0u;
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
        static constexpr u32 kSlotsPerPage = 256u;
        static constexpr u32 kMaxPages = 4096u;
        static constexpr u32 kMaxSlots = kSlotsPerPage * kMaxPages;

        explicit GpuResourceRegistry(u32 capacity = kMaxSlots);
        ~GpuResourceRegistry();
        GpuResourceRegistry(const GpuResourceRegistry &) = delete;
        GpuResourceRegistry &operator=(const GpuResourceRegistry &) = delete;

        // Covers the complete lifetime of borrowed raw resources, not just the Resolve call.
        // Concurrent publishing is allowed. Normal collection briefly waits new admissions; strict mutation rejects them.
        class AILU_API ReadScope
        {
        public:
            explicit ReadScope(const GpuResourceRegistry &registry);
            ~ReadScope();
            ReadScope(const ReadScope &) = delete;
            ReadScope &operator=(const ReadScope &) = delete;

        private:
            const GpuResourceRegistry *_registry;
        };

        static GpuResourceRegistry &Get();
        // 原子取走并清零当帧累计值，供帧边界快照使用（避免读取时与下一帧并发累加）。
        static GpuResourceResolveStats TakeResolveStats();
        static GpuResourceResolveStats GetResolveStats();
        static void ResetResolveStats();

        GpuResourceHandle Add(std::unique_ptr<GpuResource> resource);
        // The producer calls this only after finishing wrapper initialization and before admitting dependent commands.
        // Publication is add-only and does not establish native/GPU readiness.
        bool Publish(GpuResourceHandle handle);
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
        // Legacy bulk publication: only at a verified quiescent point with no unfinished producers.
        void PublishPendingAdds();
        // CPU readers must be quiescent; detached old owners remain alive until their actual GPU fence completes.
        void RetireAndCollect(u64 completed_fence);
        // Normal maintenance belongs to the registry's constructing owner; false only means CPU readers/gate are busy.
        bool TryRetireAndCollect(u64 completed_fence);
        GpuResourceCollectionStats GetCollectionStats() const;
        // Quiescent composition of bulk publication and retirement, retained for initialization and old safe points.
        void Sync(u64 completed_fence);
        u32 Capacity() const { return _capacity; }
        GpuResourcePendingStats GetPendingStats() const;
        GpuResourceSyncStats GetSyncStats() const;
        void CaptureQuickSummary(GpuResourceInventorySummary &out_summary) const;
        void CaptureInventory(GpuResourceInventorySummary &out_summary, Vector<GpuResourceInventoryEntry> &out_entries,
                              u32 max_entries = 512u, u32 offset = 0u, bool include_retiring = true) const;
        void Clear();

    private:
        struct SlotPage
        {
            GpuResourceSlot _slots[kSlotsPerPage];
        };

        class QuiescentMutation
        {
        public:
            explicit QuiescentMutation(GpuResourceRegistry &registry, bool try_normal_collection = false);
            ~QuiescentMutation();
            QuiescentMutation(const QuiescentMutation &) = delete;
            QuiescentMutation &operator=(const QuiescentMutation &) = delete;
            bool IsAcquired() const { return _acquired; }
        private:
            GpuResourceRegistry &_registry;
            bool _acquired = false;
        };

#if defined(_DEBUG)
        friend struct GpuResourceRegistryTestAccess;
#endif
        void RetireAndCollectImpl(u64 completed_fence, Vector<std::unique_ptr<GpuResource>> &resources_to_destroy);
        GpuResourceSlot *FindSlot(u32 index) const;
        bool PublishLocked(GpuResourceHandle handle);
        void RemovePendingAddLocked(GpuResourceSlot &slot);
        static constexpr u32 kQuiescentBit = 1u << 31u;
        static constexpr u32 kNormalCollectionBit = 1u << 30u;
        static constexpr u32 kMutationBits = kQuiescentBit | kNormalCollectionBit;
        static constexpr u32 kReaderCountMask = kNormalCollectionBit - 1u;
        const u32 _capacity;
        const std::thread::id _collection_owner = std::this_thread::get_id();
        std::atomic<u64> _try_collect_attempt_count{0u};
        std::atomic<u64> _try_collect_success_count{0u};
        std::atomic<u64> _try_collect_skip_count{0u};
        std::atomic<u64> _consecutive_collect_skip_count{0u};
        std::atomic<u64> _max_consecutive_collect_skip_count{0u};
        mutable std::atomic<u64> _reader_wait_count{0u};
        u64 _pending_retire_bytes = 0u;
        u64 _retired_resource_bytes = 0u;
        mutable std::atomic<u32> _reader_state{0u};
        mutable std::mutex _slot_snapshot_mutex;
        std::atomic<u64> _alive_slot_count{0u};
        std::atomic<u64> _retiring_slot_count{0u};
#if defined(_DEBUG)
        std::atomic<u64> _sync_count{0u};
        std::atomic<u64> _applied_add_count{0u};
        std::atomic<u64> _applied_retire_count{0u};
        std::atomic<u64> _collected_resource_count{0u};
        std::atomic<u64> _max_pending_add_count{0u};
        std::atomic<u64> _max_pending_retire_count{0u};
#endif
        std::array<std::unique_ptr<SlotPage>, kMaxPages> _pages;
        std::atomic<SlotPage *> _published_pages[kMaxPages]{};
        std::atomic<u32> _allocated_slot_count{0u};
        std::deque<RetiredGpuResource> _retired_resources;
        mutable std::mutex _pending_mutation_mutex;
        Vector<GpuResourceHandle> _pending_adds;
        Vector<PendingGpuResourceRetire> _pending_retires;
        Vector<GpuResourceHandle> _available_handles;
        u32 _next_slot_index = 0u;
        mutable std::mutex _pending_release_mutex;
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
        static u64 TotalMemSize() { return s_total_mem_size.load(std::memory_order_relaxed); }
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
        u64 GetSize() const { return _mem_size.load(std::memory_order_relaxed); }
        using Object::Name;
        void Name(const String &value) override;
        [[nodiscard]] String NameSnapshot() const;
        [[nodiscard]] std::unique_lock<std::recursive_mutex> LockMetadata() const { return std::unique_lock(_resource_mutation_mutex); }
        u64 UploadRevision() const { return _upload_revision.load(std::memory_order_acquire); }
        // 热路径按绑定逐项查询物化数据版本；用虚函数替代 dynamic_cast<GPUBuffer*>。
        virtual const BufferDataVersion *CurrentBufferDataVersion() const { return nullptr; }
        GpuResourceHandle Handle() const { return _handle; }
        template<typename tag_t>
        GpuHandle<tag_t> TypedHandle() const { return {_handle._index, _handle._generation}; }
        void SetHandle(GpuResourceHandle handle) { _handle = handle; }
        void SetCreatedFence(u64 fence);
        u64 BeginCreation();
        void CompleteCreation(u64 revision, u64 fence);
        EGpuResType GetResourceType() const {return _res_type;}
        bool IsReady();
        // Zero means ready; max means not submitted. Only wait on a real submitted creation fence.
        u64 CreationFence() const { return _created_fence.load(std::memory_order_acquire); }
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
        inline static std::atomic<u64> s_total_mem_size{0u};
        std::atomic<u64> _mem_size{0u};
        std::atomic<u64> _accounted_mem_size{0u};
        std::atomic<u64> _created_fence{~u64(0)};
        std::mutex _creation_mutex;
        u64 _creation_revision = 0u;
        mutable std::recursive_mutex _resource_mutation_mutex;
        u64 _create_frame = 0u;
        std::atomic<u64> _last_used_frame{0u};
        GpuResourceHandle _handle;
        // 必须显式初始化：未初始化时 GetResourceType() 会返回调试填充值，
        // 依赖资源类型分派的逻辑（例如常量缓冲绑定）会随之走错分支。
        EGpuResType _res_type = EGpuResType::kBuffer;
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

    template<typename resource_t>
    Ref<resource_t> PublishGpuResource(Ref<resource_t> resource)
    {
        static_assert(std::is_base_of_v<GpuResource, resource_t>);
        if (resource != nullptr && !GpuResourceRegistry::Get().Publish(resource->Handle()))
            throw std::logic_error("GPU resource wrapper publication failed");
        return resource;
    }
}// namespace Ailu

#endif// !FRAME_RESOURCE_H__
