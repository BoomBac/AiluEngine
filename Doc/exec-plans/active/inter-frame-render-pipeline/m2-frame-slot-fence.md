# M2 — FrameSlot & Fence Ownership

Status: PASSED (2026-12-07; M2-FINAL-ANALYSIS.json and progress.md) · Prerequisite: M1 PASSED · CPU submission capacity = 1

## Purpose / Scope

移除 `NewFrame()` 对上一帧已全部提交的隐式假设；把实际 GPU fence 与资源 slot 的占用代次绑定。FrameResourceManager、RenderPipeline per-slot FrameResource、upload、constant buffer、RG transient frees 统一遵循明确的占用/封口/完成/复用协议。仍保留旧帧级 CPU wait。M3 处理 legacy RenderTexturePool 与跨模块共享状态。

## Baseline / Relevant Files

- `Engine/{Inc,Src}/Render/FrameResource.*`, `FrameAllocator.*`, `Buffer.*` (`ConstBufferPool::ResetFrameSlot` / frame upload path), `Material.cpp`, `CommandBuffer.cpp`, `RenderPipeline.*`, `Renderer.*`。
- `Engine/{Inc,Src}/Render/GpuCommandWorker.*`, `GraphicsContext.*`, `Engine/Inc/Render/GfxCommand.h`。
- `Engine/Src/RHI/DX12/D3DContext.cpp`: `PresentFrameImpl`, `EndFrame`, `ProcessGpuCommand` terminal branches, `PresentImpl`, `EndFrameImpl`, `ExecuteRHICommandBuffer`；`D3DQueue.cpp`: `Submit`, `RunPostSubmitCallbacks`；`D3DCommandBuffer.cpp`/header, `DescriptorManager.cpp`。
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`, `ResourcePool.cpp`, `UI/UIRenderer.cpp`, `Render/Gizmo.cpp`, `Framework/Common/MemoryDebugService.cpp`。

Current slot count is `RenderConstants::kFrameCount + 1 = 3`. RG frees currently accumulate in global `_pending_texture_frees`/`_pending_buffer_frees`, transferred into previous slot during next `NewFrame`. Terminal submit happens inside ProcessGpuCommand. There is a second outer Execute call in Worker boundary path; do not derive the fence from it.

## Design

### 1. Frame ticket and slot record

Use a small value ticket shared by frontend context, worker frame record and completion. Prefer embedding in M1 types instead of redundant FrameContext copies.

```cpp
struct FrameTicket
{
    u64 _frame_id = 0u;
    u32 _slot_index = 0u;
    u64 _slot_epoch = 0u;
};
struct FrameCompletion
{
    FrameTicket _ticket;
    u64 _terminal_sequence = 0u;
    u64 _submitted_fence = 0u;
};
```

Slot epoch increments on each acquisition (can use globally unique frame ID if it is provably never reused; still validate index + identity). Use existing arrays, or consolidate slot metadata into one fixed-size record; do not allocate new allocator/upload buffer each frame.

```text
Available -> Producing -> UploadClosed / TerminalQueued -> Sealed
          -> CPUComplete(final_fence) -> GPUComplete -> Available (on reuse)
```

`Consuming` overlaps Producing/Sealed; no enum that forces consumption to happen only after Seal. CPU completion and fence publication are separate from a GPU-completed test. `GPUComplete` can be computed on query/reuse, not polled by extra thread. Failure/aborted slot has explicit state; never pretend CPU/GPU complete.

### 2. Acquire / close / complete

Suggested contract names, adapt to existing interfaces:

```cpp
FrameTicket AcquireFrameSlot(u64 frame_id);
void CloseFrontendUploadPhase(const FrameTicket &ticket);
void SealFrameResources(const FrameTicket &ticket);
void PublishFrameCompletion(const FrameCompletion &completion);
```

- Main keeps round-robin `active_slot` and `previous_slot` as frontend-only metadata. Before acquire, verify target previous generation CPU completed. If not, wait specific ticket (M4 generalized); after completion wait exact GPU fence if required. Do not hold slot lock across waits. Acquire after wait only if slot generation still matches; reset existing `FrameAllocator`, frame upload, constant buffer pool and slot-owned deferred lists exactly once.
- `RenderPipeline::_frame_res[slot]` follows same ticket; initialize index once. Preserve prev-slot logic only for frontend reading validated immutable prior CPU metadata; no use as authority for GPU safety. Do not change slot count.
- `AllocFrameUpload`, `GetActiveFrameAllocator` and `GetActiveFrameSlot` are frontend-owner or explicitly bound to ticket; Mapped upload bytes allocated during frontend window only. All frontend jobs must join before close; reject late allocation on a closed slot. Backend uploads use existing recording-owned/persistent allocation facilities, not active frontend slot. `IsFrontendUploadPhaseOpen()` alone is not authorization for arbitrary thread to allocate: verify caller ownership/explicit ticket in `GPUBuffer::SetData`/material/command paths.
- `CloseFrontendUploadPhase` at existing `PresentFrameImpl`/`EndFrame` before terminal admission. `SealFrameResources` finalizes all CPU metadata and lists before Worker sees Seal. Calls after terminal must route to legal next-frame Prelude persistent upload path, never append to sealed slot.
- Main and Worker write distinct metadata or use existing slot mutex; publish completion with release/acquire or under mutex. Wait predicate includes matching generation and valid outcome. No writes to another active slot on backend completion. A generation mismatch is fatal invariant violation; no silently overwriting a slot.

### 3. Actual terminal Fence: required implementation

Use existing RHI PostSubmitCallback on the **actual terminal native command list before** `PresentImpl`/`EndFrameImpl` submits it; or equivalent return path proven to return actual queue fence. Do not read `gfx.GetFenceValueCPU()` on next NewFrame, from frontend mid-frame, or sample latest queue fence after unrelated submissions.

Implementation shape:

1. At terminal enqueue capture ticket and terminal completion record owned by that command/worker frame (bounded lifetime; no stack-reference callback). Attach to `CommandPresent` or `CommandEndFrame` and `SubmitParams` using existing payload mechanisms. No generic RHI resource system redesign.
2. `ProcessGpuCommand` terminal branch installs callback beside current `_resource_releases` retirement callback; actual `D3DQueue::Submit` calls `RunPostSubmitCallbacks(submitted_fence)` after `MarkSubmitted/Finalize`. Store that queue's known fence in record, validate nonzero and not device-removal sentinel; callback is one-shot. Post-submit code must not publish CPU Complete yet.
3. Existing `PumpFrame` executes boundary after previous groups/batches submitted; terminal `PresentImpl`/`EndFrameImpl` executes internally, and outer `ExecuteRHICommandBuffer` may be no-op. Audit if any subsequent submission uses this slot. If so, track real maximum actual submission fence for that frame via explicit submit results/callbacks; no global counter inference. Confirm terminal fence covers all slot consumers by same-queue order. SwapChain MoveToNextFrame may signal a different fence; do not mix it with RHI queue timeline.
4. After terminal execution succeeds, all recording jobs joined, group/resource owners released and `ReadScope` exited, publish `FrameCompletion` to manager before notifying waiters/returning CPU frame credit. Hook at actual Worker completion (not early `OnWorkerEndFrame` while readers still active). Existing cleanup must complete before CPUComplete. Preserve present/offscreen paths and sync path. Record actual fence in frame diagnostics.
5. If callback missing, duplicate, wrong ticket, actual submit fails, device removed or callback throws: no CPU-success record and no reusable slot. Wake waiters with error; handle abort per existing shutdown. If any prefix submitted, keep its owners/slot pinned until known queue completion or existing device teardown. Do not clear memory on failed submission and do not assign a fake fence. Aborted never-submitted work can release after proof all CPU users are gone; conservatively retain until drain/shutdown in first version.

### 4. RG texture/buffer pool frees

- Replace global pending frees with lists keyed by ticket (existing retired arrays can be used directly). `RenderGraph` records resources into owning frame lease list. `FreeTexture/FreeBuffer` capture active ticket at frontend release; validate frame and avoid duplicate return. Backend-created/standalone resources must use actual native submit fence/owned lifetime, not guessed active slot.
- Main appends only while its frame is producing (including defined close phase); seal lists immutable. Return handles to `_texture_pool/_buffer_pool` only on owning slot GPU completion, on Main; preserve current conservative reuse behavior (no new aliasing scheme). For RG exported/imported/persistent resources respect existing ownership and last-use; do not return exported resource while another frame/owner can still use it.
- Move global stale-cleanup for these pools to Main safe maintenance after slot retirement rather than Worker `FrameCleanup` accessing mutable pool. Audit `THashableResourcePool` lock and lease key; do not call under protocol lock. M3 legacy RT cleanup separate.
- For `FrameAllocator`/command snapshots, raw storage lifetime extends to slot reuse. CommandGroup/RHI resource and descriptor owner retention continue until actual GPU fence; reset order must not clear storage before destructors of pending CPU objects.
- Audit D3D upload pages, `ConstBufferPool` per-slot data, descriptor preparation adoption, `FrameResource` scene/view buffers, UI drawer blocks and Gizmo geometry. Any CPU write to same mapped storage across frames must either be per-slot or be copied into recording-owned allocation. No blanket copying GPU-only history resources. Mark findings that require M3.

### 5. Memory statistics and diagnostic contract

`CapturePoolStats` must represent Producing, Sealed/in-flight CPU, submitted GPU-pending, reusable; old `slot != active_slot && fence > completed` misses CPU-pending slots. Use coherent metadata snapshot under lock, then inspect allocator/pool safely without nested locks across callbacks. Track per-slot frame ID/epoch/fence and wait reason. `0` or sentinel is not GPU success. Keep existing MemoryDebugService/automation output; add fields only as needed for validation.

## Implementation Steps

1. Inventory per-slot storage and pending list users; document owners and lock order. Add ticket state and explicit acquisition/reset (retain wait capacity 1).
2. Move fence source to actual terminal submit; wire CPUComplete after readers and cleanup for async and sync. Test terminal already-executed path and offscreen.
3. Move RG pending frees to ticket; ensure slot-specific cleanup and reset. Audit upload access, const buffer and descriptor retention.
4. Update memory/trace stats; inject controlled delayed backend completion / delayed GPU fence / abort in existing test infrastructure or debug harness. Do not add a production-only delay.
5. Build/run gates. Do not remove previous-frame wait yet.

## Validation / Acceptance Criteria

- [x] For >=1000 frames and multiple slot wraps, every reset has logged matching prior ticket CPUComplete and exact completed queue fence; no reset before either condition, no global CPU fence sampling at NewFrame.
- [x] Artificial backend delay (incl. final terminal not yet submitted) and GPU backlog demonstrate slot not reused; no deadlock holding lock during wait. Verify first frame and zero/invalid/no-submit states.
- [x] Present and offscreen terminal use actual callback fence even if outer Worker Execute is no-op; all preceding submits covered. Sync/async completion and error paths exercised.
- [x] Rapidly change per-draw material parameters, large upload data, UI/Gizmo, RG texture/buffer churn; no corrupted data, stale handle, D3D debug layer lifetime/barrier errors. RG resources returned only after owning fence. Memory plateaus after warm-up; no orphaned descriptor recording.
- [x] Failure/stop tests do not fabricate completion or reuse pinned submitted memory. Mode switch still works with capacity=1; slot generation increments.
- [x] Existing features/benchmark smoke pass and evidence saved; M3 unlocked by this acceptance. Evidence is scoped: errors0 does not mean warnings0; synthetic metadata tests are not causal terminal proof; no inter-frame/performance claim.

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

Use progress.md; include slot state transition sample, final-fence callback trace, lock order and remaining M3 audit findings. Keep capacity 1; no implicit wait removal.
