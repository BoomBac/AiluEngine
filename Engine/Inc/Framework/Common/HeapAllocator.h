#pragma once

#include "Framework/Common/MemoryTag.h"
#include "Framework/Platform/Api.h"
#include <cstddef>
#include <limits>
#include <new>
#include <type_traits>
#include <vector>

namespace Ailu
{
    namespace Memory
    {
        // Thin DLL bridge to Allocator; keeps Allocator.hpp out of CoreMinimal/SmartPtr and container aliases.
        AILU_API void *AllocateHeap(std::size_t bytes, std::size_t alignment, EMemoryTag tag);
        AILU_API void *AllocateOwnedHeap(std::size_t bytes, std::size_t alignment, EMemoryTag tag, ObjectId owner_id);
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

    template<typename T, EMemoryTag Tag = EMemoryTag::kDefault>
    class OwnedHeapAllocator
    {
    public:
        static_assert(Tag < EMemoryTag::kCount, "OwnedHeapAllocator requires a valid memory tag");
        using value_type = T;
        using size_type = std::size_t;
        using difference_type = std::ptrdiff_t;
        using is_always_equal = std::false_type;
        using propagate_on_container_copy_assignment = std::false_type;
        using propagate_on_container_move_assignment = std::false_type;
        using propagate_on_container_swap = std::false_type;

        template<typename U>
        struct rebind { using other = OwnedHeapAllocator<U, Tag>; };

        explicit constexpr OwnedHeapAllocator(ObjectId owner_id = kInvalidObjectId) noexcept : _owner_id(owner_id) {}
        template<typename U>
        constexpr OwnedHeapAllocator(const OwnedHeapAllocator<U, Tag> &other) noexcept : _owner_id(other.OwnerId()) {}

        [[nodiscard]] T *allocate(size_type count)
        {
            if (count > max_size()) throw std::bad_array_new_length();
            if (count == 0u) return nullptr;
            return static_cast<T *>(Memory::AllocateOwnedHeap(count * sizeof(T), alignof(T), Tag, _owner_id));
        }
        void deallocate(T *memory, size_type) noexcept { Memory::DeallocateHeap(memory); }
        constexpr size_type max_size() const noexcept
        { return static_cast<size_type>((std::numeric_limits<difference_type>::max)()) / sizeof(T); }
        constexpr ObjectId OwnerId() const noexcept { return _owner_id; }
        constexpr OwnedHeapAllocator select_on_container_copy_construction() const noexcept
        { return OwnedHeapAllocator{}; }

    private:
        template<typename, EMemoryTag> friend class OwnedHeapAllocator;
        ObjectId _owner_id = kInvalidObjectId;
    };

    template<typename T, EMemoryTag Tag, typename U, EMemoryTag OtherTag>
    constexpr bool operator==(const OwnedHeapAllocator<T, Tag> &left, const OwnedHeapAllocator<U, OtherTag> &right) noexcept
    { return Tag == OtherTag && left.OwnerId() == right.OwnerId(); }
    template<typename T, EMemoryTag Tag, typename U, EMemoryTag OtherTag>
    constexpr bool operator!=(const OwnedHeapAllocator<T, Tag> &left, const OwnedHeapAllocator<U, OtherTag> &right) noexcept
    { return !(left == right); }

    template<typename T, EMemoryTag Tag>
    bool CheckedSwap(std::vector<T, OwnedHeapAllocator<T, Tag>> &left, std::vector<T, OwnedHeapAllocator<T, Tag>> &right) noexcept
    {
        if (left.get_allocator().OwnerId() != right.get_allocator().OwnerId()) return false;
        left.swap(right);
        return true;
    }

    template<typename T, EMemoryTag Tag, typename U, EMemoryTag OtherTag>
    constexpr bool operator==(const HeapAllocator<T, Tag> &, const HeapAllocator<U, OtherTag> &) noexcept
    { return Tag == OtherTag; }
    template<typename T, EMemoryTag Tag, typename U, EMemoryTag OtherTag>
    constexpr bool operator!=(const HeapAllocator<T, Tag> &left, const HeapAllocator<U, OtherTag> &right) noexcept
    { return !(left == right); }
}// namespace Ailu
