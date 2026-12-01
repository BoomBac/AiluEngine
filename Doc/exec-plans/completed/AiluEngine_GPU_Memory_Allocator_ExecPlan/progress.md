# Progress — Free Range & GPU Physical Memory Allocator

## Current Milestone

**M5 — COMPLETE WITH CAPABILITY EXCLUSIONS (2026-12-01)**. M0–M5 supported gates pass. Ordinary eligible production resources default to placed;
explicit committed-only remains the control. Final Debug normal/GBV/default Editor checks pass. DXR/vendor execution, optimized performance and physical
device-loss recovery remain unclaimed. Visible-window acceptance is explicitly user-owned; no supplementary visible test was launched.

- Branch/worktree: `codex/gpu-memory-allocator`, `F:/AiluEngine/Worktrees/gpu-memory-allocator`.
- Source baseline master: `17ace692`; M2 checkpoint: `6bf0ceee`. M3 checkpoint is saved with this milestone; exact hash is indexed in current M3/acceptance.json after commit.
- Current evidence: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/`; authoritative M3 index/report: `M3/acceptance.json`, m3-validation-report.md.
- All remaining work stays Debug only (D017). Private CMakePresets.json MUST NOT be committed.
- Original master dirty changes remain separate. Restored worktree pins all eight submodules and uses existing SDKs as input.

## Progress

| Milestone | Status | Checkpoint/evidence |
|---|---|---|
| M0 | PASS | `cd0100800ec696b87422d97fa0ec6652a596616c`; m0-validation-report.md; previous host |
| M1 | PASS | `0ea24ffd4ff184350a1a0ffdec17998783f7f625`; m1-validation-report.md |
| M2 | PASS | `6bf0ceee2d5c2dac47656ead34c4c05a1ce7bd28`; m2-validation-report.md; current-host Upload Page regression also PASS |
| M3 | PASS | m3-validation-report.md + current M3/acceptance.json; native normal/GBV and independent oracles |
| M4 | PASS — supported scope | m4-validation-report.md + M4/acceptance.json;49 runtime cohorts:47 raw PASS +2 supported-state subsets,0 native errors,49 complete teardown reports; DXR/interop GPU execution not claimed |
| M5 | PASS — supported scope | validation-report.md +M5/acceptance.json; epoch05 default/control normal/GBV/Editor PASS |

## Decision Log

| ID | Decision |
|---|---|
| D001–D004 | Reuse Page dual-index ranges in API-independent FreeRangeAllocator; separate ownership/fence; no Buddy/TLSF/D3D12MA; future allocator owner is D3DContext, public RHI API unchanged |
| D005–D008 | Conservative Tier1-compatible classes; ordinary GPU-only Buffer/non-RTDS Texture first production scope; production RTDS/MSAA/AS/interop excluded; notifier+actual fence+simple-model activation; DescriptorPage/RG aliasing/residency are follow-ups |
| D009 | Production integration must have committed control switch; default placed policy waits for M5 validation |
| D010–D014 | Isolated source baseline excludes coordinator dirty changes; M0 probes opt-in after measurement; hidden numerical/image lane refrozen; normal Application Finalize owns cleanup; old v1 manual-drain crash is not accepted or a proven production fix |
| D015 | Batch stage edits, minimal relevant checks, avoid unaffected rebuild/rerun |
| D017 | Explicit user instruction: Debug only for remainder. Historical M0/M1 optimized results stay historical; M5 uses same-version/same-Debug committed/placed A/B with limits stated |
| D018 | Restore branch from saved M2 checkpoint into current F: worktree; M2 pending-checkpoint text was stale |
| D019 | Budget is advisory growth hint, never reservation-available bytes. Existing ranges first; pressure trims then one explicit committed native attempt; native HRESULT decides failure |
| D020 | Stop/join creators before allocator destruction/ShutdownAfterQueueStopped; queue/native lifetime is owner's precondition. Callback owns Inbox only, no Heap/Context/native |
| D021 | M3 byte-centered RT clear input replaces a half-LSB input; preserve exact expected bytes/global thresholds. Independent committed/placed native control and spec confirm original127 result is valid |
| D022 | Native/heap IDs remain process-monotonic across reinit; allocator cookie is independent. Native private tags and destruction inbox follow exact COM lifetime |
| D023 | An atomic pending-activation count skips submission's touched-native walk when empty; activation/state commit only after successful Signal. No per-Draw allocator lookup |
| D024 | M4 preserves strict DXR raw failures, accepts only independently verified supported state subsets under T4.4 capability rules; no AS/interop execution claim. M5 was unstarted at that checkpoint |

- Historical M4 evidence: `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M4/`. At M4, startup defaulted to committed-only. M5 now defaults eligible production resources to placed, fixed at initialization.
- Native/heap IDs use process-monotonic identity counters across allocator reinitialization; these counters own no resource or allocator state. Activation commits only after successful submission Signal.



## Surprises & Discoveries

- M0 reproduced exact-fit zero node, u16 release truncation, fragmented-page selection and >2MiB request policy defects. M1/M2 resolved their scoped paths; original source/policy evidence remains historical.
- CB root VA needs slice-specific recording/submission leases; parent COM alone cannot prevent slice overwrite. M2 immutable shared token plus manager weak records now reuse command completion/cancellation.
- Native allocation lifetime must follow exact native versions, including raw COM and replacements; state tracker registration alone cannot cover every first-use seam. M4 now covers raw retain/UAV/native callbacks and production factory callers.
- UINT64_MAX is device removal, not GPU completion. Execute-before-failed-Signal must fail-stop instead of recycling from stale fences.
- Current host GTX1050 is **HeapTier1**, LUID0xD487, UMA=false; real Tier1 normal/GBV evidence is now available. Previous RTX5070 results are not current-host timing evidence.
- RT clear0.5 is an ambiguous exact-byte oracle: committed and placed both return green127 here. Byte-centered input gives exact64/128/191/255; full failed and independent-control evidence is retained.
- Two rejected native cohorts exposed fixture oracle/count/pointer defects, now corrected. Accepted native-normal-03 and native-gbv-01 have complete teardown evidence and matching binary pair; do not reuse failed cohorts.

## Validation

| Layer | Actual result |
|---|---|
| Historical M0 | Source/lifetime matrices, CPU RED, native baseline, hidden frame/probe/inventory; see baseline.md/m0-validation-report.md. Raw20261130-01 artifacts absent on current host |
| Historical M1/M2 | Stage PASS checkpoints above; original release evidence stays historical, no new Release work |
| M3 Debug build | Engine and final RhiValidation PASS, build-debug-retry4.log/result; initial test linkage error and all diagnostic/redundant build logs retained/excluded as documented |
| Current range CPU | PASS:200000 random operations,21018621 checks,11 split/6 Free OOM sites |
| M3 normal +GBV | Each PASS:3065 checks,39120 independently recomputed values,74 live rows/3 classes, full Trim0, complete polling through teardown/errors0/exit0 |
| Current Upload Page | PASS:2669 checks,7 cases,384 exact GPU words,6144 logical slices, actual86<87<88 fence order and normal shutdown weak expiration |
| Native RT control | PASS:4 independent committed/placed cases×16 pixels, correct centered bytes,0 messages/errors/corruption |
| Analyzer CPU rejection | PASS:9 rejected corrupted/incomplete/overlap/GBV-mismatch cases; these are not extra GPU/performance runs |
| M4 integration | Debug Engine/Editor/Player/RhiValidation PASS; LIFE/ACT normal+GBV; production normal both modes + placed GBV; full supported regression matrix; see M4/acceptance.json |
| Production modes | PASS:20 records/mode,placed9 buffers +7 textures;4 additional shape natives incl legacy CubeMap;12848 main +4902 shape values independently checked across core7 |
| M4 regressions |43 rows:41 raw PASS +2 strict no-DXR exits with21 supported state cases/38 traces each; real10000-resource churn both modes; Native39120 values per normal/GBV; UPLOAD384 words/mode |
| M5 final | Full54 regression, final core14, Debug A/B3/mode,12 detailed inventory exports, lifecycle, final default native4 and Editor2 PASS; see final report |
| Visual/performance limits | User owns visible-window acceptance; Debug-only timing and exact native payload/golden evidence do not establish optimized speedups |

## Blockers

No ordinary-resource M4 implementation blocker remains. Actual GTX1050 has no DXR: strict STATE-CORRECTNESS exits1 only at ST-AS after all21 supported cases pass; the DXR synchronization companion does not run. Both raw FAIL results remain intact, alongside independent supported-subset analyses and native Device capability crosschecks. Vendor interop execution and physical device-loss recovery are not claimed.
Old M0 manual-drain and M3 rejected/control cohorts remain excluded, as documented in their reports.

## Next Step

No implementation work remains in this plan. User performs visible-window acceptance independently. Reopen only a concrete follow-up with its own scope.

## Known Follow-ups

- Production RTDS/MSAA/AS/interop, descriptor allocator reuse, RG aliasing/defrag/residency and Vulkan remain excluded.
- Native first-use submit overhead and64MiB block/idle-cache costs are measured; optimize only with a separate profiling task. No optimized/residency benefit claimed.
- Legacy RTDS/UI warm caches retain real owners; finite resize/reload bounds and raw counts are reported. Further cache tuning is outside this allocator task.
- Physical device removal/recovery, supported DXR/vendor execution and visible-window acceptance are unverified; the last item is explicitly user-owned.

## Outcomes

M0–M5 are complete in the supported scope. Core FreeRangeAllocator serves legacy upload slices and device-owned physical heaps. Exact native destruction,
actual submitted/completed fences and first-use alias activation protect ranges independently of logical wrappers. M5 adds authoritative complete managed
accounting, per-heap/free layouts, native metadata, existing diagnostic/export integration and independent analyzers. Ordinary eligible production resources
now default to placed. Explicit committed control and special-resource policies remain available.

Debug builds, normal/GBV numerical/lifetime/fault gates, same-Debug3-repeat A/B and Editor lifecycle evidence pass. Creation is cheaper in the measured churn,
while first-use submit and reserved/observed memory cost more; no universal speedup or memory reduction is claimed. See validation-report.md and
M5/acceptance.json for exact source/binary epochs, raw exclusions and checkpoint. Private CMakePresets.json remains uncommitted; no push.

## Resume Protocol

Read README.md +this file and only the current/next named milestone. Inspect git status, checkpoint, actual host and task processes before new work.
Use this F: worktree, its isolated Debug outputs and fresh F: artifact directories; keep private presets out of commits. Original master dirty code is outside this task.
Do not reread all older milestone files or repeat accepted unaffected checks. Preserve measured/expected/unsupported distinctions and progress hard gates sequentially.
Pre-consolidation chronology is preserved in current M3/progress-before-m3-consolidation.md; original M0 chronology was recorded at historical M0/progress-before-m0-consolidation.md.

### M5 implementation checkpoint — 2026-12-01

Base 495aa8a7, F: worktree; private preset excluded. Fresh evidence in `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M5/`. Implementing consistent ledger (including concurrent creation reservations), native metadata and inventory semantics; default remains committed-only until final gates.

- M5 CPU checks: SDK-free RHI dependency check PASS (16 roots/18 headers/26 native seams); new offline ledger tests3 PASS; existing memory-analysis suite9 tests OK with1 existing skip. Initial Debug build pending at this checkpoint.

### M5 resume checkpoint — core validation running

- Debug build01 and build02 PASS for Engine/RhiValidation/Editor/Player; build02 also compiles the production ledger/inventory export fixture.
- SDK-free header guard PASS. CPU range PASS:200000 operations,21018621 checks,11 split/6 free OOM sites.
- Offline ledger3 tests PASS; existing analysis9 tests OK/1 existing skip. Old/new owner dedup same-input RED65536B -> GREEN1310720B for20 shared-heap allocations.
- Independent telemetry corruption rejects7 cases in `M5/telemetry-analyzer-self-tests-02/results.json`. First self-test setup did not actually change an offset and is excluded.
- telemetry-normal-01 (pre-final fixture epoch), telemetry-normal-02 and telemetry-gbv-01 runtime/teardown+independent layouts PASS.
- production committed/placed normal PASS, including independent M4 payload/shape and new complete-ledger crosscheck: placed has179 managed natives vs103 inventory-observed IDs; counter native absent from logical inventory but present in ledger.
- `M5/RunM5Core.py` is currently running serial8-case core cohort (progress in core-progress.json); completed6 at checkpoint, including committed12288-resource churn. Session output is only a convenience; inspect artifact results before continuing.
- Remaining: finish placed long stress and short GBV, full supported M0–M4 regression, original hidden3D/create-probe + static inventory Debug A/B3 repeats, Editor reload/resize/normal exits, final default policy and deliverables/checkpoint.
- Source newer than build02: AutomationEditorService unknown allocation metadata now emits unavailable instead of zero-valued committed identity; compile in next batch before Editor acceptance.
- Review follow-up before final batch: TagCommittedResource now owns ledger records; validate optional native requirement hints and reject unavailable requirements rather than recording0. Existing M4 committed-control test passed desc.Width as size (identity-only then); update that fixture to actual requirements/default query and add invalid-hint/notifier rollback assertions. No such change has been applied at this checkpoint.
- Header comments need final synchronization: TagCommittedResource still has its old no-record/no-callback comment; inventory summary comment predates complete managed ledger. Their code is already new; keep source/build provenance explicit when correcting comments.
- Default remains committed-only. All task evidence is in `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M5/`; private CMakePresets.json must remain uncommitted.

### M5 core cohort complete / registration hardening batch

All8 core cohorts PASS runtime, complete teardown/errors0 and independent ledger/token analyzers. Both normal modes create/use/retire12288 natives;
placed GBV covers1536. Initial accepted pair is correctness evidence, not a three-repeat final A/B claim. `M5/core-progress.json` indexes all8.
Registration hardening now applied: committed requirement hints must match native allocation info; missing requirements fail explicitly; metadata OOM
returns HRESULT; notifier failure rolls back tag/record and permits retry. The old M4 identity fixture now queries true requirements instead of passing
logical Buffer width. TELEMETRY adds wrong-hint/metadata/notifier failure assertions. These changes + Editor unavailable JSON compile in build-debug03.
Default remains committed-only; full regressions and final same-Debug A/B remain outstanding.

### Pending final batch after epoch03 regression

Epoch03 source/binary manifest is frozen in `M5/source-epoch03/manifest.json`; full54-case serial regression is running from build03.
After freezing it, pending source now also counts committed-registration successes/failures in the existing managed request counters; TELEMETRY expects
1048 requests =1045 successes +3 injected/invalid failures and1045 retirements after drain. This counter-only refinement is NOT in build03; compile it
with the final startup-default candidate after functional regressions pass, then rerun TELEMETRY normal/GBV and final A/B on that synchronized binary epoch.
No production eligibility/lifetime/activation rule was changed by the counter refinement. The field scope explicitly excludes direct native failures before registration.

### USER PAUSE checkpoint — 2026-12-01

The user explicitly requested: "先暂停，之后等我命令". Test scheduling was stopped by terminating only the owned RunM5Regression.py parent
(PID23936); the already-running RunM5.py child for `regression-placed-cmd-worker-01` was allowed to finish safe native teardown. Its eventual
status must be checked against result.json/run-summary.json/binaries-pair.json before resume; it may not be indexed in regression-progress.json
because the scheduler stopped. Do not infer a new run from the absence of its progress row, and do not overwrite its fresh-directory evidence.

- Indexed regression progress at pause: 43/54; raw PASS 41; supported no-DXR subsets 2; no unclassified failure.

- Core8/8 PASS: both12288-native normal modes +1536-native placed GBV, telemetry normal/GBV, production both modes/placed GBV. Independent layout/token/native-counter checks PASS.
- Build03 PASS and EXE/DLL copies matched. Exact source epoch03 and actual RhiValidation.exe/Editor.exe/Engine_d.dll are preserved in `M5/source-epoch03/`.
- Current production default is still committed-only. M5 is NOT accepted, NOT archived and NOT committed. Private CMakePresets.json remains pre-existing/uncommitted.
- Source pending the next batch (not in build03): TagCommittedResource managed request success/failure counters + TELEMETRY1048=1045+3/retirement assertions;
  backend GpuCommitted.* aggregate pool rows; explicit owner unknown/current per-reason fields in existing automation JSON. No eligibility/lifetime/activation changes in this pending batch.
- Prepared but NOT RUN: `M5/RunM5Scenes.py` (original1k hidden scene,120 warmup+300 samples,3 repeats/mode, existing golden checks and controlled300-create probe);
  `M5/RunM5Memory.py` (original Baseline3D inventory +task-owned reload/resize cases, natural exit, native validation reports, exact runtime evidence retained).
- Remaining: finish54-case supported regression; compile pending batch/final policy candidate after functional gates; final TELEMETRY normal/GBV and synchronized production/long stress repeats;
  original-workload same-Debug3-repeat A/B +Editor inventory/reload/resize/exit; validation-report.md, final coverage/architecture/progress, default policy gate and checkpoint.
- Pending review: current stress CSV writes DXGI numeric fields without an availability flag (accepted current samples have valid nonzero budgets). Before final reusable A/B tooling,
  represent unavailable samples explicitly. Header comments for TagCommittedResource and inventory summary still describe older metadata semantics; synchronize as documentation.
- To resume the regression driver, reconcile existing case directories first. `RunM5Regression.py` reuses indexed completed rows but enforces fresh directories for unindexed runs.
- F: space was conserved by compacting25 completed PASS cohorts' identical Engine/Res inputs: `M5/shared-engine-inputs/` +canonical manifest and each cohort's `engine-input-reference.json`/delta
  exactly reconstruct the original input tree. CSV/logs/native/teardown reports remain in their original paths. No prior M3/M4 evidence or source inputs were removed.
- M5 tool/source scope notes and all fresh evidence remain under `F:/AiluEngine/TestArtifacts/GpuMemoryAllocator/20261201-resume/M5/`.

Pause cleanup complete: the in-flight CMD-WORKER round has now naturally exited0, native PASS/errors0/complete teardown; no task test process remains. It is still unindexed in regression-progress.json and must be reconciled on resume. Waiting for explicit user instruction.

### User resumed — 2026-12-01

User explicitly said 继续. Pause instruction revoked. Reconciled CMD-WORKER natural exit0, complete errors0/teardown, unchanged binary pair/workspace; indexed44/54. Resume remaining10 cases using the unchanged epoch03 binary, then compile pending final batch and complete Debug-only A/B/Editor gates. Historical pause notes above are retained for chronology.

### Epoch03 regression complete

54/54 complete:51 raw PASS +3 strict no-DXR supported subsets;54 complete teardown/workspace/binary checks,0 native errors. `M5/regression-runtime-acceptance.json` and regression-progress.json are authoritative. Final diagnostics/counter/DXGI availability source batch compiles in build-debug04; default remains committed-only pending A/B/lifecycle gates.

### Epoch04 and final lanes checkpoint

Build04 PASS; final core14/14 PASS (TELEMETRY2, production3, six12288-native interleaved A/B, short GBV, original scene fixture generation2).
Exact managed request/failure/retirement assertions PASS. Current M0 fixture manifest hash exactly reproduces1ACEA694...AD171;1000 primitives/1 view/704x384/seed17.
Raw A/B data is in stress-ab-report.json: Debug create p50 medians0.3249ms ->0.0440ms, submit0.4478 ->0.8531ms, placed reserve256–384MiB; no optimized/GPU gain claim.
Scene setup rejected01 missing PIX runtime (pre-main0xC0000135), rejected02 default Blender module missing despite full420-frame/native/probe/exit0. Preserved/excluded.
Staged existing WinPixEventRuntime.dll and built existing AiluBlenderLiveLink/AiluAgentPlugin with build-debug. Epoch04 Engine/EXE hashes unchanged.
Fresh committed three-repeat scene cohort03 is running via RunM5Scenes.py. Remaining: placed same-reference cohort, original static inventory3/mode, lifecycle checks,
final policy default gate/build/smoke, final acceptance documents and commit. Default remains committed-only.

### Final default candidate — epoch05

- Regression54/54 complete (51 raw PASS +3 strict no-DXR supported subsets); final core14/14 PASS.
- Same-Debug raw stress3/mode, hidden1k scene3/mode and original L1 static Baseline3D3/mode accepted. VMMap was installed at F:/VMMap; first PATH discovery failure is preserved/excluded.
- Scene2520 raw/1800 valid/720 warmup frames, six identical704x384 payloads and original golden comparisons,1800 probe native creations/destructions PASS.
- Independent11 complete inventory exports PASS; seven corruption inputs rejected; CPU ledger/export4 PASS and existing analysis9 OK/1 pre-existing skip.
- Five real11/1-entity reload/unload cycles;4-size resize, extended3/8 cycles and committed control;12 normal memory/lifecycle Editor exits/errors0.
  Placed live bytes repeat with dimensions, actual native owners/caches retained. Legacy RTDS warm-cache count/bytes do not equal cold start; see report for finite observed bounds and30s settling evidence.
- Build05 Debug Engine/RhiValidation/Editor/Player PASS; four Engine copies identical. C++ behavior delta from epoch04 is startup policy only; header comments synchronized.
  Source and actual binaries are frozen in M5/source-epoch05. Explicit A/B observations from epoch04 remain valid for unchanged explicit strategies.
- User explicitly declined supplementary visible-window test and will perform it themselves. No UI/whole-Editor visual acceptance claim.
- Final default/control smokes and hidden default Editor checks are pending; M5 is not yet marked COMPLETE or archived.

### Final M5 acceptance

Epoch05 default/control native4/4 PASS, independently checked production20 natives/9 Buffer+7 Texture placements, exact payloads/shapes, full teardown/errors0.
Default hidden Editor scene420 frames/300 valid samples/0 invalid matches committed raw DDS payload exactly; default L1 inventory reconciles4 heaps/680 managed natives.
M5/acceptance.json is the authoritative final index; source/binary manifests03/04/05 remain frozen. Final source/diff checks PASS. This plan is archived under completed.
The M5 checkpoint is the commit containing this final record, with its hash also written into the external acceptance index after commit.
