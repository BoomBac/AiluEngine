#pragma once

#include "Framework/Common/LinearAllocator.h"
#include "Framework/Common/LinearMemoryResource.h"

namespace Ailu
{
    // Call on the owning thread; ordinary Get/Allocate/Rewind after initialization takes no lock.
    AILU_API void InitializeThreadScratchAllocator();
    AILU_API LinearAllocator &GetThreadScratchAllocator();
    AILU_API bool ShutdownThreadScratchAllocator();

    // Allocator lifecycle hooks. Host must stop/join all users before shutdown; active scopes refuse teardown.
    AILU_API void InitializeScratchAllocators();
    AILU_API bool ShutdownScratchAllocators();

    // Raw memory must not escape the scope into asynchronous work or cross-frame storage.
    // Explicit allocators are supported; their owner controls thread affinity and lifetime.
    class AILU_API ScratchScope : public NonCopyable
    {
    public:
        explicit ScratchScope(LinearAllocator &allocator);
        ~ScratchScope();
        ScratchScope(ScratchScope &&) = delete;
        ScratchScope &operator=(ScratchScope &&) = delete;
        LinearMemoryResource *Resource() noexcept { return &_resource; }
        void *Allocate(u64 size, u64 align = 16u) { return _allocator.Allocate(size, align); }
        template<typename T>
        T *Allocate(u64 count = 1u, u64 align = alignof(T)) { return _allocator.Allocate<T>(count, align); }

    private:
        LinearAllocator &_allocator;
        LinearAllocator::Marker _marker;
        LinearMemoryResource _resource;
    };
}
