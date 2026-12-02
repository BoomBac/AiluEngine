# M4 — Validation Results

## Status

Engine/Editor Debug build and numerical acceptance PASS. The user owns real Light/Dark Editor interaction, screenshots and image review;
those gates remain pending. M4 is ready for user UI acceptance and is not yet fully accepted.

Subsequent user-requested Owner click behavior and Snapshot layout/wrapping/divider changes are source-only pending a combined build at the user's request.
The successful build/numerical evidence below predates those UI follow-ups; it is not a validation claim for the latest UI code.

## Implementation and accounting contract

The existing MemoryDebugService joins typed ObjectIds from CPU Payload, Debug CPU Owner allocations, GPU logical resources and the managed native
allocation ledger. Each domain keeps optional metrics and independent coverage. Owner 0 has separate nullable subtotals. Missing data never implies zero.
Logical resources deduplicate Resource ObjectId; physical allocations deduplicate AllocationId. Physical total is live plus retiring; retiring is a subset.
Payload and Allocation are never added together. Heap capacity, shared pool pages and DXGI usage are not added to per-object physical totals.

The detailed CPU Owner scan is explicit, bounded to 8192 owners, and absent from CaptureEngineStats. UI Snapshot history retains at most eight captures and
32 MiB of counted DTO/vector/string capacity, excluding allocator metadata/rounding. Saved snapshots release raw physical allocation/heap vectors and
their capacities. Same-session ObjectId comparison requires matching nonzero process session IDs; persistent GUID matching remains a follow-up.

## Build and numerical evidence

Artifact root: `F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M4/`.
All builds used `cmake --build --preset build-debug`. The full target group passed in `build-resume-01.log`; the final Engine/Editor/Integration incremental
build passed in `build-final-01.log` after the unavailable-counter robustness fix. Earlier failed and user-interrupted logs are preserved.

| Gate | Result | Evidence relative to artifact root |
| --- | --- | --- |
| Final Integration, four domains/session/bounds/unavailable | 37 checks, 0 failures, exit 0 | integration-final-01/ |
| CPU Owner allocator | 42 checks, 0 failures, exit 0 | MemoryOwnerAllocatorSmoke-01/ |
| Allocator adapters | 1711 checks, 0 failures, exit 0 | AllocatorAdaptersSmoke-01/ |
| Mesh CPU ownership/payload | 88 checks PASS, exit 0 | MeshMemoryAccountingSmoke-01/ |
| Asset Heap containers | 41 checks PASS, exit 0 | AssetHeapContainersSmoke-01/ |
| Memory telemetry | 91 checks, 0 failures, exit 0 | memory-telemetry-01/ |
| GPU Owner accounting | 46 checks, 0 failures, exit 0 | gpu-owner-01/ |
| Actual Queue/Fence lifetime | 34 checks PASS, exit 0 | lifetime-01/ |

Focused regressions ran before the last service-only stale-coverage-counter fix; final Integration validates that fix with two additional assertions.
The lifetime gate ran one iteration, zero warmups, Debug Layer enabled, GBV disabled, errors 0; protected workspace files were unchanged (8/8).
Current adapter is NVIDIA GeForce GTX 1050. This does not validate supported DXR, Release performance or another adapter.

## Same-session Mesh report

Final fixture session `786852140038649`, Mesh ObjectId `563`, name `MemoryAccountingIntegrationMesh`. The observed union contains 213 object rows,
all captured, no object-row truncation. These IDs only apply to this process. Report/CSV/JSON: `integration-final-01/`.

| Domain | Metrics | Coverage |
| --- | --- | --- |
| CPU Payload | Used 1771 B; capacity 1804 B | Available provider subset |
| CPU Allocation | Requested 1100 B; allocator charge 4032 B; 29 allocations | Available Owner-aware subset, Resource tag |
| GPU Logical | 228 B; 3 unique Resource ObjectIds | Available inventory subset |
| GPU Physical | Total/live/placed 393216 B; retiring/committed 0 B; 6 allocations | Available managed ledger subset |

VertexBuffer ResourceId 564 has AllocationIds 64–67; IndexBuffer ResourceIds 565/566 have AllocationIds 68/69. Every native is 65536 B, OwnerId 563,
live and placed. The unique sum is 393216 B (384 KiB), independently checked against the join; heap capacity is not counted per native.

CPU allocation values are independently reconciled with active Debug owner records and Owner+Tag totals. Payload includes imported material standard
strings/metadata that remain Payload-only; Debug vector proxy allocations can contribute to Owner Requested. Therefore the CPU domains differ legitimately.
Object/control-block, CRT and unowned allocation overhead remain excluded. External/staging/swapchain/RTAS resources and shared pages are not attributed.
Available means the declared tracked domain was captured, not complete process memory coverage.

## Capture cost

Final offscreen Debug fixture: two warmups, seven interleaved samples per path. Values are median / min / max milliseconds.

| Path | ms |
| --- | --- |
| Fast engine stats | 1.9811 / 1.5752 / 3.0028 |
| Full detailed inventory | 21.5735 / 20.1017 / 26.4294 |
| Same-scope inventory without object join | 12.2028 / 9.1378 / 20.8373 |
| Same-scope inventory with object join | 24.0361 / 19.8690 / 30.6428 |

The latter pair shows an observed 11.8333 ms difference between medians for detailed object capture in this small Debug fixture. It is on demand,
not per-frame cost. These samples do not establish whole-Editor frame overhead or an allocator tracking before/after A/B result. Full timing ranges and
binary identities are retained in `numerical-validation.md`; the earlier run has different timings and is preserved rather than averaged into this run.

## Editor visual and interaction evidence

The user explicitly took ownership of real interaction, screenshots and image review in both themes; automated UI work stopped. The three retained runs
ui-20261202-01/02/03 did not produce screenshots or complete the acceptance flow. The first failed at launcher quoting, the second at workspace RPC's
existing-dock-only behavior, and the third did not create the dock via native menu input. These observations do not establish product UI correctness.
The F-only driver is not end-to-end validated and must not be described as a passed Editor smoke.

The last owned Editor exited 0, driver exited 1 with INCOMPLETE status, theme restoration succeeded, and no owned Editor/Python remained. Protected inputs
and the source template tree were unchanged in all three runs; no PNG was produced. Manual entry points and remaining criteria are in m4-user-acceptance.md.
Do not accept M4 or archive until the user's UI acceptance outcome is recorded.
