# VS Profiler workflow and real Editor comparison

## Purpose
Fix sample-interval reporting, make validated VS CPU capture/analysis repeatable, and inspect real develop/release Editor CPU occupancy.

## Scope / Non-goals
Parser, targeted regression tests, capture/analysis scripts, profiling documentation/skill, two Editor builds and matched-scene CPU traces.
No rendering/allocator optimization, generic monitoring framework, native Instrumentation, or unrequested business migration.

## Architecture Constraints
Use real VS CPU sampling and matching module/PDB identities. Own only task-created sessions/processes; never stop existing user sessions.
Preserve existing dirty changes and isolate Editor user state. Keep capture, symbol resolution, CPU diagnosis and frame-time evidence distinct.
The user explicitly requests develop/release for this task, overriding the repository's default Debug-only validation rule for these builds.

## Baseline
Collector E:/VS2026/Team Tools/DiagnosticsHub/Collector/VSDiagnostics.exe 18.13.37829.3 was validated with a 100Hz/10ms CPU workload.
Parser report text still says 1ms in two places. Existing scripts do not offer the validated bounded VS capture workflow.
Develop maps to RelWithDebInfo, with Engine /Od and Editor /O1; Release uses /O2 and normally omits debug information.

## Target Outcome
Correct actual-interval text, tested scripts and maintained skill, two matching-PDB Editor captures of one fixed real scene, evidence-backed comparison.

## Relevant Files
Tools/DiagSessionProfiler; Tools/Profiling/CaptureVsCpuProfile.ps1; Test/ProfilingUsage.md;
.agents/skills/ailu-performance-profiling/SKILL.md; CMakePresets.json; Engine/CMakeLists.txt; Editor/CMakeLists.txt.

## Milestones
- M1: parser fix/tests and repeatable capture/analysis scripts/documentation.
- M2: build requested develop/release Editors with matching PDBs; collect stable real-scene CPU samples.
- M3: analyze CPU/symbol/thread/call-stack evidence and produce comparison/limitations.

## Global Rules
Build/capture/cache/report artifacts go under F:/AiluEngine/TestArtifacts/VSProfilerWorkflow_20261130/.
The explicit default-wrapper test uses its documented unique F:/AiluEngine/TestArtifacts/DiagSessionProfiler/ directory; earlier verified smoke evidence is referenced in place.
No profiler installation or machine-wide settings changes; no Tracy capture. Record actual compiler flags, not just configuration names.

## Known Follow-ups
Existing xperf Stack PID/TID association validation and inactive Created-record cleanup remain bounded limitations; no follow-up implementation is authorized automatically.

## Resume Protocol
Read README.md, progress.md and only the current milestone file, then inspect current source/diff and referenced artifacts.
