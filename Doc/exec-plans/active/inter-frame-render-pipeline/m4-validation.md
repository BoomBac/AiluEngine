# M4 validation — bounded submission protocol

Status: PASSED · Real CPU capacity1 · Isolated mock capacity2 · No performance claim

## Baseline / Implementation

Source baseline is M3 `2d64340d`. One ordered ingress/Pump/JobSystem remains. Two stable CPU records, a separate legacy record and sparse ID outcomes
replace the single shared frame fields; CPU records are independent of the three actual-fence GPU slots. Reserve acquires credit before setup,
Begin binds the exact ID/ticket, Seal protects one terminal, and CPU credit returns after all readers/owners and M2 completion publication.
Normal Application completion CV/booleans are removed. Ordinary256/low128, total Prelude4096 including adoption, six recording batches and one
terminal per frame remain bounded. Only actual resource uploads form unbound Prelude; old Custom/copy fixtures were migrated.

## Validation / Evidence

Artifacts are under `F:/AiluEngine/TestArtifacts/InterFrameRenderPipeline_20261207_01` (ART). M4-FINAL-ANALYSIS.json is the machine-checked index.
Final Engine SHA256 is `e7e41ee9692a6d2087f88786b2f731e34b234e33486757ebafa16c54d2abfb0e`; runtime-m4-final-manifest.json records provenance.

| Gate | Evidence | Result / scope |
| --- | --- | --- |
| Default Debug | build-m4-native-header-fix.log | Exit0, configured13-target cohort; only build-debug used. |
| Normal and deferred CPU | m4-core-worker-04 | Both full suites PASS;17 new normal protocol cases, existing identity/MPSC/prefix/owner-terminal/200 restarts retained. |
| Native packet / mode failure | m4-core-native-04/cmd-worker | PASS; original boundary error preserved, mode false, one owner joined, actual fence240 unchanged, healthy sync retry. |
| Native streaming / view identity | m4-core-native-04/streaming | PASS; prefix fences68/69 before terminal70, real upload fence71, next terminal73;64 independent words;28 frontend/native normal/cubemap rows. |
| Actual frame slots | m4-core-native-04/frame-slot | PASS;1000 verified frames(500 sync/500 async),1003 actual upload readbacks, wrong/duplicate generations rejected, allocator plateau. |
| Queued owners GBV | m4-core-native-04/queued-owners-gbv | PASS/errors0 with actual GPU-based validation enabled. |
| ImGui and capture | m4-core-native-04/imgui-payload and capture | PASS/errors0; existing concrete output/ownership oracles. |
| Resize / Stop | m4-core-native-04/resize-stop | PASS/errors0; active/queued owners, old-backbuffer actual fence and native resized pixels retained. |
| Scene / assets and uncertain submit | m4-core-native-04/scene-boundary and state-submit-failure | PASS/errors0; explicit owner boundaries and no uncertain-fence reuse. |
| Direct prefix flush | m4-core-native-flush-01/flush | PASS; real GPU-blocked prefix returned, future group excluded until second flush, failure propagated/tail canceled. |
| Real applications | m4-editor-01; M4-APPLICATION-ANALYSIS.json | Five processes Exit0; Editor native errors0, single/streaming120 ordered unique snapshots, scene PNG pixel-identical to M3. |
| Player | m4-editor-01/player/probe | Normal exit/138 logic frames/source0; first PNG hash matches M3. Player probe is not D3D debug-layer certification. |

All10 selected native result.json records have errors0, complete callback/message evidence and info_queue_callback transport. Warnings and allocator
diagnostics are retained. Full-suite EXIT0 and per-case markers are required; deferred configuration cannot silently skip the cap2 normal cohort.

## Exact binary scope

The five application gates use parent runtime-m4 Engine `ab9c63ab682e7f8073c2dda966983b9ae6613df0550d53c5d8ed58bc25674131`.
Final runtime-m4-final changes only Application's mode-boundary exception branch: Drain/Flush failure disables Main mode, Stop/joins, then rethrows.
ART/m4-parent-Application.cpp reconstructs the exact parent bytes/hash; m4-final-production-delta.json verifies all other changed production files
remain identical. Final CPU and all10 native gates use the exact final Engine; command-mode-failure.json directly covers the new exception path.
Normal-path application evidence is retained by this explicit source-delta scope, without claiming those five processes loaded the final DLL.

## Source review / Failure history

- Main producer/reservation is distinct from the consuming record. A dedicated legacy-consumer flag avoids treating normal completion/credit-return
  windows as legacy ownership. A gated completion-hook regression admits the next normal frame before the old hook returns.
- Legacy terminal suffix credit remains unbound and is later flushed/adopted exactly once. Public Pause rejects a future suffix beyond an unsealed
  terminal. Owner terminal pauses before Seal and resumes by actual acquired ownership, including Stop races.
- Failure outcome delivery may precede locked-state detachment and out-of-lock owner destruction. OBS diagnostics proved weak owner1/abort hook0 at
  the error-delivered phase; the same case passes after the actual abort hook. No credit/owner oracle was weakened.
- Old tests assumed auto recovery or admission during async Pause. They now explicitly Stop after execution failure and defer/recreate rejected packets
  after Resume. Native Prelude uses real GPUBuffer creation/upload, with copy/readback placed only after the next Begin.
- Original build errors(member swap, missing direct snapshot definitions/protected query) and failed worker/native cohorts remain in ART. Earlier
  native cleanup attempted another terminal after sticky failure and crashed; failed harness cleanup now Stop/joins, retains the original failure,
  records cleanup errors and emits FAIL rather than appending another terminal.

## Outcomes / Known follow-ups / Resume

All M4 acceptance criteria passed at real capacity1/mock2. Parent normal application scopes and static image limits are explicit; no new global memory,
full temporal/SDK/theme visual certification, real capacity2 rendering, throughput or latency claim is made. Record the local source checkpoint, then
read M5 and the profiling skill. Keep the default unchanged until M5 correctness/overlap/performance/memory/latency gates are independently satisfied.
