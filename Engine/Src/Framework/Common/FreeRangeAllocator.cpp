#include "Framework/Common/FreeRangeAllocator.h"
#include <stdexcept>

namespace Ailu
{
    FreeRangeAllocator::FreeRangeAllocator(u64 capacity) : _capacity(capacity), _available_size(capacity)
    {
        if (capacity != 0u) InsertFreeRange(_free_by_offset, _free_by_size, 0u, capacity);
    }

    void FreeRangeAllocator::InsertFreeRange(FreeListByOffset &offsets, FreeListBySize &sizes, u64 offset, u64 size)
    {
        const auto offset_it = offsets.emplace(offset, FreeBlockInfo(size)).first;
        offset_it->second._it_by_size = sizes.emplace(size, offset_it);
    }

    FreeRangeAllocator::FreeListBySize::const_iterator FreeRangeAllocator::FindFreeRange(u64 size, u64 alignment, u64 &aligned_offset) const
    {
        if (size == 0u || alignment == 0u || (alignment & (alignment - 1u)) != 0u || size > _available_size) return _free_by_size.end();
        for (auto it = _free_by_size.lower_bound(size); it != _free_by_size.end(); ++it)
        {
            const u64 offset = it->second->first;
            const u64 mask = alignment - 1u;
            const u64 padding = (alignment - (offset & mask)) & mask;
            if (padding > it->first || size > it->first - padding) continue;
            // padding is contained in an existing capacity-bounded free range, so this addition cannot overflow.
            aligned_offset = offset + padding;
            return it;
        }
        return _free_by_size.end();
    }

    bool FreeRangeAllocator::CanAllocate(u64 size, u64 alignment) const
    {
        u64 aligned_offset = 0u;
        return FindFreeRange(size, alignment, aligned_offset) != _free_by_size.end();
    }

    bool FreeRangeAllocator::Allocate(u64 size, u64 alignment, AllocationRange &out)
    {
        u64 aligned_offset = 0u;
        const auto size_it = FindFreeRange(size, alignment, aligned_offset);
        if (size_it == _free_by_size.end()) return false;
        const auto offset_it = size_it->second;
        const u64 prefix = aligned_offset - offset_it->first;
        const u64 suffix = offset_it->second._size - prefix - size;

        // Stage every potentially allocating operation before touching published state. The same default allocators permit node transfer.
        FreeListByOffset staged_offsets;
        FreeListBySize staged_sizes;
        std::map<u64, u64> staged_allocations;
        if (prefix != 0u) InsertFreeRange(staged_offsets, staged_sizes, offset_it->first, prefix);
        if (suffix != 0u) InsertFreeRange(staged_offsets, staged_sizes, aligned_offset + size, suffix);
        staged_allocations.emplace(aligned_offset, size);

        if (staged_offsets.size() > _free_by_offset.max_size() - (_free_by_offset.size() - 1u) ||
            staged_sizes.size() > _free_by_size.max_size() - (_free_by_size.size() - 1u) ||
            staged_allocations.size() > _allocations.max_size() - _allocations.size())
            throw std::length_error("FreeRangeAllocator metadata capacity exceeded");
        // Preflight excludes merge length errors; integral comparisons cannot throw and equal-allocator node transfers allocate nothing.
        // Transferred iterators remain valid in the destination indexes.
        _free_by_size.erase(size_it);
        _free_by_offset.erase(offset_it);
        _free_by_offset.merge(staged_offsets);
        _free_by_size.merge(staged_sizes);
        _allocations.merge(staged_allocations);
        _available_size -= size;
        out = {aligned_offset, size};
        return true;
    }

    bool FreeRangeAllocator::Free(u64 offset, u64 size)
    {
        if (size == 0u || offset >= _capacity || size > _capacity - offset || size > _capacity - _available_size) return false;
        const auto allocation = _allocations.find(offset);
        if (allocation == _allocations.end() || allocation->second != size) return false;
        const auto next = _free_by_offset.lower_bound(offset);
        auto previous = next;
        if (previous != _free_by_offset.begin()) --previous;
        else
            previous = _free_by_offset.end();
        if (previous != _free_by_offset.end() && previous->second._size > offset - previous->first) return false;
        if (next != _free_by_offset.end() && next->first - offset < size) return false;

        const bool merge_left = previous != _free_by_offset.end() && previous->second._size == offset - previous->first;
        const bool merge_right = next != _free_by_offset.end() && next->first - offset == size;
        const u64 merged_offset = merge_left ? previous->first : offset;
        u64 merged_end = offset + size;// Checked against capacity before the live-range lookup.
        if (merge_right)
        {
            if (next->second._size > _capacity - merged_end) return false;
            merged_end += next->second._size;
        }
        FreeListByOffset staged_offsets;
        FreeListBySize staged_sizes;
        InsertFreeRange(staged_offsets, staged_sizes, merged_offset, merged_end - merged_offset);
        const u64 removed_count = static_cast<u64>(merge_left) + static_cast<u64>(merge_right);
        if (staged_offsets.size() > _free_by_offset.max_size() - (_free_by_offset.size() - removed_count) ||
            staged_sizes.size() > _free_by_size.max_size() - (_free_by_size.size() - removed_count))
            throw std::length_error("FreeRangeAllocator metadata capacity exceeded");

        if (merge_left)
        {
            _free_by_size.erase(previous->second._it_by_size);
            _free_by_offset.erase(previous);
        }
        if (merge_right)
        {
            _free_by_size.erase(next->second._it_by_size);
            _free_by_offset.erase(next);
        }
        _allocations.erase(allocation);
        _free_by_offset.merge(staged_offsets);
        _free_by_size.merge(staged_sizes);
        _available_size += size;
        return true;
    }

    bool FreeRangeAllocator::Validate() const
    {
        if (_available_size > _capacity || _free_by_offset.size() != _free_by_size.size()) return false;
        u64 cursor = 0u, free_size = 0u;
        bool previous_free = false;
        auto free_it = _free_by_offset.begin();
        auto live_it = _allocations.begin();
        while (free_it != _free_by_offset.end() || live_it != _allocations.end())
        {
            const bool is_free = live_it == _allocations.end() || (free_it != _free_by_offset.end() && free_it->first < live_it->first);
            const u64 offset = is_free ? free_it->first : live_it->first;
            const u64 size = is_free ? free_it->second._size : live_it->second;
            if (offset != cursor || size == 0u || size > _capacity - cursor || (is_free && previous_free)) return false;
            if (is_free)
            {
                const auto size_it = free_it->second._it_by_size;
                if (size_it == _free_by_size.end() || size_it->first != size || size_it->second != free_it) return false;
                free_size += size;
                ++free_it;
            }
            else
                ++live_it;
            cursor += size;
            previous_free = is_free;
        }
        return cursor == _capacity && free_size == _available_size;
    }
    void FreeRangeAllocator::CaptureFreeRanges(std::vector<AllocationRange> &out) const
    {
        out.clear();
        out.reserve(_free_by_offset.size());
        for (const auto &[offset, block] : _free_by_offset) out.push_back({offset, block._size});
    }
}// namespace Ailu
