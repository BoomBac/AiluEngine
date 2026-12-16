#pragma once

#include "Render/GpuResource.h"
#include "Framework/Core/Containers/Vector.h"
#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace Ailu
{
    struct GpuResourceInventoryEntry;
    struct GpuResourceInventorySummary;
}

namespace Ailu::Render
{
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


}
