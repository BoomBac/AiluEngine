# M3 validation — 2026-12-02

M3 PASS. Execution stopped after M3 at the user's explicit request. M4 has not started.

## Implementation

- Existing GpuResource, DX12 factories, D3DGpuMemoryAllocator and MemoryDebugService are reused; no replacement memory system.
- GpuResource defaults to its own ObjectId. A cold-path mutex serializes owner query/set/freeze against asynchronous upload and version creation.
- Mesh/SkeletonMesh set the parent Mesh ID before enqueueing exclusive vertex/index wrappers. Every stream, version and counter propagates both IDs.
- Request, native private tag, allocation record, query and detailed snapshot retain Resource ObjectId and Owner ObjectId through retirement.
- Repeated committed tagging accepts identical identity/requirements only; conflicting owner re-tagging is rejected.
- The detailed service helper deduplicates AllocationId; conflicting duplicates are omitted and Partial is reported. Owner 0 is a separate subtotal.
- Physical bytes use native allocation requirements. Heap capacity, logical bytes, shared Page backing and DXGI residency are separate domains.

## Build and checks

All builds used `cmake --build --preset build-debug`, with focused targets Engine, GpuOwnerAccountingSmoke and RhiValidation.

| Check | Result | Evidence under F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M3/ |
| --- | --- | --- |
| Engine Debug compile/link | PASS | build.log, rhi-build.log |
| GPU Owner smoke | 46 checks, 0 failures, exit 0 | owner-build-fixed.log, owner-smoke-01.log, owner-smoke-01/gpu-owner-accounting-smoke.txt |
| Actual queue/fence lifetime regression | 34 checks, PASS, exit 0 | lifetime-01/gpu-heap-lifetime-results.json, lifetime-01/run-summary.json |
| D3D12 debug layer | 0 errors; GBV disabled | lifetime-01/result.json, debug_messages.log |
| Workspace-protection hashes | PASS | lifetime-01/workspace-integrity.json |
| Focused git diff whitespace check | PASS | terminal check at milestone closeout |

Smoke coverage includes placed allocation, committed Buffer/Texture, self-owned Texture and committed RTDS RenderTexture, Mesh streams/index children,
two exact native upload versions via the exported production CommandBuffer path, Counter, immutable owner, shared ConstantBuffer pool exclusion,
unregistered native resource exclusion, unowned subtotal, unavailable details, identical/conflicting duplicate IDs and incomplete resource identity.

The isolated allocator's unused natives exercise logical completed/submitted fence 6/7. The separate existing GPU-HEAP-LIFETIME case validates real
queue usage, retained native references and failure/shutdown paths. These are separate evidence layers.

Current adapter reported by the running DXGI query: NVIDIA GeForce GTX 1050. Tests ran in Debug on Windows 10. Release and other adapters were not run.

## Mesh GPU numeric evidence

The real `GpuOwnerMeshFixture` in the smoke has Mesh OwnerId 692:

| Wrapper Resource ObjectId | Native AllocationIds | Count | Native allocation bytes |
| --- | --- | --- | --- |
| VertexBuffer 693 | 74, 75, 76, 77 | 4 streams | 262144 |
| IndexBuffer 694 | 78 | 1 | 65536 |
| IndexBuffer 695 | 79 | 1 | 65536 |
| Unique total | 74–79 | 6 | 393216 (384 KiB) |

All six records are placed, live and owned by 692 at capture. This total is allocation requirements, not heap capacity or logical Mesh data.
Raw evidence: `owner-smoke-01/runtime/mesh-gpu-allocations.csv`. IDs apply only to that process run.

The M2 CPU fixture is a different object/process and must not be joined to these rows. The final same-session four-domain Mesh report, Memory Insights
UI/screenshots, bounded object Snapshot A/B and final capture overhead remain M4 work. No such final acceptance is claimed here.

## Fixes during validation

The first smoke link used non-exported backend methods. The test was changed to existing exported GPUBuffer factory, CommandBuffer::EnsureBufferVersion
and ConstBufferPool::Acquire paths; no production exports or backend duplication were added. Engine compiled successfully before this test-only correction.

## Coverage and resume boundary

Direct external/staging/swapchain/RTAS natives remain outside managed owner attribution. Shared ConstantBuffer and Upload/Readback Page backing is not
multiplied across logical objects. Missing data remains explicit, and physical aggregation never fills gaps with logical sizes.

On an explicit request to continue, read README.md, progress.md and m4-unified-memory-insights.md, then recheck current source/dirty changes.
Do not start M4 automatically. This plan remains in active/ because M4 and the overall task are unfinished.
