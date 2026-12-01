# Memory allocation adapters

## Ownership and entry points

Persistent allocations use the existing process `Allocator`. `Allocator::Init`/`Shutdown` retain their original owners and synchronization.
`Framework/Common/MemoryTag.h` contains the unchanged `EMemoryTag` values and names. `HeapAllocator.h` includes this lightweight header,
platform exports and standard allocator support; it does not include `Allocator.hpp` or `CoreMinimal`. Two exported functions in
`HeapAllocator.cpp` forward to `Allocator::Get().Allocate/Deallocate`; they own no heap, cache, registry or lifetime state.
This avoids the `Allocator.hpp -> CoreMinimal -> SmartPtr.h -> Allocator.hpp` dependency cycle.

`Vector`, `Map`, `HashMap`, `MakeRef` and `MakeScope` keep their original behavior. No global new/delete override is installed.
The explicit aliases in `Framework/Core/Containers/AllocatorContainers.h` do not change existing container headers.

## Persistent heap containers and shared ownership

```cpp
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Core/SmartPtr.h"

Ailu::HeapVector<int, Ailu::EMemoryTag::kRenderer> indices;
Ailu::HeapHashMap<int, int, Ailu::EMemoryTag::kAsset> lookup;
auto value = Ailu::MakeTaggedRef<int, Ailu::EMemoryTag::kAsset>(42);
```

`HeapAllocator<T, Tag>` is stateless. Rebind and conversion across value types preserve Tag. Allocators with the same Tag compare equal;
different Tags compare unequal. `is_always_equal` and copy/move/swap propagation traits are true within one allocator type.
`allocate` provides raw storage and `deallocate` returns it to the existing Allocator; construction and destruction remain STL responsibilities.
Zero element count returns nullptr. Counts exceeding `PTRDIFF_MAX / sizeof(T)` throw `std::bad_array_new_length` before multiplication.
Backend allocation failure throws `std::bad_alloc`. Over-alignment is forwarded unchanged; the existing backend stores alignment in u16,
so supported power-of-two alignments are at most 32768. Larger/invalid alignments are rejected with `std::bad_alloc` before backend assertions.

HeapVector, HeapMap, HeapHashMap, HeapSet and HeapHashSet take Tag after their element/key/value arguments. Ordered containers accept an
optional comparator after Tag; hash containers accept optional Hasher and KeyEqual after Tag. Standard STL APIs and shared_ptr types remain intact.
Plain nested STL elements keep their own allocators: a HeapVector of ordinary std::string does not tag each string buffer automatically.

`MakeTaggedRef<T, Tag>` uses `std::allocate_shared`, preserving Tag when the implementation rebinds to its control-block type. Objects and
control blocks use the same engine allocator. The last shared owner destroys the object; surviving weak owners can retain the allocation.
All containers, shared owners and weak owners must retire before Allocator shutdown or their implementing DLL unloads. Hosts and DLLs must use
compatible STL/compiler/CRT configurations, as with the existing exported STL-bearing Engine interfaces. Changing ScratchScope's layout requires rebuilding consumers.

HeapAllocator retains the existing global allocator mutex and event/statistics overhead. It provides coverage and attribution, not a throughput guarantee.
Debug active-allocation records and Debug/optimized event telemetry retain Tag; optimized builds still omit detailed per-allocation tracking.
Source metadata identifies the forwarding allocation site, not an arbitrary business call site.

## Linear and frame PMR resources

`LinearMemoryResource` borrows a `LinearAllocator`; `Render::FrameMemoryResource` borrows a `Render::FrameAllocator`.
The Frame adapter lives in the Render layer so Framework does not depend on Render. Both implement `std::pmr::memory_resource` with:

- Allocate forwarding size and alignment, normalizing zero bytes to one, and throwing `std::bad_alloc` when the backing allocator fails.
- No-op deallocation: element destructors still run, but storage is reclaimed only by the owner at Reset/Rewind.
- Identity equality only: two wrappers are unequal even when they borrow the same backing allocator. Resources cannot be copied or moved.

Resources do not own their allocators or reset them automatically. They must outlive all their containers, allocator copies and users.
Destroy containers before Reset/Rewind; `clear()` alone retains vector storage or hash buckets and does not make a container safe across reclamation.
Growth and erase/reinsert can consume additional linear storage until reclamation; reserve when the required size is known.
Page backing remains counted by the general Allocator, with no separate record for each PMR suballocation. Do not add logical PMR bytes to backing bytes.

```cpp
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"

void BuildTemporaryData()
{
    Ailu::ScratchScope scratch(Ailu::GetThreadScratchAllocator());
    Ailu::ScratchHashMap<int, std::pmr::vector<int>> dependencies(scratch.Resource());
    dependencies[7].push_back(3); // Nested PMR vector inherits the resource through uses_allocator.
} // Containers are destroyed first, then ScratchScope rewinds.
```

ScratchScope embeds one LinearMemoryResource, exposed by `Resource()`. Nested scopes have independent resource identities and preserve LIFO rewind.
Scopes and resources are owner-thread objects; thread scratch memory cannot escape to asynchronous tasks, cross-thread owners or cross-frame storage.
Ordinary std::vector/std::string nested inside a PMR container do not inherit its resource; use allocator-aware PMR element types.

```cpp
#include "Render/FrameAllocator.h"
#include "Render/FrameMemoryResource.h"
#include "Framework/Core/Containers/AllocatorContainers.h"

void BuildFrameData(Ailu::Render::FrameAllocator &slot_allocator)
{
    Ailu::Render::FrameMemoryResource resource(slot_allocator);
    Ailu::FrameVector<int> passes(&resource);
    passes.push_back(1);
} // Container and resource end here; frame-slot owner reclaims storage at its existing safe boundary.
```

FrameMemoryResource calls the synchronized FrameAllocator entry point. Independent containers may allocate concurrently through that resource;
this does not make one STL container thread-safe. FrameResourceManager continues to own CPU-worker joins, frame-slot selection and fence retirement.
A Frame container must not outlive either its wrapper resource or the storage interval of its frame slot.
The adapters do not expose a new shortcut around frame retirement or resource ownership.

## PMR container propagation

Scratch/Frame Vector, Map, HashMap, Set and HashSet are aliases of standard PMR containers. The names do not select an allocator automatically:
default construction still uses `std::pmr::get_default_resource()`. Pass the intended resource explicitly.
Copy construction without an explicit allocator selects the default resource; copy assignment keeps the destination resource.
Move construction without an explicit allocator retains the source resource. Move assignment keeps the destination resource and can allocate/move elements
when resources differ. Swap requires equal resources; unequal-resource swap is undefined behavior. Prefer explicit-resource copies and avoid returning temporary
containers into longer-lived ownership. These rules also apply when both resource wrappers happen to borrow the same backing allocator.

## Stable asset CPU payloads

Mesh/SkeletonMesh geometry streams, submesh index buffers, bounds, triangle/BVH arrays, bone attributes and retained previous-vertex data use
`HeapVector<T, EMemoryTag::kResource>`. MeshArtifact geometry arrays and transferable FBX/glTF geometry buffers use that same allocator so
tagged rvalue setters retain storage transfer. Span setters copy into the owned resource container. Mesh/SkeletonMesh have no generic
`std::vector` rvalue compatibility overloads. `Mesh::CreateFromData` accepts Resource HeapVectors for every geometry stream and both the
outer submesh array and its inner index arrays. Callers create tagged owned data directly or supply an explicit borrowed span for a copy.
Imported-mesh cloning reads source spans directly rather than constructing an additional ordinary-Vector copy first.

Texture mip pointer/status arrays and Texture2D imported byte/subresource storage use Resource HeapVectors; TextureArtifact pixel and
subresource arrays use the same tag. Pointer-array tracking covers its slots, while separately allocated legacy pixel bytes retain their
existing allocation/free path. Imported pixels remain owned by Texture2D through GPU upload; changing container allocators does not alter
CPU/GPU retirement, pointer ownership or the existing mutation-before-upload check.

AnimationClip tracks/events, Track keyframes, SpriteAnimationTrack frames and Skeleton joints/child-index arrays use Resource HeapVectors.
Runtime poses, event queues and process-level clip registries retain their existing allocation policy. None of these payload arrays is reflected
as a changed serialized field: artifact versions and explicit wire encoders remain unchanged. Consumers must rebuild for changed C++ container
types and exported signatures. No global STL defaults, object/control-block allocators or string character allocators are replaced.

## Rendering scratch slices

`RenderGraph::Compile` owns a function-level thread ScratchScope for its dependency, unique-dependency and in-degree maps.
Their nested vectors/sets are PMR containers using the same resource. The maps end before scope rewind, including failed validation/cycle exits;
compiled graph/member data retains its existing ownership. Dependency construction and insertion order are unchanged.

`SceneRenderPreparation` owns a separate 256 KiB-page LinearAllocator for primitive-build temporary storage, retaining pages across frames.
The calling thread creates scopes, builds GI indices and reserves the chunk array and every chunk's primitive/data output before dispatch.
Workers fill separate reserved vectors and throw before capacity growth; they never allocate from this unsynchronized arena.
The internal `ScenePreparationJobs` batch retains WaitHandles, waits all submitted tasks through callable-capture release, then consumes results.
Its destructor joins during unwind, so worker/caller failures cannot reclaim live outputs. Successful results merge in original chunk order;
containers end before scope rewind. Material preparation uses a separate function-level TLS ScratchScope.
Persistent scene primitive/data vector capacity and GI/material caches keep their existing allocators and lifetimes.
The capacity pre-scan and stronger completion checks have a cost; retained pages preserve the high-water footprint until preparation destruction.
These choices do not imply a whole-frame speedup or cover all GI/skinned workloads.

## Validation entry points

`Test/AllocatorAdaptersSmoke.cpp` exercises real allocator sources in a CPU-only executable and also links against Engine as AllocatorAdaptersDllSmoke.
`Test/BuildAllocatorAdaptersTests.ps1 -RunBenchmark -RunAsan` builds Debug and optimized CPU suites, optionally ASAN and a rotating seven-sample microbenchmark.
Only logging/assert plumbing is stubbed in standalone tests. Engine DLL tests use the real exported implementations.
The minimal DLL consumer preserves Engine's existing ObjectRegister allocation and verifies the exact entry/exit allocation baseline;
it initializes/finalizes LogMgr but does not own the Engine module's global Allocator lifetime. The isolated CPU fixture validates full shutdown/leak reporting.
Artifacts belong below `F:/AiluEngine/TestArtifacts/`; microbenchmarks do not establish Editor frame-time gains or authorize business-container migration.
