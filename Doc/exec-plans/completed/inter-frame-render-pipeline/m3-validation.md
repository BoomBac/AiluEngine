# M3 validation ledger — completed acceptance evidence

Status: **验收完成，等待 root 最终 checkpoint**. Capacity remains1; all previous-frame waits remain. No M4/M5 work is recorded here.
Snapshot:2026-12-07. This update only read existing source/JSON/log text; it ran no compiler, native process, image analyzer or binary helper.
Root performed the final representative-image review. Detailed ownership decisions remain in adjacent M3 audit files.

Artifact root: `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01` (`ART`). Paths below are relative to ART unless stated otherwise.

## Frozen inputs and build scope

`build-m3-final-boundaries.log` completed the13-target parent batch; the final Application restore fix was built in `build-m3-window-restore.log`.
`runtime-m3-final-manifest.json` records final Engine SHA `a3033c83ca8a3cb50252f19742d79bdcc85421346cbfe04719b89a84e1c3775d`, parent Engine SHA
`472cf5d5cc3b904038c3559398459d50ff61766b61e8e6dea65faedbc23d2a28`, and final Editor SHA
`3f4ee3aadb7ff99862874c748ab98822bf63779da344d3e2088627ef49a158f8`. The sole final production delta atomically resumes Pause on a primary
positive-size resize and resets the timer, preserving Exit/other states and the GPU resize boundary. Parent native/application evidence is reused within
that delta scope; SDK02/window, Shader, PIX and temporal gates use final binaries. Old runtime/evidence directories remain preserved.

## Completed correctness matrix

RhiValidation results use nested `validation`: errors0, complete callback/message evidence, `info_queue_callback`. Warnings are retained, not asserted0.
Worker/bridge, OIDN and Player evidence have their own executable/probe contracts; Exit0 alone is not universal native-validation certification.

| Boundary | Accepted evidence | Result / scope |
| --- | --- | --- |
| Registry publication / reader admission / Try / teardown / backlog | `m3-core-01/registry` | CPU concurrency stress PASS; publication/reader wait, retired owners and shader notifications |
| Worker owner-terminal / Stop / canceled prefix | `m3-core-final-native-01/worker-final` | Exit0/PASS including final canceled-prefix/unsealed-terminal regression; final native aggregate whole PASS, six processes Exit0 |
| Copied Camera / owning native bridge | `m3-core-final-native-01/streamline-bridge` | Exit0/PASS; delayed Camera, failed upgrades and owning native COM; actual SDK evaluation is separately tested below |
| Legacy RT ticket / standalone list / exact last fence / stale lease | `m3-core-01/rt-lease/native/{result,legacy-rt-lease-summary}.json` | PASS29 checks; prefix69/final71, gated completed70/final73; fresh opaque lease797→801,2 failed pinned/2 cached; N/N+1 metadata isolation does not imply two-frame admission |
| Scene mutation / temporary Scene switch / Play / Simulate / retirement | `m3-core-final-native-01/scene-asset-boundary/native/scene-submission-boundary.json` | PASS20 checks,4 deferred mode frames; empty retirement no-drain, Scene destroyed after reader; CPU boundary returns before GPU |
| Public asset replacement / unregister | Same directory `asset-submission-boundary.json` | PASS LoadSnapshot/RequestReload(force)/Unregister; revision1→2, owner980→982,48 actual pixel values; old pixels preserved/new source published/unregister retired |
| Render config / no-op diagnostics | `m3-core-01/scene-boundary/native/render-config-boundary.json` | PASS queued Main update once after CPU complete while GPU pending; empty queue/residency diagnostics no-drain; under-budget Trim candidate not exercised |
| Typed queued owners | `m3-core-remaining-01/queued-owners` and `queued-owners-gbv` | PASS64 exact GPU words after caller shader/target Refs dropped |
| Physical pool keys / streaming / frame slots | `m3-core-remaining-01/{texture-pool,streaming,frame-slot}` | PASS topology/physical reuse/command identity and1000-frame slot lifetime regression |
| Known-fence callback failure | `m3-core-remaining-01/post-submit/native/result.json` | PASS actual callbacks/fence and128 words |
| Execute-without-fence failure | `m3-core-final-native-01/uncertain-submission/native/{result,submission-failure}.json` | PASS pre-execute reject/retry, post-execute stopped/unfenced recording pinned,64 GPU words |
| DX12 state / DXR | `m3-core-remaining-01/state-dxr/native/result.json` | PASS STATE-CORRECTNESS |
| ImGui deep payload / descriptors / ring fence / maintenance guards | `m3-core-runtime-recheck-01/imgui-payload` and `imgui-payload-gbv` | PASS3 payloads/1296 exact pixels each, actual two-slot wrap wait, mutation guards, safe cancels/rebuild; worker destruction leaves ImGui debug alloc/free counters unchanged |
| ImGui secondary platform windows | `m3-core-runtime-recheck-01/descriptor-imgui/native/imgui-oracle.json` | PASS3 rounds/432 pixels/3 vendor windows; distinct from Engine swapchains |
| Engine multiple swapchains | `m3-core-final-native-01/device-integration/native/{result,device-integration}.json` | PASS465 checks/768 words/18 Engine-window cycles/36 resizes; handles baseline/final/peak1024; capture not exercised in this case |
| FrameDebugger / captured-texture service | `m3-core-capture-final-01/capture/native/{result,captured-texture}.json` | PASS341 checks/43 images/1352 texels; modes0/1/2, two views, reuse/budgets/cancel/fence retirement and invalid/default inputs |
| Immediate prefix / native resize / Stop | `m3-core-stop-recheck-01/{resize-stop,flush}` | PASS native readback/callbacks; prior native evidence reused alongside final Worker regression |
| Statistics publication / UI / Profiler | RenderingStates.cpp:22–75; GpuCommandWorker.cpp:588,808–826,1343–1357; Profiler.cpp:232–277 | Existing source verified: Main frontend payload, command-local parallel counters, joined owner merge, mutex-published value snapshot; UI reads copies; Profiler CPU/GPU locks and Main-only cache callers. No new runtime claim from review |
| OIDN host + actual GPU callbacks | `m3-core-01/denoiser-cpu`; `m3-core-final-native-01/oidn-gpu-guides/{run.json,stdout.log}` | Host contract PASS separately; GPU Exit0, OIDN2.5.1 CUDA RTX5070/guides1/100 Ready, odd63×33→127×65, quality0→2 and activation changes; no structured RhiValidation JSON is implied |
| Real application modes / frame identity / fixed scene | `m3-editor-02-manifest.json`; `M3-APPLICATION-ANALYSIS.json` | PASS five processes Exit0; single/streaming each120 unique ordered snapshots/source10–129/skips0, Scene PNG max/RMS0 vs M2, Player PNG SHA matches M2 |
| Real restore / SDK / live Scene URI switch / Play-Stop | `m3-sdk-editor-02/sdk-native-dispatch-reanalysis.json` | PASS actual FSR78/DLSS86 dispatches/all results0; native501 frames/errors0/warnings268; four capture sequences/12 frames; window cycle, distinct Scene GUID roundtrip and Play/Stop; Editor/driver/window Exit0/no forced kill |
| Shader update through normal render boundary | `m3-shader-01/{run,acceptance,report}.json` | PASS queued SubmitShaderUpdate(red→blue), ProcessPendingShaderUpdates/frame_barrier1/streaming+jobs true, independent red/blue PNG pixel oracle; native21/errors0/warnings252 |
| PIX native capture transport | `m3-core-pix-final-01/pix/native/{result,pix-multiwindow}.json` | PASS/errors0/two Engine windows/two Present frames/5723-byte `.wpix`; `event_replay_verified=false` |
| Fixed-camera temporal pair + representative review | `visual-m3-02/{baseline-streaming,candidate-streaming}/run.json`; `analysis-streaming/analysis.json` | Both CAPTURED/Exit0,20 sessions/240 frames total,13 ROI envelopes within; five comparison sheets reviewed by root, no obvious geometric corruption |

## Actual application paths and parent/final distinction

| Mode | Actual CWD / fixture / output roots | Evidence |
| --- | --- | --- |
| Single | `m3-editor-02/single` project/user/profile and `profile.rhi-golden` | Existing rhi-baseline collector120 sampled frames/errors0; target0 PNG768×384 |
| Streaming | `m3-editor-02/streaming` project/user/profile/native report |131 native frames/errors0/warnings265 |
| Offscreen | `m3-editor-02/offscreen` project/user/native report |120 native frames/errors0/warnings265 |
| UI-only | Actual CWD/config/recent/captures in `m3-editor-01/ui-only`; run/stdout/stderr/native report in `m3-editor-02/ui-only` |120 native frames/errors0/warnings205; retry retained these command paths, no earlier successful files overwritten |
| Player | Executable `binaries/player/out/player/bin/x64/debug/Player.exe`; run/log/probe in `m3-editor-01/player` | PID10420, application126/engine125, finalized success/normal exit; PNG SHA `bacd5950aeaa399e368deb2199b47fd3554e1173cda61cd0112e1c4b7c245fcf` matches M2; no debug-layer certification |

These modes use preserved parent `runtime-m3` Engine hash472cf5d5; `M3-APPLICATION-ANALYSIS.json` explicitly scopes the final Application-only delta
to the separate final SDK/window gate. `runtime-m3-final-manifest.json` and per-cohort identities retain the parent/child relationship.

## Temporal numeric result and image-review scope

Final pair uses the same fixed camera/scene/config, TAA, Fog, AutoExposure and real8-probe DDGI; warm240 frames, gap120, two12-frame windows per
selector. Source submission IDs are consecutive within each sequence. Both runs have history revision4, valid DDGI history diagnostics and runtime errors0.
SDK OFF/ON is coordinator build provenance, not a runtime flag query; both use SR0. This is image regression evidence, not performance A/B.

| Selected full-image metric | Observed result |
| --- | --- |
| Final cross-mean RMS |0.115417 vs baseline within-run window drift0.190295 (8-bit codes) |
| TAA maximum adjacent RMS | Baseline3.769 / candidate3.655; full-image adjacent P99 both11 |
| Fog maximum adjacent RMS | Baseline5.855 / candidate5.770 |
| AutoExposure cross-mean difference |6.4497e-5 EV; actual raw values finite/nonzero |
| DDGI cross-mean RMS |0.00193051 vs within-run drift baseline0.00227006 / candidate0.00224208; actual raw irradiance finite/nonzero |
| DDGI short-window adjacent tails | Candidate max RMS0.001659 vs baseline0.001457 (~14% higher); P99 0.007726 vs0.007011 (~10% higher) |

All13 ROI diagnostics are `WITHIN_STATIONARY_ENVELOPE`. The JSON retains `NUMERICAL_ANALYSIS_COMPLETE_VISUAL_REVIEW_REQUIRED`; root subsequently
reviewed `final-comparison.png`, `taa-comparison.png`, `fog-comparison.png`, `auto-exposure-comparison.png` and `ddgi-radiance-comparison.png` under
`visual-m3-02/analysis-streaming`. Root observed consistent final/TAA/Fog geometry without obvious damage and checked raw exposure/DDGI values.
This later review is recorded here, without rewriting the original analyzer status. DDGI's higher candidate short-window tails remain visible;
unaligned random rotations/jitter and two stationary windows do not establish strict stochastic equivalence or independent process repetitions.

## Retained failures and their resolution

- Original ImGui payload destructor abort, capture fixture errors and Stop/prefix failures remain in their original directories. Rechecks in the matrix
  cover fixes; no whole failed aggregate is relabeled PASS. Normal/GBV payload checks include worker-thread destruction and exact pixels.
- `m3-editor-01/single` Exit1/native frames0: driver enabled two exclusive collectors. Retry reused rhi-baseline alone. The first attempt ran only
  single; UI-only/Player01 output paths above therefore did not overwrite successful earlier evidence.
- `m3-sdk-editor-01`: actual Win32 actions passed without stealing focus, but restore stayed paused/native frames1 and first Main RPC timed out.
  Primary positive-size resize now resumes Pause atomically/reset timer; final SDK02 proves resumed frames, live RPC, SDK work and clean exit.
- SDK02 original `sdk-native-dispatch.json` is preserved FAILED: its parser omitted `user/FileAppender_log.txt`. The separate reanalysis records the
  original report SHA and actual78/86 successful dispatch diagnostics; production was not changed to make that parser pass.
- `visual-m3-01/candidate-streaming` and the preserved fresh02 preflight attempt rejected external Editor overlap before any owned runtime/capture.
  Final02 baseline/candidate completed in isolated windows; earlier failures and preliminary01 baseline remain preserved.

## Explicit acceptance limits and checkpoint rule

- Capacity1, previous waits, ordered GPU queue and fence retirement stay enabled. No cross-frame CPU overlap, capacity2 or performance gain is accepted.
- Temporal evidence is one fixed TAA/Fog/AutoExposure/DDGI fixture and stationary windows. Optional cloud/Surfel modes, all random phases and runtime
  cubemap/multiview history are not separately image-certified. SDK dispatch/capture evidence does not certify SDK numerical image quality.
- PIX establishes capture transport only. No event replay inspection, timing analysis or performance conclusion follows from the5723-byte file.
- Native errors0 does not mean warnings0; known startup/PSO/clear-value/barrier/sampler warnings remain. Player probe/image checks are not D3D debug certification.
- Pool/slot/ring plateau and physical reuse are scoped evidence, not process RSS/global GPU peak-memory improvement or exhaustive device-removal recovery.
  No-op maintenance branches passed; the under-budget Trim candidate branch remains explicitly unexercised.
- Current source E15 owner/snapshot review found no production Worker/Main UI/Profiler data race. Raw owner-only accessors still rely on their contract;
  this source conclusion does not replace runtime race instrumentation.

All requested M3 acceptance gates above are complete within these limits. Root owns the final checkpoint and milestone/progress updates; this ledger
alone does not advance M4. Preserve binary identities, unsuccessful attempts and the distinction between build, native correctness, capture transport,
numeric envelopes and root's representative-image review.
