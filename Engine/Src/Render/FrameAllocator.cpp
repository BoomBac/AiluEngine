#include "Render/FrameAllocator.h"

#include <atomic>
#include <limits>
#include <thread>

namespace Ailu::Render
{
    namespace
    {
        std::atomic<u64> s_next_frame_allocator_id{1u};
    }

    FrameAllocator::FrameAllocator(u64 page_size) : _allocator(page_size), _instance_id(s_next_frame_allocator_id.fetch_add(1u, std::memory_order_relaxed)) {}
    FrameAllocator::~FrameAllocator() = default;

    void *FrameAllocator::Allocate(u64 size, u64 align)
    {
        constexpr u64 kSmallAllocationLimit = kSubArenaBlockSize / 2u;
        struct ThreadSubArena
        {
            FrameAllocator *_owner = nullptr;
            u64 _owner_id = 0u;
            u64 _epoch = 0u;
            u8 *_cursor = nullptr;
            u8 *_end = nullptr;
        };
        static thread_local ThreadSubArena s_thread_sub_arena;

        const auto record_requested = [&](u64 bytes)
        {
            const u64 new_requested = _requested_bytes.fetch_add(bytes, std::memory_order_acq_rel) + bytes;
            u64 peak = _peak_requested_bytes.load(std::memory_order_relaxed);
            while (peak < new_requested &&
                   !_peak_requested_bytes.compare_exchange_weak(peak, new_requested, std::memory_order_release,
                                                                 std::memory_order_relaxed))
            {}
        };

        if (size == 0u || align == 0u || (align & (align - 1u)) != 0u || size > (std::numeric_limits<u64>::max)() - (align - 1u))
        {
            return nullptr;
        }
        if (size <= kSmallAllocationLimit && align <= 16u)
        {
            const auto epoch = _reset_epoch.load(std::memory_order_acquire);
            if (s_thread_sub_arena._owner == this && s_thread_sub_arena._owner_id == _instance_id && s_thread_sub_arena._epoch == epoch)
            {
                _active_fast_allocations.fetch_add(1u, std::memory_order_acq_rel);
                if (_reset_epoch.load(std::memory_order_acquire) == epoch)
                {
                    const auto address = reinterpret_cast<std::uintptr_t>(s_thread_sub_arena._cursor);
                    const auto aligned = (address + align - 1u) & ~(static_cast<std::uintptr_t>(align) - 1u);
                    auto *result = reinterpret_cast<u8 *>(aligned);
                    if (result <= s_thread_sub_arena._end && size <= static_cast<u64>(s_thread_sub_arena._end - result))
                    {
                        s_thread_sub_arena._cursor = result + size;
                        record_requested(size);
                        _active_fast_allocations.fetch_sub(1u, std::memory_order_release);
                        return result;
                    }
                }
                _active_fast_allocations.fetch_sub(1u, std::memory_order_release);
            }

            std::lock_guard lock(_mutex);
            auto *block = static_cast<u8 *>(_allocator.Allocate(kSubArenaBlockSize, 16u));
            if (block == nullptr)
                return nullptr;
            s_thread_sub_arena._owner = this;
            s_thread_sub_arena._owner_id = _instance_id;
            s_thread_sub_arena._epoch = _reset_epoch.load(std::memory_order_relaxed);
            const auto address = reinterpret_cast<std::uintptr_t>(block);
            const auto aligned = (address + align - 1u) & ~(static_cast<std::uintptr_t>(align) - 1u);
            s_thread_sub_arena._cursor = reinterpret_cast<u8 *>(aligned);
            s_thread_sub_arena._end = block + kSubArenaBlockSize;
            if (s_thread_sub_arena._cursor > s_thread_sub_arena._end || size > static_cast<u64>(s_thread_sub_arena._end - s_thread_sub_arena._cursor))
                return nullptr;
            auto *result = s_thread_sub_arena._cursor;
            s_thread_sub_arena._cursor += size;
            record_requested(size);
            return result;
        }
        std::lock_guard lock(_mutex);
        void *result = _allocator.Allocate(size, align);
        if (result != nullptr)
            record_requested(size);
        return result;
    }

    void FrameAllocator::Reset()
    {
        std::lock_guard lock(_mutex);
        _reset_epoch.fetch_add(1u, std::memory_order_acq_rel);
        while (_active_fast_allocations.load(std::memory_order_acquire) != 0u)
            std::this_thread::yield();
        _requested_bytes.store(0u, std::memory_order_release);
        _allocator.Reset();
        _reset_epoch.fetch_add(1u, std::memory_order_release);
    }

    void FrameAllocator::NewFrame(u64 frame_count)
    {
        std::lock_guard lock(_mutex);
        if (_last_frame == frame_count)
            return;
        _reset_epoch.fetch_add(1u, std::memory_order_acq_rel);
        while (_active_fast_allocations.load(std::memory_order_acquire) != 0u)
            std::this_thread::yield();
        _requested_bytes.store(0u, std::memory_order_release);
        _allocator.Reset();
        _reset_epoch.fetch_add(1u, std::memory_order_release);
        _last_frame = frame_count;
    }

    u64 FrameAllocator::TotalSize() const { std::lock_guard lock(_mutex); return _allocator.TotalSize(); }
    u64 FrameAllocator::UsedSize() const { return _requested_bytes.load(std::memory_order_acquire); }
    u64 FrameAllocator::ConsumedSize() const { std::lock_guard lock(_mutex); return _allocator.ConsumedSize(); }
    u64 FrameAllocator::PeakUsage() const { return _peak_requested_bytes.load(std::memory_order_acquire); }
    u64 FrameAllocator::PageGrowthCount() const { std::lock_guard lock(_mutex); return _allocator.PageGrowthCount(); }

    void FrameAllocator::CaptureStats(u64 &out_page_count, u64 &out_used_bytes, u64 &out_capacity_bytes, u64 &out_last_frame) const
    {
        u64 consumed = 0u, peak = 0u;
        CaptureStats(out_page_count, out_used_bytes, consumed, out_capacity_bytes, peak, out_last_frame);
    }

    void FrameAllocator::CaptureStats(u64 &out_page_count, u64 &out_used_bytes, u64 &out_consumed_bytes, u64 &out_capacity_bytes,
                                      u64 &out_peak_bytes, u64 &out_last_frame) const
    {
        std::lock_guard lock(_mutex);
        out_page_count = _allocator.PageCount();
        out_used_bytes = _requested_bytes.load(std::memory_order_acquire);
        out_consumed_bytes = _allocator.ConsumedSize();
        out_capacity_bytes = _allocator.TotalSize();
        out_peak_bytes = _peak_requested_bytes.load(std::memory_order_acquire);
        out_last_frame = _last_frame;
    }
}
