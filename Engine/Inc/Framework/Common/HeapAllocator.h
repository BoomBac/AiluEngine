#pragma once

#include "Framework/Common/MemoryTag.h"
#include "Framework/Platform/Api.h"
#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>

namespace Ailu
{
    namespace Memory
    {
        // Thin DLL bridge to Allocator; keeps Allocator.hpp out of CoreMinimal/SmartPtr and container aliases.
        AILU_API void *AllocateHeap(std::size_t bytes, std::size_t alignment, EMemoryTag tag);
        AILU_API void DeallocateHeap(void *memory) noexcept;
    }// namespace Memory

    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault>
    class HeapAllocator
    {
    public:
        static_assert(Tag < EMemoryTag::kCount, "HeapAllocator requires a valid memory tag");
        using value_type = T;
        using size_type = std::size_t;
        using difference_type = std::ptrdiff_t;
        using is_always_equal = std::true_type;
        using propagate_on_container_copy_assignment = std::true_type;
        using propagate_on_container_move_assignment = std::true_type;
        using propagate_on_container_swap = std::true_type;

        template<typename U>
        struct rebind
        {
            using other = HeapAllocator<U, Tag>;
        };

        constexpr HeapAllocator() noexcept = default;
        template<typename U>
        constexpr HeapAllocator(const HeapAllocator<U, Tag> &) noexcept
        {
        }

        [[nodiscard]] T *allocate(size_type count)
        {
            if (count > max_size()) throw std::bad_array_new_length();
            if (count == 0u) return nullptr;
            return static_cast<T *>(Memory::AllocateHeap(count * sizeof(T), alignof(T), Tag));
        }
        void deallocate(T *memory, size_type) noexcept { Memory::DeallocateHeap(memory); }
        constexpr size_type max_size() const noexcept { return static_cast<size_type>((std::numeric_limits<difference_type>::max)()) / sizeof(T); }
    };

    template<typename T, EMemoryTag Tag, typename U, EMemoryTag OtherTag>
    constexpr bool operator==(const HeapAllocator<T, Tag> &, const HeapAllocator<U, OtherTag> &) noexcept
    { return Tag == OtherTag; }
    template<typename T, EMemoryTag Tag, typename U, EMemoryTag OtherTag>
    constexpr bool operator!=(const HeapAllocator<T, Tag> &left, const HeapAllocator<U, OtherTag> &right) noexcept
    { return !(left == right); }
}// namespace Ailu
