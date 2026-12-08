# M5 implementation contract

Status: IMPLEMENTED AND VALIDATED within m5-validation.md scopes. Baseline: accepted M4 source `033494b8`. This is the coordinated source contract, not M5 acceptance evidence.
Current Debug12/Release06 and scoped native/application/image/RT/SDK gates pass. Actual Debug/Release frontend/backend work intersections are measured.
All four optimized series plus a separate trace diagnostic pass; final interpretation and limits are in m5-performance.md. See progress.md for exact scopes and preserved failures.
Read [README.md](README.md), [progress.md](progress.md) and [m5-enable-cross-frame.md](m5-enable-cross-frame.md) for task scope and acceptance.

## Purpose / Scope / Non-goals

Enable opt-in capacity2 through the existing Main producer, single ordered Worker/Pump/Jobs and DIRECT queue, with three existing GPU-lifetime slots.
Provide exact CPU/GPU identity and real work-overlap evidence. Do not add a queue/thread/slot, change default to on, broaden shader/rendering features,
or substitute admitted records, GPU overlap, forced delays or removed waits for actual frontend/backend work overlap. No Tracy toolchain is authorized.

## Architecture constraints / Baseline / Target outcome

M1–M4 identity, immutable ownership, exact ticket/epoch/fence, bounded credits, strict Prelude and cancellation rules remain binding. CPU-complete
publication happens after jobs/readers/pump scopes and M2 slot publication; executed sequences are distinct from canceled acknowledgments.
Real cap2 rendering, exact ticket/fence lifetimes and scoped native overlap are validated in M5; this contract does not substitute for evidence.
M5 targets matched same-binary performance/memory/latency evidence. The final optimized matrix and offline interpretation pass; default remains false.

## Runtime mode contract

- Add reflected Render property `EngineConfig::_enable_inter_frame_streaming = false`; reload resets it to false before deserializing so an old JSON
  without the field cannot retain a prior opt-in. Normal AiluHeadTool/build regenerates metadata; do not edit generated files manually.
- Existing `isMultiThreadRender` controls Worker enablement. MT=false means capacity1; MT=true uses capacity1/2 according to the inter-frame request.
  Graphics Jobs remains independent. UI-only honors explicit MT config; CPU-only stays synchronous with no graphics admission.
- `Application::RequestInterFrameStreaming` uses the existing queued Main config boundary. Its callback only records requested/pending mode; actual
  apply runs after Seal and after leaving the config pause. `SetInterFrameStreaming` is the direct Main boundary API and defers an open producer.
  Same-MT calls still apply requested-capacity changes. Start/capacity failure Stop/joins and reports the original failure instead of silently downgrading.
- `GraphicsContext::SetSubmissionFrameCapacity` records requested capacity. `RequestedSubmissionFrameCapacity` and `CaptureSubmissionModeState`
  are Main-only; the POD contains requested/effective capacity, serialization reason, cumulative capacity-transition count/drain nanoseconds and
  separate cumulative special-drain count/nanoseconds. These diagnostic totals do not themselves prove a blocking wait.
  Stop resets context request/effective capacity to1; the persistent config bit remains available for later explicit MT enablement.
- Common `ReserveSubmissionFrame` applies policy before creating the producer. Effective reason precedence is SingleThread, FrameDebugger,
  BackendCapture, then None. Only a changed effective target drains the finite admitted set and legal prefix. An unchanged ordinary target adds no drain.
  Requested2 is explicitly invalid without a running async Worker or with cached defer-until-Seal diagnostics, even during a capture override to1.
- Worker capacity transition requires unpaused Main, no producer/reservation and no admitted records. Capture cutoff and `pause_requested` are set
  under the same protocol lock, blocking foreign admission. Reuse the existing prefix driver/ack; change capacity only with no consumer and empty
  ingress while paused, then Resume. Do not reopen admission between flush and capacity mutation. Previously paused callers still reject.
- Main logic frame count is `atomic<u64>` with explicit relaxed observations/increments; this is an observation domain, not a resource-lifetime fence.

## Capture compatibility contract

- FrameDebugger `RequestCapture` requires the Main owner (frontend owner when a GraphicsContext exists); existing native tests request on Main.
  This prevents a foreign request racing the pre-admission compatibility decision and session creation. `NeedsSerializedSubmission` is pure-atomic:
  request/cancel, Armed, Capturing or Finalizing requires effective1. Idle/Ready can
  restore the requested target on a later admission. Keeping LatestCapture does not force serialization. Scene and UI-only call actual BeginFrame
  after Reserve with its exact source ID, retaining the conditional writer-drain boundary.
- Native backend exposes a compatibility latch and serialization-ready handshake. Main records requested kind/options and a native window handle;
  it does not inspect mutable SDK capture state. A request made inside a cap2 producer remains pending and cannot start the SDK.
- The next pre-admission drains old sealed records, switches actual capacity to1 and publishes ready. An idle cap2 direct request prepares this
  boundary synchronously; current cap1 can be ready immediately. Only the ordered native consumer starts PIX/RenderDoc after ready.
- The latch covers request, explicit native Begin, active capture and actual end/failure. Do not infer compatibility from a pending/active OR with a
  false transition gap. Only actual end or failed start releases the latch; then requested2 may restore at the next legal admission.
  Neither inactive capture polling nor ordinary frames add a CPU drain/GPU idle. Capture SDK overhead is a separate scoped compatibility cost.

- RenderDoc uses existing API StartFrameCapture on the ordered consumer, then verifies IsFrameCapturing. Normal Present and offscreen EndFrame
  explicitly EndFrameCapture before the existing completed-file/UI path. No next-frame TriggerCapture is queued. Failed start/end is logged and
  cannot be accepted as native capture success. The existing queried API is1.1.2; Start/End are available there.
- Worker failure unwinds/joins recording jobs before OnWorkerAbortFrame; Main Stop joins the consumer before invoking that hook again. Cleanup
  atomically claims native-active state once, clears pending/triggered/ready/window/required admission state and never opens Replay UI. Active PIX
  uses PIXEndCapture(false); RenderDoc abort uses DiscardFrameCapture only when actual GetAPIVersion is at least1.4 and the function is available,
  otherwise EndFrameCapture. Failed SDK return values explicitly leave cancellation unestablished; local flag reset is not SDK success evidence.

## CPU telemetry and export contract

`SubmissionFrameTelemetry` travels with the exact source frame and includes logic ID/begin, frontend begin/end, Worker begin/CPU-complete,
terminal return, frame/group credit waits, slot CPU/GPU waits, slot/epoch/final fence, requested/effective capacity and reason, peak CPU occupied,
terminal kind and cumulative special-drain count/nanoseconds (independent of capacity-transition totals). Use differences for an interval; do not sum
these cumulative values across frame rows. CPU time uses the shared `steady_clock` nanosecond domain across Main, Worker and record jobs.
Logic overlap is separate from frame-specific frontend work; input/logic-to-terminal return is a latency proxy, not motion-to-photon.

`RenderingStates::ConfigureSubmissionCapture` is Main/quiescent and preallocates bounded completion, trace and GPU result rings. Native publication
copies POD records; overflow is explicit invalid evidence, never silently dropped. Reset does not append completion history; publish only after true
CPU completion/M2 publication. Disabled capture preserves pending records/status and introduces no capture-ring work on ordinary frames.

`SubmissionTraceEvent` carries source/target ID, fence, clock interval, OS thread ID, phase and reason. Phases cover frontend setup/views/graph/UI,
Worker recording/submission/terminal and the separate wait/drain categories. Semantic trace collection is opt-in and bounded; native/Chrome timeline
and existing VS/ETW may supplement it. Do not enable/rely on Tracy or add a profiler dependency.

Editor `--submission-profile-capture warmup samples output` uses bounded per-ID metadata plus drained CPU-complete records, not latest-only display
stats. Optional `--submission-trace` / `--submission-gpu-timing` export raw sidecars/status. Preserve exact requested sample count, unique ordered IDs,
no overflow and explicit missing/unavailable values. Tail CPU drain/GPU collection happens after measured frontend work and is reported separately.
Scene/image capture or golden checks belong outside the performance sample interval so they do not silently force effective1 during cap2 measurement.

Memory sidecar sampling is Main-only at the first, every64th and last measured producer. Query time is recorded separately from frontend work;
FrameResource/backend pool snapshots and DXGI local usage/budget are separate domains, with shares_backing retained and no mixed total. Existing
per-frame process private/working-set observations remain distinct. Query APIs do not add Worker drains or GPU waits.

UI-only launcher accepts submission-profile capture and its optional trace/GPU flags, including the existing launcher image capture option; legacy
profile/E2E and other incompatible guards remain. Its collector never accesses unavailable project SceneMgr/camera services; entity/render size may
be zero, while actual logic/source/ticket/epoch/capacity/terminal-fence checks remain strict.

PlayerRunProbe exports actual requested/effective mode and compatibility reason at initialized/sparse snapshots, plus reserved/admitted counts and
last-admitted source frontier in snapshots (currently rate-limited to250ms). These observations prove only their sampled state: no complete per-frame
submission history, peak over all frames, exact source continuity or completion/fence history may be inferred from them.

## GPU sampling contract

The opt-in production query sampler has three query slots keyed by the actual ticket slot and epoch, not frame modulo N: six timestamp queries
and one independent16-byte readback per slot. Begin is before the first actual ticket submission's prologue barriers; terminal native list ends with
end timestamp plus Resolve. The query owner binds the actual terminal submitted fence and does not Map/read/recycle until that precise fence completes.

`SubmissionGpuSample` records frame/slot/epoch/query-pair, frequency, begin/end ticks, actual final/completed fences, validity/reason and the count of
actual ExternalGpuWaits requests. Queue interval includes submission gaps and external waits; it is not GPU busy or isolated shader work. Nonzero
external wait count stays visible and may be valid. GPU ticks are not aligned to the CPU clock domain. Missing ticket/end/fence, uncertain submit,
unretired slot reuse or invalid ticks produces explicit invalid reason, never a fabricated zero-duration success.

Normal collection only polls completed fences. A tail collector may, once Main has no producer and has CPU-drained, wait the maximum pending
sampling fence and collect. Per-frame wait-for-GPU or reuse-before-fence is prohibited. Native sampler and per-ticket CPU/GPU/fence correspondence are validated within the exact binary scopes recorded in m5-validation.md.

## Relevant files / Owners

| Owner | Scope |
| --- | --- |
| `/root` coordinator | Worker/GraphicsContext/frontend/slot telemetry wiring, combined review, sole build/runtime windows and final evidence decisions. |
| `/root/m1_capture_identity` | EngineConfig/Application/mode/capture policy and atomic tick source (delivered/frozen), plan state/contracts and read-only runner review. |
| `/root/m1_worker_tests` | RenderingStates telemetry POD and bounded rings, SubmissionTraceScope; EditorMain per-ID collector/sidecars/optional trace and GPU tail export; native capture Abort cleanup and Main request guard. |
| `/root/frame_identity_audit` | D3DGPUTimer/CommandBuffer/Queue/Context ticketed GPU query lifecycle and two GC no-op collector interfaces; descriptor mutex and FRAME-INTER native fixture source. |

Coordinate shared Worker/GC/D3DContext edits before writing. No agent builds or runs native/helpers independently. Batch related source/test changes;
normal compile validation remains the coordinator's default Debug build. Optimized paired measurements use one frozen Release DLL/configuration,
with profiler/Tracy/debug-layer/PIX flags off and identical controls in both modes; no build-develop path.

## Milestones / Current milestone / Progress / Validation

M5 is PASSED within recorded scopes. Debug12/Release06, selected native/SDK/RT/PIX/image/application evidence and the26-process matched Release matrix are complete. progress.md, m5-validation.md and m5-performance.md own the final evidence, historical failures, costs and limits.

## Decisions / Surprises / Known follow-ups / Outcomes / Resume protocol

Requested/effective separation, atomic prefix closure, native ready handshake and bounded identity-preserving capture are deliberate constraints.
RenderDoc completed-file timeout and actual SDK cleanup-failure recovery remain known scope limits; no cancellation success is fabricated.
Implementation, matched matrix interpretation and source/documentation review are complete; no additional milestone is pending. Read this contract and the current milestone before continuing; inspect owning source and current coordinator
freeze/CPU-window state. Preserve earlier failed artifacts and distinguish source, build, runtime, capture transport, numeric and visual acceptance.
