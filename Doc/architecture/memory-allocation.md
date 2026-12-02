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

`OwnedHeapAllocator<T, Tag>` and `OwnedHeapVector<T, Tag>` are explicit stateful alternatives carrying only a numeric ObjectId.
They never retain Object pointers. Equality compares Tag and OwnerId; copy/move/swap assignment propagation is false.
Copy construction without an explicit allocator selects owner 0 (unowned); explicit destination allocators preserve the destination identity.
Same-owner moves can transfer storage; cross-owner move assignment retains the destination allocator and moves elements into its storage.
Use `CheckedSwap` for owned vectors: unequal owners return false without mutation. Direct STL swap requires equal allocators.
The stateless HeapAllocator traits and existing aliases remain unchanged.

Allocator telemetry exports fixed per-Tag counters under its existing mutex in all configurations. Requested bytes, allocator charge,
Page Reserved and OS commit are separate domains: small-allocation charge is the Bin block size; system-allocation charge is the requested
size including internal header/alignment slack. `_actual_size` still means requested+header+alignment slack, not OS physical consumption.
Debug active records/events carry owner and charge; `CaptureOwnerStats` is an explicit detailed scan by OwnerId+Tag (owner 0 is excluded).
Allocator rebind also attributes STL-internal allocations, such as MSVC Debug vector iterator proxies, to the same owner. These are real allocator
requests outside vector element capacity. Standard name/material storage can be Payload-only in the opposite direction. Therefore Payload Capacity
and Owner Requested need not match; validate known data-allocation addresses and report ancillary requests separately instead of adjusting either domain.
Optimized builds report owner aggregates unavailable, while per-Tag counters remain available. Debug invalid/double frees are rejected through
the existing live map before header access; optimized builds still require a valid allocation pointer and cannot validate arbitrary addresses.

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
`OwnedHeapVector<T, EMemoryTag::kResource>`, initialized with the Mesh ObjectId after base Object construction. Both outer Submesh storage
and each inner index array use that ID; GPU reference-slot arrays are owned CPU storage, without counting referenced GPU objects here.
MeshArtifact and FBX/glTF temporary geometry retain unowned Resource HeapVectors. Mesh rvalue setters move their elements into destination-owned
storage instead of stealing unowned backing allocations; span setters copy into that storage. Mesh/SkeletonMesh copy and move stay deleted.
`Mesh::CreateFromData` retains its Resource HeapVector input signatures, including nested index input arrays.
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

## Native Memory Insights workspace

Window > Memory Insights opens `MemoryInsightsWindow`, a reflected native `DockWindow`; the former ImGui Allocator Debug panel is removed.
The workspace reuses `MemoryDebugService` and existing allocator, process, DXGI, resource-registry and physical GPU ledger DTOs. Its three small
CPU/GPU/Snapshots helpers own value caches and native UI subtrees; `UITableElement` virtualizes tables and `UIRenderer` paints trend/heap/page views.
EditorLayer updates the shared service from its main-thread `OnUpdate`, independently of ImGui. Panel pause, 1/2/5 Hz/manual refresh and visibility
only control this window's copies. Hidden/collapsed windows do not request detail. Explicit CPU refresh/Page selection use the existing locked capture
path through service wrappers; neither runtime owners nor GPU waits change.

Overview keeps 600 timestamped samples and at most 256 existing lifecycle markers. Process, CPU requested/reserved, DXGI local/non-local and placed
heap live/capacity are distinct domains; managed committed bytes, logical resource bytes and shared pool backing are not added to heap capacity.
GPU inventory is bounded to 8192 resources; detailed physical ledger capture is bounded and reports omitted/conflicting allocation coverage. Page values
carry capture epochs because there is no page generation. Unknown page pending/corrupt state, Scratch aggregate coverage and missing resource
associations remain Unavailable. Fixed per-Tag allocator counters are available independently of optimized-build owner aggregates.

Snapshots retain at most eight captures/32 MiB of counted owned-value capacity, with a 4096-resource inventory limit; CPU bin/tag capture is explicit.
The budget sums tracked DTO/vector/string capacities and excludes allocator and container metadata. CPU addresses
are never stable allocation identities. Complete same-session GPU handle/generation/native-version identities support conditional added/removed
comparison; partial inventories do not. JSON exports use unique files in the chosen artifact directory. Each embedded Memory Insights document uses
schema version 2 and includes bounded object summaries/session identity; the outer A/B comparison wrapper remains version 1 and embeds the legacy
Memory Diagnostics snapshot-v1 metric/table documents. This wrapper is not a CLI run bundle. Growth alone is not leak attribution.

Detailed inventories join typed CPU payload, owner-aware CPU allocator records, GPU logical resources and managed GPU physical allocations by numeric
ObjectId. `CaptureEngineStats` remains the fast path and does not scan owner allocations; `CaptureEngineInventory` and the CPU-only
`CaptureObjectMemoryInventory` perform detailed capture. The CPU owner scan is one bounded bulk pass. Each object row carries independent optional
values and coverage status/note/counts for CPU payload, CPU allocation, GPU logical and GPU physical domains. Missing data is null/Unavailable,
partial sources and row limits are labelled, and owner 0 is reported in separate unowned subtotals. The joined object list is capped at 8192 rows;
the observed union count is not a claim about objects hidden by a truncated source. GPU logical bytes deduplicate Resource ObjectId and group by
AllocationOwnerId. GPU physical bytes deduplicate AllocationId and use managed native allocation requirements; total is live plus retiring, with
retiring a subset. Heap capacity is not added to object physical totals. No ObjectRegister pointers are retained. Asset GUID is currently null and
cross-session asset matching is not implemented; process-local session IDs only permit same-process snapshot comparison.

Snapshots default to native Object distribution: CPU asset payload and GPU logical resource bytes are separate selectable domains, with a two-level
type/object Treemap and a linked virtual table. Clicking a type drills into its objects; All types returns. Percent Captured uses the known-byte
total of the selected captured domain, and Percent In type uses the original type total. Search only changes the visible subtotal/normalized
layout; those denominators remain fixed. Unknown byte sizes are listed as Unavailable and receive no fictitious area; known zero sizes have zero area.
The existing A/B grouped and GPU-identity comparisons remain selectable views.
Treemap category colors are assigned from the complete captured type set before filtering, so search/drill do not recolor categories. Small unselected
groups render as a single labelled type block (vertical label for narrow strips); clicking the group clears object search and expands all its captured
objects. Ordinary group/object totals and area weights remain unchanged. Native inset borders are painted after all category fills.

Explicit snapshots request at most4096 CPU object records through the optional `cpu_asset_limit` in MemoryDebugService. Saved snapshots retain only
bounded object summaries and GPU resource summaries; raw GPU allocation and heap vectors are released after aggregation. ResourceMgr emits these
owned name/type/Object-ID/payload-byte values inside its existing deduplicated CPU payload calculation loop, with unchanged temporary-ref/lock
ownership; ordinary stats requests keep the default zero limit and emit no object rows.

All 21 registered asset runtime types implement the optional `ICpuPayloadProvider` capability in `Framework/Common/CpuPayload.h`; Object is unchanged.
The query returns named `CpuPayloadUsage` used/capacity/availability/static coverage fields. Helpers count retained vector capacities, node-value payload
(excluding implementation node/bucket overhead) and external strings (excluding inline buffers already embedded in their parent value).
Owners measure their actual retained data under existing owning-thread/lock rules, without loading, serializing, compiling or waiting for GPU work.
Mesh/SkeletonMesh use their real owned container capacities. Texture records actual pixel allocation sizes separately from mutable texture metadata,
plus retained imported staging/bookkeeping; no CPU pixels are inferred from GPU dimensions. Shader/ComputeShader retain published bytecode/constant/root
signature accounting; Material retains persistent pass blocks and value buffers. Other providers cover animation/skeleton, input, audio metadata,
scripts, sprites, graph, prefab, authored Widget trees, Scene ECS/identity buffers and probe coefficients. Every provider returns its coverage exclusions.
Audio backend PCM/decoder storage, Font shared raster caches, system/private/COM/driver data and reflected control internals remain separate owners/subsets.

ResourceMgr performs one capability dispatch per deduplicated runtime Object. It also queries its default Font using an explicit non-Object owner key.
`CpuPayloadContext` is local to one capture; Widget owners claim shared node identities once, and later aliases contribute only their independent data.
Unknown types/data remain null+reason and count as unavailable; known zero remains available. Generic per-type rows carry object/measured/unavailable counts
and known used/capacity totals. These rows drive Overview, snapshot metrics and automation JSON without adding per-type UI branches.
Object rows include used/capacity and coverage notes; Treemap uses known used bytes. Old type-specific CPU aggregate fields and pair getters are removed;
consumers use `_types` and the unified query. These values are not process RAM/GPU residency and cannot identify CPU allocations across captures.
Native telemetry/capability consumers must rebuild; asset serialization/artifact formats are unchanged.

### Extending CPU asset payload coverage

Add `public ICpuPayloadProvider` after the existing reflected engine base, then implement `GetCpuPayloadUsage() const` on the owner.
Start with `CpuPayloadUsage::Known("precise coverage and exclusions")`, add owned storage with `AddVector`, `AddEntries`, `AddString` and checked
`AddBytes`/`AddUsage`, and inspect nested containers explicitly. Do not recurse into referenced assets or count enclosing inline storage twice.
Unknown custom/native data can return `Unavailable(reason)`; an empty measured payload returns Known with zero bytes.
For shared owned CPU blocks, also override the context-taking query and use capture-local `context.Claim(block)` before traversing them;
standalone queries may create their own context. The ordinary no-argument query is sufficient for exclusively owned payload.

Registering the runtime Object through the existing resource/asset lifecycle then makes its values appear in `_types`, bounded `_objects`, native type/object
views and JSON automatically. No collector sizing branch, new category DTO field or per-type UI/export switch is required.
Add a capability assertion for a new handler type plus focused empty/growth/release/reference tests, then run MemoryTelemetrySmoke using Debug.

## Validation entry points

`Test/AllocatorAdaptersSmoke.cpp` exercises real allocator sources in a CPU-only executable and also links against Engine as AllocatorAdaptersDllSmoke.
`Test/BuildAllocatorAdaptersTests.ps1 -RunBenchmark -RunAsan` builds Debug and optimized CPU suites, optionally ASAN and a rotating seven-sample microbenchmark.
Only logging/assert plumbing is stubbed in standalone tests. Engine DLL tests use the real exported implementations.
The minimal DLL consumer preserves Engine's existing ObjectRegister allocation and verifies the exact entry/exit allocation baseline;
it initializes/finalizes LogMgr but does not own the Engine module's global Allocator lifetime. The isolated CPU fixture validates full shutdown/leak reporting.
Artifacts belong below `F:/AiluEngine/TestArtifacts/`; microbenchmarks do not establish Editor frame-time gains or authorize business-container migration.
