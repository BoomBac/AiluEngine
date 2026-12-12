#pragma once

#include "Framework/Common/LinearAllocator.h"
#include <atomic>
#include <mutex>

namespace Ailu::Render
{
    class AILU_API FrameAllocator : public NonCopyable
    {
    public:
        static constexpr u64 kDefaultPageSize = 4 * 1024 * 1024;
        explicit FrameAllocator(u64 page_size = kDefaultPageSize);
        ~FrameAllocator();
        void *Allocate(u64 size, u64 align = 16u);
        template<typename T>
        T *Allocate(u64 count = 1u, u64 align = alignof(T))
        {
            if (count > (std::numeric_limits<u64>::max)() / sizeof(T) || align < alignof(T))
                return nullptr;
            return static_cast<T *>(Allocate(sizeof(T) * count, align));
        }
        void Reset();
        void NewFrame(u64 frame_count);
        u64 PageSize() const { return _allocator.PageSize(); }
        u64 TotalSize() const;
        u64 UsedSize() const;
        u64 ConsumedSize() const;
        u64 PeakUsage() const;
        u64 PageGrowthCount() const;
        void CaptureStats(u64 &out_page_count, u64 &out_used_bytes, u64 &out_capacity_bytes, u64 &out_last_frame) const;
        void CaptureStats(u64 &out_page_count, u64 &out_used_bytes, u64 &out_consumed_bytes, u64 &out_capacity_bytes,
                          u64 &out_peak_bytes, u64 &out_last_frame) const;

    private:
        inline static constexpr u64 kSubArenaBlockSize = 64u * 1024u;
        mutable std::mutex _mutex;
        LinearAllocator _allocator;
        const u64 _instance_id;
        std::atomic<u64> _reset_epoch{1u};
        std::atomic<u32> _active_fast_allocations{0u};
        std::atomic<u64> _requested_bytes{0u};
        std::atomic<u64> _peak_requested_bytes{0u};
        u64 _last_frame = static_cast<u64>(-1);
    };
}
