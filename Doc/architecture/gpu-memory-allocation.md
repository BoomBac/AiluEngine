# GPU physical memory allocation

## Modules and scope

`D3DContext` owns one `D3DGpuMemoryAllocator` after native device/queue initialization and before ordinary assets. Creation factories borrow it;
public Buffer/Texture descriptions, Registry handles, descriptor/state identities and RenderGraph pool leases remain independent.
`AILU_GPU_MEMORY_MODE` is read once per initialization. `committed-only` is the diagnostic control; `placed-enabled` permits eligible resources.
Unset or empty mode defaults to placed-enabled; committed-only remains the reproducible control. No residency manager, defragmentation or RenderGraph alias planner exists.

```mermaid
flowchart TD
    R[RHI Device and legacy wrappers] --> F[Validated DX12 Buffer / Texture factory]
    F --> P{Ordinary GPU-only buffer or single-sample non-RTDS texture?}
    P -->|eligible and enabled| A[DEFAULT allocator]
    P -->|excluded or control| C[Committed native + managed identity/notifier]
    A --> H[Compatible heap + aligned range]
    A -->|large or budget growth pressure| C
    H --> N[Placed native + identity/notifier]
    N --> S[First actual submission: alias activation before initial transitions]
    S --> O[Recording / descriptor / raw COM owners]
    C --> O
    O --> D[Exact native destruction notification]
    D --> Q[Collector stamps actual submitted fence]
    Q -->|completed fence reached| V[Return range / remove committed record]
```

The DEFAULT classes are Buffer, non-RTDS Texture and RTDS, each using Tier1-compatible heap flags. Default block size is64MiB, large threshold32MiB;
resources at/above the large threshold or above half a block, MSAA and disabled standalone allocations use committed resources. Production RTDS/MSAA/AS/CPU upload/readback stay committed.
Texture2D initial full-upload staging retains its direct committed UPLOAD allocation and command/fence lifetime, but registers the exact native with the existing
allocator ledger as committed/fallback-upload, using the Texture's resource ObjectId and frozen AllocationOwnerId. Native destruction notifies the existing inbox;
this adds attribution, without changing upload ownership or reducing memory. These CPU-UPLOAD requirements are backing bytes, not VRAM residency.
Other unregistered staging (including region/cube/3D paths), swapchain and vendor resources remain outside the managed ledger. Unsupported vendor/DXR execution
must not be inferred from ordinary-resource tests. Factories preserve validation, formats, views, initial states and upload footprints.

## Core ranges

`FreeRangeAllocator` manages `[0, capacity)` with offset/size indexes, aligned best fit, splitting and adjacent coalescing. It has no device, lock, fence or owner.
Allocate/Free validate arithmetic and preserve state on failure. Capacity equals live ranges plus free ranges; ranges never overlap and free nodes have positive size.
Callers serialize access. `CaptureFreeRanges` copies the free layout only when requested. Upload Pages and physical heaps reuse this arithmetic.

Legacy ConstantBuffer slices cannot use native destruction as their slice retirement signal: many logical slices share a long-lived UPLOAD parent.
Their immutable recording/submission leases protect each slice until cancellation or actual command completion. A placed resource instead has its own native
identity/range and follows exact COM destruction plus conservative submission-fence collection. Frame numbers are neither protocol's completion signal.

## Native ownership, activation and failure

Every managed native receives an immutable private tag with process-monotonic allocation/heap IDs, owner cookie, range size/offset, heap capacity, kind and reason.
Managed records never AddRef the native. The destruction callback owns only a preallocated event and shared inbox; it does not allocate, invoke GPU APIs,
release a heap, access Context/native pointers or wait. Raw COM, old versions, counters and descriptor/command ownership can outlive logical wrappers.

Managed requests, immutable native tags, allocation records and detailed snapshots also carry opaque `resource_object_id` and `owner_object_id`.
The allocator never resolves these IDs or retains Object pointers. `GpuResource` defaults allocation ownership to its own ObjectId; exclusively held
Mesh vertex/index wrappers override it with the Mesh ID before creation. Set/query/freeze share one cold-path mutex because uploads can execute on a worker.
Upload and native-creation helpers freeze ownership; later streams, counters and native versions retain that identity. Shared resources keep their own identity.
Repeated committed tagging is idempotent only with the same immutable identity and native requirements; it cannot reassign an existing native allocation.

Logical inventory exposes wrapper ObjectId and AllocationOwnerId; its primary NativeResource remains just a primary-resource inspection view.
Automation GPU-resource rows export `object_id`/`allocation_owner_id`, and managed native-allocation rows export `resource_object_id`/`owner_object_id`,
as decimal strings. These identify process-local objects exactly without JavaScript number rounding; they are not durable Asset GUIDs.
`MemoryDebugService::AggregateGpuAllocations` uses the complete detailed ledger, including every stream/version and retiring allocation, deduplicating
AllocationId. Conflicting duplicate identities are excluded and reported Partial. Owner 0 remains an explicit unowned subtotal. Live/retiring and
placed/committed subtotals use allocation requirements, never Heap Capacity. Tagged Texture2D initial-upload helper natives share their logical Texture identity
with an independent AllocationId and fallback-upload reason; the primary Texture native and helper allocations remain distinct. Other external/unregistered staging/swapchain and shared ConstantBuffer/Upload Page backing
are outside per-object managed attribution; neither logical bytes nor residency estimates fill those gaps.

Submission gathers only touched exact natives when an atomic pending-activation count is nonzero. Each inactive placed resource receives a null-to-native alias
barrier in its first actual list's prelude, before state transitions. Activation/state bits commit only after successful Signal. Draw/Dispatch does not query the allocator.
Pre-execute failure/cancellation permits retry; post-execute failed Signal and UINT64_MAX freeze reuse. No per-resource WaitIdle is added.

Lock order is Context submit mutex -> allocator state. Callback takes inbox only. Snapshot/Collect/shutdown take inbox -> state; native heap release is outside
those locks. Creators/recorders must stop and the queue must drain before shutdown. Shutdown rejects surviving managed natives. Normal Application/Context
finalization owns the drain and release order, keeping device alive until allocator destruction. Physical device-loss recovery is outside scope.

A native create, metadata or notifier failure is an explicit error with rollback; it does not silently retry committed. Budget is an advisory growth hint:
reuse a fitting compatible range first, then trim empty heaps and make one explicit budget-reason committed attempt when a new block would exceed the signal.
The native HRESULT decides actual success/OOM. Active, creating and retiring blocks cannot be trimmed. One empty block per class is cached by default;
explicit full Trim releases all empty blocks. AvailableForReservation is reported separately and is never treated as spendable budget.

## Diagnostics and accounting

`memory.stats` exposes aggregate `gpu_memory`, DXGI and the existing physical heap pool rows. The native Memory Insights workspace consumes these rows.
`memory.snapshot` and inventory export request detailed heap/free-range/allocation tables; ordinary per-frame rendering does not build them.
Logical inventory may miss counters, vertex streams and retained native versions. The allocator ledger records every managed native independently; unknown owner
association stays unknown. Direct/unmanaged legacy resources remain in inventory domains and are not guessed into the ledger.

Object attribution is a detailed inventory operation, not part of fast `CaptureEngineStats`. It joins the independently sampled logical inventory and
managed physical ledger by ObjectId, grouping logical resources by AllocationOwnerId and physical records by owner after AllocationId deduplication.
Each domain carries its own optional values and Available/Partial/Unavailable coverage with notes and omitted-record counts; a missing row is not zero.
Owner 0 is summarized separately as unowned. Physical object bytes are live plus retiring native allocation requirements, with retiring a subset;
heap capacity is not added. Detailed joined rows are bounded to 8192, and source truncation means the observed object count is not the full population.
The join does not retain ObjectRegister pointers. Saved telemetry snapshots keep bounded resource/object summaries and discard raw allocation/heap vectors
after aggregation; direct detailed inventory/export remains the route for native ranges. Process-local session IDs allow same-process comparison only.
Managed ledger coverage still excludes direct/native staging, swapchain, vendor resources and shared pool backing; object physical attribution does not
infer ownership for those exclusions.

One inbox/state lock pair captures all physical byte/range fields consistently:

```text
placed reserved = held/live + retiring + reusable free
placed allocated = held/live + retiring
heap count = nonempty heaps + cached empty heaps
```

Held/live includes creating reservations before native publication, with creating bytes/count exposed separately. A raw-held native remains live.
A destruction event makes its range retiring immediately; a conservative safe fence is null until Collect actually observes one. A completed fence alone
cannot release a live native. Committed managed bytes include held/retiring committed requirements until collection; these are not physical residency.
Each heap reports its own largest free range and `1 - largest/free`; free0 gives null fragmentation. Class largest is a maximum across blocks, never their sum.
Detailed layouts include reusable free intervals and exact native ranges. During concurrent creation a separately identified creating total can exist before
its native record is published; aggregate conservation remains exact.

Per-resource `native_allocation_bytes` means native range/requirements size. `heap_capacity` is association metadata and must not be summed per resource.
Inventory `unique_native_backing_bytes` uses complete managed heap capacities and managed committed bytes once, then adds only inventory-observed unmanaged
backings with identity deduplication. `placed_allocation_bytes` separately reports managed live+retiring ranges. Inventory and ledger samples are individually
consistent but may occur at different instants; DXGI also has its own observation time and is never added to either total.

Fallback count/bytes are bounded cumulative success counters by reason, not current allocations. Activation/retirement/trim counts and placed reserved/allocated
peaks are allocator-local. Create-attempt/success/failure counters cover allocator CreateResource and caller-created committed registration requests, including metadata/notifier
failures. They do not count direct native API calls/failures before registration. Native API failure rates outside that interface are unavailable, rather
than implied0. In-flight request counters may be observed mid-call. Successful managed requests match native retirement after complete owner drain.

## Validation and maintenance

Completed gates, commands, actual hardware, capability exclusions and fresh evidence are recorded in the archived GPU Memory Allocator ExecPlan, especially
its [validation report](../exec-plans/completed/AiluEngine_GPU_Memory_Allocator_ExecPlan/validation-report.md) and progress.md. Numerical acceptance, complete Debug/GBV teardown, CPU range oracles, hidden scene output,
Debug A/B timing and interactive visual acceptance are distinct. Debug timing does not establish optimized production performance or exact physical residency.
