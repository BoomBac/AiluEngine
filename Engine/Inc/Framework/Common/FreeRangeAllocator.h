#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Platform/Api.h"
#include <map>
#include <vector>

namespace Ailu
{
    struct AllocationRange
    {
        u64 _offset = 0u;
        u64 _size = 0u;
    };

    // Integer ranges only; callers serialize access and retain allocation identity/lifetime (including ABA protection).
    // Invalid/unsatisfied requests leave state and output unchanged. Metadata allocation failures may throw with the same guarantee.
    class AILU_API FreeRangeAllocator final
    {
    public:
        explicit FreeRangeAllocator(u64 capacity);
        FreeRangeAllocator(const FreeRangeAllocator &) = delete;
        FreeRangeAllocator &operator=(const FreeRangeAllocator &) = delete;
        FreeRangeAllocator(FreeRangeAllocator &&) = delete;
        FreeRangeAllocator &operator=(FreeRangeAllocator &&) = delete;

        bool Allocate(u64 size, u64 alignment, AllocationRange &out);
        bool CanAllocate(u64 size, u64 alignment = 1u) const;
        bool Free(u64 offset, u64 size);
        [[nodiscard]] u64 Capacity() const noexcept { return _capacity; }
        [[nodiscard]] u64 AvailableSize() const noexcept { return _available_size; }
        void CaptureFreeRanges(std::vector<AllocationRange> &out) const;
        [[nodiscard]] u64 LargestFreeRange() const noexcept { return _free_by_size.empty() ? 0u : _free_by_size.rbegin()->first; }
        [[nodiscard]] u64 AllocationCount() const noexcept { return static_cast<u64>(_allocations.size()); }
        [[nodiscard]] u64 FreeRangeCount() const noexcept { return static_cast<u64>(_free_by_offset.size()); }
        // Explicit diagnostic scan; Allocate/Free never invoke it.
        [[nodiscard]] bool Validate() const;

    private:
        struct FreeBlockInfo;
        using FreeListByOffset = std::map<u64, FreeBlockInfo>;
        using FreeListBySize = std::multimap<u64, FreeListByOffset::iterator>;
        struct FreeBlockInfo
        {
            explicit FreeBlockInfo(u64 size) : _size(size) {}
            u64 _size;
            FreeListBySize::iterator _it_by_size;
        };
        static void InsertFreeRange(FreeListByOffset &offsets, FreeListBySize &sizes, u64 offset, u64 size);
        FreeListBySize::const_iterator FindFreeRange(u64 size, u64 alignment, u64 &aligned_offset) const;

        const u64 _capacity;
        u64 _available_size;
        FreeListByOffset _free_by_offset;
        FreeListBySize _free_by_size;
        std::map<u64, u64> _allocations;
    };
}// namespace Ailu
