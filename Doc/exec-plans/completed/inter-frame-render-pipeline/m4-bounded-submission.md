# M4 — Bounded Multi-frame Submission Protocol

Status: PASSED · Prerequisite: M3 PASSED · Production CPU submission capacity = 1

## Purpose / Scope

将 GpuCommandWorker 的单活动帧状态扩展为有界帧队列，允许多个已准入帧存在，但后端仍只消费队首帧。复用现有 `_ingress_queue`、`PumpFrame`、RecordingBatch、JobSystem、queue state tracker；此阶段生产配置仍为 1，确保行为等价。容量 2 只在隔离协议测试中使用；真实渲染开启在 M5。

## Baseline / Relevant Files

- `Engine/{Inc,Src}/Render/GpuCommandWorker.*`: WakeState, CommandGroup, RecordingBatch, Push, BeginFrame, SealFrame, WaitForFrame, CompleteFrame, Pause/Resume, PumpFrame, RunAsync, RunSync, FlushPending, Start/Stop, DrainIngressQueue, telemetry.
- `Engine/{Inc,Src}/Render/GraphicsContext.*`: submit, Begin/Seal/Wait/IsSubmissionFrame*, PauseSubmission, OnWorkerBegin/End/Abort, sync dispatch.
- `Engine/{Inc,Src}/Framework/Common/Application.*`: mode toggle, WaitForRender, WaitForPendingRenderFrame, WaitForMain, NotifyRender/NotifyMain, RenderUIOnly, PresentFrame, EndFrame, CleanupSubmittedRenderFrame.
- `Engine/{Inc,Src}/Render/RenderPipeline.*`, `FrameResource.*`, `RenderingStates.*`, `Engine/Inc/Render/GfxCommand.h`, M1–M3 completed designs and progress evidence.

Current Worker global frame state couples `_frame_active`, `_frame_id`, `_frame_generation`, `_terminal_sequence`, `_sealed`, `_terminal_completed`, `_waiting_for_seal`. Queue already stops pulling at terminal. Current Push permits resource-only Prelude after terminal; Application `_after_update_delegate` may produce it before Seal. Preserve the exact ordering and avoid deadlock on that path.

## Design

### 1. Separate producer and consumer ownership

Use stable bounded frame records (fixed capacity 2 or small deque with stable lifetime); do not reuse a record until completion published and no jobs/callback refer to it. Queue of indices or records in admitted order. No per-frame second command queue, no new worker thread, no per-draw allocation. Example semantic fields (reuse M2 ticket):

```cpp
struct SubmissionFrame
{
    FrameTicket _ticket;
    u64 _first_sequence = 0u;
    u64 _terminal_sequence = 0u;
    u32 _outstanding_groups = 0u;
    bool _sealed = false;
    bool _consuming = false;
    // M2 completion record and per-frame telemetry live here or in existing bounded storage.
};
```

- Main has at most one producing frame reference; after terminal queued, no further normal groups for it; after Seal, producer cleared. Worker consumes oldest admitted frame, even while producing (streaming). Queue head stays until CPU completion. Frame record containing M2 completion and fences not reused early.
- `WakeState` retains mutex/CV, `_ingress_queue`, global next sequence, stop/failure/epoch, pause request/cutoff, global group credit totals and stable frame records. Remove single global fields or confine them explicitly to current consumer (no producer writes). `completed_frame_id`/generation watermark is only for successful ordered completions; preserve abort/error outcomes and worker epoch; do not infer completion of arbitrary skipped ID.
- Every admitted CommandGroup has immutable frame identity (or explicit Prelude/standalone type until bound). RecordingBatch stores its frame identity. Capture per-frame submission index increments within consumed frame; never reset N telemetry from Begin N+1.
- No RecordingBatch crosses frame boundary. Per-frame sequence range contiguous with its adopted Prelude; global sequence remains strictly increasing and used for prefix ordering. If frame has no ordinary commands, terminal still required. Frame terminal is final group of that frame; groups after it cannot be admitted to it.

### 2. Submission API contract

Replace ambiguous open/sealed/wait APIs with explicit semantics; temporary forwarding wrappers only during migration. Suggested contract (names not mandate to duplicate APIs):

```cpp
void WaitForFrameCredit();
void BeginSubmissionFrame(const FrameTicket &ticket);
void SealSubmissionFrame(const FrameTicket &ticket);
void WaitForSubmissionFrame(u64 frame_id);
void DrainSubmissionFrames();
bool HasProducingFrame() const;
bool HasOutstandingFrames() const;
```

- Admission (`WaitForFrameCredit` + reserve slot + Begin) performed by one Main owner. Acquire CPU credit before slot preparation so setup/resource allocation cannot grow unbounded. Credit reservation must release on failure/skip before admission, and not permit consumption of uninitialized frame. Do not hold worker mutex while acquiring slot/GPU fence, initializing frame resources, or callbacks. If implementation uses reservation token internally, keep it minimal and validate cancel path.
- `Begin` accepts unique ticket and available credit, no current producing frame; adopts resource-only Prelude in global order, initializes record, wakes CV. Do not mark producer active only after commands have been admitted without ownership. Resource setup commands before Begin are validated Prelude; frame-dependent work after Begin. `Seal(ticket)` requires exact producer, one terminal, resource upload phase already closed and frontend lists immutable; publishes final seal timestamp and clears producer. Worker waits for this *specific frame's* seal before consuming its terminal; no dependency on a later frame seal.
- `WaitForSubmissionFrame(id)` waits exact previously admitted frame CPU outcome. Immediate return for already successful completion. Invalid/future ID rejected (not indefinite wait), failed/stopped frame throws/returns explicit failure, never treated as success. Use id/epoch or successful watermark plus known admission/abort status. Wait predicate includes stop/failure and wakes all.
- `DrainSubmissionFrames()` captures finite target set/watermark of admitted frames, waits them to CPU complete, does not GPU idle and does not implicitly seal current frame. Only legal if all target frames sealed; request from unsealed producer must be deferred or use prefix API with limited guarantee. Main cannot wait for its own unsealed frame to complete. Stop path separate abort semantics.
- `HasProducingFrame` answers Main ownership, `HasOutstandingFrames` any admitted/incomplete, `IsProducingFrameSealed` replace with explicit per-ticket state/terminal queued if needed, no single ambiguous `IsSubmissionFrameOpen` means both. Inventory all callers (Application, DX12 immediate EndFrame, resize, mode, Scene etc.) and migrate by intended question. Remove obsolete `_render_finished`/pending boolean paths for explicit protocol once callers migrated; preserve compatibility startup/bootstrap only where actually needed, document it. Do not use flags to count two completions.

### 3. Prelude protocol (must preserve ordering)

Choose **one global ordered ingress with an unbound next-frame resource-only suffix**. No extra unbounded next frame queue. Keep existing pre-frame bootstrap/implicit resource execution behavior explicitly separate from regular rendering.

| State at Push | Allowed owner/group | Association |
| --- | --- | --- |
| No admitted producer / before Begin | resource-only legal Prelude | unbound suffix for next admitted frame |
| Producing, before terminal | normal render/resource commands with valid frame scope | current producer |
| Terminal queued, before/after Seal | resource-only next-frame Prelude (incl. after_update delegate) | unbound suffix |
| Active producer wants second terminal / Draw/RG after terminal | reject | none |
| Outside explicit frame protocol (startup/shutdown/standalone immediate) | existing approved resource-only path | standalone ordered prefix, no fake render ID |

- Define allowlist based on actual command kinds, including resource upload/create/release required by existing paths. Existing Draw/RG/end checks are minimum; explicitly reject frame-dependent dispatch/copy/custom callbacks that need current frame/slot if they are not proven standalone. Audit async producers; do not auto-attach a late command of N to N+1 just because lock acquisition occurred later. Such commands need explicit ticket or resource-only contract. Preserve move-owned data and native descriptor tokens. No frontend slot upload allocation in unbound Prelude; use existing persistent/standalone owner paths.
- Assign unbound suffix to next frame atomically at Begin; preserve global sequence and adoption order. Worker pulls only head frame's admitted groups; stops at terminal or unbound suffix. A future producer's groups cannot be recorded ahead of current terminal. Resource-only Prelude can be flushed outside frames only via explicit owner safe path after prior admitted frames have completed; do not accidentally consume future render frame or create fake frame completion. Keep bootstrap and no-render/resource-only flush behavior tested.
- `_after_update_delegate` runs after terminal enqueue but before Seal. If it submits next Prelude, enqueue must not wait for that Prelude to be consumed, since Worker may be waiting for Seal. Maintain a separate bounded Prelude allowance (existing 4096) and nonblocking overflow error/defer behavior; never block Main waiting for its own unadmitted future Prelude. On next Begin, adopted Prelude consumes group's credit; if it exceeds ordinary high-watermark, allow Begin and progress to drain rather than require it empty first. Frame terminal admission remains possible even at capacity.
- Explicitly protect `_after_update_delegate` from destructive operations that assume all frames drained: defer operation until Seal and legal boundary; preserve order of required resource commands. No silent drop or reassignment.

### 4. Credits and backpressure

Keep four orthogonal bounds:

| Credit | Bound / purpose |
| --- | --- |
| CPU frame credit | M4 production 1; M5 2; acquired before frontend frame preparation, returned only after CPUComplete published |
| Ordinary CommandGroup credit | preserve existing high 256 / low 128 semantics; count outstanding groups through local ingress, accumulating, jobs, submitted-prefix-blocked batches |
| Prelude allowance | existing max 4096 resource-only pending suffix; no blocking on unbound work; bound and report separately |
| RecordingBatch | existing max 6; target cost 1024, max groups/batch 8, coalescing deadline 200us (no tuning in this task) |
| GPU slot | 3; CPUComplete + completed actual fence gate reuse |

Use per-frame ordinary group counts + global hard bound (<= frame_capacity * 256 + bounded adopted/unbound Prelude allowance + one terminal per admitted frame; adopted Prelude capacity counted separately until acknowledged; total Prelude outstanding incl. adopted remains bounded). No unbounded allowance growth across frames. Existing 256/128 behavior when one frame active and no exceptional Prelude. Main may wait ordinary group credit only if queue head/consumer can make progress without Main performing Seal/Pause/Resume. For active N+1 behind sealed N, Worker can consume N then N+1 before its Seal; allow progress; if head's terminal blocked on own Seal, ordinary current-frame producer cannot be trapped waiting for next Prelude. In synchronous / defer-until-seal / owner pause situations retain existing owner-prefix pump or explicit overflow/error, not a blocking CV that can never progress. Non-owner resource producers defer/retry under pressure as before. Terminal bypass reserved credits (one per frame) and Seal always possible.

Count groups acknowledged exactly once using existing global sequences; retire per-frame/Prelude count when submitted/canceled, not merely popped from ingress. Keep telemetry for wait reason and depth. Validate no lost wakeups: changes to predicates under mutex, notify on enqueue, seal, completion, acknowledge, resume, failure/stop; waits predicate not notification counts.

### 5. Reuse PumpFrame and ordered submit

`RunAsync` becomes consumer of head frame, waiting on Worker CV for admitted work/pause/stop, not `Application::WaitForMain` single boolean. Capture stable frame record/ID before unlocking; do not read latest producer fields in jobs. Startup implicit path only if required by actual callers; normal frames always explicit.

```text
while not stop:
    wait for admissible head / pause / standalone prefix / stop
    select oldest admitted frame (one consumer)
    OnWorkerBeginFrame(head.id) once
    enter existing Registry ReadScope and PumpFrame(head, ...)
      pull groups belonging to head only
      record/dispatch batches with existing coalescing and boundary logic
      submit legal ready prefix in global sequence order
      if head terminal encountered: wait head.sealed, flush all previous jobs/submits
      execute actual terminal; obtain M2 final fence
    leave ReadScope and ensure CPU cleanup/owners complete
    if terminal success: publish completion (M2), pop head, return credit, notify
    if paused: acknowledge prefix after reader/job/pump release, resume same head later
    if failure: propagate and cancel/drain safely, no successful completion fabrication
```

- `PumpFrame` parameterize consuming ticket/record, `through_sequence`, stop epoch. Local-ingress pull checks head association; retain existing `local_saw_terminal` guard. Preserve batch collection/deadline and sequential boundary execution. No changes to GPU state tracker or queue order.
- Worker `OnWorkerBegin/EndFrame` takes consumed ticket; exactly once per frame, not each resume/prefix pump. `EndFrame` resets only consumer-local stats, finalizes capture targeting that frame. `RenderingStates::TakeFrontendData` taken from producer at terminal, backend final snapshot by consumer; no global telemetry reset from Begin N+1. `_frame_first_enqueue_ns` and seal timestamp per frame record, record/submit/end times per consumer; keep aggregate global queue depth diagnostic distinct. Avoid `Ref`/mutex cost per draw solely to read frame ID; copy scalar to job.
- `RunSync` uses same Pump, capacity=1, owner executes sealed frame or explicit prefix. No separate submission algorithm. Deferred-until-seal diagnostic (`AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL`) remains capacity=1 initially; do not use it as new crossframe mode.
- Completion order: actual terminal submit -> terminal execution (Present and relevant cleanup) -> release all job/command readers/owners -> M2 PublishFrameCompletion -> update completed watermark/pop queue/return CPU credit -> notify. No `NotifyMain` before metadata visible. If Registry retirement happens independently it still must follow M3 gate.

### 6. Pause, prefix drain, immediate and destructive operations

Distinguish three wait domains:

| API semantic | What caller can assume |
| --- | --- |
| `WaitForSubmissionFrame(id)` | that admitted sealed frame CPUComplete; no GPU guarantee |
| `DrainSubmissionFrames()` | all captured admitted sealed frames CPUComplete; not future Prelude or GPU idle |
| `FlushPendingCommands` / `ScopedSubmissionPause` | all commands through fixed allowed sequence submitted, all relevant recording jobs/readers released; producer may remain open; no terminal/slot completion guarantee for incomplete producer |

Pause algorithm (reuse existing nested scope/pump mutex):

1. Main captures fixed `_next_sequence - 1` cutoff, under protocol mutex, blocks/defer new non-owner admissions per current contract. If current producer terminal queued but not sealed, clamp to before that terminal; unbound Prelude beyond it cannot be drained before its predecessor's Seal. If operation requires beyond clamp, defer to boundary or explicit error, not pretend flushed. If older frames sealed and in queue, include their terminal in prefix and publish their normal completions while draining.
2. Worker drains admitted prefix in order, completes older sealed frames, stops at cutoff without auto-sealing current frame. Joins all relevant recording jobs and exits registry ReadScope and pump mutex before setting pause ack. Do not wait under locks needed by job, queue, callback. Nested pause on owner increments depth, does not advance cutoff implicitly.
3. While paused owner may record approved native immediate operation under existing ownership contract. New deferred queued commands remain ordered after cutoff and not secretly executed; do not introduce reorder relative to immediate operation. Verify current `FlushPendingCommands`, `ExecuteCommandBufferImmediate`, `ProcessPendingShaderUpdates`, native creation/copy semantics; if they need all queued work first, explicitly drain safe prefix before immediate, and reject/defer after-terminal future suffix. Resource-only standalone flush with no active frame drains prior sealed frames then allowed suffix. Do not infer GPU idle.
4. Resume wakes Worker; if head partially processed, preserve its sequence, telemetry and begin state. If head completed while pause, start next head only after resume. New queue admissions do not invalidate fixed cutoff. For synchronous mode owner pumps same ordered prefix; no async waits on itself.

`WaitForPendingRenderFrame` existing early return on unsealed frame is NOT a safe destruction guarantee. Migrate each callsite to exact prior admitted ID wait, safe prefix, full sealed drain, or defer destructive operation. `Scene`, ResourceMgr, AssetLoader, Automation, Surfel inspector are known callsites. Do not change behavior by globally replacing it with GPU wait.

### 7. Stop / abort / mode switch

- Requested mode switch while producer open -> defer until after Seal; drain all admitted sealed frames (not just newest shared boolean); then stop/restart or adjust frame credit at safe boundary. SingleThread capacity=1, preserve old config. Keep monotonic frame ID, new worker epoch for wait cancellation, reset per-consumer/pause/telemetry flags without losing pending legal Prelude. Explicitly define whether prelude is retained/adopted or safely standalone-flushed; never silent drop during normal switch.
- Normal shutdown: reject new producers, seal already-valid terminal or explicitly abort unsealed frame; join jobs/worker, drain submitted owners to known fence via existing shutdown; don't wait for Main to Seal after Main exits. Canceled unsubmitted groups release owners once. Partial submitted slots retained per M2; no fake success. Propagate failure to Main and wake all frame/slot/group/pause waiters, including owner blocked by backpressure.
- Device lost / failed terminal / callback exception: sticky failure, cancel remaining groups, no later frame completion success; preserve actual submission fences and native owners until safe teardown. Avoid clearing failure on arbitrary Begin. Exception-safe RAII release without destroying under protocol lock; test `Stop` during open frame, sealed backlog, paused worker and mode restart.

## Implementation Steps

1. Convert WakeState to bounded frame records and explicit producer/consumer/credit APIs. Keep production capacity=1; add exact frame waits and stop/failure predicates.
2. Introduce group association/Prelude binding and bounded credits. Route normal and UI-only paths. Keep terminal and Seal distinct. Add protocol tests independent of renderer using existing test facilities or minimal deterministic debug harness.
3. Parameterize PumpFrame and RunAsync/RunSync by stable consuming frame; remove obsolete single frame notification handshake from normal protocol; move telemetry and callback IDs.
4. Generalize pause/prefix/standalone immediate and destructive waits; audit all legacy IsOpen/Wait calls. Fix stop/abort/restart mode handling.
5. Run production capacity=1 parity tests; isolated mock/protocol tests with capacity=2 and controlled delays only (no enabling real two-frame rendering yet). Record queue state sequences and traces. Stop on deadlock/invariant violation.

## Validation / Acceptance Criteria

- [x] Production capacity=1 single-thread and streaming behavior matches M3: same legal submission order, same rendering output, before-Seal prefix still submits, no unnecessary GPU idle or delayed full-frame buffering.
- [x] Deterministic protocol test: Begin N -> groups -> terminal -> next Prelude before Seal -> Seal N -> Begin N+1 -> groups; consumer blocked/delayed on N; N+1 groups never recorded/submitted before N terminal; wait N succeeds before N+1 completes; exact credits bounded; no second terminal or stale ID.
- [x] Backpressure test at high/low watermark, full Prelude allowance, terminal bypass and Seal, async background rejection/defer, deferred-until-seal and sync prefix pump; no cyclic wait. Queue credit accounting zero after completion/cancel.
- [x] Pause with two admitted mock frames drains older sealed terminal, partial current prefix, leaves unsealed terminal untouched; nested pause/resume; immediate resource-only bootstrap/flush; illegal future prefix rejected; no premature slot completion or lost wakeup.
- [x] Stop/failure while waiting frame credit/group credit/pause/terminal; all waiters awaken with correct result, jobs joined, no fake fence, no stale completed watermark after restart. Runtime normal mode switch with capacity=1 preserves Prelude and frame identity.
- [x] Per-frame trace/telemetry independent; group submission indices reset for each consumed frame, captures target correct frame. No remaining ambiguous global open/sealed wait use on normal path. Build/smoke and DX12 debug validation pass; production cap=1 confirmed. M5 locked until PASSED.

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

Use progress.md; include protocol state diagram if implementation differs, exact test traces, lock order and callsite mapping. Do not enable actual multi-frame rendering before gates.


Implementation interfaces/ownership are recorded in m4-protocol-contract.md. Completed build/runtime evidence is indexed in m4-validation.md; real capacity2 remains M5.
