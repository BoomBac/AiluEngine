// Compile-only C++17 consumer. No CoreMinimal, Allocator.hpp or rendering implementation dependency is permitted here.
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Common/LinearMemoryResource.h"
#include "Render/FrameMemoryResource.h"

#if defined(__ALLOCATOR__) || defined(_SIMD)
#error Allocator adapter entry points pulled in Allocator.hpp or CoreMinimal.h
#endif

static_assert(std::is_empty_v<Ailu::HeapAllocator<int>>);
static_assert(std::is_same_v<std::allocator_traits<Ailu::HeapAllocator<int, Ailu::EMemoryTag::kAsset>>::rebind_alloc<char>,
                             Ailu::HeapAllocator<char, Ailu::EMemoryTag::kAsset>>);

void InstantiateAllocatorAdapters(Ailu::LinearAllocator &linear_allocator, Ailu::Render::FrameAllocator &frame_allocator)
{
    Ailu::HeapVector<int> values(3u, 5);
    Ailu::HeapMap<int, int> ordered;
    Ailu::HeapHashMap<int, int> hashed;
    Ailu::HeapSet<int> ordered_set;
    Ailu::HeapHashSet<int> hashed_set;
    ordered.emplace(1, values.front()); hashed.emplace(1, 2); ordered_set.emplace(1); hashed_set.emplace(2);
    auto shared = Ailu::MakeTaggedRef<int, Ailu::EMemoryTag::kAsset>(7);
    Ailu::Weak<int> weak(shared);
    Ailu::LinearMemoryResource linear_resource(linear_allocator);
    Ailu::Render::FrameMemoryResource frame_resource(frame_allocator);
    Ailu::ScratchMap<int, int> temporary_map(&linear_resource);
    Ailu::ScratchSet<int> temporary_set(&linear_resource);
    Ailu::ScratchHashSet<int> temporary_hash_set(&linear_resource);
    Ailu::FrameMap<int, int> frame_map(&frame_resource);
    Ailu::FrameSet<int> frame_set(&frame_resource);
    Ailu::FrameHashSet<int> frame_hash_set(&frame_resource);
    temporary_map.emplace(1, 2); temporary_set.emplace(1); temporary_hash_set.emplace(1);
    frame_map.emplace(1, 2); frame_set.emplace(1); frame_hash_set.emplace(1);
}
