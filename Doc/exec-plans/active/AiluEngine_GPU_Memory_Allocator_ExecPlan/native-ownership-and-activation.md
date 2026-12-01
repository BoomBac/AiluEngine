# M4 — Native ownership and activation

## Scope and policy

D3DContext owns the DEFAULT physical heap allocator, created after device/queue initialization and before engine assets. `AILU_GPU_MEMORY_MODE` is read once: absent/`committed-only` keeps production committed; `placed-enabled` opts ordinary GPU-only buffers and single-sample non-attachment textures into allocation. Invalid values fail initialization. The standalone allocator remains available to backend fixtures in either mode. M5 controls any future default change; this document makes no performance or residency claim.

## Ownership and identity

Every dispatcher-created native version receives an immutable private tag: allocator cookie, process-monotonic native ID, heap ID, range, kind and fallback reason. Pointer addresses and state IDs are not allocation identity. Managed placed versions additionally register a destruction notifier. Its callback owns only the preallocated event/inbox; it never accesses a Context, allocator, native resource or heap. Allocator records keep a raw identity pointer, not an AddRef cycle. A native AddRef, descriptor recording, command retain or external callback owner therefore delays the notification naturally.

Replacements complete native creation and metadata registration before publishing the new native/view version. Shutdown/reinitialization does not reset native/heap identity counters. Committed dispatcher tags carry independent IDs and explicit reasons but require no placed range or notifier record. Direct committed helper/control allocations are intentionally outside dispatcher fallback counters.

## Submission transaction and lock order

The serialized production DIRECT submission inspects only the closed lists in actual batch order. It gathers exact native resources from state maps, explicit native/barrier retains, and descriptor-recording resource owners. Pointer dedup occurs before private-tag lookup. The allocator then produces one activation plan, with at most one inactive allocation ID at its earliest list index. No Draw/Dispatch invokes an allocator lookup or lock, and submission performs no scan of all allocations. An atomic pending-activation count skips the native-use walk entirely when there are no published inactive placed versions; empty activation plans skip the allocator lock.

For each original list, its prelude emits `AliasingBarrier(nullptr, exact_native)` before initial state transitions. Activation-only preludes are submitted even when no transition is necessary. All preludes/original lists execute in that order. State overlay and activation bits commit only after successful queue Signal. Recording cancellation and pre-execute failure leave activation pending, allowing retry. Post-execute Signal failure freezes collection/reuse; executing command owners remain pinned until explicit queue drain and shutdown. Debug tracing stores POD addresses/IDs/barriers only and allocates trace capacity before execution.

Lock order: Context submit mutex -> allocator state mutex. Native destruction callback only takes inbox mutex. Collection takes inbox then state while processing retirement events; it releases both before trimming/native release. Shutdown takes inbox then state after producers/recorders and GPU have stopped. Native creation/COM release is kept outside allocator state critical sections. Process identity counters own no resource or allocator state.

## Retirement and shutdown

Native notification is the earliest retirement observation, never proof of completion. Collection stamps pending ranges with the actual last submitted fence and reclaims only after actual completed fence reaches it. `UINT64_MAX` means device removal and freezes collection. Queue idle/fence waits check this sentinel before and after the completion event; failed wait/event operations latch fail-stop and throw instead of reporting completion. Failed submission freezes reuse even if an older fence has completed. Physical device recovery is outside this task.

Application finalization joins worker/recording work, drains the production queue and releases command/frame/constant/resource pool owners. Context destruction cancels descriptor preparation, joins compiler work, drains again, releases external lifetimes, registry resources, windows and descriptor allocators. Only then does it collect healthy retirement events or keep failed state frozen, call `ShutdownAfterQueueStopped` and destroy the allocator while the native device still lives. Shutdown rejects surviving managed natives. Fixtures use this ordinary finalizer; they do not manually shut down the Context allocator.

## Creation and native-use matrix

| Path | Production policy / native owner | Submission coverage |
|---|---|---|
| RHI Device storage/typed buffers, legacy GPUBuffer, V/I, counter | New Buffer dispatcher; ordinary GPU-only eligible | Existing RequireState, explicit retain, descriptor recording |
| CPU upload/readback, AS-flagged buffers | Committed; Upload/Readback/AccelerationStructure reason | Existing owners/fences unchanged |
| RHI Device texture and legacy 2D/cube/3D | New Texture dispatcher; ordinary eligible | Upload/copy, typed views and bindless keep exact native |
| RenderTexture / MSAA | Committed; RTDS/MSAA reason | Existing clear/load/state contracts preserved |
| FrameResourceManager / RG ordinary pool texture | Same legacy factory; initial native created synchronously before pool publication | Existing graph Import/Read/Write and COMMON lease boundaries unchanged; no added GPU wait |
| Swapchain, direct upload pages/staging/readback, OIDN shared resources | Existing explicit committed or external native path | Existing window/queue/external lifetime controls; outside dispatcher reason counters |
| DXR shader tables retained via pipeline objects | Existing committed upload native objects | Existing retained pipeline-object COM; excluded from ordinary DEFAULT placement |
| Optional vendor SDK/native callbacks | Existing explicit resource/state/retain handoff | Callback must retain the exact native it records; unsupported SDK/hardware paths are not claimed GPU-validated |

## Validation

Implementation source audit is separate from Debug build, GPU numerical acceptance, native message transport and teardown acceptance. Current raw cohorts and accepted/rejected results are indexed by M4 acceptance artifacts and the milestone validation report. No result is accepted from this design document alone. Internal LIFE/ACT/production/shape PASS JSON covers fixture checks before application finalization; it is insufficient alone. Acceptance additionally requires runner exit0/no timeout, final result.json with complete message evidence/errors0, stable pre/post binary hashes, workspace-integrity and full native log checks.

## Diagnostic limits

Placed inventory entries report shared heap identity and unavailable physical allocation bytes: per-resource range bytes must not be deduplicated as heap capacity. Existing aggregate inventory bytes therefore remain partial in placed mode; physical heap capacity, free ranges and complete summary semantics are M5 work. Dispatcher reason counts exclude direct committed controls/uploads/external calls.
