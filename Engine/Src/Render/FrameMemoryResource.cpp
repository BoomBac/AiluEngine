#include "Render/FrameMemoryResource.h"
#include "Render/FrameAllocator.h"
#include <new>

namespace Ailu::Render
{
    void *FrameMemoryResource::do_allocate(std::size_t bytes, std::size_t alignment)
    {
        // Use the synchronized entry point; resource compatibility does not imply slot retirement.
        void *memory = _allocator.Allocate(bytes == 0u ? 1u : bytes, alignment);
        if (memory == nullptr) throw std::bad_alloc();
        return memory;
    }
}// namespace Ailu::Render
