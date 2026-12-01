# VB/IB RequireState hot-path optimization

## Purpose

Remove repeated native heap-property queries and discarded state mappings while preserving validation, state tracking and resource lifetime.

## Scope / Non-goals

Only cache physical VB/IB heap classification and replace D3DCommandBuffer's validation-only mapping with its existing predicate.
No public API changes, tracker redesign, retention deduplication, binding bypass, barrier batching changes or business migration.

## Architecture Constraints

- Refresh classification immediately after every native allocation/replacement, including copied external-stream resources.
- External GPU streams still select their command-local version through D3DGPUBuffer::RequireState.
- Unknown classification retries the original query without shared cache writes during parallel recording.
- Keep null-resource behavior, invalid-mask exception/message, tracking, emitted transition mapping, retention, queues and Fences unchanged.
- Preserve existing unrelated allocator/profiler edits. All temporary evidence lives under F:/AiluEngine/TestArtifacts/RequireStateOptimization_20261130/.

## Baseline

Owned VB streams and IB used GetHeapProperties on every RequireState. D3DCommandBuffer converted a public mask to a native mask solely to validate it,
then discarded the result. The old Release EXE/DLL/PDBs and the three owning source files were preserved before editing.

## Target Outcome

Remove the two avoidable draw-path operations and quantify actual same-scene Release results, including an inconclusive whole-Editor outcome if noise dominates.

## Relevant Files

| File | Final change |
|---|---|
| Engine/Inc/RHI/DX12/D3DBuffer.h | Physical heap-type metadata per VB stream and IB |
| Engine/Src/RHI/DX12/D3DBuffer.cpp | Populate metadata on allocation/replacement; read it during RequireState; preserve Unknown retry |
| Engine/Src/RHI/DX12/D3DCommandBuffer.cpp | Validate with IsValidResourceState; retain the identical invalid_argument message |
| Test/RhiStateCorrectnessValidation.h | Owned-buffer replacement/retirement, external streams and invalid first/satisfied-state requests |
| Test/AnalyzeRhiStateCorrectness.py | Register the new required state cases |
| Doc/architecture/rhi-dx12.md | Document current classification ownership and mapping phase |

## Milestones

1. M1: preserve the baseline; implement the two optimizations; validate supported correctness cases; build Debug tests and symbolized Release Editor. Complete.
2. M2: matched real Editor captures, independent CPU windows, identity/oracle checks and evidence-backed comparison. Complete.

## Current Milestone

Complete. The local hot-path improvement is visible; stable whole-Editor CPU improvement was not demonstrated.

## Progress

- Implementation and independent source review completed; every native replacement path refreshes its metadata.
- Debug Engine/test targets and Release Editor compiled and linked successfully.
- Completed 11 independently launched Editor runs; every owned Editor exited normally and every collector stopped normally.
- Fixed profiling cohorts: before-2/3/4 and after-3/4/5, three qualified traces per version.
- Retained excluded evidence: before-1 has 6,126 build samples; after-1 has 194; after-2 has 22,010. Exclusions use build activity, not CPU outcome.
- Recheck-1's profiled after endpoint has 970 total draw commands versus 968, so that profiled bookend fails the strict oracle.
  Its separate unprofiled window passes its own endpoint checks. Recheck-2 passes the profiled oracle and remains outside cohort statistics.
- Restored the original project automation session byte-for-byte. Scene, project and source Editor configuration hashes remain unchanged.

## Decision Log

- Cache actual physical heap type rather than mutable logical flags. Keep a retry path for unavailable metadata and avoid recording-time writes.
- Remove only the discarded mapping. Actual barrier emission still maps native states; invalid first-use and no-op requirements still reject invalid masks.
- Preserve immutable before/after binaries and match actual loaded module paths, PE identifiers, image sizes and PDB GUID/age against them.
- User explicitly authorized Release capture/builds and selected waiting for the concurrent CYou/Unity build to become idle.
- Guard Bee build processes as well as cl/link after compiler gaps proved insufficient. Pause new runs while offline analysis executes.
- Replace the two contaminated after runs before observing any qualified after result. Keep all raw runs and all unfavorable results.
- Keep process CPU rates primary. Report two independent unprofiled pairs separately; never pool them into the three-run profiler cohorts.
- Add render-frame progression only to independent unprofiled windows as a work-rate covariate. This is GraphicsContext frame progress, not exact displayed GPU FPS.
  The derived whole-Editor CPU/frame estimate is approximate and does not establish statistical significance.

## Surprises & Discoveries

- The clean old version itself drifted from 43.20% to 49.62% core-equivalent CPU across initial runs. Occupancy is not directly a per-frame cost.
- A compiler pause was followed by Bee/code-generation activity and another compiler phase. ETL process samples exposed the interference.
- Retiring logical owners requires the real EndFrame release-to-Fence route; Sync alone is insufficient. The lifetime fixture also releases completed
  upload-list references before checking whether an active test recording still pins the resource. Only test setup changed.
- The independent CPU/frame estimates disagree in direction; selecting only the favorable pair would misrepresent the result.

## Validation

Builds:

- `cmake --build --preset build-debug --target RhiStateMappingSmoke RhiValidation -- /p:LinkIncremental=false`
- `cmake --build --preset build-release --target Editor -- /p:LinkIncremental=false`
- Release profiling symbols enabled with the existing option; both versions retain /O2 and matching symbol/link settings.

Correctness:

| Check | Result |
|---|---|
| State mapping CPU smoke | 57,520 checks, zero failures |
| STATE-CORRECTNESS supported cases | 24/24 PASS, including the new replacement/invalid-state cases |
| BUFFER-DYNAMIC | 49/49 PASS, including in-flight rebuild, readback and lifetime |
| STATE-OVERLAY | 133 differential cases and 64 concurrent submissions PASS; independent analyzer PASS |
| D3D12 validation errors | Zero in all native validation runs |
| Full STATE-CORRECTNESS | FAIL at unchanged `ST-AS requires a DXR-capable device`; full-suite/DXR acceptance is not claimed |

Capture controls:

- Project F:/AiluEngine/AiluTestProj/empty.ailuproject, project://scene/pref_test.almap, edit mode, 6 entities.
- Matching camera, FOV60, 1491x902 client, 896x512 SceneView, visible/restored and background at measured endpoints.
- Qualified cohort endpoints have 879 scene draws and 968 total draw commands; unchanged scene/configuration hashes.
- Each fresh process receives 120s warmup, a frame-progress check and 30s VS CPU sampling. Selected independent windows are approximately 60s without Profiler.
- Actual ETL sampling interval 10ms, lost events 0, correct target PIDs, zero build samples for qualified traces.
- Engine/Editor sampled addresses resolve 100% with matching PDBs. Cohort stack coverage is 90.98%-97.99%, distinct from symbol coverage.
- Final comparisons use project functions only. Earlier traces include full system symbols; remaining traces resolve project PDBs without unnecessary
  system-symbol work. No cross-mode external-function comparison is made.
- All 11 staged/loaded build-identity audits pass. All 11 runs exit0 without forced cleanup; collectors start/stop0 and status Stopped.

## Outcomes

### Target path

Inclusive sample-rate medians across the three qualified traces per version, in samples per ETL second:

| Project function | Before | After | Observed change |
|---|---:|---:|---:|
| D3DVertexBuffer::RequireState | 1.862 | 0.745 | -60.0% |
| D3DIndexBuffer::RequireState | 0.372 | 0.031 | -91.7% |
| IsUploadHeapResource / cached heap-query helper | 1.303 | 0 observed | Query hotspot absent after warmup |
| D3DCommandBuffer::RequireState | 0.419 | 0.124 | -70.4% |

These nested inclusive counts overlap and must not be added. Zero samples does not mean zero possible calls: creation-time queries and Unknown retries remain.
The source and regression tests establish the semantic preservation; sampling is an observed path-cost signal, not exact per-call timing.

### Whole Editor

Process CPU rate uses TotalProcessorTime divided by the independent actual CPU-counter window, not ETL/package duration.

| Three-run qualified cohort | Core-equivalent median (range) | Machine-share median, 12 logical CPUs |
|---|---:|---:|
| Before | 46.38% (43.20%-49.62%) | 3.87% |
| After | 48.84% (46.97%-50.09%) | 4.07% |

Measured cohort median CPU rate increased about 5.3% relatively; this experiment does not demonstrate lower overall occupancy.
Temporal drift and variable frame work-rate prevent treating the difference as a controlled per-frame code regression.

Independent unprofiled checks retain both directions:

| Pair | After / old CPU rate, core-equivalent | After / old render-frame progress | Approx. after / old Editor CPU per frame | Estimated reduction |
|---|---:|---:|---:|---:|
| after-3 / recheck-1 | 46.04% / 50.56% | 64.22 / 66.69 frames/s | 7.17 / 7.58 ms | +5.4% |
| after-5 / recheck-2 | 51.76% / 50.57% | 65.26 / 67.90 frames/s | 7.93 / 7.45 ms | -6.5% |

The windows are close but not perfectly coextensive; frame-rate timing bounds are not confidence intervals. Their adjacent ETL build checks and idle guards
support interference checks, but no ETW recording directly covers the entire unprofiled window. These are descriptive pairs, not a formal significance test.
Conclusion: the two intended hot paths are smaller, while stable whole-Editor CPU/frame or FPS gains remain unconfirmed. No additional production optimization was attempted.

Primary artifacts under F:/AiluEngine/TestArtifacts/RequireStateOptimization_20261130/:

- comparison.md/json: every run, gates, CPU statistics and independent pairs.
- hotspot-comparison.json: raw project sample counts/rates and median calculations.
- captures/<run>/cpu.diagsession and analysis/: original traces and matching-PDB reports.
- build-identity-audit.json, workload-identity.json, capture-lifecycle-audit.json, session-restore-audit.json.
- builds/ and validation/: compiler logs, native case outputs, independent oracle output and supported-state audit.

## Known Follow-ups

For stronger end-to-end attribution, use a fixed-work benchmark with controlled pacing/CPU frequency and synchronized frame/CPU counters.
This is not started automatically. Tracker caches, retention deduplication, used-stream filtering and other rendering migrations remain out of scope.
The profiler's existing sparse stack-association and external fallback-symbol limitations still apply. No new monitoring framework was added to the product.

## Resume Protocol

Task complete. Read this report, the targeted source diff and raw evidence if revisiting the result. Preserve all unrelated dirty changes and excluded runs;
do not promote the local sample-rate decrease to an unproven whole-frame speedup.
