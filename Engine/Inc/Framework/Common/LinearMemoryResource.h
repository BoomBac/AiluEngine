#pragma once

#include "Framework/Platform/Api.h"
#include <memory_resource>

namespace Ailu
{
    class LinearAllocator;

    // Borrows an owner-serialized allocator. Destroy all containers before Reset/Rewind and before this resource.
    class AILU_API LinearMemoryResource final : public std::pmr::memory_resource
    {
    public:
        explicit LinearMemoryResource(LinearAllocator &allocator) noexcept : _allocator(allocator) {}
        LinearMemoryResource(const LinearMemoryResource &) = delete;
        LinearMemoryResource &operator=(const LinearMemoryResource &) = delete;
        LinearMemoryResource(LinearMemoryResource &&) = delete;
        LinearMemoryResource &operator=(LinearMemoryResource &&) = delete;

    private:
        void *do_allocate(std::size_t bytes, std::size_t alignment) override;
        void do_deallocate(void *, std::size_t, std::size_t) override {}
        bool do_is_equal(const std::pmr::memory_resource &other) const noexcept override { return this == &other; }
        LinearAllocator &_allocator;
    };
}// namespace Ailu
