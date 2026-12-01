#include "Render/FrameAllocator.h"

namespace Ailu::Render
{
    FrameAllocator::FrameAllocator(u64 page_size) : _allocator(page_size) {}
    FrameAllocator::~FrameAllocator() = default;

    void *FrameAllocator::Allocate(u64 size, u64 align)
    {
        std::lock_guard lock(_mutex);
        return _allocator.Allocate(size, align);
    }

    void FrameAllocator::Reset()
    {
        std::lock_guard lock(_mutex);
        _allocator.Reset();
    }

    void FrameAllocator::NewFrame(u64 frame_count)
    {
        std::lock_guard lock(_mutex);
        if (_last_frame == frame_count)
            return;
        _allocator.Reset();
        _last_frame = frame_count;
    }

    u64 FrameAllocator::TotalSize() const { std::lock_guard lock(_mutex); return _allocator.TotalSize(); }
    u64 FrameAllocator::UsedSize() const { std::lock_guard lock(_mutex); return _allocator.UsedSize(); }
    u64 FrameAllocator::ConsumedSize() const { std::lock_guard lock(_mutex); return _allocator.ConsumedSize(); }
    u64 FrameAllocator::PeakUsage() const { std::lock_guard lock(_mutex); return _allocator.PeakUsage(); }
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
        out_used_bytes = _allocator.UsedSize();
        out_consumed_bytes = _allocator.ConsumedSize();
        out_capacity_bytes = _allocator.TotalSize();
        out_peak_bytes = _allocator.PeakUsage();
        out_last_frame = _last_frame;
    }
}
