#include "Framework/Common/ScratchAllocator.h"
#include <algorithm>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        constexpr u64 kScratchPageSize = 256u * 1024u;
        std::mutex s_registry_mutex;
        Vector<std::unique_ptr<LinearAllocator>> s_instances;
        // Odd generations are active, even generations are shut down. No TLS destructor owns pages.
        std::atomic<u64> s_generation{0u};
        thread_local LinearAllocator *s_thread_allocator = nullptr;
        thread_local u64 s_thread_generation = 0u;
    }

    void InitializeScratchAllocators()
    {
        std::lock_guard lock(s_registry_mutex);
        if ((s_generation.load(std::memory_order_relaxed) & 1u) == 0u)
            s_generation.fetch_add(1u, std::memory_order_release);
    }

    void InitializeThreadScratchAllocator()
    {
        const u64 generation = s_generation.load(std::memory_order_acquire);
        if ((generation & 1u) == 0u)
            throw std::logic_error("Scratch allocator requires Allocator::Init and must not be used during shutdown");
        if (s_thread_allocator != nullptr && s_thread_generation == generation)
            return;
        std::lock_guard lock(s_registry_mutex);
        if (s_generation.load(std::memory_order_relaxed) != generation)
            throw std::logic_error("Scratch allocator lifetime changed during thread registration");
        auto allocator = std::make_unique<LinearAllocator>(kScratchPageSize);
        s_instances.push_back(std::move(allocator));
        s_thread_allocator = s_instances.back().get();
        s_thread_generation = generation;
    }

    LinearAllocator &GetThreadScratchAllocator()
    {
        InitializeThreadScratchAllocator();
        return *s_thread_allocator;
    }

    bool ShutdownThreadScratchAllocator()
    {
        std::lock_guard lock(s_registry_mutex);
        const u64 generation = s_generation.load(std::memory_order_relaxed);
        if (s_thread_allocator == nullptr || s_thread_generation != generation)
        {
            s_thread_allocator = nullptr;
            return true;
        }
        if (s_thread_allocator->HasMarkers())
        {
            AL_ASSERT(!s_thread_allocator->HasMarkers());
            return false;
        }
        const auto found = std::find_if(s_instances.begin(), s_instances.end(), [](const auto &instance)
                                       { return instance.get() == s_thread_allocator; });
        if (found != s_instances.end())
            s_instances.erase(found);
        s_thread_allocator = nullptr;
        return true;
    }

    bool ShutdownScratchAllocators()
    {
        std::lock_guard lock(s_registry_mutex);
        for (const auto &instance : s_instances)
        {
            if (instance->HasMarkers())
            {
                AL_ASSERT(!instance->HasMarkers());
                return false;
            }
        }
        if ((s_generation.load(std::memory_order_relaxed) & 1u) != 0u)
            s_generation.fetch_add(1u, std::memory_order_release);
        s_instances.clear();
        s_thread_allocator = nullptr;
        return true;
    }

    ScratchScope::ScratchScope(LinearAllocator &allocator) : _allocator(allocator), _marker(allocator.Mark()), _resource(allocator) {}
    ScratchScope::~ScratchScope() { _allocator.Rewind(_marker); }
}
