# M5 — Enable & Validate Inter-frame Streaming

Status: LOCKED · Prerequisite: M4 PASSED · First actual production-rendering capacity=2 (opt-in)

## Purpose / Scope

开放渲染前端领先后端一帧，移除普通帧路径的 previous-frame CPU completion wait。保留原同帧 streaming 与 ordered GPU queue，完成 editor/player/offscreen/UI-only 的正确性验证、压力测试和性能对比。不得继续增加线程、队列深度、slot 数或扩大任务范围。

## Baseline / Relevant Files

- M1–M4 已验收源码和 progress。特别读取 `FrameTicket`/Completion、M3 audit matrix、M4 prefix/wait semantics 和 mode 规则。
- `Engine/Src/Render/RenderPipeline.cpp` Render/Setup/FrameCleanup, `Engine/Src/Framework/Common/Application.cpp` LogicLoop/RenderUIOnly/RenderEditor/PresentFrame/EndFrame, `Engine/{Inc,Src}/Render/GraphicsContext.*`, `GpuCommandWorker.*`, `FrameResource.*`。
- `Engine/Src/RHI/DX12/D3DContext.cpp`, `D3DQueue.cpp`, `D3DSwapchain*.cpp`, frame/descriptor pool and debug validation; `RenderingStates`, `MemoryDebugService`, `Profiler`, Editor automation / benchmark / capture harness.

## Design

### 1. Runtime configuration and shared path

Expose crossframe mode as one setting (existing `enable_multi_thread_rendering` / actual config naming + new `enable_inter_frame_streaming` or equivalent). Do not create a parallel implementation. Three semantics:

| Mode | Worker | CPU frame capacity |
| --- | --- | ---: |
| SingleThread | owner sync Pump | 1 |
| IntraFrameStreaming | async Worker + existing Jobs setting | 1 |
| InterFrameStreaming | same async Worker/Pump/Jobs | 2 |

- Default initially IntraFrameStreaming when multi-thread enabled; InterFrame opt-in until measured evidence and user approval of default. Existing Graphics Jobs toggle independent. Deferred-until-seal diagnostic remains capacity 1, explicitly reported incompatible with inter-frame mode (do not silently pick one).
- Mode transitions only on legal post-Seal/pre-Begin boundary, drain outstanding sealed frames, validate pending Prelude handling, update capacity; if worker thread changes, use existing Start/Stop semantics from M4. Do not change mode atomics from editor UI mid-frame. Log actual/effective mode and reason for downgrade.
- Capture/resize/etc. override effective capacity only as scoped compatibility action. If already 2 outstanding and need cap=1, wait appropriate sealed frames before admitting new frame, not mutate capacity underneath an active producer. Restore requested mode when special action completes. No per-frame drain for inactive special path.

### 2. Main loop admission — remove only redundant waits

Desired control flow, preserving real source ordering and logic updates:

```text
LogicLoop:
    logic/input/resource/layer/scene updates              # already overlap with previous backend
    if eligible to render:
        handle pending special boundaries (only when needed)
        WaitForFrameCredit()                               # 2 in inter-frame, 1 otherwise
        reserve unique FrameId and acquire free FrameSlot   # wait exact slot CPU + GPU fence if needed
        initialize frame context / adopt Prelude / Begin
        render scene(s) or UI-only, stream CommandGroups
        RenderEditor / finalize UI payload
        CloseFrontendUploadPhase(ticket), enqueue terminal
        run after_update_delegate (only legal next Prelude)
        seal resources and Seal(ticket), release producer reference
    end logic tick / next loop
```

- Common frontend admission for scene and UI-only. `RenderPipeline::Render` and `Application::RenderUIOnly` remove unconditional `WaitForRender`/`IsSubmissionFrameOpen` sync only after equivalent required constraints (credit, slot, M3 special boundaries) are in place. Do not move wait to LogicLoop start or always drain in `ProcessPendingShaderUpdates`, registry maintenance or ImGui if snapshot isolated. If any unavoidable scoped fallback remains, show it in telemetry and scope evidence.
- Acquire credit at render frontend entry before expensive frame-specific allocations and graph setup, not before normal logic. Credit reserved before slot wait, no lock across wait; failure/skip cancels reservation. Keep skip/minimize behavior and previous Frame ID semantics. If frame begun then error/early exit, ensure explicit abort/cleanup; no orphaned producer or terminal missing. CPU-only/no rendering does not create frame. Do not produce `Present`/`EndFrame` if no current producer, even when older frame outstanding.
- All camera/views/render features, custom game UI and editor UI attach to producing ticket. `Application::EndFrame` seals that ticket, not newest/current backend head. `_after_update_delegate` preserves Prelude semantics. On N completion Worker only publishes N slot/telemetry; cannot mutate Main's N+1 context.
- No additional inter-frame CPU consumption: at most N consuming and N+1 producing/sealed. If Main reaches N+2 before N completes, credit blocks until N CPUComplete. If slot unavailable, wait its precise fence. No automatic increase to 3 CPU outstanding to hide stalls.
- On destructive operations use M3/M4 boundaries: resize, window destroy, scene switch, capture, hot reload, SDK compatibility, exit/mode. No regression in `WaitForPendingRenderFrame` semantics. Actual SwapChain binding remains Worker-owned; ordered history dependencies via GPU queue.

### 3. Instrumentation — show real overlap, not just queued work

Reuse Tracy, RenderingStates, memory panel, automation. Add per-frame trace zones/timestamps with explicit ID and slot, using existing trace infrastructure (avoid heavy log per command in release):

| Trace/metric | Definition |
| --- | --- |
| `FrontendBegin/End` | actual frame-specific CPU work after admission, through UI/terminal generation (not logic tick) |
| `WorkerBegin/CPUComplete` | head selected / all recording+terminal+cleanup completed |
| `FirstGroupEnqueue/FirstRecord/FirstSubmit/Seal` | existing streaming anchors now per frame |
| `WaitFrameCredit` | CPU outstanding full; separate from worker queue backpressure |
| `WaitSlotCPU`, `WaitSlotGPU` | specific prior slot generation CPU/fence waits |
| `GroupBackpressure`, `RecordingBatchPeak` | existing group/batch bounds |
| `SpecialDrain` | operation reason, affected frame IDs, duration; separate CPU/GPU if both |
| `SlotAcquire/Reset/FinalFence` | ticket and actual queue fence |
| `Present/OffscreenTerminal`, GPU time | consume/present correlation, existing GPU profiler |

Real overlap sample: intersection of `[FrontendBegin(N+1), FrontendEnd(N+1)]` with `[WorkerBegin(N), CPUComplete(N)]`, subtract waits inside frontend if possible; show actual frontend work zone overlapping backend activity or jobs, not merely two admitted records or Main stalled. Record `overlap_ms`, distribution and representative Tracy capture. Keep logic overlap separate from new rendering overlap. Do not count GPU overlap alone as success. Log mode, credits, slot counts, peak queue depth; no diagnostic forced delay in performance measurements.

### 4. Correctness tests (before performance tests)

Use existing scene/assets and automation, actual build/run commands from checkout. Record baseline/candidate captures with fixed camera and simulation timestep where available, compare stable output and temporal behavior. DX12 debug layer/native validation enabled for correctness (separate non-debug performance build). Minimum matrix:

| Scenario | What to verify |
| --- | --- |
| Basic editor scene / Player / offscreen / UI-only | valid output, exact frame IDs/terminal/fence, first frame and skipped frames |
| CPU-heavy draw scene, Graphics Jobs on/off | true inter-frame overlap; legal submit order; no slot/descriptor/CB reuse before fence |
| GPU-heavy/postprocess/RT | slot GPU backpressure, no unbounded memory, temporal history correct |
| Dynamic materials + object/camera/scene update | different per-frame constants, draw snapshot ownership, previous frame's data not overwritten |
| RG transient churn + legacy temp RT + texture preview | pool leases, descriptor ownership, no stale handle or cross-frame cleanup |
| ImGui editor input/dock/preview; engine UI/Gizmo | correct per-frame draw data/descriptor token, safe fallback if M3 required; single-thread platform windows behavior retained |
| TAA/exposure/DDGI/Surfel/Fog/Clouds/RTGI/SR as available | ordered temporal history, per-frame random/jitter ID, external callback ownership |
| Multi-view/cubemap/multi-window + resize/minimize/restore | correct physical image, no N+1 references to resized old swapchain; no frame ID/slot mismatch |
| Play/stop/scene load/unload, hot reload, immediate commands | destructive boundary semantics, no deadlock or dangling borrow |
| FrameDebugger/PIX or available capture, image readback | requested frame matches result; cap=1 during relevant capture; restore actual mode |
| Repeated mode toggle and exit/stop/error injection | all waiters notified, no stale worker epoch/completion, submitted slot pinned on failure |

Stress procedure: run >=1000 consecutive frames per main correctness workload, include repeated slot wraps, intentionally delay worker at pre-terminal/record-job/Present boundary in debug test (not production), vary frontend speed and GPU pressure. Test N+1 actual frontend generation before N CPUComplete; check N reads immutable values after Main changes authoring state. Verify `CPU outstanding <= 2` throughout and no frame drop/duplicate. Repeated resize/mode/scene transitions at least 20 cycles per supported automated scenario; include failure/abort tests from M2/M4. No regression accepted by merely disabling an affected feature. If vendor SDK unavailable, record explicit validation gap and request scope approval if required for gate; do not invent result.

### 5. Performance benchmark (paired comparison)

Use same engine revision with only mode changed; same hardware, build configuration (optimized, no debugger/debug layer unless comparing diagnostic separately), resolution, scene, camera path/timestep, vsync/present pacing, Graphics Jobs, worker count, shader/PSO cache warm-up and capture settings. Do not compare warmed candidate to cold baseline. At minimum:

- CPU-limited draw/command-recording benchmark (large number of draw calls/materials or existing CPU rendering benchmarks); GPU headroom proven by GPU timer.
- GPU-limited scene (representative GI/postprocess) and editor real workload. Include offscreen no-Present comparison to separate Present wait from recording improvement.
- Baseline modes: SingleThread optional reference, IntraFrameStreaming cap 1 required. Candidate InterFrameStreaming cap 2. Graphics Jobs setting matched; optional second paired series off. `AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL` only separate diagnostic, not baseline replacement.
- Warm up >=120 frames (or longer until shader/PSO/resource state stable), measure >=1000 frames or >=20 s per run, >=3 paired repetitions where practical, alternate mode order. Report median, p95/p99 and variation (not single best FPS). Disable vsync/frame cap for throughput test if supported; also measure normal presentation settings separately. No artificial delays.

Report table (fill actual values; no guessed gains):

| Metric | Intra (cap 1) | Inter (cap 2) | Delta / notes |
| --- | ---: | ---: | --- |
| CPU frame throughput / median & p95 interval | TBD | TBD | |
| Main frontend work ms, logic ms | TBD | TBD | |
| previous-frame wait / frame-credit wait ms | TBD | TBD | |
| slot CPU wait, slot GPU wait ms | TBD | TBD | |
| group backpressure, recording time, terminal/Present time | TBD | TBD | |
| N+1 frontend vs N backend overlap median/peak | TBD | TBD | |
| GPU frame ms, submit count, idle bubbles | TBD | TBD | |
| CPU private commit / working set, peak allocator/heap usage | TBD | TBD | |
| GPU local memory, upload/descriptor/pool peak & steady state | TBD | TBD | |
| queue depth, outstanding frames, special drain count/duration | TBD | TBD | |
| input->present latency proxy (if measurable) | TBD | TBD | |

Performance interpretation: old wait after Logic is roughly `max(0, backend residual after Seal - next Logic duration)`. Only portion overlapped with actual next frontend is direct opportunity; queue backpressure and GPU slot waits may shift it elsewhere. Main speed-up does not prove FPS speed-up if backend/GPU/present pacing limits. Compare steady-state end-to-end throughput and tail latency, not only WaitForRender zone disappearance. Additional CPU lead can add input latency; if possible correlate input/logic tick to present frame ID with existing instrumentation, explicitly distinguish proxy from physical motion-to-photon. Don't promise zero cost or FPS target. Memory growth bounded by additional queued command payloads and slot residency; no increase to slot count; investigate unbounded per-frame growth.

### 6. Final release decision

M5 can pass correctness and architecture even if a GPU-bound scene has no FPS benefit. To claim cross-frame success require real measured overlap in at least one supported CPU-bound workload without hidden unconditional wait, and no correctness regressions. Default remains opt-in if performance benefit inconsistent, special compatibility gates expensive, latency unmeasured or memory tail concerning. If no real overlap even with CPU pressure, mark FAILED and investigate actual blockers rather than claiming success. If a workload cannot be safely supported, report explicit limitation and keep mode disabled for it; user approval needed to narrow originally planned scope. Do not auto-increase queue depth or redesign other systems.

## Implementation Steps

1. Add scoped mode/credit configuration; integrate common admission and remove previous-frame waits only from normal scene/UI-only paths. Preserve mode=1 and correct special paths.
2. Add/verify trace markers, frame/slot/queue diagnostics; run smoke cap=2, then deterministic delay tests; fix correctness before measuring.
3. Execute full correctness matrix and DX12 validation. Test rollback mode; ensure no hidden drains every frame except reported compatibility limitation.
4. Run paired benchmarks, collect Tracy traces, memory and latency proxy. Inspect actual overlap and wait breakdown. Evaluate whether benefit is worth default on; leave opt-in unless approved.
5. Update progress with outcome, exact commands/artifacts and code diff/commit. Summarize unresolved follow-ups and explicit limitations. No new milestone in this task.

## Validation / Acceptance Criteria

- [ ] In InterFrameStreaming production path, CPU outstanding <=2; N+1 frontend and N backend overlap in actual Tracy work zones; N+2 admission blocks only on proper credit/slot, not old unconditional prior-frame wait. Same-frame streaming preserved.
- [ ] Exact frame IDs, slot epoch, terminal, actual fence and completion on both modes; no cross-frame recording batch or out-of-order submit; no invalid reuse, leaked owners, DX12 debug layer errors or visual regression in supported correctness matrix.
- [ ] All special paths and repeated mode switch/stop exercised; fallback reason/duration visible. Editor supported without unsafe ImGui state; any compatibility limit explicitly documented and not conflated with measured editor overlap.
- [ ] Paired baseline/candidate benchmark artifacts include median/tails, CPU/GPU timing, overlap, waits, peak and steady memory, queue depths and latency proxy/limitation. Memory bounded after warm-up, no silent drops.
- [ ] Capacity=1 and SingleThread still work via same Pump. No increase in slot count, new RHI thread, multi-queue or broad architecture changes. Initial default mode explicitly documented and not changed without evidence/approval.
- [ ] Final progress marked PASSED only with all evidence and scope limitations approved. Otherwise FAILED/BLOCKED, capacity=1 safe fallback, record next concrete action.

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

Use progress.md. Record actual results and links to local evidence (not fabricated), mode default decision and remaining risks. Complete plan only after all M1–M5 PASSED. If compaction before finish, keep last validated mode and resume from exact failed/unrun gate.
