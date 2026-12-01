#pragma once

#include "Framework/Platform/Api.h"
#include <memory_resource>

namespace Ailu::Render
{
    class FrameAllocator;

    // Borrows one frame-slot allocator. Its owner still retires CPU/GPU users before slot reset.
    class AILU_API FrameMemoryResource final : public std::pmr::memory_resource
    {
    public:
        explicit FrameMemoryResource(FrameAllocator &allocator) noexcept : _allocator(allocator) {}
        FrameMemoryResource(const FrameMemoryResource &) = delete;
        FrameMemoryResource &operator=(const FrameMemoryResource &) = delete;
        FrameMemoryResource(FrameMemoryResource &&) = delete;
        FrameMemoryResource &operator=(FrameMemoryResource &&) = delete;

    private:
        void *do_allocate(std::size_t bytes, std::size_t alignment) override;
        void do_deallocate(void *, std::size_t, std::size_t) override {}
        bool do_is_equal(const std::pmr::memory_resource &other) const noexcept override { return this == &other; }
        FrameAllocator &_allocator;
    };
}// namespace Ailu::Render
