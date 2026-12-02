# M0 audit — 2026-12-02

## Baseline and validation entry points

Current checkout has existing uncommitted Object Identity, CPU Payload, Memory Insights and rendering work. These changes are preserved.
`CMakePresets.json` defines `build-debug`, Debug, binary directory `F:/AiluEngine/build/debug`; all builds use that preset.
Actual focused targets: `AllocatorAdaptersSmoke`, `AllocatorAdaptersDllSmoke`, `AssetHeapContainersSmoke`, `MemoryTelemetrySmoke`,
`MemoryDiagnosticFixture`, `RhiValidation`. CPU-only adapters compile production Allocator/HeapAllocator with test assertion/log plumbing.
GPU cases in `RhiValidation.cpp` / `RunRhiValidation.ps1`: GPU-HEAP-NATIVE/LIFETIME/ACTIVATION/TELEMETRY/STRESS/PRODUCTION.
Evidence destination: `F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/` (not checkout-local TestArtifacts).

## CPU propagation and coverage matrix

| Domain | Current source / operation | M1–M2 contract |
| --- | --- | --- |
| HeapAllocator | Stateless, always equal within Tag; copy/move/swap propagate | Unchanged |
| OwnedHeapAllocator | New explicit numeric owner adapter | All propagation false; copy construction unowned; equality Tag+Owner; checked swap only |
| Allocator | One existing mutex; header requested+slack; Debug active map | Fixed tag array; small charge=Bin block, system charge=API request; owner only numeric |
| Mesh streams | vertices/normals/tangents/colors/UVs | Owner-initialized persistent vectors; borrowed setters copy into destination owner |
| Mesh spatial data | bounds/triangles/BVH/ranges | Same owner; reorder temporary cannot replace allocator identity |
| Mesh submeshes | outer vector and inner index vectors | Explicitly construct both with Mesh ID; no implicit default-owner inner storage |
| Mesh GPU references | vertex wrapper / index wrapper reference array | Reference slots CPU-owned by Mesh; exclusively owned wrappers set GPU owner before upload |
| SkeletonMesh | bone weights/indices/previous vertices | Same Object ID initialized after base Object construction |
| MeshArtifact/importers | Geometry already Resource HeapVectors in actual checkout | Temporary input stays unowned; copy or move elements into owned persistent storage |
| Material metadata | Standard outer vector, strings and string buffers | Payload-only; no allocation owner claim |
| Object/shared control block | Constructed before ID exists | Out of scope, unowned |

Mesh copy/move construction and assignment are deleted; no Mesh swap path. Current rvalue HeapVector setters steal stateless storage;
changing persistent vector type requires an explicit destination-owner copy/move range path. Submesh copy/move and outer-vector growth require
explicit nested-owner handling. Other HeapVector containers remain stateless, so their existing copy/move/swap semantics remain valid.
MeshArtifact wire versions and serialization stay unchanged; ordinary asset containers are not broadly migrated.

## GPU creation map

| Source | Native creation | Attribution contract |
| --- | --- | --- |
| D3DBuffer.cpp::CreateOwnedBuffer | D3DBufferFactory::CreateBufferResource | Pass resource ID + frozen owner into placed request and committed tag |
| D3DTexture.cpp::CreateOwnedTextureResource | D3DTextureFactory::CreateTextureResource | Same, covers 2D/Cube/3D/RenderTexture |
| D3DDeviceTexture.cpp | Texture factory directly | Same |
| D3DVertexBuffer | Separate native per stream | All stream allocations carry same owner, distinct AllocationId |
| D3DGPUBuffer | UploadImpl, ApplyUploadVersion, counter | Every version/counter tagged; old record retains IDs through retirement |
| UploadBuffer/shared ConstantBuffer | Shared pages | Pool domain only; never multiply page bytes per object |
| Direct native paths | D3DTexture staging, D3DContext, D3DGPUTimer, RayTracing geometry/scene, OIDN | Unowned/unavailable, no inferred owner |
| Swapchain | Window backbuffers | External/unowned |

All production D3DGpuResourceRequest and TagCommittedResource calls are in the two factories. Tests also create/tag isolated allocations;
optional trailing opaque IDs keep their existing calls valid. The allocator destruction notifier and Collect(completed, submitted) retain ledger
records through fence retirement. Inventory currently queries only first NativeResource; object physical aggregation must instead scan the complete
ledger and deduplicate AllocationId. `_owner_tag` remains category metadata.

## Service and UI contract

MemoryDebugService periodic allocator sampling defaults to 0.2s; detailed bins/arenas/live records are opt-in (panel visibility / track live).
CaptureEngineStats uses lightweight physical snapshot(false) and quick GPU summary. CaptureEngineInventory uses snapshot(true), pageable GPU
inventory; UI refresh supports 1/0.5/0.2 seconds and manual capture. Owner aggregation belongs only in detailed inventory/manual snapshot.
Snapshots already have bounded caches (32 saved allocator, 8 telemetry); retain bounded owner summaries, never saved full allocation ledgers.
Every domain keeps availability/partial/truncation notes. Payload/Allocation and Logical/Physical remain separate columns; ObjectId comparisons
are same-session only. GPU native record IDs persist without holding Object pointers or extending Object lifetime.

## Acceptance

M0 PASS: static source audit, no build. All known allocator/factory creation paths have propagation or explicit exclusion, nested persistent
Mesh ownership has a concrete strategy, and build/test entry points are grounded in this checkout. M1 may begin.
