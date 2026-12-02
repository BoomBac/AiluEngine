#include "Framework/Common/HeapAllocator.h"
#include "Framework/Common/Allocator.hpp"

namespace Ailu::Memory
{
    static void *AllocateHeapInternal(std::size_t bytes, std::size_t alignment, EMemoryTag tag, ObjectId owner_id)
    {
        // Allocator stores alignment in u16. Reject unsupported requests before its assertion/header arithmetic.
        if (bytes > static_cast<std::size_t>((std::numeric_limits<std::ptrdiff_t>::max)()) || alignment == 0u || (alignment & (alignment - 1u)) != 0u ||
            alignment > (std::numeric_limits<u16>::max)())
            throw std::bad_alloc();
        void *memory = Allocator::Get().Allocate(bytes == 0u ? 1u : bytes, __FILE__, __FUNCTION__, __LINE__, alignment, tag, owner_id);
        if (memory == nullptr) throw std::bad_alloc();
        return memory;
    }

    void *AllocateHeap(std::size_t bytes, std::size_t alignment, EMemoryTag tag)
    { return AllocateHeapInternal(bytes, alignment, tag, kInvalidObjectId); }

    void *AllocateOwnedHeap(std::size_t bytes, std::size_t alignment, EMemoryTag tag, ObjectId owner_id)
    { return AllocateHeapInternal(bytes, alignment, tag, owner_id); }

    void DeallocateHeap(void *memory) noexcept
    {
        if (memory != nullptr) Allocator::Get().Deallocate(memory);
    }
}// namespace Ailu::Memory
