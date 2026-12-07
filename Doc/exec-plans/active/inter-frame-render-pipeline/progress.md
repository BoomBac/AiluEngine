# Execution Progress — Inter-frame Render Pipeline

## Current Milestone

M4 — Bounded Submission Protocol · PASSED. M1–M4 are accepted within their recorded scope. M4 source checkpoint is being recorded; next is M5.
Real rendering remains CPU capacity1; capacity2 has only run in isolated CPU mocks. Checkout:
`C:/Users/BoomBac/.codex/worktrees/inter-frame-render-pipeline/AiluEngine`, branch `codex/inter-frame-render-pipeline`;
baseline master `058eebf9` plus user-authorized Begin/Seal prerequisites. M3 checkpoint `2d64340d` remains the M4 source baseline.

## Progress

| Milestone | Status | Evidence / commit |
| --- | --- | --- |
| M1 | PASSED | `743b71c8`; M1-FINAL-ANALYSIS.json, native identity gates and480-frame scoped temporal evidence. |
| M2 | PASSED | `a81b09c0`; M2-FINAL-ANALYSIS.json,17-run cohort and actual post-submit failure gate. |
| M3 | PASSED | M3-FINAL-ANALYSIS.json;19 native result records, CPU stresses, actual SDK/Shader/application/240-frame image gates. Local checkpoint `2d64340d`. |
| M4 | PASSED | M4-FINAL-ANALYSIS.json; full normal/deferred Worker suites,17 mock protocol cases,10 native results/errors0, scoped five-application parity. |
| M5 | NEXT / NOT STARTED | Enter after M4 checkpoint/diff review; real capacity2, overlap, performance, memory and latency gates remain. |

## Decision Log

- Master `058eebf9` lacks Begin/Seal. User approved only required streaming prerequisites; import manifest is
  `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/prerequisite-import.json`. Unrelated main-tree changes were excluded.
- Preserve one Main producer, one ordered Worker/queue,3 GPU-lifetime slots, explicit source Frame ID (0 valid), exact slot epoch and actual terminal
  fence. CPU credit includes producing/sealed/consuming frames. No frame%2/backend-count inference and no silent drop/fake zero-fence completion.
- M3 uses exact queued owners, frame/standalone RT leases, normal Registry Try collection, sealed ImGui data with owned vendor adapter, explicit
  destructive/special-operation boundaries and value/locked statistics snapshots. Ordinary no-op maintenance adds no drain.
- Batch changes before build, keep SDK-enabled local Debug validation isolated, reuse unchanged passing gates. Parent `runtime-m3` evidence is retained
  after the sole final Application restore-event delta; new `runtime-m3-final` separately validates the affected window path plus SDK/Shader/images.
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

## Blockers

No unresolved M1–M4 blocker within the recorded scopes. M4 is PASSED; M5 has not started. Current own build/Editor/native processes exited;
ScenePassBatching ordered window was explicitly RELEASED before final validation. If another window is requested, record true current process state.

## Next Step

Record the reviewed M4 local source checkpoint, then read m5-enable-cross-frame.md and the performance-profiling skill. Implement the opt-in real
capacity2 path and verify actual overlap with matched correctness/performance evidence. Do not infer throughput or latency from M4 mock tests.

## Known Follow-ups / Scope Limits

Nonzero native/allocator/startup warnings are retained. No process-global RSS/GPU-memory plateau, warning-free/leak-free, exhaustive device-removal,
SDK image-quality, full live UI/input/theme or PIX replay certification. Nonforce under-budget Trim candidate is source-reviewed, not directly fixture-
tested via current public API. Optional clouds/Surfel are source-audited; selected temporal capture is scoped. Raw stats/profile pointer APIs still rely
on owner contracts; inspected production callers use the proper local/joined/locked paths. No M3 performance or real two-frame overlap claim.

## Outcomes

M1–M4 complete within their documented scopes; real production capacity remains1 through bounded reservation. All changes are local to the independent
checkout; M4 source checkpoint is being recorded. Main checkout/push/merge are untouched. Overall objective awaits M5.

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
