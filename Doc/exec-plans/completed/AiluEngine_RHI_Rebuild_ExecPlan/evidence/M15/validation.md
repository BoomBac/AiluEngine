# M15 validation evidence — Core A and pending final B

2026-11-03. **M15 remains IN_PROGRESS / NOT ACCEPTED.** This record preserves the actual Core A results and selected retries. It does not grant FINAL-01..10, close M15, advance another milestone, or replace the final `ValidationReport` maintained by the root executor.

Artifact root (all relative artifact paths below resolve here):

```text
F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/2026-11-03/session-01/
```

## Version and environment boundary

- Checkout: `C:/Users/liusongchen_e/OneDrive/AiluEngine`; recorded HEAD `be86f556865240422c22eaa58d38a9a778cd8eac`, with existing dirty work preserved. A HEAD alone does not identify this uncommitted source tree; use `starting-dirty.patch`, `core-a-source-manifest.json` and the final source/production delta records.
- **Core A Engine SHA256**: `F5F17AD3373843D0752D46A710C2F3141D47A49FF84F149C6627ED0EA3754A51`.
- Core A production fixture `RhiValidation.exe` SHA256 recorded by the actual runtime summaries: `50B27FF34B7126E4A74E49E4C1D8788E7397BEB2A4C7CE1B6D7DE5BCDE33C897`.
- Core A actual Editor SHA256: `3D7BCF55F3C92B29FA47008F0BAD952CCE9E3205280DA4BB7A02F8494A4A5E69`.
- Current-host evidence reports Windows 10 Enterprise `10.0.19045`, GTX 1050 driver `31.0.15.5161`; the full adapter inventory, including virtual display adapters, is retained in runtime summaries. The GTX 1050 does not satisfy the actual ST-AS/DXR gate.
- Builds use `cmake --build --preset build-debug`; Debug profiler stays ON. Performance remains deferred under D036. Optional SDK configuration and actual runtime evidence remain distinct.
- **Final B is a separate version.** Core A PASS evidence is not relabeled as final B evidence. `final-production-delta.patch` records the constructor-validation change against Core A. The root executor must bind final B binaries, source delta, builds and selected final attempts before recording its outcome.

## Core A executed matrix

| Evidence | Actual result | Acceptance boundary |
| --- | --- | --- |
| `cpu-01/closure-summary.json` | 25 steps; all exited 0; `SELECTED_RUNTIME_CHECKS_PASSED` | Includes static public dependency/packet coverage, pool/model/type/legacy/PSO smoke tests. This predates the new constructor-accounting test; it is not the final 26-step CPU suite. |
| `native-02/closure-summary.json` | 16 steps, eight fixtures in Debug and GBV; all PASS | Exact executable hashes are per row. Five migrated native fixtures explicitly report complete polling-message evidence and zero errors. `native-01` is retained separately and is not promoted by this later result. |
| `production-01/closure-summary.json` | 136 runtime/analyzer steps; **17 failed**, 20 rows require case-specific review | The aggregate remains FAILED. The breakdown and selected retries below explain the failures without editing their original results. |
| `lifetime-01/closure-summary.json` | Six steps; initial Debug lifetime runtime/analyzer failed; GBV lifetime and both static-RG runs passed | The failed aggregate is preserved. The longer Debug retry is separate evidence, not an overwrite. |
| `lifetime-debug-retry-01/{run-summary,result,numeric_analysis}.json` | 100000 Debug lifetime iterations, timeout allowance900s, exit0, independent analysis PASS | This is a direct production-runner output directory, **not** a closure-group directory; no `closure-summary.json` is expected here. |
| `production-parameter-retry-01/closure-summary.json` | Eight steps, all exit0; four runtime results remain **BASELINE** | Only BASE-06/07 Debug/GBV and their analyzers were rerun. The runtime count is1000, a legal baseline count. BASELINE does not become correctness PASS. |

Native `native-02` details, each executed in **both** Debug and GBV:

| Fixture | Checks per mode | Recorded scope |
| --- | ---: | --- |
| RhiFormatDx12Smoke | 640 | Actual format conversion/capability/resource/readback matrix; complete `info_queue_poll`, errors0 |
| RhiSamplerDx12Smoke | 283 | Sampler mapping/cache/GPU matrix; complete polling evidence, errors0 |
| RhiTextureDx12Smoke | 269 | Physical texture/resource matrix; complete polling evidence, errors0 |
| RhiBufferDx12Smoke | 2133 | Buffer matrix,160 GPU cases; complete polling evidence, errors0 |
| RhiViewDx12Smoke | 73 | View matrix,19 GPU cases; complete polling evidence, errors0 |
| RhiPipelineNativeSmoke | 41 | Pipeline converter/native GPU matrix,7 GPU cases; recorded polling, errors0 |
| RhiCommandSyncNativeSmoke | 13 | Actual queue/attachment/fence/resolve/indirect fixture; recorded polling, errors0 |
| D3DDebugMessageCaptureSmoke | 35 | Message-capture behavior with intentional message injection; this is not a declaration that injected messages were absent |

Complete polling evidence for the first five fixtures is checked explicitly by `SummarizeRhiClosure.py`: missing/false completeness, unavailable transport or null error count cannot be treated as zero errors. Field availability differs for the remaining fixtures and is not invented in this report.

## Original production failures and selected retries

The17 failures in `production-01` are exactly:

| Original failed steps | Count | Cause and disposition |
| --- | ---: | --- |
| BASE-06/07 × Debug/GBV × runtime/analyzer | 8 | Runner initially supplied12; actual `RunStateChurn` requires1000 or10000. The runner now fixes both cases to1000. Separate `production-parameter-retry-01` has eight exit0 steps. Runtime/analysis BASELINE semantics remain. |
| FORMAT-LEGACY × Debug/GBV × runtime/analyzer | 4 | The negative unsupported-format fixture encountered `Unsupported texture pixel format` earlier than its expected rejection boundary. Final B changes the fixture and validates before legacy texture base construction/accounting. Final B targeted retest is pending in this record. |
| STATE-CORRECTNESS × Debug/GBV × runtime/analyzer | 4 | Raw failure: `ST-AS requires a DXR-capable device`. Strict analyzer remains FAIL:21 supported cases and38 transition-subresource observations do not satisfy the required ST-AS case. No analyzer expectation or gate is removed. |
| BUSINESS-BRIDGE GBV runtime | 1 | Raw failure: `RG-08 legacy volume UAV-write SRV-read GPU oracle remains exact`. Fixture creation used `CreateResourceSync` without waiting for the GPU readiness required by the later observation. The final fixture adds the wait/readiness check; final retest is pending here. Debug's prior PASS is not a substitute for GBV. |

The production group covers submission/pool/resize; descriptor ring/bindless/worker/ImGui; state/overlay/submission-failure; command-worker/postsubmit/resize-stop; legacy format/texture/CPU texture; buffer readback/pool/dynamic; View/mipmap; Binding/UAV/library; Device; sky/color-only; RG contract and business bridge. A runtime process PASS alone does not close the rows marked `ReviewRequired`; their actual CSV/pixel/counter evidence needs the independent case-specific checks and final selected-attempt index.

Keep all original directories and raw status fields. The old136-step summary must not be rewritten as a fully passing suite by replacing its failed entries in place.

## Lifetime and static RenderGraph evidence

- The first100k Debug LIFE attempt was killed by the **inner180-second** production-runner deadline. Its raw nested `run-summary.json` records `TimedOut=true`, exit-1 and no completed `result.json`; the outer closure row had not itself reached its240-second deadline and therefore shows a different timeout flag. These are separate timeout layers, not evidence that the run completed.
- The selected retry `lifetime-debug-retry-01` used900 seconds and completed100k Debug with complete polling-message evidence, zero errors and independent PASS. Checkpoints1000/10000/100000 have active0, pending0, state_entries=resident2, retired equal to creations; final submitted=completed6273.
- `lifetime-01/production/GBV/STATE-LIFETIME/output` completed10000 GBV with independent PASS; final resident/state_entries2, pending0, retired10000, submitted=completed647.
- Each of `lifetime-01/production/{Debug,GBV}/RG-STATIC/output` completed1000 frames and32000 checked pixels. Both report three transient allocations, resident63, peak/final state entries66, pending0, submitted=completed3091, and final verification of six source subresources. Static observations retain continuous frame IDs, persistent source identity, pixel-match flags and Fence/state bounds.
- This follows the existing D033 split:100k Debug plus10k GBV. It neither waives confirmed leaks/Fence errors nor changes historical long-GBV failures into PASS. Static RG's serialized readback workload is not a frame-time benchmark or a proof of whole-engine leak freedom.

## Assets, presented Editor and PIX

`asset-02/summary.json` and `report.md` record four isolated CPU commands, all exit0: asset record/replay, MaterialShaderLifetimeSmoke and PlayerBootstrapSmoke. Material lifetime covers32 reload/refresh/override/copy/move/teardown cycles. Scene replay checks19 entities and persistent GUID roundtrip; the derived v1 Prefab checks the root ScriptComponent reference to `01234567-89ab-cdef-0123-456789abcdef`. Fixture and binary post-checks passed. Earlier `asset-01` and asset-02 setup/console interruptions remain preserved; successful commands were not rerun merely to replace their logs.

This has explicit limits: the Scene is a byte-exact **current-checkout** `Engine/Res/WaterTest/empty_scene.almap`, and the Prefab is a **derived v1 schema oracle**. Neither is an original historical serializer recording. PlayerBootstrapSmoke checks read-only runtime roots/save protection; it is not an actual cooked Player GPU run or natural standalone PlayerMain exit. These CPU results do not independently close FINAL-04.

`editor-01` ran the actual isolated Baseline3D Editor:120 warmup +120 sample frames, normal exit0, actual foreground screenshot before/after verification, nine protected workspace entries restored, numeric analysis PASS with240 frames/zero validation errors. Its own analysis explicitly says **no M0 golden or performance comparison**. The screenshot evidence is a current-host presented baseline, not the missing original M0 golden or final B presentation.

`pix-core-a-01` is actual automation-triggered PIX transport:180 expected/actual frames, normal exit0, native probe validation PASS, protected files restored. The raw capture runner deliberately retains `PASS_TRANSPORT_ONLY`, `ReplayVerified=false` and `VisualAcceptanceVerified=false`.
`pix-replay-core-a-01/run-summary.json` separately records pixtool open/save-event-list/single-playback exit0, binding the capture SHA256:

```text
C1696932F0222F2E9B98616C212F2BD4D1B41777F897FD66C8770E767B4EDC2E
```

The `.wpix` is18934507 bytes. Replay is separate positive evidence; it does not alter the capture runner's transport-only result, establish visual acceptance, or provide RenderDoc/DXR evidence. D101 permits the automation trigger without menu clicks.

## Final B — completed feasible validation, acceptance remains blocked

The full Debug command exited0 (`build-final-debug-01.log`), as did explicit Player/RhiValidation/new constructor-smoke targets (`build-final-targets-01.log`). Normal AiluHeadTool generation ran; these are incremental-tree builds, not clean-pull evidence.

Final Engine SHA256 is `9CB0FC6697CDAEDF979DDFD029D04A3D15B18116AC84BAC011519E2B9760E475`; Editor EXE remains`3D7BCF55...`. `final-runtime/manifest.json` archives five final binaries. `version-boundary.json` verifies1173 of1174 frozen production sources unchanged from Core A; onlyD3DTexture.cpp differs, moving format rejection ahead of base allocation/2D release. This is not a blanket new ownership/accounting design.

- `cpu-final-01`:26 steps PASS, including8 invalid2D/3D/RT/Cube construction cases without GPU. Exact global/RT counters stay0, rejection succeeds, native resource absent. `creation-red-01` retains the original Core A four-case counter-underflow RED.
- `production-final-01`:five cases × Debug/GBV plus six analyzers,16 steps PASS/0validation errors. FORMAT-LEGACY each mode has4 ordinary and13 artifact uploads/59mip readbacks/4depth/5negative creates/5accounting checks;4live invalidReCreate cases preserve native resource, typed View, metadata,70CPU bytes and counters. TEXTURE-INTEGRATION/TEXTURE-CPU/RG-CONTRACT also PASS.
- BUSINESS-BRIDGE both modes PASS after fixture-only readiness wait/assertion. Typed/legacy volume each4channels and two old-inflight/new raster publication pairs match actual expected values. The original twoGBV root errors remain in original evidence.
- `editor-rg-final-01` failed at native selection because its old hardcoded M14 reference screenshot was absent; seven raster output classes were already captured. It exited normally and restored workspace. `RunRhiDxrEditor.ps1` now accepts an explicit reviewed reference image and logs SHA; PID/1280×720/foreground/obstruction/SendInput and actual selection-query checks are retained.
- `editor-rg-final-02`:8capture classes/32native frames independently PASS in`rendergraph-editor-analysis.json`; normalexit0, RenderThread true, three native window actions, selected-outline screenshot viewed, camera/settings/features/temporaryVolume Undo/selection/workspace restored. Current screenshot was reviewed before the retry. No originalM0golden claim.
- `rdc-final-01`:actual finalB RenderDoc capture, SHA`9B038D30DE849822A056AC2EEEBB6ACF4CB6E0A7F598482BBF8B93581DAA1FDA`. `rdc-replay-final-01` native replay loops1 and thumbnail extraction exit0; thumbnail viewed. CaptureOnly/SkipRhiProbe explicitly retains unavailable Debug evidence andnullValidationClean. Transport JSON is not rewritten to replay/visual PASS.
- `selected-runtime-review.json`:independent raw/hash/CSV/pixel/counter review checks147 selected Core A and42 finalB steps, failures=[]; excluded original failed steps are enumerated, full-suite status remainsBLOCKED/acceptance NOT_GRANTED. Native diagnostic/Device progress schema was separately verified with8actual samples and7negative tamper tests, preserving callback-only SKIP as review. `core-a-original-strict-review-02.json` stillFAILs on historical attempts and missing new CPU case; these are not overwritten by selected successes.
- `final-code-review.patch`/`final-code-snapshots/manifest.json`:24 changed code/architecture/generated files, exact final bytes and baseline provenance, limiteddiff-check and reverse dry-runPASS. Originaldirty stays in baselines; some pre-existinguntracked baseline is explicitly text-derived, not original raw bytes. Source snapshots and version manifests enable review, not a fictitious clean checkout build.

Do not label all Core A results as final B. `SummarizeRhiClosure.py --binary-archive` can query only an exact-basename old exe with the recorded exact SHA; it does not relax Engine hashes, expected steps, result modes, working-directory containment or raw evidence. Original JSON files remain unchanged.

## Strict remaining gates and retained follow-ups

- **FINAL-01/06/09:** unsupported ST-AS and actual ASBuild/DispatchRays synchronization remain strict gaps on GTX1050. D084/D090 historically released M11/M12 only; they do not waive M15. Supported21-case state evidence/native queues cannot substitute for DXR.
- **FINAL-02:** a clean isolated pull/source snapshot, all dependencies, normal reflection generation and clean full build have not been demonstrated. A successful incremental Debug build cannot close this gate.
- **FINAL-04/05:** actual cooked Player startup/GPU rendering/natural exit and authentic historical Shader/Texture/Material/Scene asset compatibility remain incomplete. CPU metadata/root tests and a current-checkout scene are narrower evidence.
- **Historical evidence:** the M0–M14 raw artifact roots, including the referenced M14 summary/manifest, were not available on this host. Preserve the prior documented decisions and version boundaries; neither invent those files nor claim original M0 golden equivalence from current screenshots.
- **Final B:** selected delta/Editor/RDC validation above is complete; no final acceptance is implied by the passing subset or cross-version source boundary.
- **SDKs/capture:** optional unconfigured FSR/Streamline/OIDN_GPU remain Not Configured; PIX/Core A and RenderDoc/finalB transport+replay have separate hashes. Unavailable capture message evidence remains unavailable, not0errors.
- **D036:** original performance thresholds, failures and unavailable comparisons remain deferred, including FINAL-07; no performance PASS is inferred from correctness samples. Confirmed lifecycle/ownership regressions remain correctness blockers.
- **Cloud/visual scope:** preserve M14's original full Cloud signal-quality FAIL and old/new controlled comparison boundary; the current color-only Cloud composite fixture does not repair or revalidate full Cloud quality. Mipmap undispatched-tail rows retain `NOT_NUMERICALLY_VALIDATED` semantics.
- **FINAL-08/10 and delivery:** API-owner/removal audit, contract/migration/rollback documentation, reproducible handoff and all selected-attempt/version bindings must be checked against their actual independent records. This evidence note alone does not close them.

M15 stays incomplete. Root-owned progress/final report must state the actual remaining gates and final B outcomes; no subsequent milestone is started by this record.
