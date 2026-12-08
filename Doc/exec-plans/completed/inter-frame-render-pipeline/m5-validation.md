# M5 Validation — Current Evidence and Remaining Gates

Status: PASSED within the documented scopes and accepted limitations. Inter-frame streaming remains opt-in/default false. ART is
`F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01`. Current source baseline remains M4 `033494b8`.


Current default Debug12 and isolated optimized Release06 compile/link PASS. Debug Engine is
`be463b4b13521f87257a1fc7db52400cd8986881bf0aa768b83257e5e7e4426e`, with unchanged Editor host
`521ef24348478189caea68b2c8ada47b2a6a0dbd47b8e8154a4ab55e0398b136` and runtime `ART/runtime-m5-be463b4b1352-e521ef243`.
Release Engine is `c99aeb84ef363be98d0a8bd8722d6cdb5367c9afe114f3796afdcc11757af7b7`; host EditorTestHarness is
`3e471a69de065c393ef4387f2c22f08b31671964988078061bdad17fe7fb2a4f`. Build12 and Release attestation BUILD06 bind these identities.

The pool retirement fix has a controlled same-EXE negative/positive test: old Engine11 reproduces false exhaustion/Exit1;
Engine12 normal and GBV PASS/errors0, preserve real128 checked-out rejection and borrow another ready list while one list's cleanup is gated.
SDK03 on Engine12 passes20 window cycles plus20 Play/Stop and scene round trips, real FSR/DLSS Quality/Performance, six sequences/18 DDS frames,
11010 native frames/errors0 and normal exit. SDK02's production failure remains FAILED, with its primary pool error distinguished from the later slot error.
RT05 independent reanalysis passes its scoped1000-source DXR gate on historical Engine11; the original count-oracle failure remains unchanged.
That result is not relabeled as a final Engine12 RT rerun or as GPU busy/headroom/performance proof.

Historical Debug11 actual-work overlap and sampled Gizmo screen-axis image review remain scoped evidence with their original binary identities.
PIX04 retains original FAILED plus independent final-file/admission/progress SCOPED_PASS; no callback errors0/replay claim.
The final four main optimized series each contain three complete cap1/cap2 pairs of1000 samples, plus one separate trace pair:26 accepted processes.
`ART/M5-PERFORMANCE-FINAL-02.json/.md` is PASS_SCOPED_MATCHED_RELEASE_PERFORMANCE_EVIDENCE/errors[]. CPU-heavy mean paired throughput changes
are +2.903% presented/+3.943% offscreen with mixed-sign pair variation; GPU-pressure is -0.364%; requested-vsync foreground is +5.271%.
GPU-pressure cap2 adds4.0284..4.7305ms to the p50 logic-to-terminal CPU-return proxy. These are finite-workload measurements, not universal gains or physical latency.
The trace pair is excluded from throughput benefit claims. Default stays false. Final metrics/interpretation are indexed in [m5-performance.md](m5-performance.md).
Optional Release jobs-off performance remains NOT_RUN; Debug jobs-off correctness/overlap is separate. Storage/foreground/OTA boundaries and all old failures
remain below. M5 is PASSED under these scopes; no main-workspace updates were imported and no default-on decision was made.

## Baseline / provenance

- User explicitly continued the existing isolated baseline without importing main-workspace updates; M4 checkpoint remains `033494b8`.
- Build06 (`build-m5-fixture-and-reasons-06.log`) Exit0, Engine
  `f41d9b8fb99fec6f06dedda16fdcb8edcc0580dbb85993de5c071a40ab260239`; runtime `ART/runtime-m5-f41d9b8fb99f`,
  source `ART/m5-source-built-06`. Its selected native/application/240-frame image evidence retains that identity.
- Build07 (`build-m5-gpu-coverage-07.log`) adds Main-immediate queue timing attribution. Engine
  `dd532ec27c85deb0549798e2eff34ce7c33ef2e2eed47731516313dd001079ad`; `M5-BUILD07-RUNTIME-ANALYSIS.json` passes30 exact
  CPU/GPU source/slot/epoch/query/fence samples/errors0. This is collector coverage, not GPU headroom or a performance pair.
  Existing f41 intervals omit some Main immediate submissions and cannot establish complete frame-work interval coverage.
- Debug08 (`build-m5-editor-cli-08.log`) and Release03 (`build-m5-optimized-editor-cli-03.log`) Exit0 implement explicit nonbatch
  graphics/render-size forwarding. First Release generated-header mtimes triggered Debug rebuilding; source/config checks found no configuration pollution.
- Historical Debug09 (`build-m5-offscreen-exit-09.log`) Exit0: `ART/M5-BUILD09-ANALYSIS.json`, runtime
  `ART/runtime-m5-d532011d6761-e521ef243`, Engine `d532011d6761f257f9968c2cfa24587b1151f91e1b7f661a9fee8cb0b5f7f42f`,
  Editor `521ef24348478189caea68b2c8ada47b2a6a0dbd47b8e8154a4ab55e0398b136`.
  Only build09 C++ delta is the null-Window guard around window-size persistence; Engine source/DLL bytes are unchanged after build08.
- Historical isolated Release04 (`build-m5-optimized-offscreen-exit-04.log`) Exit0: `ART/M5-RELEASE-GPU-COVERAGE.json`, Engine
  `c0841ab8930c2759aca68dd7fb25d869eb9e9bd475d1ce528868283afd44bebe`, EditorTestHarness
  `f0290ce61ad8b3f4700b317f3149fdf6038dcc072aa522e776cc47d86cba4336`. This attests build/source/runtime identity only;
  that historical artifact contains no optimized native pair. Release requires Tracy/profiler/debug-layer/PIX OFF. Existing Debug instrumentation is diagnostic-only,
  with no Tracy tools or collection and performance_eligible=false.
- Earlier build01–05 failures/provenance remain in `ART/M5-BUILD-ANALYSIS.json`. The interrupted first Release remains in
  `ART/m5-optimized-build01-interruption.json`; Release02 retry passed without a source fix. Do not relabel the interruption as PASS.
- Debug10 `ART/build-m5-gizmo-streams-10.log` compiles/links Engine SHA
  `91038854ec1e2635cee2f18181886f53a7b20685ca01c4bafcf40bf30815a3e4`, but RhiValidation LNK2019/LNK1120 fails on
  RunGpuOnlyGeometryStreamVersionOracle's use of the unexported VertexBufferLayout initializer-list constructor. Full default build10 is not PASS;
  that original failed attempt remains unchanged. Fixture-only layout construction then fixed it without public API expansion; Debug11 default all14 targets PASS.
- Historical Debug11/Release05: `M5-BUILD11-ANALYSIS.json`, runtime manifest11, `m5-source-built-11`, `M5-RELEASE-GPU-COVERAGE-BUILD05.json`.
  Runtime `runtime-m5-91038854ec1e-e521ef243` binds Debug Engine91038854…/Editor521ef243…; Release Engine
  `ee80907f9148070fb8a6940d3fbbce5e44c4d1e291604ea39da68070f9953022`. Raw inherited manifest pending status is retained; actual file identities/native results
  are separate evidence. Compile/attestation is not formal optimized performance.
- Current Debug12: `M5-BUILD12-ANALYSIS.json`, `build-m5-pool-retirement-12.log` Exit0, source `m5-source-built-12`, runtime
  `runtime-m5-be463b4b1352-e521ef243`. Its raw BUILD_PASS_RUNTIME_PENDING status is preserved; actual later pool/SDK runtime evidence is separate below.
  Only the pool retirement change supersedes Engine11 production behavior; no capacity/slot-count/default change was made.
- Current Release06: `M5-RELEASE-GPU-COVERAGE-BUILD06.json`, `build-m5-optimized-pool-retirement-06.log` Exit0; both canonical/runtime Engine hashes
  equal c99aeb84ef36… and EditorTestHarness3e471a69de06… . Attestation includes the pool/Gizmo/timing/host source identities and post07 GPU coverage.
  Compile/source/binary attestation is not a native correctness or optimized performance PASS. Existing flags remain optimized/no heavy profiler/debug layer/PIX.
- `_enable_inter_frame_streaming=false` remains the default. Tests opt into capacity2; three GPU slots are unchanged.

## Completed scoped matrix

| Gate | Actual result | Evidence / scope |
| --- | --- | --- |
| Build06 | Exit0 | Default Debug compile/link; original runtime scope retained. |
| Historical Debug09 / Release04 | Both Exit0 | `M5-BUILD09-ANALYSIS.json`, `M5-RELEASE-GPU-COVERAGE.json`; build/source provenance only. |
| Historical Debug11 / Release05 | Both Exit0 | Original build/runtime/source manifest11 and Release attestation BUILD05 retained. |
| Current Debug12 / Release06 | Both Exit0 | Build12/source12 and Release attestation BUILD06; runtime and performance layers remain separate. |
| Final optimized run integrity |26 processes PASS |24 main runs/four3-pair series plus two trace-diagnostic runs; Vsync09 replaces failed05–08. |
| Final derived performance | PASS_SCOPED_MATCHED_RELEASE_PERFORMANCE_EVIDENCE | `M5-PERFORMANCE-FINAL-02.json/.md`, errors[]; [m5-performance.md](m5-performance.md), variation/proxy/OTA/memory limits retained. |
| Pool cleanup concurrency | PASS_CONTROLLED_REGRESSION | Same EXE: Engine11 EXPECTED_FAIL/Exit1; Engine12 normal+GBV PASS/errors0; true capacity rejection preserved. |
| SDK03 on current Engine12 | PASS/errors0/normal exit |20 window+20 Play/Stop/scene cycles; FSR245/DLSS255 dispatches, six sequences/18 DDS frames. |
| RT05 independent reanalysis | PASS_SCOPED; original FAILED | Engine11; hardware Raw readiness +1000 complete post-readiness source/ticket/fence/GPU history; not GPU busy/headroom/performance. |
| Geometry normal/GBV | PASS/errors0 | `m5-gizmo-native-01/manifest.json`; old/new raster and GPUOnly stream bytes. |
| CPU on03 / off02 | PASS/errors0; real overlap |1000 samples each;995/999 and998/999 positive pairs, p50 5.9575/31.8074ms; Debug only. |
| Gizmo screen-axis scope | PASS_SCOPED_GIZMO_SCREEN_AXES | `m5-gizmo-visual-01/analysis/{analysis,visual-review}.json`; root reviewed originals/previews; world/32texture-quads not exercised. |
| PIX04 independent reanalysis | SCOPED_PASS; original FAILED | `m5-pix04-independent-reanalysis.json`; early/final growth retained, real+18 progress, no callback errors0/replay. |
| CPU jobs-on02 / jobs-off01 reanalysis | Scoped correctness PASS/errors0 | `m5-cpu-heavy-pre-gizmo-10.json`;1000 samples each, both actual-work overlap0/999. |
| PIX03 independent reanalysis | SCOPED_PASS; original driver FAILED | `m5-pix03-independent-reanalysis.json`; SDK/file/admission only, no after_progress. |
| Main-immediate sampler07 |30 exact samples PASS/errors0 | `M5-BUILD07-RUNTIME-ANALYSIS.json`; no headroom/performance claim. |
| Actual offscreen03 | PASS/Exit0 | `m5-applications-03/manifest.json`; HWND0,1000 rows/GPU samples, native errors0. |
| Populated Player02 | PASS_SCOPED_REANALYSIS | `m5-populated-player-02/paired-reanalysis.json`; two capacities, sparse probes/two PNGs only. |
| SDK01 | PASS_SCOPED_REANALYSIS | `m5-sdk-editor-01/sdk-native-dispatch-reanalysis.json`;20 boundary cycles,6 sequences/18 DDS frames. |
| Worker | Normal/deferred suites Exit0 | `ART/m5-core-worker-01/manifest.json`, build05 reused by explicit source-delta provenance in native analysis. |
| Native correctness | Six selected records PASS/errors0 | [M5-NATIVE-ANALYSIS.json](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/M5-NATIVE-ANALYSIS.json), native02. |
| Real capacity2 tickets | Normal + GBV PASS | FRAME-INTER delay,1003 readbacks,20 mode cycles; details below. |
| Applications | Five processes normal exit; offscreen label withdrawn | [M5-APPLICATION-ANALYSIS.json](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/M5-APPLICATION-ANALYSIS.json). |
| Temporal capture transport | Both sides CAPTURED/Exit0;20 sessions/240 frames | `ART/visual-m5-02/{baseline,candidate}-streaming/run.json`; same f41 Debug runtime. |
| Image numerical analysis | All 13 ROI envelopes within | [analysis.json](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/visual-m5-02/analysis-streaming/analysis.json). |
| Selected-image review | PASS_SCOPED_REVIEW, five sheets | [visual-review.json](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/visual-m5-02/analysis-streaming/visual-review.json). |
| Exposure/DDGI raw energy | Finite and nonzero PASS | [raw-energy-check.json](F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01/visual-m5-02/analysis-streaming/raw-energy-check.json); no absolute calibration. |

### Native tickets and lifecycle

`ART/m5-core-native-02/manifest.json` is PASS with six Exit0/no-timeout processes: FRAME-INTER normal/GBV, CMD-WORKER,
CAPTURED-TEXTURE, CMD-RESIZE-STOP and SCENE-BOUNDARY. Native analysis records complete callback/message evidence and errors0 for each.

- Each FRAME-INTER variant proves actual capacity2, two valid tickets, N+1 production before gated N CPUComplete, immutable128 GPU words,
  four producing canary words, and N cleanup preserving the N+1 producing context/upload window. Artificial delay is diagnostic only.
- Each stress run checks1000 frames plus3 warmup, 1003 exact upload readbacks/64192 GPU words, three slots, peak CPU occupied2 and
  warmed allocator/upload plateau, without unconditional per-frame explicit CPU/GPU wait.
- Each mode test covers20 cycles/60 transitions/80 ticket frames/5120 GPU words with requested/effective agreement. This is mode-API
  coverage; it does not prove20 scene/resize cycles. Other selected boundary tests retain their own narrower oracles.
- Worker build05 reuse is limited to unchanged worker/protocol code; native analysis records the sole later production delta as
  DX12 diagnostic pause reason literals9–14 and normalized source-byte agreement. Build05 is not mislabeled as build06 runtime.

### Applications and overlap observations

`ART/m5-applications-01/manifest.json` records intra(cap1), inter(cap2), offscreen(cap2), UI-only(cap2) and Player(cap2), all Exit0.
The four Editor profiles each contain1000 CPUComplete rows/1000 valid GPU samples across all three slots.
**Scope correction:** the run labeled offscreen actually used Present/terminal_kind1 and768x384; it is an extra windowed cap2 record, not offscreen coverage.
`ART/M5-OFFSCREEN-EVIDENCE-AUDIT.json` preserves exact original hashes. Pre08 nonbatch CLI ignored graphics/render-size; original files stay unchanged. Their native reports each
complete1121 frames/errors0; warnings265 for intra/inter/offscreen and205 for UI-only. Player completes1027 native frames/errors0/
warnings250. Warnings are retained.

- Intra, inter and offscreen show actual plugin_loaded=true; the earlier diagnostic's plugin containment failure is not promoted to PASS.
- Player first capture source0/submission_frame is1600×900, max channel error0 against the M4 first PNG. This is existing Player probe
  coverage, not the separate populated-Player fixture acceptance.
- Explicit work-scope intersection observations: intra0/999 positive pairs, inter84/999(mean0.03092ms,p95 0.0073ms),
  offscreen61/999(mean0.00200ms), UI-only767/999(mean0.04941ms). These are Debug wall-scope observations, not sampled CPU
  utilization or optimized benefit. Whole frontend-envelope overlap is larger and must not substitute for actual work intersection.
- Memory is sparse Main observation with overlapping logical/backing/DXGI domains kept separate. The report does not certify
  process-global plateau/leak freedom, input latency or the full correctness/performance matrix.
- GPU timestamp source/slot/fence validity is established for tagged submissions. Before the build07 fix, Main immediate
  lists can precede the first tagged submit; the f41 interval cannot prove GPU headroom or a complete frame-work upper bound.

### Fixed-camera temporal evidence

Same f41 Debug binary, SDK ON and sr_mode0 on both sides; baseline=cap1, candidate=cap2, MT/jobs=true. Five passes:
ToneMapping, TemporalAA, VolumetricFog_Composite, AutoExposureReduceAndAdapt and DDGI Probe Radiance. Fixed camera,8-probe DDGI,
240 warm frames, two 12-frame windows/pass separated by120 frames. Manifests enforce consecutive capture/source IDs and finite pixels.

- Native capture reports: baseline1064 frames/errors0/warnings265; candidate1124 frames/errors0/warnings265; both completed/Exit0.
- cap2 has direct requested2/effective2/reason0 log evidence. Initial cap1 emits no transition: config/default1 plus absence of contrary
  transitions is the stated evidence. Capture-period mode/worker checks passed; no capacity RPC query is claimed.
- All 13 ROI means remain within the unchanged M3 diagnostic envelope: RMS/P99 <=3×max(stationary adjacency/window drift,floor).
  Floors remain PNG1 code, exposure0.02EV and DDGI0.001 linear irradiance. No threshold was loosened.
- Full-image cross mean RMS: final0.17256, TAA0.08247, fog0.17481, exposure0.000002846, DDGI0.00181239.
  DDGI full-image within-run window drift RMS is0.00216382/0.00208096; its cross mean P99 is0.00892586.
- Recorded five-sheet review finds intact sky/ground/nine cubes and small edge-localized differences, no gross selected-fixture corruption.
  Exposure raw values are approximately1.6674–1.6677EV; DDGI raw min/max across windows approximately0.00233–0.10468, finite/nonzero.
- Image review is scoped stationary regression under capture load. Random DDGI rotation/jitter is unaligned; two windows are not
  independent process repetitions. No strict stochastic equivalence, multi-view/cubemap, live-input or performance acceptance is claimed.

## Preserved failures / corrected fixtures

| Attempt | Preserved result | Correction / current limit |
| --- | --- | --- |
| build01–04 | Compile/link failures retained | Exported atomics/LOG braces; restored resize definitions; collector index; test includes. Build05 then Exit0. |
| native01 FRAME-INTER | FAILED_FIXTURE_WATCHDOG | Startup shader publication paused on the intentionally closed CPU gate. Fixture drains/asserts startup readiness before gates; native02 passes. Production wait/watchdog unchanged. |
| populatedPlayer01 cap1 | FAILED_FIXTURE_PRECREATED_OUTPUT, Exit1 | Driver pre-created PlayerRunProbe output. Script leaves output creation to Player; later Player02 passed scoped independent reanalysis. This original attempt rendered nothing. |
| collector-smoke01 plugin | Canonical-containment failure | Bin-only junction replaced by whole-plugin isolated junction; later application plugin-load evidence above is scoped separately. |

`ART/m5-native-01-analysis.json`, `ART/m5-populated-player-01-analysis.json` and original stderr/manifests remain unchanged.
The startup repair alone was preparation; Player02 is a separately identified scoped native result below. Diagnostic30 CPU/GPU samples establish collector
transport only. `ART/m5-special-drain-reasons.json` documents reason9–14; reason13 is a pause cause, not a GPU-copy count.

## Outcomes / Remaining Follow-ups

M5 is PASSED within the documented correctness, actual-overlap and matched performance scopes. Current build identities remain Debug12/Release06.
Root accepted the final report `ART/M5-PERFORMANCE-FINAL-02.json` with errors[] after all26 measured native processes and controllers exited successfully.
The prior final-report attempt FAILED on a diff-hunk function-scope observer remains unchanged; fresh02 uses the independently archived before/after AST
scope proof and preserves raw records. This does not turn any earlier rejected native/foreground/SDK/disk/idle run into accepted data.

- Capacity2 remains opt-in/default false: CPU-heavy gains vary between pairs; GPU-pressure shows essentially flat throughput and a larger CPU-return proxy.
  No new slot, deeper credit queue, GPU queue or default-on decision is introduced. Source/feature boundaries remain unchanged.
- Historical native/application/image/RT records retain exact older binary identities; they are reused only within explicit source-change and scoped-test
  boundaries. Current Engine12 pool normal/GBV and SDK03 are separate final-DLL evidence, not a blanket claim that every older case reran on Engine12.
- Optional trace-off Release jobs-off performance remains NOT_RUN. Source-unavailable Surfel GI sampling/Clouds and unexercised actual Gizmo world/32 texture-quads
  remain accepted scope limits, with no full live-input/theme/API, exhaustive DXR/SDK image quality or PIX replay certification.
- Physical input-to-photon latency, GPU busy/headroom as utilization, process-global memory plateau/leak freedom and historical global OTA DLL byte identity
  are not established. Logical pool/backing/DXGI/process domains remain separate. Sparse17-point memory evidence is a finite warmed observation only.
- Root owns final whole-plan diff/document review, movement to completed and local checkpoint. This file does not claim that move/commit/push/merge already happened.
  Resume from the final performance/index records and retained evidence; do not rerun unaffected gates or overwrite original failures merely for a new label.

This update reads existing reports/JSON and edits only this Markdown index; it launches no native/build/helper, new analysis or large-file hashing.
## 2026-12-08 continued independent baseline

### Populated Player02 and exact SDK log classification

- `ART/m5-populated-player-02/paired-reanalysis.json`: PASS_SCOPED_REANALYSIS, cap1/cap2 native frames1028/1023/errors0/warnings251,
  normal Exit0, last observed application frames1026/1013,35 sparse snapshots per process. Engine is build07 `dd532ec27c85…`, Player
  `6a76677b0b8e1e2308a03c992e8c7136a496ac7a1a67c12e4bdadc950d836369`; do not label it build09 evidence.
- Actual manifest-v1 scene has11 entities including real camera/light/nine meshes;704x384 source-domain PNGs are nonblack/nonuniform.
  Both images were reviewed: sky/ground/nine cubes intact; pair RGB RMS approximately0.057/0.060/0.066 code values.
  Scope is development manifest-v1 correctness. Sparse observations are not full per-source fence history; two PNGs are not temporal/performance certification.
- Original cap1 logger-path analysis failure and cap2 immutable-input/sl.log failure remain unchanged. Probe owns cwd, so its real logger is
  `probe/FileAppender_log.txt`. Reanalysis checks all other staged inputs unchanged, binds exact binaries/manifests and retains before/after SDK log hashes.
  No native process was rerun solely to correct these analyses.
- `ART/m5-sdk-log-exclusion-offline-01/analysis.json`:8 strict offline checks. Only exact `Streamline/sl.log` is mutable SDK runtime output;
  all other SDK files/file sets, including other logs and nested/FSR names, remain immutable. Log bytes are archived; old sl.log is not seeded.
  `source-gate-delta.json` records the later Debug-only inherited instrumentation classification; Release OFF requirements remain strict.

### Actual offscreen02 failure and offscreen03 acceptance

- Pre08 applications01 offscreen label is withdrawn by `M5-OFFSCREEN-EVIDENCE-AUDIT.json`: its actual terminal was Present/kind1 at768x384.
- `ART/M5-OFFSCREEN02-FAILURE-ANALYSIS.json`:1000 valid CPU/GPU samples,0 pending/overflow and143 HWND0 observations, but finalization
  failed0xC0000005 because `EditorApp::SaveEditorConfig` dereferenced null `_p_window`. This is FAILED_NATIVE_EXIT_AFTER_SAMPLING, not runtime PASS.
- Build09 guards only window-size persistence when no Window exists; camera/scene config persistence remains. `m5-applications-03/manifest.json`
  and `offscreen/run.json` then record real `--graphics offscreen --render-size704x384`,1000 rows, capacity2, normal Exit0/no timeout,
  1121 completed native frames/errors0/warnings248. All146 primary-window observations have HWND0.
  `offscreen/profile.submission-status.json` records1000 GPU samples,17 memory observations,32995 trace events,0 pending/overflow.
  This is actual offscreen application/collector correctness; it is not offscreen DXR output, image parity, memory plateau or performance proof.

### SDK01 independent reanalysis

- `ART/m5-sdk-editor-01/sdk-native-dispatch-reanalysis.json`: PASS_SCOPED_REANALYSIS on exact build09 Engine/Editor,7901 native
  frames/errors0/warnings268,20 window/PlayStop/scene boundary cycles, FSR203/DLSS217 native dispatches,6 transport sequences/18 DDS frames.
- Original postprocessor compared raw camera revision with the native view-composed reset key; independent native dispatch/capture correlation
  checks correct that analysis without rerunning processes. `sdk-native-dispatch.json` stays unchanged, with original hash provenance.
- Scope is actual SDK modes/results/reset-key consistency and captured boundary transport. Actual mode evidence is sparse transition logs,
  not all-frame history. No SDK pixel-quality, performance or per-dispatch FSR frame-identity claim is made.

### GPU-heavy01 failed bootstrap; no readiness acceptance

- `ART/m5-gpu-heavy-01/run.json` is FAILED: actual offscreen DXR bootstrap failed, readiness=null and anchor=null; no fallback accepted.
  Cold RT variant compilation coincided with request7 `render.set_feature_active` timing out waiting for Main after settings had enabled DXR.
  Cleanup request8 also timed out (`gpu-heavy-cleanup-failure.json`). The original runner returned while its owned child was still running;
  no HWND existed for WM_CLOSE, so it left the PID for the coordinator instead of forcibly terminating it.
- The child subsequently self-exited. Final `native-validation.json` records3001 completed frames/errors0/warnings253, and
  `profile.submission-status.json` has1000 valid CPU/GPU samples/0 pending/overflow. These later artifacts do not create a missing readiness/QPC anchor,
  prove three post-readiness nonzero DXR DDS outputs or turn the failed attempt into PASS. Original run exit_code=null remains unchanged.
- Prepared bootstrap removes redundant mutating activation, adds bounded read-only cold-start retries and prewrite-only known-connect-error
  retries through shared Attempt. Mutating payloads are never replayed after write. This preparation has no new native RT acceptance here.

### PIX01/02 original failures and superseded diagnoses

- `ART/m5-pix-editor-01/pix-boundary-summary.json` and `m5-pix-editor-02/pix-boundary-summary.json` remain FAILED with no observations/capture sent.
  Both already record32 backend advances and successful before_state; PIX02 explicitly records startup readiness. Neither is correctly described
  as startup not ready. Native PIX fallback/restoration/capture transport and event replay remain unverified by these attempts.
- `ART/m5-pix-startup-fixture-02.json` is preserved historical preparation; its startup cause is superseded by the original summaries.
  The prior overescaping diagnosis is also withdrawn: `m5-drivers/pix-single-attempt-offline-20261208.json` proves both old literals decode to
  the same correct pipe prefix. `pix-single-attempt-change-inputs.json` retains pre-change source/literal and failed-report identities.
- Offline status is OFFLINE_FAKE_PROTOCOL_PASS with fake fs/net only. Two prewrite ENOENTs produce exactly one mutating payload; postwrite
  error/timeout is never replayed; nonwhitelisted EACCES is not retried. Known ENOENT/EBUSY/ECONNREFUSED retries require request_started=false
  and a5-second connection budget. Original failed report hashes are unchanged.
- Shared client SHA is `a9d521c2a17e1bdd30dfe026d8a9ec95551c6175cef452d667e87f3395e87238`; prewrite-only revision PIX JS was
  `2a25cfdc2b1cd591f8d04dd2a25f06bc800caed014d6474a1735aa0c636b8389`. The server's single-instance close/recreate loop supports a possible
  connection gap; it does not prove the unique cause of original PIX02 ENOENT. Offline protocol PASS is not native PIX acceptance.

### CPU jobs-on01 failure and fixture02 preparation

- `ART/m5-cpu-heavy-jobs-on-01/validation.json` is FAIL for native error/assert evidence: inactive VFX startup shader support was absent.
  `m5-cpu-heavy-on01-trace-diagnostic.json` explicitly limits analysis to this failed fixture cohort. Actual work overlap is0/999 positive pairs,
  mean/p95/p99 all0ms. Frontend work mean87.381558ms and envelope overlap mean0.173456ms do not establish inter-frame work-overlap success.
- `ART/m5-cpu-fixtures-02/manifest.json` is FIXTURE_SUPPORT_COMPLETED_NO_SCENE_CHANGE: only `Shaders/hlsl/vfx_particle.alasset`
  (SHA `a4e13688ceb4ec1688837da0eec234f068454b52ded9522be31836ce31808a5e`) and `Shaders/hlsl/vfx_particle.hlsl`
  (`977569ec3a2dac081edaabfa8c523714057825f01bd1f8631ab6a412b44bcf11`) are added from this isolated baseline.
  All previous scene/material/camera/Engine inputs remain unchanged. This is fixture repair, not native acceptance or a changed workload.
- Fixture02 jobs-off01 completed1000 samples, Exit0/no timeout. Original cohort FAIL was a trace count/status mismatch:
  collector retains60074 events while native IncludeTrace exports60003 measured-source/target or intersecting SpecialDrain events; event_overflow=0.
  `ART/m5-cpu-heavy-jobs-off-01/render.cpu.submission.4k.mixed/pair-01-1-cap2/reanalysis.json` is independent offline PASS for
  driver input/identity/query validation. Validation now permits collected>=exported while retaining strict per-event CSV/Chrome identity,
  clock and timestamp checks; original cohort/run stay unchanged. This reanalysis is not M5 visual/latency/scene acceptance or a speedup claim.
- Jobs-off01 is Debug/performance_eligible=false, cap2, actual-work overlap0/999 positive pairs, mean/p95/p99 all0ms; envelope mean0.030034ms
  does not pass M5's CPU-heavy actual-work overlap requirement. `ART/m5-cpu-heavy-pre-gizmo-10.json` separately records fixture02 jobs-on02 PASS,
  1000 samples/1121 native frames/errors0/warnings265 and normal exit, Engine `d532011d6761…`; it also has actual-work overlap0/999.
  Jobs-on02 frontend wall-work mean91.443328ms and jobs-off01 mean110.062565ms are Debug diagnostics, not an optimized paired speedup claim.

### Actual offscreen03 work-overlap diagnostic

`ART/m5-offscreen03-overlap-readonly.json` records22/999 positive explicit frontend-work versus previous nonterminal WorkerRecord/Submit intersections:
maximum0.1098ms, mean0.000424424ms, p50/p95 zero. This is actual but tiny overlap and must not be generalized from or to CPU4k's all-zero result.
All1000 CPU/GPU source/slot/epoch/fence identities agree; GPU samples are valid with external waits0, slot-GPU and frame-credit waits0.
CPUComplete interval mean7.092638ms (140.991 intervals/s), GPU DIRECT interval mean3.935656ms, logic-before-frontend mean1.670858ms and post-Seal CPU tail
mean1.535569ms are consistent with CPU-side pacing in this Debug small scene. DIRECT includes queue holes and is not GPU busy or CPU-aligned utilization;
no optimized throughput/headroom/latency acceptance follows from this diagnostic.

### Gizmo prefix-drain diagnosis and local versioned-stream fix

`ART/m5-cpu-heavy-on01-overlap-causal-readonly.json` rules out invalid FrontendSetup source IDs and finds two tiny late reason13 spans per frame.
The source chain is Gizmo private dynamic legacy VB SetData -> PrepareLegacyMutation -> GraphicsContext::FlushPendingCommands -> Worker finite prefix drain,
then resource ApplySync/CreateResourceSync reason13. The earlier Flush is outside that later reason13 measurement. Next Logic can hide the remaining tail;
frontend wall scopes may include uninstrumented blocking. Possible NewFrame cleanup/shared-pool lock gaps remain candidates, not measured unique causes.

`ART/m5-cpu-heavy-pre-gizmo-10.json` binds pre-fix CPU on02/off01 evidence and source finding. The local production change is confined to Gizmo.cpp:
fixed-capacity vertex-only GPUOnly buffers use existing SetData data versions and SetGpuStream with actual written size. It avoids generic legacy mutation;
old packets retain existing versioned owner/native snapshots. Public synchronization, queue, CPU credit and three slots are unchanged; instance-matrix SRV
behavior remains separate. `Doc/architecture/rhi-dx12.md` is synchronized. Debug10 fixture link failure was repaired; full Debug11/Release05 and focused native/image gates now pass as recorded below.
Post-fix acceptance comes from those actual gates, not source/Engine linkage alone. The later final scoped optimized result is recorded below; these Debug gates alone establish no benefit.

### PIX03 original timeout, independent scoped reanalysis and observation repair

`ART/m5-pix-editor-03/run.json` and its boundary summary remain FAILED. The one prewrite ENOENT was followed by exactly one mutating request/response.
Full post-exit native log records actual2/2/reason0 ->2/1/reason3 ->Begin ->End result0 ->2/2/reason0, one .wpix19056071bytes and owned PID18672 normal Exit0.
`ART/m5-pix03-independent-reanalysis.json` is SCOPED_PASS for SDK/file/admission/normal-close only; four post-exit size observations agree and original hashes
are preserved. after_progress is null/NOT_COLLECTED. There is no replay, callback errors0, after-capture source progression, image or performance claim.

FileAppender ordinary info/warning Print does not flush; destructor does. The SDK/file timestamps precede the JS120-second timeout, supporting a buffered-log
observation failure without uniquely proving every live poll's content. ART driver repair stops JS at CAPTURE_FILE_STABLE_PENDING_FINAL_LOG after exactly
one stable nonempty file, live Frames16/after_state and SHA/size checks. Python normally closes only its owned PID, then verifies full flushed actual capacity,
unique SDK Begin/End S_OK, native filename/path/hash, error absence and real progress before final PASS. SDK/recovery criteria are not weakened.
`ART/m5-drivers/pix-buffered-log-offline-20261208.json` records4 actual-JS mock and19 actual-Python finalizer offline contracts plus syntax checks; native retry was pending at that preparation point (later PIX04 is recorded below). Prepared driver SHA: run-pix-editor.py `006d3b1ff015533d766cf62a485e35d93bc94b412e38d6ef838adfc3570e3d79`, pix-boundary.mjs
`704bb2034e1eb2c728f2698b566c79f67d16fb0be198afb2f876304c08e8c7cb`. PIX04 later ran on frozen Debug11; its original failure and independent final-file reanalysis are recorded below.

### RT02 raw-output target failure and prepared repair

`ART/m5-gpu-heavy-02/run.json` remains FAILED with readiness/anchor null. The capture default output/access0 is a buffer, while the actual
RayTraceGI_PathTraceRaw texture is output/access4. ART gpu-heavy-bootstrap.mjs now explicitly selects4 and guards the resource name; this repair is offline-only.
Offscreen render settings may address a camera distinct from SceneView automation; the next native RT gate uses windowed rendering rather than assuming
those camera domains are identical. Actual hardware/active pass/raw nonzero changing DDS and post-readiness1000-frame identity/QPC history were pending at RT02; RT05 scoped reanalysis below supersedes that pending state.

### Historical Engine11 post-Gizmo native and actual-work gates

`m5-gizmo-native-01/manifest.json` binds historical Debug11 Engine91038854…/RhiValidation41f2181d… . Geometry normal and GBV both PASS/Exit0/errors0 with complete
callback/message transport. GPUOnly POSITION/NORMAL two-stream checks cover version/count, old/new raster pixels and actual GPU bytes plus retained snapshots;
not actual32 Gizmo texture-quads or performance.

CPU on03/off02 each PASS1000 samples/errors0. On03 has995/999 actual-work-positive pairs, mean6.300190ms/p50 5.9575ms/max20.4294ms;
off02 has998/999, mean32.288889ms/p50 31.8074ms/max47.0522ms. `m5-gizmo-on03-overlap-analysis.json` independently reproduces the union across different OS TIDs:
Setup993/999 and PrepareViews995/999 positive; Graph/Views/UI0 against preceding nonterminal Record/Submit. Source857 Main40312 Setup
[8856322702800,8856322934400)ns intersects source856 WorkerRecord34552 by231600ns. New trace has5 unbound special drains:reason8x3(target122/244/364),
reason5+6(target124), cumulative185->190; old on02 trace has2002 reason13 spans/work0. This is concurrent wall-scope evidence, not sampled CPU execution,
absence of uninstrumented waiting or Release performance benefit.

### Current sampled screen-axis numerical and actual-image review

`m5-gizmo-visual-01/manifest.json` transport, independent `analysis/analysis.json` numerical analysis and root `analysis/visual-review.json`
PASS_SCOPED_GIZMO_SCREEN_AXES are distinct layers. Root viewed two representative original PNGs and full/axis previews. Both sides use actual768x384 SceneView,
fixed camera/projection, AA0/SR0/manual exposure, per-session three consecutive source frames, equal input hashes and expected old/new Engine identities.
All12 PNGs have identical34-pixel red/green masks, one8-connected component/zero gaps, correctly upper-right;12 DDS are finite/nonblack/nonuniform.
Full/axis cross-all-window means RMS0.021934/0.021296codes, P990, satisfy unchanged M3 envelope3*max(stationary noise/drift,1code). World injection and actual32
texture-quads are NOT_EXERCISED. No live input/theme/full API or performance certification.

### PIX04 final completion and retained original early-file failure

`m5-pix-editor-04` original run/summary remain FAILED: initially16408067bytes/hash6793b622… paused for3 polls then grew while real progress was collected.
Strict early-hash equality correctly refused premature completion. `m5-pix04-independent-reanalysis.json` SCOPED_PASS separately verifies unique Begin/EndS_OK,
actual2->1reason3->2, ownedPID19132 normal Exit0, true backend counter80->98/+18 and after_state, same-path final19133902bytes/hash4a0cc3ed… stable after exit.
Both witnesses/hashes remain; early_hash_unchanged=false. Final completion relies on SDKEnd+normal exit+stable final file, not early write lull. Sparse progress
is genuinely observed after early witness; no exact subsecond ordering against End/restore logs or all-frame source/fence history is reconstructed.
No callback errors0, GBV, replay, image or performance claim.

### Storage approval, preserved bytes/paths and bounded performance queue

Initial automatic review rejected bulk historical hardlink replacement and that action did not run. User then explicitly approved the listed393-path plan.
`m5-storage-hardlink-execution.json` PASS_BYTES_AND_PATHS_PRESERVED records393 replaced/425 paths main-stream SHA verified,32 groups and free space
16834146304->23088930816bytes (+6254784512). Original per-path timestamp/shared-mtime audit is `m5-storage-hardlink-execution.jsonl`.
Main checkout/source/build/current outputs, unique binaries, assets/config/cache/logs were untouched; paths/SHA/ACL constraints remain preserved.

The historical pre-final queue was4 main optimized series+1 trace-on diagnostic; all26 selected processes later passed as recorded below. Optional trace-off Release jobs-off performance is NOT_RUN as originally optional;
Debug jobs-off correctness/overlap PASS is separate. Plan projected_surplus_after_reserve_bytes=907759700; against observed execution free_after,
five-series fixture+reserve budget22182887340bytes leaves906043476bytes extra margin above4GiB reserve (about0.8GiB), before subsequent RT/SDK disk use.
That was the historical copy-only estimate. Current new-destination runtime input links retain8GiB reserve and strict CheckDisk/live input/bin gates; neither budget is a measured upper bound on cache growth.
Older6cohort/28run/8GiB estimate stays unchanged historical metadata. The intermediate08 attempt used the separately recorded6GiB decision; final09 restored8GiB reserve after external disk space became available.

### Engine12 pool retirement fix: deterministic old/fixed control

`ART/m5-pool-regression-01/{staging,manifest}.json` records the same RhiValidation EXE SHA
6303f08f1dafd49e755f63390d6f810dcd809279ef2d70e88c26b4c455c1047e with identical private dependencies; only Engine11/Engine12 changes.
Raw staging status STAGED_NOT_RUN remains untouched; the later manifest is PASS_CONTROLLED_REGRESSION with three selected runs.

- Old Engine11 is EXPECTED_FAIL_BASELINE_REPRODUCED/Exit1, not correctness PASS. Its callback/message transport completed with errors0;
  the test's controlled false-exhaustion failure is CPU protocol behavior, not a DX12 validation error.
- Fixed Engine12 normal and GBV each PASS/Exit0/errors0 with complete callback/message evidence. GEOMETRY-VERSIONS also retains the old/new
  raster/GPUOnly stream byte tests. Pool capacity128 and true all-checked-out rejection remain; cleanup gate entered1, Get returned before
  cleanup release1, watchdog expired0, completed selected fence120 and CPU fence before/after Get120/120 in both variants.
- The fixture submits/completes its selected list before filling128 leases, then attaches a gated last submission-owner destructor. It never
  needs a queue-prologue lease while128 lists are checked out. The successful Get borrows a different ready list while cleanup is blocked.
  The artificial cleanup gate is correctness-only; no delayed workload is performance evidence.
- Production retirement now snapshots candidate references without marking the whole pool unavailable. It revalidates and claims only the
  current ready/available list under lock, releases tracked owners outside that lock and returns that lease after success. A cleanup failure
  keeps its current list unavailable; unrelated lists were never claimed. No pool-capacity/slot/depth increase, frame drain or false completion was added.

### SDK02 original production failure and Engine12 SDK03 acceptance

`ART/m5-sdk-editor-02/run.json` retains Editor/driver Exit1. Its boundary journal has12 completed cycles and ends at cycle-13-before,
UTC2026-12-08T14:02:56.367/backend6718/edit/Baseline3D. The next driver block is Play request/wait/progress; no cycle13 Play/Stop/Scene-open
completion is established. Twenty Win32 cycles had completed earlier; this is not a cycle13 resize failure.
Native log first reports Worker pool capacity with no safely waitable submitted buffer at22:02:56, then teardown and Main's
Frame allocation requires an open producing slot at22:02:57. The latter is a subsequent failed-slot symptom, not proof of a missing initial Begin.
Source and deterministic regression identify the whole-pool retirement claim race. The original failure/logs are not overwritten by the fix.

`ART/m5-sdk-editor-03/{run,sdk-boundary-summary,sdk-native-dispatch,binary-identities}.json` runs current Engine12/unchanged Editor521ef243… .
Editor, Node and Win32 drivers all Exit0, own WM_CLOSE succeeds, forced_termination=false/still_running=false; native callback completes11010
frames/errors0/warnings268 (not GBV). Actual requested2/effective2/reason0 is observed; these logs remain sparse mode evidence, not all-frame history.

- 20 own-window resize/minimize/restore cycles and20 Play/Stop plus EmptyEditor/Baseline3D round trips complete with concrete stable scene GUIDs;
  scene/Play rendering advances and final edit scene/camera restoration are recorded.
- FSR Quality0/Performance2 and DLSS Quality0/Performance2 report actual active backend, matching camera1, resolved temporal mode3/2, empty status_reason
  and real native result0 dispatches:245 FSR/255 DLSS. Render sizes are512x256 for Quality and384x192 for Performance.
- Six sequences/eighteen DDS frames include both restored ToneMapping renders and all four SuperResolutionEvaluate cases. Each has three complete
  consecutive submission-frame identities and valid capture files. This is boundary/SDK dispatch/output transport, not SDK image-quality or long-history equivalence.

### RT03/04 failed attempts and RT05 independent scoped acceptance

`ART/m5-gpu-heavy-03/run.json` and `m5-gpu-heavy-04/run.json` remain FAILED with Actual DXR bootstrap failed; no fallback was accepted.
Both original processes record Exit1/forced_termination=false. They are not relabeled as passing cold-start/readiness results.
`ART/m5-gpu-heavy-05/run.json` also remains FAILED, despite native Exit0, on Measured dimensions/scene differ from the real DXR readiness image.
The independent record `m5-gpu-heavy-05/independent-reanalysis.json` is PASS_SCOPED_INDEPENDENT_REANALYSIS and verifies preserved artifact hashes;
original status/error/hash records remain unchanged.

The failing count comparison conflated Automation Scene.EntityNum with the collector's direct register count. Source/hash checks define11 serialized
entities (9 mesh,1 camera,1 light) plus the constructor-created nonserialized SceneRoot: expected register12. All observed register counts are12;
readiness and measured dimensions are768x384. Only that independently defined count comparison changes in the reanalysis AST (one semantic node);
all other sampling/clock/mode/size/capacity/PSO/slot/epoch/fence/GPU/overflow gates remain unchanged.

Actual frozen binary is historical Engine11 91038854…/Editor521ef243…; this was not rerun under current Engine12. Hardware-supported/enabled DXR
realtime mode and scheduled Raw pass have three finite/nonzero/changing native float DDS frames at source155/156/157. Measured sources2000..2999
are1000 complete CPU/GPU source/ticket/epoch/query/final-fence records, after the source-ID and shared-QPC readiness guard. First logic_begin_ns
10739253347300 is after guarded readiness10725800520000; bootstrap/helper/capture analysis ended before measurement. No fixed warmup alone proves readiness.
Native callback completes3001 frames/errors0/warnings270, not GBV; the original native process exits normally. GPU external_wait_count0 and valid
ordered DIRECT intervals are retained, but those intervals include queue holes and do not prove GPU busy or a CPU-bound workload's headroom.
Seventeen sparse memory observations keep logical pools, shared backing, process and DXGI domains separate; no global plateau/leak-free conclusion.
This is actual DXR Raw-output readiness plus1000-source submission integrity, not exhaustive per-frame DispatchRays instruction proof, temporal/SDK
image-quality acceptance, final-DLL RT recertification, physical latency or performance benefit. The separate Engine12 controlled pool/SDK records
justify their own scopes and do not silently replace this Engine11 provenance.
### Final optimized run integrity, foreground control and preserved rejected attempts

The selected cohorts are `ART/m5-performance-release-01-trace`, `02-cpu`, `03-offscreen`, `04-gpu` and `09-vsync` (each prefix retains
its full directory name). Their separate matrix/cohort records PASS within requested-series scope; each matrix's complete_matrix=false means it is a
subset, not a missing pair. Aggregated selection is24 main processes (four series x three cap1/cap2 pairs) plus two trace-diagnostic processes:
26 actual native processes,1000 samples each, complete raw status/history, accepted run controls and normal owned exits. The trace pair is excluded
from throughput-benefit claims. Root confirmed no native process remained and explicitly released performance08; VFX acknowledged all coordination
windows released in `coord-vfx-performance-08.json`. Compilation/source identity remains Debug12/Release06; no native rebuild was needed for foreground control.

The exact foreground-only Python change is archived under `ART/m5-drivers/RunInterFrameSubmission-{before,after}-foreground-activation.py`
and the corresponding diff. Before SHA is fd10632b04619378eb34441d8297b6cda3183fc4bab4121074ec80f6c39934ce;
after SHA is f11de288c33c6360b95719be8ddf266c0a6f3974cd7c066115ecdfe5da83052e; diff SHA is
1a42e2f541cfe47d2d25e95c4215dd1c2c4c9aff9336f2598dcd9833f472dae7. `foreground-activation-harness-audit.json` records22 offline fake-contract
checks PASS and exact full-module AST equivalence after removing only the new helpers/explicit foreground branches. It does not broadly waive Python/source checks.

Only09-vsync uses this audited f11 version. It validates own PID/window class, actual foreground observation with machine-QPC timestamp, and requires
the first measured frontend to begin after that observation; measured focus loss/minimize polls reject a run. The bounded activation/one Alt pair is
not repeated after foreground loss; previous focus restores only while the owned target still holds it. Offline contracts are distinct from09's actual
six-process foreground/QPC receipts and successful controllers. One-Hz polls do not certify every between-poll instant or physical display presentation.

| Preserved attempt | Actual rejection | Later treatment |
| --- | --- | --- |
|05-vsync | Native Exit0/1000 rows, but actual foreground never observed. | Remains FAILED; neither samples nor normal exit waive foreground admission. |
|06-vsync | Strict native logger ERROR rejection; shared NVIDIA OTA mapping was observed empty/unreadable during startup. | Remains FAILED; not reclassified as a render-pipeline defect and no ERROR filter was weakened. |
|07-vsync | Live disk admission rejected the selected series under the then8GiB reserve. | No discarded evidence/deletion. Intermediate08 used6GiB/cache128MiB then failed CPUidle; final09 restored8GiB/cache128MiB after external space recovery. The intermediate decision remains in `m5-storage-final-vsync-budget-decision.json`. |
|08-vsync | CPU idle preflight failed, with external CPU snapshot retained. | No native child launched and no performance samples accepted. |
|09-vsync | Six processes/three complete pairs plus controllers PASS. | Selected final foreground/vsync cohort; old05–08 artifacts stay unchanged. |

### Final derived metrics and bounded outcome

`ART/M5-PERFORMANCE-FINAL-02.json/.md` has status PASS_SCOPED_MATCHED_RELEASE_PERFORMANCE_EVIDENCE, errors[] and raw_files_modified=false.
The original `M5-PERFORMANCE-FINAL.json/.md` remains FAILED because the first offline diff-hunk observer incorrectly required a reviewed function name
in its selected textual hunk context. Fresh02 uses the exact archived before/after AST scope audit without changing raw runs, data gates or the allowed
foreground-only exception. Root reviewed the final scoped result. Detailed per-run mean/p50/p95/p99, all waits/recording/submission/tails, memory domain
observations and exact evidence SHA are in the report and [m5-performance.md](m5-performance.md).

| Main series | Paired CPU-completion throughput change min / mean / max % | Interpretation |
| --- | ---: | --- |
| CPU-heavy presented | -0.945 / +2.903 / +7.583 | Mixed-sign pair variation; no universal speedup. |
| Same-size CPU-heavy offscreen | -3.673 / +3.943 / +10.697 | Separates no-Present workload; variation retained. |
| High-resolution GPU pressure | -0.994 / -0.364 / +0.395 | Essentially flat throughput; added CPU lead still costs latency proxy. |
| Requested-vsync/actual foreground | +4.203 / +5.271 / +7.118 | This workload/control setting only; not physical refresh/input-to-photon evidence. |

The separate trace-on pair proves real cap2 frontend work against preceding nonterminal backend work on distinct OS TIDs, with recorded waits/terminal
excluded; it is not sampled CPU utilization and its throughput is not included in the benefit table. GPU DIRECT intervals include queue holes, are not
CPU-clock-aligned busy time and do not certify utilization. Logic-begin to terminal CPU return is only a proxy. In GPU pressure, cap2 adds
4.0284..4.7305ms to proxy p50 and3.3456..5.0134ms to proxy p95 across pairs. Default therefore remains opt-in/false even though scoped architecture,
correctness and measured-overlap gates pass. Flat GPU-bound throughput does not erase that proxy cost.

Each of24 main runs retains17 sparse memory observations; every observed pool's first/last capacity matches in this finite warmed window. Per-slot
pool rows can be observed fewer times. This is bounded observed capacity, not proof of every intervening peak, long-term process/global GPU plateau
or leak freedom. Process private commit/RSS, logical pool usage/capacity/retired bytes, physical/shared backing and DXGI domains remain separate;
no overlapping domains were summed. All warmup/tail collection costs and source ranges remain in raw/report records.

### Bundled SDK identity versus external NVIDIA OTA observations

Bundled Editor/Engine/shader/plugin/SDK files and receipts retain exact SHA controls. That does not freeze NVIDIA's external global OTA directory.
`ART/m5-performance-sdk-runtime-log-audit.json/.md` records the20 earlier selected CPU/offscreen/GPU/trace processes reporting host SDK2.14.1 and loaded
sl.common/sl.dlss/sl.pcl2.14.16.b742680bf from global version134672 paths. These are logged version/path observations; historical runs did not independently
prehash each global loaded OTA DLL, so no retrospective claim of unchanged global SDK bytes is made. SR0 throughput is not actual DLSS dispatch evidence.

For the final09 attempt only, `m5-ota-shared-state-preflight-01.json` is a read-only valid/stable mapping and three-file byte observation;
`m5-ota-shared-state-post-vsync09.json` records mapping_matches_preflight=true and all three sl_common/sl_dlss/sl_pcl version134672 DLL SHA matches.
This bounds the current pre/post window, not every historical load or intervening OS write. No SDK-cache/DRS modification or hidden driver fallback was
used to turn06 into PASS;06 remains rejected. This external identity limitation remains part of the accepted scoped result.
### Explicit source-availability limits

Surfel actual GI sampling is SOURCE_NOT_AVAILABLE: isolated deferred_lighting.hlsl explicitly returns zero/false in the user-owned
SampleSurfelIrradiance stub. C++ uploads/debug disks/reference fill do not prove real GI consumption. Evidence is
`ART/m5-drivers/surfel-source-availability.json`; no fake GI stress or shader implementation was added. Clouds are absent from builtin registration.
