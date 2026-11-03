# Editor Debug CPU comparison, 2026-11-03

## Purpose
Compare the supplied current Editor with commit 44257c29 using VS CPU diagnostics and repeated foreground frame-count measurements.

## Scope
Existing current binary, isolated old Debug build, same project/scene/camera/window/config, CPU reports and FPS.

## Non-goals
No engine optimization or source refactor, no develop build, no visual equivalence or GPU bottleneck claim.

## Architecture Constraints
Preserve checkout and runtime configuration. Bind captures to exact binary/PDB hashes. Keep unprofiled throughput, sampled CPU, build and visual acceptance separate.

## Baseline
Initial checkout clean, master HEAD 5258dd183aeb69d917028a96b22e4d0d3e8bc152. Existing Editor F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe dated Nov 3 23:19.
Runtime VSync / D3D12 debug / PIX enabled. Built-in CPU profiler enabled, Debug /Od. Full build feature macros matched for old binary.
Artifacts: F:/AiluEngine/TestArtifacts/vs-cpu-compare-20261103-5258dd18/.

## Target Outcome
Two valid symbol-resolved VS CPU recordings, repeated matched FPS, evidence-bounded attribution, restored configuration.

## Relevant Files
- Tools/DiagSessionProfiler; Editor/Src/Automation/AutomationSceneService.cpp; CMakePresets.json.
- Engine/Src/Framework/Common/Profiler.cpp:130; Engine/Inc/Framework/Common/Profiler.h:141.
- Engine/Src/Render/GpuResource.cpp:290; Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp:269; Engine/Src/UI/UIRenderer.cpp:145.
- Artifact comparison.md, fps-comparison.json, hotspot-comparison.json, restoration.json, sample-validation.json.

## Milestones
1. M1 preserve state and capture current: PASS. Three foreground FPS windows, exact symbols and valid session 74.
2. M2 isolated 44257c29 build: PASS. Full cmake --build --preset build-debug exit 0; separate source/build/artifacts, no current binary overwrite.
3. M3 capture old, compare and restore: PASS for requested performance recording. Session 76, same original Dock baseline, same render size, repeat current FPS, final restoration audit. Visual acceptance outside scope.

## Current Milestone
Complete, all requested performance-recording milestones independently validated.

## Progress
- Current existing binary captured before any old build. Current files and PDBs preserved in current/symbols and binaries.json.
- Old detached worktree at artifact old-source, build old-build/debug, binaries old-artifacts; only build preset paths isolated. Local third-party submodules reused at matching revisions.
- Scene empty, GUID 3df3d38a-e4cc-49e1-97a0-82d8e38d0e44, 7 entities / 7 TLAS nodes. Scene not saved. Camera and 1024x576 output matched.
- Current first: 3690 frames / 45.0151s, 81.97 FPS. Current recheck: 3705 frames / 44.9998s, 82.33 FPS.
- Formal old matched-layout: 4299 frames / 45.0189s, 95.49 FPS. Current lower by 14.16%, repeat lower by 13.78%.
- Timed CPU sessions: current 3183 frames / 40.0068s (79.56 FPS); formal old 3675 / 40.0163s (91.84 FPS).

## Decision Log
- Isolate old worktree instead of switching master. Keep existing current binary untouched.
- Use actual recent project empty.ailuproject; shortcut empty.json was obsolete.
- Use unprofiled FPS for headline; separately report sampling overhead and full ETW duration.
- Final result uses old/matched-layout and old/matched-analysis. Initial old/run-1 only had render dimensions matched, not original Dock layout ratios.
- No implementation fixes were authorized by this diagnostic request.

## Surprises & Discoveries
- Sandbox identity lacked checkout access; elevated execution required. Git safe.directory supplied per command, no global config change.
- VS start failed when scratch directory did not exist, while exit code was 0. current/run-1/profiled is invalid and excluded. Valid current CPU data is current/run-2.
- Native SceneView output differs across versions even with same window/config; old defaults 1088x640. Existing render.path_tracer_settings temporarily set output_size to 1024x576 without enabling PathTracer.
- Dock layout persists under source Editor/dock_layout.json in addition to exe configs. Runtime-only changes were archived, restored from initially clean HEAD, and original layout copied to old worktree for formal rerun. Git stat cache refreshed after restoration; content diff empty.
- Current Profiler CPU storage changed Array to deque; StartCPUProfile holds mutex while scanning. Both CPU reports support this as a candidate for follow-up, not sole proven FPS cause.

## Validation
- Source/build options: Debug /Od, matching feature definitions verified in vcxproj.
- Old full build-debug: PASS, log old-build.log and old-build-exit.txt=0.
- Formal VS sessions: valid .diagsession files; no lost ETW events; stack coverage about 96%; Engine/Editor PDB GUID+age checked and address coverage about 98%/100%.
- 226 foreground/dimension checks PASS across valid current/old/recheck intervals; every checked sample 1024x576 and target foreground PID.
- Restoration: 8 config SHA256 checks and 4 original executable/DLL/PDB checks PASS; source Dock restored; no Editor processes left; master unchanged.
- Current was not rebuilt; no regression executable tests required for diagnostic-only work. No capture/image/GPU/visual acceptance performed.

## Known Follow-ups
- Controlled built-in profiler ON/OFF or container/scanning A/B to quantify StartCPUProfile cost (old 8.99% vs current 12.65% inclusive samples).
- Decompose resource/PSO binding and UI preparation with nested costs kept separate. Inclusive paths overlap.
- Additional stress scenes, GPU timeline, Release/develop and frame-time percentiles were not measured. Debug Layer / PIX / profiler remain part of this result.

## Blockers
None for the requested diagnostic comparison.

## Outcomes
Repeatable Debug Editor throughput decrease of about 14% in this scene; average interval 10.47ms old to 12.20ms current. CPU candidates documented with raw VS sessions and exact binary identities. No engine/editor source changes, current binary unchanged, original configs/layout restored.

## Resume Protocol
Read artifact comparison.md and JSON manifests. Formal old evidence is matched-layout/matched-analysis, not the preliminary run. Preserve original binaries/configs. Any optimization is a new scoped task requiring its own controlled A/B validation.
