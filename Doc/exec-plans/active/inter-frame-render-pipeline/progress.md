# Execution Progress — Inter-frame Render Pipeline

## Current Milestone

M3 — Shared State & Retirement · IN PROGRESS (source audit). M1/M2 PASSED; M4–M5 locked. Implementation checkout: `C:/Users/BoomBac/.codex/worktrees/inter-frame-render-pipeline/AiluEngine`, branch `codex/inter-frame-render-pipeline`, local master base `058eebf9`. The archive is design context; actual source and recorded prerequisite import define this baseline.

## Progress

| Milestone | Status | Evidence / commit |
| --- | --- | --- |
| M1 | PASSED | Local checkpoint `743b71c8`; final Debug/core + five migrated standalone consumers Exit0; M1-FINAL-ANALYSIS.json, worker, native normal/GBV, 480 temporal captures. |
| M2 | PASSED | build-m2-retry.log Exit0; 17-run m2-manifest.json plus real post-submit failure gate; M2-FINAL-ANALYSIS.json. |
| M3 | IN PROGRESS | Source audit; capacity remains1. |
| M4 | LOCKED | — |
| M5 | LOCKED | — |

Status vocabulary: NOT STARTED / IN PROGRESS / BLOCKED / FAILED / PASSED. Only PASSED unlocks next milestone. Update this table at every handoff.

## Decision Log

- D09 (implementation): one Main-owned GraphicsContext sequence; existing RenderFrameContext carries ID/slot/allocator. Worker consumes copied IDs;
  no thread-dependent GetFrameCount or new global timeline.
- D10: standalone previews keep optional/no submission identity plus their allocation epoch. Capture manifests explicitly label submission versus
  legacy diagnostic domains; timeout accounting stays in backend progress. Main command buffers are prepared before joined draw jobs; background
  resource-only buffers remain usable with no frontend allocation borrow.
- D11: GameView output cache is used before admission by GameUI, so both cache writes/expiry use explicitly named logic ages. Surfel authoring/debug
  shader ages also share logic ticks. Resource retirement ages/fences remain unchanged for M2/M3. Memory lifecycle marker uses invalid instead of zero
  as its omitted-frame sentinel.

| ID | Decision | Reason |
| --- | --- | --- |
| D01 | Single frontend / ordered single consumer; CPU credit=2 only at M5 | Reuse streaming Pump and avoid cross-frame backend recording |
| D02 | Keep 3 frame resource slots and GPU queue unchanged | Separate CPU lead from GPU lifetime |
| D03 | Explicit Frame ID, slot epoch, terminal actual fence and CPU completion | Remove implicit global counters and next-Begin fence inference |
| D04 | Preserve ordered Prelude and prefix drain; no default frame skipping | Maintain existing async creation, immediate and post-terminal delegates |
| D05 | Keep special operations conservative and observable | Avoid broad capture/SDK/scene redesign |
| D06 | ImGui immutable draw/descriptor payload preferred; if vendor contract cannot be isolated, gate only ImGui portion and report limitation | Existing vendor backend source absent in supplied archive; cloning draw lists alone is not proof of thread safety |
| D07 | Registry normal retirement remains Main-owned, nonblocking at safe boundaries; bounded maintenance drain only if needed | Avoid destructor thread migration or new epoch GC; protect reader admission and queued owner lifetimes |
| D08 | Mode initially opt-in; no automatic default flip | User did not explicitly request default enable; decide from validated evidence |

All decisions above are design choices, not implemented facts. Record changes with rationale, alternatives and impact.

## Surprises & Discoveries

- The cross-module view oracle exposed an existing DLL boundary bug: unexported FrameResource inline static Active state was duplicated in Engine and
  native consumers. COFF symbol inspection found a defined s_active in both Renderer.obj and RhiValidation.obj; DLL exports contained none. This is
  corrected at the owning API rather than weakening the native identity comparison. The owner also clears its borrow on resource destruction.

- 2026-12-07: `master` commit `058eebf9` lacks the plan's Begin/Seal prerequisite. User explicitly chose master plus only required uncommitted streaming changes. Import manifest: `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/prerequisite-import.json`. Unrelated asset/VFX/Gizmo changes excluded.
- The source workspace is actively used by another chat for temporary per-draw instrumentation. Its `CommandBuffer.cpp` diagnostic include/timing hooks and `RenderGraph.cpp` timing changes were excluded; the independent checkout is frozen separately.
- Default presets share F: build/output paths across worktrees. This checkout's local preset paths are isolated under the task artifact root. Eight existing vendor source trees are read through local junctions; no vendor source edits are authorized/needed.

- Terminal executes a real queue submit *inside* `D3DContext::PresentImpl` / `EndFrameImpl` while Worker also has an outer boundary Execute call. Need actual terminal callback fence, not global next-Begin sampling.
- `Application::EndFrame` invokes `_after_update_delegate` after terminal enqueue and before Seal. Its legal resource-only commands belong to next Prelude, not current frame; this is a deadlock risk if a global group credit prevents Seal.
- `RenderTexturePool` currently uses `_pending_fence` and `GetFrameCount`/global fence inference; there is also a separate RG resource pool with pending free lists. Both require lifecycle decisions.
- `ReadScope` currently throws if mutation gate is set; simply making `RetireAndCollect` a nonthrowing try is insufficient if new readers can arrive during mutation.
- ImGui draw data, descriptor recording, backend context, platform-window state have separate lifetimes. Multi-thread secondary platform windows already disabled; third-party implementation not included in archive.
- `Application::GetFrameCount` is a separate logic count (not DX12 backend frame count); offscreen EndFrame also advances backend count. Frame zero is legal.

## Validation

### M2 implementation — 2026-12-07 (historical pre-validation record)

- Terminal packet and Worker share one frame-owned completion record. Actual D3D native post-submit callback stores its own fence;
  CPU completion publishes only after Pump, joins, cleanup and Registry ReadScope have exited. Legacy standalone terminals use the same mechanism.
- FrameResource manager ownership, ticket-keyed RG frees, upload validation and persistent standalone payloads are being updated together.
- Source audit identified standalone preview commands can occur after a previous slot closed; these must retain persistent upload owners rather than
  borrow the old slot. Native tests with synthetic repeated NewFrame and Free-after-terminal must migrate to real terminal boundaries.
- Existing prior-frame waits and capacity1 remain. M3–M5 locked. Manager and slot tests are implemented; runtime acceptance remains pending.
- First concentrated M2 build (`build-m2.log`) was cancelled to integrate the late compute/DXR internal-constant ownership correction before runtime.
  Two compile errors already observed: SkinningSystem.cpp aggregate initialization after inserting CommandResourceBinding metadata in the middle.
  The new field was moved to the end to preserve the old three-field initializer shape; no unrelated Skinning edit. Retry not yet run.
- `CheckRhiPublicHeaders.py` reports two pre-existing native include edges in Shader.cpp and RayTracingShader.cpp (D3DShaderCompiler.h).
  Both exact includes are present at M1 checkpoint743b71c8. No new native dependency exemptions were added; persistent upload construction stays in Buffer.cpp.
- Compute/DXR default constants now use frozen ticket upload storage, or an owned standalone raw upload. Production blur has no reflected internal
  constants; the focused joined-recorder test therefore pairs real blur kernels with a numeric-constant kernel to exercise both paths.
- Pool lease review found a stale handle copy could return a newly re-leased resource after pointer reuse (ABA). Handles now carry a manager-issued
  nonzero lease ID, checked together with pointer/key before return. BUF-10 preserves its actual pointer/registry reuse oracle and verifies old-copy
  rejection followed by a valid new-lease return. No generic pool behavior or owner hierarchy was rewritten.
- GeometrySnapshotCache CPU/GPU window was honored through explicit RELEASE, then the concentrated retry began (`build-m2-retry.log`).
  Engine compile/link has passed so far; nine-target build is still running. No runtime result established yet.

### M1 implementation checks — 2026-12-07

- Concentrated change completed across common admission, frame context/allocator epoch, Renderer/Camera/features, command snapshots, Worker group IDs,
  statistics and capture provenance. Capacity remains one and all prior-frame waits/fence retirement rules remain.
- `cmake --build --preset build-debug`: Engine/Editor/Player/Worker passed; RhiValidation initially failed on 10 old debugger Record calls in three
  GraphicsAnalyzer test headers. All calls now pass the standalone graph's explicit frame zero. No engine API fallback was added to hide this error.
- Same command, `build-m1-test-interface-retry.log`: PASS, including RhiValidation, CameraTemporalHistorySmoke and RenderingStatesConcurrencySmoke.
- `m1-cpu/worker.log`: PASS, new 100 synchronous + 100 asynchronous explicit-ID frames with backend offset 41; frame zero, owner access,
  group index/ID, single terminal/Seal/completion/stats and abort/restart nonreuse checks. Existing streaming/deferred, failure and 200 restart tests pass.
- `run_m1.py` / `m1-run.log`: PASS all 10 runs. Camera/Stats, 120-frame single/streaming/offscreen/UI-only/Player, native streaming normal+GBV and
  native command snapshots all exit 0. Native cases have complete callback evidence and 0 Debug errors. `m1-analysis.json`: each Editor mode has
  120 consecutive unique snapshot IDs 10–129, PSO skips 0; fixed SceneView PNG is pixel-identical to baseline and Player first-frame PNG hash matches.
- `m1-trace-analysis.json`: each real Editor mode has 120 unique ordered Begin/Seal/CPUComplete triplets (IDs 10–129), exactly one Present terminal
  recording per complete ID, no record-group IDs outside traced frames. Partial recording/drain boundary frames are retained separately.
- Final callsite audit found the pre-existing UI Reflector cache diagnostic used backend modulo two for a three-slot cache. It now reads actual active slot;
  no geometry, colors, interaction or rendering behavior changed. Editor-only compile verification passed in build-m1-final-gates.log and build-m1-active-boundary-fix.log.
- `visual-acceptance-final/RESULT.md` and `summary-reviewed.json`: four processes Exit0, 40 sessions/480 frames; TAA, Auto exposure,
  temporal Fog and real eight-probe DDGI captured. All sequences have 12 consecutive IDs, candidate submission domains, finite values and no camera
  history reset after warmup. Mean-image ROI differences fit baseline temporal noise; final RMS is 0.1127/255 streaming, 0.1457/255 single; EV mean
  difference about 1.94e-5. Root inspected representative final worst pairs and DDGI shared-exposure images with no new structural discontinuity.
  Additional short-window local-tail diagnostic flags remain visible; random rotations are unaligned, so full stochastic equivalence is not claimed.
- Native multi-view/cubemap gate was added to CMD-STREAMING and built. First normal run failed its unchanged resource/slot/allocator/ID assertion
  (`m1-final-native/normal`), with 0 Debug errors. Investigation found the old FrameResource Active/SetActive inline static had separate definitions
  in RhiValidation.obj and Renderer.obj, and no Engine DLL export. The external observer read its own null Active copy; the frame context copy path was intact.
  Active/SetActive now use exported Engine-owned functions with a single backing definition, and FrameResource destruction clears its current borrow.
  The strict oracle is retained. build-m1-active-boundary-fix.log Exit0; m1-active-boundary-native normal/GBV both PASS/errors0, 28 frontend/native rows each, seven distinct stable view IDs and matching allocator epochs. Latest actual Editor single/streaming and Player reruns also PASS (m1-active-boundary-manifest.json; M1-FINAL-ANALYSIS.json).


### Final prerequisite baseline — 2026-12-07

`F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/BASELINE.json` is authoritative: default Debug and focused Editor/Player/GpuCommandWorkerSmoke/RhiValidation build passed; restart regression and Worker passed; single-thread and streaming Editor each produced 120 unique consecutive completed snapshots; offscreen/UI-only/Player 120-frame smoke passed. Native CMD-STREAMING normal and GBV passed with 0 Debug errors and complete callback evidence. Player first-frame capture completed; single-thread SceneView PNG inspected (valid geometry/grid/sky), UI transport completed. These are scoped baseline checks, not enabled-feature temporal certification or performance evidence.

Failures preserved: native test compile missing literal Packages/dxc include fixed by worktree SDK junction; driver initially used invalid --rhi-baseline mode/debug flag, conflicting/nonexistent launcher config arguments, and Player foreground capture. Final retries use native hidden Player probe and isolated config roots. No engine behavior fix was needed for those attempts.

### Baseline preparation — 2026-12-07

- `cmake --preset debug`: PASS (isolated cache/source root; configure-baseline.log).
- `python Test/RenderWorkerRestartRegression.py --output F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/baseline-restart`: PASS (startup/frame zero/200 restart cycles/failure propagation).
- `cmake --build --preset build-debug`: PASS (exit 0); build-baseline.log. Default build excludes Player and native/worker validation targets; next invocation batches those required targets with Editor using a worktree-local preset override. No intermediate M1 build. This initial prerequisite baseline build is necessary for before/after evidence. M1 changes will be batched into one build after baseline runtime evidence.
- Final runtime/capture selection is BASELINE.json above; initial failures are preserved separately.
- CPU-heavy/GPU-heavy performance baselines were not measured in M1. Frozen baseline binaries and configurations are retained for M5 paired measurement; no speedup or memory regression conclusion is made at this gate.

### M1 acceptance — 2026-12-07

- Final migrated-consumer batch `cmake --build --preset build-debug` Exit0: GpuWorkloadBenchmark, MemoryDiagnosticFixture, MemoryTelemetrySmoke,
  SamplerSmoke, VfxRenderSmoke (`build-m1-migrated-consumers.log`). Their changes only pass explicit allocation epochs; no unrelated runtime rerun.
- `M1-FINAL-ANALYSIS.json`: latest binaries each produce 120 ordered unique Begin/Seal/CPUComplete IDs and one terminal, PSO skips0;
  fixed SceneView max/RMS0 and Player PNG hash identical to baseline. Native sync/async normal-view + six-face identity passes normal and GBV.
- The fixed-scene temporal gate passes within the recorded mean-image noise envelope with no new history reset or structural discontinuity.
  Short-window stochastic local-tail flags remain recorded; this does not certify all random phases or live interactive UI behavior.
- Source inventory and final diff review retain explicit logic/backend-age/standalone exceptions. Capacity remains1, previous waits and GPU lifetime
  policy remain unchanged. The shared Engine-owned FrameResource Active borrow is the only additional ownership correction revealed by the oracle.
- M1 PASSED. M2 is unlocked. Performance, real cross-frame overlap and capacity2 remain M5 gates.

Per milestone append date, command, environment (GPU/driver, build type, graphics jobs, vsync), result, log/capture path, known limitations. Failed tests stay visible; do not overwrite history. If test automation requires unavailable executable/assets/SDK, record blocker.

### M2 acceptance — 2026-12-07

- Concentrated retry `cmake --build --preset build-debug` Exit0 (`build-m2-retry.log`): Engine and nine requested targets (Editor, Player,
  GpuCommandWorkerSmoke, RhiValidation, GpuWorkloadBenchmark, MemoryDiagnosticFixture, MemoryTelemetrySmoke, SamplerSmoke, VfxRenderSmoke).
  Generated Shader.gen.h was updated by normal code generation, not manually edited. Machine-specific presets remain excluded from the checkpoint.
- `m2-manifest.json`: all17 runs Exit0, no timeout. Worker CPU regression; FRAME-SLOT normal/GBV; CMD-STREAMING normal/GBV;
  FRAME-POOL, BUFFER-POOL, CMD-WORKER normal/GBV and STATE-CORRECTNESS; 120-frame single/streaming/offscreen/UI-only/Player;
  draw.material and graph.reuse2 smoke. Editor/Player/test Engine DLL SHA values match (`m2-binary-identities.json`).
- FRAME-SLOT in each normal/GBV process: 1000 verified frames (500 sync/500 async) plus3 warmups,1003 real upload head/tail readbacks;
  all3 slots and increasing epochs. Independent CSV checks match each prior CPU completion and exact completed GPU fence. Allocator/upload backing
  reaches the fixture's warm plateau. Delayed backend publishes neither CPU completion nor final fence early; gated GPU wrap stays blocked without
  retaining the slot lock. Four sync/async Present/EndFrame routes publish actual callbacks. These are allocation-pool plateau checks, not process-memory certification.
- Real joined worker records production blur_x/blur_y and MaxZ with internal uint2 radius2,2;4352 finite float values match within2e-5 in normal/GBV.
  BUFFER-POOL's41 checks include actual pointer/key/registry reuse with fresh lease ID, old-copy rejection, normal replacement return,64 GPU words and
  a one-byte constant. CMD-WORKER covers rapid versioned geometry/material snapshots; actual Editor/UI renders retain their normal Gizmo/native UI paths.
- Supplemental native-post-submit CMD-POSTSUBMIT: Exit0/PASS/errors0, all3 callbacks publish, known submitted owners stay pinned,128 words verified,
  healthy retry succeeds (`command-postsubmit.json`). Synthetic no-GPU-borrower manager fault tests separately prove illegal/duplicate completion rejection,
  lock release and failed-slot pinning; they are explicitly not causal terminal submission evidence.
- `M2-FINAL-ANALYSIS.json`: each real Editor mode has120 unique ordered Begin/Seal/CPUComplete/terminal snapshots,120 reset checks against prior CPU/GPU
  completion, and117(single)/118(streaming) prior callback fences directly correlated inside the trace window. PSO skips0. Fixed SceneView PNG max/RMS0
  to frozen baseline; Player PNG hash matches. Root inspected native Dark launcher PNG with coherent text/controls. No full theme/input certification.
- All native gates have errors0 and complete callback/message evidence. Nonzero warnings remain: pipeline cache/PSO/startup notices, fixture clear-value
  mismatch820, DXR redundant-barrier1008/initial-state1328, sampler1361. No warning-free claim; benchmark timing fields are not performance acceptance.
- Source/diff review complete. Baseline header-check failures remain as recorded above. M2 PASSED; M3 unlocked. CPU capacity1,3 slots, ordered queue and
  all previous-frame waits retained. No real cross-frame overlap, performance gain, exhaustive optional SDK or device-removal recovery claim.

## Blockers

No current M2 blocker. M3 must complete shared-state/retirement boundaries before M4. Capacity remains1 and previous-frame waits stay enabled.
The RHI public dependency checker still reports two verified baseline shader compiler include edges; no new exemption was added.

## Next Step

Read m3-shared-state-retirement.md and actual Registry, legacy RT pool, ImGui/native callback, Renderer/UI/Gizmo and destructive-operation ownership.
Implement within M3, retain capacity1 and all old frame waits, then batch one build and targeted validation. M4 remains locked until M3 PASSED.

## Known Follow-ups

See README. Record out-of-scope findings here with file/symbol, risk, reason deferred; no speculative helper frameworks.

## Outcomes

Pending. Final entry must include actual overlap trace, CPU/GPU timings, peak memory, mode support, special-path fallback frequency, known regression/limitations, and recommended default mode. No performance targets are claimed measured yet.

## Resume Protocol

Read README, this file, current milestone. Restore latest evidence and inspect git diff; resume from last recorded incomplete step. Update this file before compaction, and only proceed after current milestone passes every gate.
