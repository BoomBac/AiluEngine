# pref_test CPU optimization at 12x8

## Purpose
Reduce actual SceneView rendering to 12x8 and optimize CPU work for the previously requested pref_test scene, develop preset, Debug Layer/PIX OFF, VS2026 diagnostic collector.

## Scope / Non-goals
Measure a new 12x8 baseline, implement a narrow CPU optimization, run relevant correctness checks and build validation, and compare the same scene/camera/draw workload. Do not remove rendering features or weaken resource lifetime validation to lower CPU time.

## Architecture constraints
Preserve pre-existing dirty RHI work. Material binding caches remain recording-thread-owned; draw snapshots remain immutable and retain the original resource/version/fence contracts. Keep window/camera pose and draw workload constant. Test-only VSync is OFF in both 12x8 measurements. Artifacts: F:/AiluEngine/TestArtifacts/pref-test-cpu-12x8-20261103-001.

## Relevant files
Editor/Src/Automation/AutomationCaptureService.cpp; Engine/Src/Render/Material.cpp; Engine/Inc/Render/Material.h; Engine/Src/RHI/DX12/D3DContext.cpp; owning tests identified during implementation.

## Current milestone
Complete: M1 verified baseline, M2 CPU implementation/regression, M3 repeated develop comparison and restoration.

## Progress
- Read architecture and current ownership/threading/source; confirmed prior sample workload and dirty checkout.
- Lowered the existing automation size minimum from 16 to 8. The first 12x8 run exposed HZB binding nonexistent mip 3 when only 3 mips exist; clamped unused output views in both existing HZB recording paths while preserving NumMipLevels and graph ranges.
- Verified two 12x8 baseline runs with identical 1742 draws / 1041 batches, VSync OFF. Baseline frontend medians: 4.119 and 4.012 ms; CPU core-time per frame: 16.855 and 15.991 ms. All baseline polls were background-window observations; compare with the same after condition and retain that limit.
- Original PNG GBuffer capture was unsupported; native DDS capture completed for all 3 baseline-repeat frames.
- Implemented sparse command overrides in Material::CaptureDrawState, skipped unused per-material block preparation, and replaced per-field integer FNV in process-local DrawSubmission keys with direct integer hash combining. Canonical/serialized PSO hashing is unchanged.
- Added focused snapshot precedence/isolation checks to the existing BUSINESS-BRIDGE validation path. Geometry-key behavior was checked by unchanged real-scene batch/draw counts and GBuffer data rather than exposing the internal registry for tests.
- Debug native regression passed (40 existing checks, 6 GPU cases, errors=0), including the new focused material snapshot checks. Optimized develop build passed.
- Completed two after measurements, matching the baseline draw/batch/upload workload. Selected GBuffer attachment: two 3-frame native DDS sequences, all six files byte-identical with continuous frame indices.
- Final scene and dock layout match the task-start backups byte-for-byte; all measurement Editors exited with code 0. Detailed analysis and raw evidence are in the task artifact directory.

## Decision Log
- Continue the user's explicit develop profiling configuration; use Debug for correctness validation of CPU code changes as appropriate.
- Disable VSync only in isolated profiling config so frame throughput can expose CPU cost.

## Surprises & Discoveries
- F: has less than 500 MB free. Preserve raw samples/reports; reclaim only this chat's regenerable analyzer caches before new builds/captures.
- Reclaimed only the prior diagnosis's derived caches, preserved raw sessions/reports, compressed independent baseline symbols and the generated Debug PDB to provide build space. Baseline Engine/Editor symbols are retained independently of later links.
- 12x8 suppresses pixel work but not shadow-map or geometry cost; do not treat this as a GPU-free workload. GPU timing entries may also retain stale pass names after resolution changes (e.g. HZB1), so do not blindly sum them as an actual current frame.
- The first RhiValidation link failed because the new test referenced a deliberately non-exported internal DrawSubmissionRegistry. Removed that unrelated dependency instead of widening the Engine API; the retry passed.
- The first failed low-resolution Editor run saved dock layout before per-run backups existed. Final hash verification caught this; restored the task-start backup after confirming the file's timestamp matched that failed run. Final restoration assertions pass.

## Validation
- Actual render width/height verified as 12x8 before and during all four performance runs; VSync, Debug Layer and PIX OFF. All polls were background-window observations in both versions.
- Debug Editor and RhiValidation build passed; BUSINESS-BRIDGE native test PASS with Debug Layer ON only for correctness, GBV OFF, info_queue_poll errors=0. No timing from this test enters the performance result.
- develop build passed. Main before/after VS sessions: 10273/10439 samples, approximately 99% stack coverage, matching project PDB identities. Only project symbols resolved; system/driver samples retain offsets.
- Same 1742 draw commands, 1041 batches, 118 material uploads / 30208 bytes and 851 overrides across versions. Three contiguous GBuffer frames per version (12x8, format 34), all SHA-256 98cd4ddabfcba3f4987e0385dfe73fc6c8358e86871c89b52da3d68a59818a97. This does not establish complete final-image or live visual acceptance.
- Scene/layout restoration asserted in `validation-summary.json`; no test Editor remains. Architecture binding snapshot description updated without changing owners or lifetimes.

## Outcomes
- CPU frontend recording medians: 4.119 -> 3.473 ms (15.68% lower), repeated 4.012 -> 3.356 ms (16.35% lower). Means also decrease. These are sparse per-frame metric polls, not full-frame P95/P99 acceptance.
- Total cross-thread CPU time/application frame: 16.855 -> 16.757 ms, repeated 15.991 -> 15.380 ms. Application throughput: 99.23 -> 100.26 fps, repeated 102.70 -> 106.28 fps. These smaller overall changes are close to baseline variation; do not claim a stable 16% overall speedup.
- Sampled CaptureDrawState inclusive share 9.92% -> 8.17%; GetPropertyBlockForFrame 3.50% -> 1.80%. Remaining dominant work is backend command recording/binding and JobSystem wait/help/yield; 12x8 still retains shadow/geometry GPU cost.
- Full results: `F:/AiluEngine/TestArtifacts/pref-test-cpu-12x8-20261103-001/analysis.md`, `comparison.json`, `validation-summary.json`, per-run metrics and `.diagsession`. Diagnostic sizing is runtime-only; Editor defaults and original state are preserved.
