#pragma once

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/NonCopyable.h"

namespace Ailu
{
    // Raw memory only. Owner serializes access and destroys instances before Allocator::Shutdown().
    class AILU_API LinearAllocator : public NonCopyable
    {
    public:
        class Marker
        {
            friend class LinearAllocator;
            const LinearAllocator *_owner = nullptr;
            u64 _instance = 0u;
            u64 _generation = 0u;
            u64 _id = 0u;
            u64 _previous = 0u;
            u64 _page = 0u;
            u64 _offset = 0u;
            u64 _used = 0u;
            u64 _consumed = 0u;
        };

        explicit LinearAllocator(u64 page_size, EMemoryTag tag = EMemoryTag::kTemporary);
        ~LinearAllocator();
        LinearAllocator(LinearAllocator &&) = delete;
        LinearAllocator &operator=(LinearAllocator &&) = delete;
        // Invalid alignment, overflow or backing allocation failure returns nullptr without consuming memory.
        AL_FORCE_INLINE void *Allocate(u64 size, u64 align = 16u)
        {
            if (size == 0u || align == 0u || (align & (align - 1u)) != 0u || size > (std::numeric_limits<u64>::max)() - (align - 1u))
                return nullptr;
            const u64 new_used = _used_size + size;
            if (new_used < _used_size)
                return nullptr;
            if (!_pages.empty())
            {
                auto &page = _pages[_current_page];
                u64 offset = 0u;
                if (FindOffset(page, size, align, offset))
                    return CommitAllocation(page, size, offset);
            }
            return AllocateSlow(size, align);
        }
        template<typename T>
        T *Allocate(u64 count = 1u, u64 align = alignof(T))
        {
            if (count > (std::numeric_limits<u64>::max)() / sizeof(T) || align < alignof(T))
                return nullptr;
            return static_cast<T *>(Allocate(sizeof(T) * count, align));
        }
        void Reset();
        // Refuses live markers; frees only empty pages. Owner must retire users before reclaiming memory.
        bool Trim();
        Marker Mark() const;
        // Single-use, strictly LIFO. Invalid tokens assert in Debug and return false.
        bool Rewind(const Marker &marker);
        u64 PageSize() const { return _page_size; }
        u64 UsedSize() const { return _used_size; }
        // The sum is bounded by retained page capacity; padding-only accounting avoids a second size write on every allocation.
        u64 ConsumedSize() const { return _used_size + _padding_size; }
        u64 TotalSize() const { return _total_size; }
        u64 PeakUsage() const { return _peak_usage; }
        u64 PageCount() const { return static_cast<u64>(_pages.size()); }
        u64 PageGrowthCount() const { return _page_growth_count; }
        bool HasMarkers() const { return _top_marker != 0u; }

    private:
        struct Page
        {
            u8 *_data = nullptr;
            u64 _size = 0u;
            u64 _offset = 0u;
        };
        static AL_FORCE_INLINE bool FindOffset(const Page &page, u64 size, u64 align, u64 &offset)
        {
            const auto address = reinterpret_cast<uintptr_t>(page._data + page._offset);
            const u64 padding = (0u - static_cast<u64>(address)) & (align - 1u);
            // Allocate already checked size + align - 1, so size + padding cannot overflow.
            if (size + padding > page._size - page._offset)
                return false;
            offset = page._offset + padding;
            return true;
        }
        AL_FORCE_INLINE void *CommitAllocation(Page &page, u64 size, u64 offset)
        {
            const u64 padding = offset - page._offset;
            if (padding != 0u)
                _padding_size += padding;
            _used_size += size;
            if (_used_size > _peak_usage)
                _peak_usage = _used_size;
            page._offset = offset + size;
            return page._data + offset;
        }
        // Called only after Allocate validates size/alignment/statistic overflow and the current page misses.
        void *AllocateSlow(u64 size, u64 align);
        bool AddPage(u64 size);
        Vector<Page> _pages;
        const u64 _page_size;
        const EMemoryTag _tag;
        const u64 _instance;
        u64 _current_page = 0u;
        u64 _used_size = 0u;
        u64 _padding_size = 0u;
        u64 _total_size = 0u;
        u64 _peak_usage = 0u;
        u64 _page_growth_count = 0u;
        u64 _generation = 1u;
        mutable u64 _next_marker = 0u;
        mutable u64 _top_marker = 0u;
    };
}
