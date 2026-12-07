# Execution Progress — Inter-frame Render Pipeline

## Current Milestone

M4 — Bounded Submission Protocol · NOT STARTED. M1–M3 PASSED. M3 source/document checkpoint is being recorded locally; read M4 only after that
checkpoint. CPU capacity remains1; M5 stays locked. Checkout: `C:/Users/BoomBac/.codex/worktrees/inter-frame-render-pipeline/AiluEngine`, branch
`codex/inter-frame-render-pipeline`; baseline local master `058eebf9` plus the user-authorized Begin/Seal prerequisite import.

## Progress

| Milestone | Status | Evidence / commit |
| --- | --- | --- |
| M1 | PASSED | `743b71c8`; M1-FINAL-ANALYSIS.json, native identity gates and480-frame scoped temporal evidence. |
| M2 | PASSED | `a81b09c0`; M2-FINAL-ANALYSIS.json,17-run cohort and actual post-submit failure gate. |
| M3 | PASSED | M3-FINAL-ANALYSIS.json;19 native result records, CPU stresses, actual SDK/Shader/application/240-frame image gates. Local checkpoint follows. |
| M4 | NOT STARTED | Read m4-bounded-submission.md next; keep capacity1. |
| M5 | LOCKED | Requires M4 PASSED; capacity2/overlap and matched performance gates are not started. |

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

No unresolved M3 ownership/runtime blocker within the recorded scope. M4/M5 have not been accepted. Current own build/Editor/native processes exited;
ScenePassBatching ordered window was explicitly RELEASED before final validation. If another window is requested, record true current process state.

## Next Step

Record local M3 source checkpoint (excluding CMakePresets), then read m4-bounded-submission.md and inspect Worker/GraphicsContext/Application protocol.
Implement/test bounded multi-frame-capable ownership at capacity1. Only M4 PASSED unlocks capacity2. Do not repeat unaffected passing gates.

## Known Follow-ups / Scope Limits

Nonzero native/allocator/startup warnings are retained. No process-global RSS/GPU-memory plateau, warning-free/leak-free, exhaustive device-removal,
SDK image-quality, full live UI/input/theme or PIX replay certification. Nonforce under-budget Trim candidate is source-reviewed, not directly fixture-
tested via current public API. Optional clouds/Surfel are source-audited; selected temporal capture is scoped. Raw stats/profile pointer APIs still rely
on owner contracts; inspected production callers use the proper local/joined/locked paths. No M3 performance or real two-frame overlap claim.

## Outcomes

M1–M3 complete within their documented scopes; current production behavior still capacity1 with previous-frame waits. All changes are local to the
independent checkout; source checkpoint is being recorded. Main checkout/push/merge are untouched. Overall objective awaits M4 and M5.

## Resume Protocol

Read README, this file and current milestone only. Inspect git status, final evidence paths and recorded source hashes before assuming drift-free state.
Resume the first incomplete step above; update current state before compaction. Mark stages PASSED only after scoped implementation/validation/diff
review. Preserve old failures/limits; never infer GPU completion from CPU acknowledgment or enable capacity2 before M4 acceptance.
