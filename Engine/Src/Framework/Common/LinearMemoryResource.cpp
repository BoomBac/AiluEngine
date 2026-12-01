#include "Framework/Common/LinearMemoryResource.h"
#include "Framework/Common/LinearAllocator.h"
#include <new>

namespace Ailu
{
    void *LinearMemoryResource::do_allocate(std::size_t bytes, std::size_t alignment)
    {
        void *memory = _allocator.Allocate(bytes == 0u ? 1u : bytes, alignment);
        if (memory == nullptr) throw std::bad_alloc();
        return memory;
    }
}// namespace Ailu
