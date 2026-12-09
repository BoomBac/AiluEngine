# Execution Progress — Inter-frame Render Pipeline

## Current Milestone

M5 — Enable & Validate Inter-frame Streaming · **PASSED within documented acceptance scopes**. M1–M5 are complete.
Current Debug12 all14 targets and optimized Release06 compile/link pass. Debug Engine is `be463b4b1352…`; Release Engine `c99aeb84ef36…`.
Exact hashes/build/runtime lineage and original failed attempts remain in [m5-validation.md](m5-validation.md).
Real production capacity2, exact source/slot/epoch/terminal/fence ownership, bounded CPU peaks1/2, native normal/GBV, mode/scene/window/SDK boundaries,
scoped temporal/Gizmo/RT/PIX/application evidence and actual work-overlap gates pass. Three GPU-lifetime slots and the ordered Worker/queue are unchanged.
All four optimized series (three cap1/cap2 pairs each) plus one trace diagnostic pass:26 accepted processes/26000 measured frames.
[M5 performance](m5-performance.md) records mixed CPU gains, approximately flat GPU throughput and GPU CPU-return proxy cost+4.03..4.73ms (p50).
All546 observed pool capacity series are constant in17-point finite windows. This is not global leak freedom or physical input-to-photon latency proof.
Default remains `_enable_inter_frame_streaming=false`; no general speedup or default-on decision is claimed.
Final source/evidence review is indexed by `ART/M5-FINAL-ANALYSIS.json`; the local commit is recorded by `ART/m5-checkpoint.json` after checkpointing.
User explicitly continued the independent baseline without importing main-workspace updates. Branch `codex/inter-frame-render-pipeline`, checkout
`C:/Users/BoomBac/.codex/worktrees/inter-frame-render-pipeline/AiluEngine`, baseline master `058eebf9` plus authorized Begin/Seal prerequisites;
M4 `033494b8` is the M5 parent. No main import, merge or push. Source-impact review remains [here](m5-source-update-impact-20261208.md).
ART is `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01`.

## Progress

| Milestone | Status | Evidence / commit |
| --- | --- | --- |
| M1 | PASSED | `743b71c8`; M1-FINAL-ANALYSIS.json, native identity gates and480-frame scoped temporal evidence. |
| M2 | PASSED | `a81b09c0`; M2-FINAL-ANALYSIS.json,17-run cohort and actual post-submit failure gate. |
| M3 | PASSED | M3-FINAL-ANALYSIS.json;19 native result records, CPU stresses, actual SDK/Shader/application/240-frame image gates. Local checkpoint `2d64340d`. |
| M4 | PASSED | `033494b8`; M4-FINAL-ANALYSIS.json; full normal/deferred Worker suites,17 mock protocol cases,10 native results/errors0, scoped five-application parity. |
| M5 | PASSED (documented scopes) | M5-FINAL-ANALYSIS.json;26-process matched Release matrix; checkpoint in ART/m5-checkpoint.json. |

## Decision Log

- 2026-12-08: Keep the feature opt-in/default false. The three CPU-present paired throughput deltas are +2.0723%/-0.9446%/+7.5827%;
  true offscreen +4.81%/-3.67%/+10.70% (rounded observations; final report recomputes exact values), and GPU-pressure is approximately flat.
  These finite repetitions do not establish a robust general speedup. Actual Release wall-scope overlap is small; physical input-to-photon latency is unmeasured.
- 2026-12-08: VSync05 is rejected rather than relabeled despite1000 valid native source/GPU samples and Exit0: requested foreground was never observed.
  The controller must explicitly activate only its owned window before measured frontend timestamps; losing foreground remains a rejection.
  No production or C++ shader changes are needed. The exact foreground-only Python version delta must be preserved and audited in the final report.
- Master `058eebf9` lacks Begin/Seal. User approved only required streaming prerequisites; import manifest is
  `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/prerequisite-import.json`. Unrelated main-tree changes were excluded.
- Preserve one Main producer, one ordered Worker/queue,3 GPU-lifetime slots, explicit source Frame ID (0 valid), exact slot epoch and actual terminal
  fence. CPU credit includes producing/sealed/consuming frames. No frame%2/backend-count inference and no silent drop/fake zero-fence completion.
- M3 uses exact queued owners, frame/standalone RT leases, normal Registry Try collection, sealed ImGui data with owned vendor adapter, explicit
  destructive/special-operation boundaries and value/locked statistics snapshots. Ordinary no-op maintenance adds no drain.
- Batch changes before build, keep SDK-enabled local Debug validation isolated, reuse unchanged passing gates. Parent `runtime-m3` evidence is retained
  after the sole final Application restore-event delta; new `runtime-m3-final` separately validates the affected window path plus SDK/Shader/images.
- M5 remains opt-in through `_enable_inter_frame_streaming=false`. Requested/effective capacity are distinct; capture overrides only effective capacity.
  Capacity changes happen outside a producer, drain the finite sealed set and legal prefix, and close foreign admission during the atomic update.
- M5 uses the native shared-clock submission timeline and optional existing VS/ETW tooling. Do not enable or build a Tracy toolchain for this milestone.
  The current source interfaces and ownership contract are in [m5-implementation-contract.md](m5-implementation-contract.md).
- FrameDebugger `RequestCapture` is Main-only. Native RenderDoc uses explicit consumer-owned Start/End, with normal Present/offscreen terminal end
  and post-recorder-retirement Abort cleanup; there is no SDK-owned queued Trigger to survive restart. Failed SDK cleanup is not reported as success.
- Special-drain count/nanoseconds are cumulative diagnostic totals, separate from capacity-transition count/drain time. Per-frame attribution requires
  differences plus source/target/reason trace spans. Player probe mode/source-frontier snapshots are sparse observations, not complete frame history.
- No merge/push/default-capacity change. CMakePresets remains local-only and is excluded from source checkpoints.

## Surprises & Discoveries

- ImGui CloneOutput/destruction updates global debug allocator counters. Snapshot buffers now use owned standard storage and detached vendor headers;
  worker destruction and native normal/GBV pixel/ring/device-guard gates passed.
- Canceled ingress is acknowledged but not executed. Flush handles an empty requested prefix even when a later unsealed terminal remains queued;
  CPU recovery tests preserve terminal/Seal/fence semantics and exactly-once completion.
- Standalone capture/OIDN fixtures needed explicit allocation epochs/source IDs. No production frame guard was weakened.
- No-focus native restore exposed Pause persisting after positive resize. Main-window Pause→Running CAS plus timer reset fixed it without overriding
  exit states; SDK retry proved real minimize/restore/resize, resumed frames and captures with unchanged foreground.
- Editor retry driver initially enabled two exclusive native collectors. Reusing its existing single-thread RHI collector corrected this without a
  production change. SDK logger verification initially omitted FileAppender_log.txt; original FAILED JSON was retained and offline reanalysis passed.
- Global Editor preflight can observe an exiting process tail. Zero-process/zero-capture candidate failure is archived with original manifest hash;
  a bounded two-zero-live-process retry retained the valid baseline and all image/runtime/identity assertions.

## Validation

Artifacts: `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01` (ART). Detailed scope/paths are in `m3-validation.md`; source audits are the
adjacent m3-*.md files. Historical setup and intermediate failures are in `history-through-m3.md`; exact pre-consolidation bytes are backed up in ART.

- Final `cmake --build --preset build-debug`: `build-m3-window-restore.log` Exit0/all13 targets. Final Engine SHA256
  `a3033c83ca8a3cb50252f19742d79bdcc85421346cbfe04719b89a84e1c3775d`; final/parent provenance is in runtime-m3-final-manifest.json.
- M3-FINAL-ANALYSIS.json selects19 independent successful native records/errors0 with complete callback/message transport; earlier failed cohorts stay
  failed. Final Worker/Registry stresses, real RT fences, queued owners normal/GBV, ImGui normal/GBV, capture341checks/1352texels,1000-frame slots,
  public asset A/B pixels/revision1→2, Scene/config no-drain boundaries, resize/Stop and uncertain-submit retention passed.
- Final native cohort includes Engine465checks/18windowcycles/36resizes/handle1024flat and actual OIDN GPU guides100 Ready results.
- M3-APPLICATION-ANALYSIS.json PASS: five applications Exit0, two120-snapshot ordered profiles, native Editor errors0; scene PNG pixel-identical to M2,
  Player PNG hash-identical/126logicframes/normal exit. Actual UI-only/Player artifacts use m3-editor-01 subpaths; their commands record this precisely.
- m3-sdk-editor-02/sdk-native-dispatch-reanalysis.json PASS:501nativeframes/errors0/warnings268, real no-focus window recovery, two Scene URI switches,
  Play/Stop, FSR78/DLSS86 native result0 dispatches,4 sequences/12 captured frames. Original parser failure remains unchanged with hash provenance.
- m3-shader-01/acceptance.json PASS: actual queued red→blue pixel oracle, Main boundary, multithread/jobs true, native errors0.
- m3-core-pix-final-01 PASS: real capturer/two windows/two Presents/stable .wpix/native errors0. Capture transport completed; event replay unverified.
- visual-m3-02 final pair:20sessions/240frames, fixed camera, real8-probe DDGI/TAA/Fog/AutoExposure, unchanged history reset, strictly consecutive source
  IDs and finite data. All13 ROI means meet diagnostic envelopes. Five sheets reviewed; no obvious selected-fixture corruption. DDGI adjacent maxima
  vary (~14% RMS/~10% P99 above baseline maxima); two windows/process are not strict stochastic equivalence. Baseline SDK OFF/candidate ON with SR0:
  this is image regression, not matched performance. VISUAL-REVIEW.json preserves metrics and limits.
- Full diff whitespace check passed after selected-document line-ending/control-character repair. Baseline RHI header checker still has two existing
  shader compiler include edges; no new exemption. Production source contains no temporary cost-diagnostic dependency.

### M5 current validation

- Latest build/runtime provenance: `M5-BUILD11-ANALYSIS.json`, `runtime-m5-build11-manifest.json`, `m5-source-built-11` and
  `M5-RELEASE-GPU-COVERAGE-BUILD05.json`; Debug11 all14 targets/Release05 Exit0. Raw old manifest pending label remains unchanged; exact identities bind native gates.
- `m5-gizmo-native-01/manifest.json`: Geometry normal/GBV PASS/errors0, version/count/raster old-new pixels and GPU stream byte oracle.
- CPU on03/off02 summaries:1000 samples/errors0 each,995/999 and998/999 actual-work-positive pairs, p50 5.9575/31.8074ms. Independent
  `m5-gizmo-on03-overlap-analysis.json` confirms distinct OS TIDs in Setup/PrepareViews; five residual special drains remain, not total zero. Debug only.
- `m5-gizmo-visual-01/analysis/{analysis,visual-review}.json`: numerical plus root-reviewed actual screen-axis scope PASS; source/pose/settings match,
  actual768x384 upper-right axes preserved. world/actual32texture-quads NOT_EXERCISED. `m5-pix04-independent-reanalysis.json`: SCOPED_PASS/+18 actual progress,
  End0/actual2->1reason3->2/normal Exit0/final stable file, while original early-file-growth driver FAILED remains unchanged; no callback errors0/replay.
- `m5-storage-hardlink-execution.json`: user-approved393 replacements/425 paths SHA preserved, observed free-space+6254784512bytes; original timestamp/shared-mtime
  audit in `.jsonl`. Initial auto-review rejection ran nothing. No Main/source/build/current-output changes. Historical copy-only budget used4GiB reserve; current opt-in new-destination runtime links restore8GiB reserve and strict per-series disk checks. No historical paths are mutated by new cohort staging.

Earlier exact-binary evidence below retains its original stage/provenance:


- `M5-BUILD09-ANALYSIS.json`: default Debug `build-m5-offscreen-exit-09.log` Exit0; Engine
  `d532011d6761f257f9968c2cfa24587b1151f91e1b7f661a9fee8cb0b5f7f42f`, Editor
  `521ef24348478189caea68b2c8ada47b2a6a0dbd47b8e8154a4ab55e0398b136`. `M5-RELEASE-GPU-COVERAGE.json` records Release04 Exit0,
  Engine `c0841ab8930c2759aca68dd7fb25d869eb9e9bd475d1ce528868283afd44bebe`; build/source provenance only, no optimized native pair.
- Build06/f41 selected native normal/GBV tickets, five application processes and 240-frame stationary image evidence retain original provenance.
  `M5-BUILD07-RUNTIME-ANALYSIS.json` separately passes30 exact CPU/GPU collector samples/errors0 with the Main-immediate coverage fix.
  Old f41 GPU intervals omit some Main immediate submissions and cannot prove headroom.
- `m5-applications-03/manifest.json`: actual offscreen03 PASS,704x384,1000 profile rows/GPU samples,1121 native frames/errors0, normal Exit0;
  146 primary-window observations all report HWND0. Offscreen02 had1000 valid samples/HWND0 but failed finalization with0xC0000005;
  the build09 null-Window guard fixes only window-size persistence. Original failure remains failed.
- `m5-populated-player-02/paired-reanalysis.json`: actual cap1/cap2 Player scoped correctness PASS,1026/1013 observed application frames,
  native errors0, normal exits and two reviewed nine-cube PNGs. Sparse snapshots/two images are not exhaustive fence, temporal or performance proof.
- `m5-sdk-editor-01/sdk-native-dispatch-reanalysis.json`: PASS_SCOPED_REANALYSIS,7901 native frames/errors0,20 boundary cycles,
  FSR203/DLSS217 dispatches and6 transport sequences/18 DDS frames. Original reset-key postprocessor failure remains unchanged;
  no SDK pixel-quality/performance or per-dispatch FSR frame-identity certification.
- GPU-heavy01 remains FAILED: cold RT compilation coincided with bootstrap request7 Main-thread timeout; no readiness/QPC anchor exists.
  The child later self-exited and finalized3001 native frames/errors0 plus1000 valid collector samples, which do not satisfy the RT readiness/output gate.
- PIX01/02 remain FAILED before capture was sent. Both already had32 backend advances and before_state; startup-readiness and overescaping
  diagnoses are superseded. `m5-drivers/pix-single-attempt-offline-20261208.json` passes fake prewrite-only reconnect/no-replay contracts,
  proves both old literals decode correctly and preserves failed report hashes. This is not native PIX acceptance or proof of a unique original cause.
- CPU jobs-on01 remains FAIL for missing inactive-VFX startup shader support. Its trace has0/999 positive actual-work overlap pairs;
  envelope mean0.17346ms is diagnostic only. `m5-cpu-fixtures-02/manifest.json` adds only `vfx_particle.alasset`/`vfx_particle.hlsl`,
  all previous inputs unchanged. Jobs-off01 completed1000 samples/Exit0; independent reanalysis passes identity/query checks after correcting collected/exported trace counting.
  Actual-work overlap is still0/999. `m5-cpu-heavy-pre-gizmo-10.json` also records jobs-on02 PASS with1000 samples/errors0 and0/999 actual-work overlap.
- `m5-offscreen03-overlap-readonly.json`: real offscreen03 has22/999 positive work-overlap pairs, max0.1098ms/mean0.000424ms, p50/p95 zero.
  All1000 CPU/GPU tickets match; CPUComplete interval mean7.092638ms versus DIRECT interval3.935656ms is scoped Debug pacing evidence only,
  with no GPU-busy, Release performance or optimized speedup claim.
- Source diagnosis: Gizmo private legacy dynamic VB SetData -> PrepareLegacyMutation -> FlushPendingCommands drains the finite same-frame prefix;
  the later CreateResourceSync reason13 does not include that earlier wait. Next Logic can hide the remaining backend tail. Rare pool-lock gaps remain
  candidates, not proven root causes. Local Gizmo.cpp now uses existing versioned GPUOnly vertex streams; public synchronization/credit/slots are unchanged.
  rhi-dx12 architecture is synchronized. Build10 links Engine SHA `91038854ec1e2635cee2f18181886f53a7b20685ca01c4bafcf40bf30815a3e4`, but
  Original Debug10 RhiValidation LNK2019 was a fixture constructor/export issue; later full Debug11/runtime/native gates above supersede its pending state.
- `m5-pix03-independent-reanalysis.json` is SCOPED_PASS for one SDK End S_OK, actual2->1(reason3)->2, stable19056071-byte .wpix and owned normal Exit0.
  Original PIX03 run/summary remain FAILED; after_progress was never collected. The ART driver now waits for stable file plus real Frames16/after_state,
  closes only its owned Editor, then validates flushed SDK/admission logs before PASS. Offline4 JS+19 Python contracts passed; PIX04 was pending at that preparation point and its later independent scoped result supersedes this state.
- RT02 original run remains FAILED: output0 was a buffer, while RayTraceGI_PathTraceRaw is output/access4. ART bootstrap now guards index4 plus exact name.
  This is offline preparation; next native uses windowed rendering to avoid assuming offscreen and SceneView cameras are the same.
- That preparation checkpoint is historical; final M5 acceptance above supersedes its IN PROGRESS state. Default remains false; see m5-validation.md for exact warnings/scopes.

## Blockers

No unresolved required milestone gate. Historical failures, source-unavailable optional features and explicit validation limits are retained in m5-validation.md.

## Next Step

All implementation and acceptance gates are complete. Final local checkpoint records the reviewed tree; no further milestone, default-on, main integration or push is authorized. For future changes, read the recorded scopes and independently inspect the then-current main source rather than importing old dirty files.

## Known Follow-ups / Scope Limits

Nonzero native/allocator/startup warnings are retained. No process-global RSS/GPU-memory plateau, warning-free/leak-free, exhaustive device-removal,
SDK image-quality, full live UI/input/theme or PIX replay certification. Nonforce under-budget Trim candidate is source-reviewed, not directly fixture-
tested via current public API. Optional clouds/Surfel are source-audited; selected temporal capture is scoped. Raw stats/profile pointer APIs still rely
on owner contracts; inspected production callers use the proper local/joined/locked paths. No M3 performance claim; scoped M5 Debug work-overlap
observations are indexed separately and do not prove optimized benefit.
Native capture cleanup uses actual SDK return codes; a failed SDK End/Discard does not prove
SDK cancellation despite reset local admission flags. RenderDoc file-completion timeout remains a known follow-up; no timeout behavior was added.

## Outcomes

M1–M5 PASSED within their documented scopes. The engine supports opt-in bounded inter-frame production without a new thread, queue or slot. A hidden Gizmo per-frame drain and real pool cleanup concurrency failure were fixed and separately validated. The final matched Release observations show variable CPU gains and GPU latency-proxy costs, so the default stays false. The explicitly authorized393-copy deduplication preserves original paths/SHA and recovers6254784512bytes; all failed evidence remains. Completed plan, architecture facts and local checkpoint are preserved; no main changes imported/merged/pushed.

## Resume Protocol

Read README, this file and current milestone only. Inspect git status, final evidence paths and recorded source hashes before assuming drift-free state.
Resume the first incomplete step above; update current state before compaction. Mark stages PASSED only after scoped implementation/validation/diff
review. Preserve old failures/limits; never infer GPU completion from CPU acknowledgment or enable capacity2 before M4 acceptance.

## M4 Validation / Outcomes

- `m4-validation.md` is the current M4 evidence index; `history-m4-validation.md` retains intermediate fixture/build failures.
- Final default Debug build: build-m4-native-header-fix.log Exit0. Exact final Engine SHA256:
  `e7e41ee9692a6d2087f88786b2f731e34b234e33486757ebafa16c54d2abfb0e`.
- m4-core-worker-04: normal/deferred full suites PASS;17 new mock cases in normal, all six failure/Stop waiter/restart scenarios, old prefix/owner-terminal/
  200-restart checks retained. M4 is mock-only capacity2; real default remains1.
- m4-core-native-04 plus m4-core-native-flush-01:10 PASS results/errors0, complete callback/message transport. Includes1000 actual slot frames,
  typed upload Prelude64-word oracle,28 normal/cubemap identity rows, GBV queued owners, ImGui/capture/resize, scene/asset and uncertain-submit gates.
- M4-APPLICATION-ANALYSIS.json: five real applications normal exit; single/streaming120 ordered unique snapshots, static scene pixel-identical to M3,
  Player138 logic frames/source0 and matching first PNG. This cohort uses parent runtime-m4. The sole later production delta is the mode-boundary
  exception catch, proven by exact reconstructed parent source hash and final native command-mode-failure.json. Preserve this binary-scope distinction.
- Failure notification precedes cancellation cleanup; test or Main teardown must use the actual abort/join boundary before asserting released owners.
  Mode-boundary failure now disables Main mode, Stop/joins and rethrows. Production/API allowlists were kept strict while old fixtures migrated.
- Architecture rendering/threading docs describe bounded records, exact waits, fixed-prefix pause and explicit lifecycle recovery. No merge/push or
  default capacity change. Local CMakePresets remains excluded. Global memory, real overlap/performance/input latency and full temporal/SDK visual
  certification are not M4 claims; M5 still needs its own evidence.

### 2026-12-08 historical resumed build state (superseded by current validation)

- Default Debug build07 Exit0, Engine `dd532ec27c85deb0549798e2eff34ce7c33ef2e2eed47731516313dd001079ad`. Sole C++ delta from build06 was timing-only Main-immediate queue attribution; the later sampler07 gate is recorded above.
- Isolated Release configure succeeded, `/O2`/matching PDB and profiler/debug-layer/PIX off verified in `ART/m5-optimized-config-proof.json`. First build linked Engine, then process interruption stopped EditorTestHarness (CL1073807364/MSB4166); no Release PASS. Evidence: `ART/m5-optimized-build01-interruption.json`.
- On resume11:04 UTC no compiler/MSBuild/Editor/native was observed. Old build-02 hold explicitly RELEASED; build03 readiness was then requested. This is historical coordination, not a current wait.

### 2026-12-08 source-update review outcome

User explicitly selected impact review without import. `m5-source-update-impact-20261208.md` records corrected imported-baseline preview:62 overlapping code files,7 textual conflicts (one generated),1 modify/delete; main master unchanged,322 tracked dirty files and55 untracked code-area paths observed. No incoming files/index/baseline changed and no validation launched for this review. Release retry `build-m5-optimized-02.log` Exit0; old interrupted attempt retained. Shared build03 window explicitly RELEASED.

### 2026-12-08 historical baseline resume (subsequent gates recorded above)

User explicitly requested continuing without main-workspace updates. Debug07 runtime is frozen as `ART/runtime-m5-dd532ec27c85`, manifest `runtime-m5-build07-manifest.json`; driver AST checks pass. Fresh `coord-vfx-native-04.json` readiness was requested at that point; later sampler/Player gates are recorded above. Remaining correctness precedes formal optimized pairs; unaffected accepted checks retain their existing provenance.

### 2026-12-08 historical sampler/Player evidence and CLI repair

New sampler07 passed30 exact CPU/GPU ticket/fence samples/errors0. Actual populated Player cap1/cap2 completed1026/1013 app frames with
errors0 and nine-cube output; paired-reanalysis.json preserves two original postprocessing failures and narrowly classifies SDK sl.log as output.
Source review withdrew old offscreen label: actual terminal was Present. Explicit nonbatch graphics/render-size context forwarding is fixed;
Debug08 and Release CLI increment both Exit0. Build05 window was RELEASED; native06 readiness was then requested. Later real-offscreen and SDK results are recorded above.
Read m5-validation.md for exact paths/remaining gates. Surfel shader sampling is an explicit user-owned stub and thus SOURCE_NOT_AVAILABLE;
Clouds unregistered. No main-tree import, no default flip and no optimized throughput claim. M5 remains IN PROGRESS.

## 2026-12-09 local Main integration verification

The user requested integration after the independent M1–M5 checkpoint. Current master `58940205` and its separately captured
75 tracked dirty plus55 untracked files are the integration inputs. Snapshot and raw backups are retained under
`F:/AiluEngine/TestArtifacts/InterFrameMainMerge_20261209_01/baseline-02`; private WIP commits must never become master ancestors.
The code-only integration retains Main asset/Scene streaming and geometry/batching changes, with exact cross-frame CPU ownership boundaries.

- Debug `build-debug-05-current-main.log` passes; all12 native cases pass in `native-05/manifest.json`, including normal/GBV frame and geometry,
  Scene/config boundaries, command streaming and six CPU/concurrency smokes. Exact native Engine SHA is `c36b27c9b9f8d4659abec7a05ee6d3d39f4bdb0d9b0425020fb67d32e0b304d1`.
- The Gizmo fixture closes its active standalone predecessor through the real EndFrame path; cap2, six verified frames and36 GPU copy/readbacks pass.
  This verifies uploaded geometry lifetime, not Gizmo raster equivalence.
- Final Debug `build-debug-06-diagnostic-counters.log` passes after only Editor CSV/runner changes. All Engine production source bytes match native12;
  final Engine `2cbb17633d2f270df3e683c23569debfc3cfce391ae0fea3cf75f1adec89bc6e` differs only in generated build identity/revision.
- `editor-smoke-04/cohort.json` passes1000 actual cap2 samples,1000 GPU samples, errors0 and exact source/slot/epoch/fence gates. Each frame observes
  one view and4000 visible primitives;8000 logical submissions conserve128 instanced batches. The new oracle also passes28 isolated positive/negative checks.
- Preserve rejected builds and Editor attempts: plugin-root isolation failure, CPU-idle refusal and the old unbatched physical-draw oracle failure.
  No guard/threshold was removed to pass; original legacy CSV gates remain. Plugin autoload stays enabled.
- This is Debug integration correctness. No new image, broad visual, optimized-performance or input-latency certification is claimed; default remains false.
  Final Main application, ancestry, source parity and uncommitted-WIP preservation are recorded by `FINAL-INTEGRATION-VALIDATION.json` in the integration ART.
