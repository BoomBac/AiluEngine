# pref_test VS2026 performance diagnosis

## Purpose
Profile the current dirty checkout with the develop preset and `C:/Users/liusongchen_e/OneDrive/AiluTestProj/Assets/scene/pref_test.almap`, with D3D12 Debug Layer and PIX disabled, using the diagnostic collector belonging to `E:/VS2026`.

## Scope / Non-goals
Collect startup and steady CPU sampling, resolve matching symbols, inspect owning source, and prioritize measured performance problems. No optimization implementation or unrelated cleanup.

## Architecture constraints
Preserve existing dirty RHI work and project assets. Keep existing multithreaded rendering, graphics jobs, VSync, and scene camera conditions. Diagnostic artifacts live in `F:/AiluEngine/TestArtifacts/vs2026-pref-test-20261103-001`. The explicit develop request overrides the default Debug-only validation rule for this task.

## Relevant files
`CMakePresets.json`, `Editor/Src/EditorMain.cpp`, `Editor/Src/EditorApp.cpp`, `Editor/EngineConfig.json`, `Tools/DiagSessionProfiler`, and source identified by sampled stacks.

## Current milestone
Complete: M1 build/capture and M2 evidence-backed diagnosis.

## Progress
- Confirmed master checkout with substantial pre-existing dirty changes.
- Confirmed develop cache source directory is the current checkout, RelWithDebInfo, Debug Layer/PIX/engine profiler OFF.
- Confirmed VS2026 CpuUsageLow.json enables the CPU sampling agent at 100 samples/sec.
- Build completed with the develop preset and invocation-local `/p:LinkIncremental=false` after the initial LNK1201.
- Captured the requested scene, validated its GUID and input SHA-256, and collected a final 78.43-second VS CPU session plus 37 synchronized metric polls (all foreground).
- Resolved matching Engine/Editor PDBs; 7633 CPU samples, 99.1% stack coverage, 99.7% leaf symbol resolution, no lost events.
- Produced `F:/AiluEngine/TestArtifacts/vs2026-pref-test-20261103-001/analysis.md`, raw startup/steady `.diagsession`, generated reports/JSON, metrics and startup-first-6s self-sample slice.

## Decision Log
- Preserve current rendering configuration; separate startup and steady profiles.
- Use an isolated runtime configuration directory to avoid persisting sampling-only Editor configuration.

## Surprises & Discoveries
- `cmake --preset develop` rejected the existing cache because its generator platform is empty while the preset specifies x64. Did not delete or rewrite the cache; proceeding with its existing build preset.
- Initial build compiled Engine but failed linking with LNK1201 on Engine.pdb. Preserved that failed output in the task artifact directory and retried the same build preset with the invocation-local MSBuild `/p:LinkIncremental=false`; Engine linked successfully and Editor compilation continued. F: has approximately 1 GB free, so runtime binaries will use same-volume hard links and the existing 378 MB cache will be copied without clearing it.
- `render.submission_stats.cpu_render_recording_ms` currently emits `CpuRenderRecordingTimeMs * 1000` cast to u64. Divide this field by 1000 when reporting milliseconds; the graph timing covers frontend recording, not the entire backend execution/frame.

## Validation
- develop build passed; successful scene GUID matches the supplied file.
- Independent process CPU-time deltas (8.19% machine CPU) agree with VS counters (8.23%).
- Actual SceneView 832x512, AA None, VSync on, original camera preserved. GPU timing values are rolling pass averages, not a complete GPU critical-path trace.
- Engine and Editor sampled addresses resolved with matching PDB identities. Corrected the generated report's fixed 1-ms sample description to the actual 10-ms interval; no tool source edits.
- Test Editor closed through its window close path; teardown logs reached graphics/cache/input shutdown. External process handle did not expose an exit code, so no numeric-exit claim is made.
- Scene SHA-256 unchanged after automatic shutdown save; original dirty dock layout restored byte-for-byte. No unrelated source changes introduced. Copied runtime cache removed after shutdown to reclaim F: space; original cache preserved.

## Outcomes
- Named GPU pass sum 15.332 ms; DeferredLighting 4.952 ms and shadows 4.599 ms dominate. Pick 1.522 ms and per-object motion 1.338 ms are worthwhile conditional-work investigations.
- CPU cost concentrates in command conversion/recording, draw sorting, material capture and binding, with 1742 draw commands and 1041 batches. FindMatchPSO inclusive share is 4.1%, below these paths. Wait includes helping jobs and yielding, not just blocked wall time.
- Frontend RenderGraph recording median 3.940 ms; sparse poll P95 9.603 ms and maximum 16.595 ms require full per-frame follow-up before claiming stutter percentiles.
- 20 external texture loads total 3125.2 ms in their logged intervals; source and startup self samples identify CPU mip generation as an actionable startup cost. Pipeline library rejection and cumulative 159 misses are separate cache diagnostics, not proven steady per-frame misses.
- No optimization implemented; no controlled performance-improvement or visual-acceptance claim. Full limitations, priorities and next validation steps are in the analysis artifact.
