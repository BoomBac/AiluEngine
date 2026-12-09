# M2 slot ownership and reset audit

## Purpose

Record the concrete ownership, lock order and lifecycle changes in FrameResourceManager. This is implementation audit evidence, not a build or runtime acceptance report. The milestone owner maintains progress.md and the M2 gate.

## Scope / Non-goals

Scope: three existing CPU/GPU-lifetime slots, their upload buffers, allocators, constant-buffer reset, RG transient lease returns and memory statistics. No new worker, queue, slot count, resource pool or generic retirement service. CPU admission capacity remains1. Legacy RenderTexturePool is a separate M3 concern.

## Architecture Constraints

- Each acquisition has a FrameTicket: valid frame ID (0 is valid), slot index and nonzero per-slot epoch. Frame IDs are strictly increasing per manager; GraphicsContext admission reconciles standalone manager epochs with its generator.
- NewFrame never samples the global CPU fence. Reuse requires the exact target generation to have sealed resources and CPU completion, plus its actual terminal submitted fence to have completed on the GPU. Zero and UINT64_MAX are not successful fence evidence.
- GPU fence completion is queried; no background polling thread is added. A failed generation stays pinned until existing runtime/device teardown.
- Main owns active/previous metadata and all pool mutation. Worker completion/failure writes only the matching slot state under the slot mutex. No backend access to a mutable current slot determines completion ownership.

## Baseline

Before M2, NewFrame sampled GetFenceValueCPU for the previous active slot and moved global pending RG returns into that slot. FrameCleanup ran stale RG pool cleanup on Worker. Upload authorization was a global open flag, and inactive-slot fence comparison missed CPU-pending slots.

## Target Outcome

One exact ticket governs allocation, upload close, immutable resource seal, terminal sequence/fence publication and eventual reuse. Normal and standalone consumers use the same manager lifecycle, with actual terminal completion wired by GraphicsContext/Worker/DX12 owners.

## Relevant Files / Ownership Inventory

| Storage or operation | Owner and lifetime | M2 boundary |
|---|---|---|
| FrameResourceManager allocator array | Main allocation or explicitly ticketed joined frontend job; pages live to slot reuse | Reset only after matching CPU completion and real GPU fence |
| RenderPipeline FrameResource array | Main, indexed by acquired ticket slot | Root binds complete context including epoch after NewFrame; no backend current-slot inference |
| Frame upload buffers/pages | Manager, one existing wrapper per slot | Explicit ticket authorizes foreign frontend jobs; no-ticket calls require manager owner |
| ConstBufferPool reset | Existing Main pool and per-slot mapped storage | ResetFrameSlot only after the same validated reuse gate |
| RG/pool texture and buffer leases | Main allocation; a reusable manager-wide live-lease vector retains caller-held handles across slot wraps | Free requires a live handle and current producing ticket; return enters that release ticket list and becomes available only after its CPU/GPU gate |
| Imported/persistent graph resources | Existing explicit external owners; they bypass transient manager allocation | No new implicit pool ownership; callers may hold pool handles across frames, then return while a release ticket is producing |
| CommandBuffer/Material snapshots | Frontend recording owner; command-owned standalone allocator handled by upload/snapshot owner | Standalone no-frame work cannot extend a completed slot's CPU allocator lifetime |
| GPUBuffer uploads outside frontend window | Existing persistent/versioned upload ownership | Foreign no-ticket callers observe closed/unavailable frontend authorization and use persistent upload |
| UI/Gizmo per-slot geometry | Existing frontend/recording snapshot owner | Slot reset gate supplies reuse safety; arbitrary current-slot backend writes remain forbidden |
| Descriptor/native resource versions | Existing command/group/native owners and queue callbacks | Root attaches actual terminal callback; no descriptor lifetime is inferred from this manager's CPU completion |
| Legacy RenderTexturePool | Separate facade and existing delayed-fence logic | Deferred to M3; do not confuse with these RG pools |

## Milestones / Current Milestone

M2 implementation only. M3 remains locked until root accepts every M2 gate.

## Progress

- Added RenderFrameTicket.h and FrameSlotState snapshots; RenderFrameContext carries slot epoch.
- Added explicit close/seal/completion/failure APIs and matching generation validation.
- Replaced previous-global-fence inference with target-ticket CPU wait and exact GPU wait, with generation revalidation after unlock.
- Track live pool leases independently of slot reuse. Acquisition tickets are diagnostic; Free records the current release ticket, whose terminal covers all last consumers before return. Lists stop changing at seal, while unreturned handles remain unavailable to the pool across any number of frames.
- Moved stale RG cleanup to Main NewFrame at the existing1000-frame cadence; Worker FrameCleanup only requests maintenance.
- Added reset proof trace containing new frame/slot/epoch, prior frame/epoch/CPU completion, exact submitted fence and verified GPU completion value.
- Statistics snapshot slot metadata and returned handles before inspecting allocator, resource sizes or upload buffers. CapturePoolStats requires frontend owner; it is not advertised as an arbitrary-thread pool query.

## Decision Log

- CPU-pending target slots wait on slot_cv with the slot mutex released. A never-sealed target generation rejects rather than waiting forever for a completion that cannot legitimately arrive. Failed target reuse rejects immediately.
- Duplicate successful completion throws without modifying the completed slot. Invalid fence/terminal data for a matching pending generation marks it failed and wakes waiters. A stale/wrong publication throws; a stale failure callback is ignored so it cannot poison a newer generation.
- FailFrameResources is noexcept and idempotent, and ordinary failure after successful CPU completion is ignored. A GPU-wait/device-removal failure during reuse separately pins that matching completed generation.
- Close is idempotent for a matching already closed, failed or completed ticket, supporting Stop/shutdown without admitting another frame. Seal is exactly once and requires upload close; it freezes already returned lists without forcing callers to release external live pool handles.
- FreeTexture/FreeBuffer may finish lease metadata during the defined upload-closed/unsealed phase; allocations and mapped upload admission are already forbidden. No returns append after seal.
- Existing vector capacity is reused for lease bookkeeping; there is no per-draw map allocation or new global singleton. Caller-owned live handles are not cleared on slot reuse. A release ticket, not the allocation ticket, authorizes eventual GPU-safe return; callers must end all future uses before Free.

## Lock Order

1. Worker protocol lock must be released before manager completion/failure entry. Root owns this integration.
2. Slot mutex protects tickets, state, completion publication, upload-allocation admission counters and lease list metadata only. No GPU wait, native resource creation, pool callback, allocator reset or GetSize runs under it.
3. NewFrame snapshots and waits for CPU completion with condition_variable releasing the slot mutex; it waits the exact GPU fence entirely unlocked, then validates generation again. Resource return/reset calls run unlocked on Main before publishing the next occupied ticket.
4. Explicit upload allocation increments a ticket-specific admission counter under the slot mutex, releases it, then takes the existing upload mutex. Upload-buffer creation/allocation does not hold the slot mutex. The upload lock is destroyed before the guard reacquires slot mutex to retire its allocation admission.
5. Close rejects allocation calls still executing. This counter is not a substitute for joining jobs: caller-owned memcpy after allocation and every frontend job must still finish before root closes uploads/seals the frame.
6. Pool statistics require Main. They copy metadata under slot lock, release it, then inspect allocator locks, upload lock and resource metadata separately. Main-only pool mutation prevents retired-handle/vector races.

## Standalone Completion Contract

A real standalone NewFrame allocation epoch may exist without explicit Worker Begin. Root captures TryCaptureActiveProducingTicket before closing/sealing its terminal; it returns invalid for no slot, failed, sealed or already CPU-complete generations. Upload-closed but unsealed is still capturable. Root carries the ticket in the actual terminal command/group completion record, publishes a real callback fence, and calls PublishFrameCompletion only after native processing, job/owner cleanup and ReadScope exit. A later terminal with no new slot epoch must not recomplete an older ticket. No fake global fence or automatic NewFrame is added for shutdown.

Old tests that called NewFrame repeatedly without any terminal are no longer allowed to wrap an unsealed slot. Test owners must complete real standalone terminals or explicitly prove a separate never-submitted cancellation path; this implementation conservatively pins failure.

## Surprises & Discoveries

- Material/CommandBuffer standalone draws previously borrowed an old frame allocator even after its completion. Persistent GPU upload alone does not protect those CPU entries; the scoped snapshot owner adds a command-owned standalone allocator.
- CPU completion can precede GPU completion. Active index alone cannot determine cached versus pending memory; state/fence queries now include CPU-pending and failed generations.
- RG EndFrame returns all existing allocated transient nodes; normal renderer calls it before frontend terminal. A legacy test ordering EndFrame after terminal seal must be corrected rather than silently mutating a sealed return list.

## Validation

Source and diff review only in this subtask. No build, native runtime, GPU capture or1000-frame gate has been run by this owner. Root/test owner provides delayed CPU/GPU, wrong-ticket, duplicate completion, failure/stop and wrap evidence before M2 can pass.

## Known Follow-ups

M3 owns legacy RT pool delayed retirement and remaining shared Renderer/registry state. Existing caller-held pool handles may span multiple frames. The caller must stop every future use before returning the handle in an active release ticket; otherwise that terminal cannot cover later consumers. Worker/GraphicsContext/DX12 integration and standalone test migrations are separate owners' changes.

## Outcomes

Manager implementation ready for combined build and validation; no M2 acceptance claimed.

## Resume Protocol

Read README.md, progress.md and m2-frame-slot-fence.md; inspect this audit and current diff. Verify terminal callbacks and CPU completion are wired to the same ticket. Fix current milestone failures before any M3 work; retain CPU capacity1.

## Pool lease identity review

Pool resource pointer/key identity can repeat after a completed return/re-lease. FrameResourceManager therefore adds a nonzero per-manager lease ID
when registering either kind of handle; return compares pointer, key and lease ID before changing any live/retired list. PoolResourceHandle keeps this
metadata at the end, preserving old aggregate field order. The underlying generic pool's allocation/return policy is unchanged. BUF-10 checks a stale
copy only after actual pointer/registry identity reuse, then returns the valid replacement lease. This regression still requires the combined native run.
