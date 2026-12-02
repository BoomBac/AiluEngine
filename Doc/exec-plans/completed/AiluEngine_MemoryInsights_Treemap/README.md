# Snapshot Object Composition — ExecPlan

## Purpose
Make type-level and within-type object memory shares immediately visible in native Snapshots.

## Scope / Non-goals
Two-level native Treemap, type/object list, selection and drill/Home, CPU/GPU switch and fixed captured denominators. Keep A/B diff, bounded history and JSON export. No new sampler/registry/UI framework, physical residency inference, fake object sizes or CPU/GPU total.

## Architecture Constraints
MemoryDebugService remains entry; optional bounded per-object CPU payload records come from the EXISTING ResourceMgr calculation loop with its existing dedup/lock/ref lifetime. Default quick telemetry unchanged. Editor owns value snapshots only. Existing native UI/theme/table/renderer; no GPU waits. CPU asset payload and GPU logical resource sizes are separate tracked subsets, neither is process footprint/physical heap residency. Missing sizes are Unavailable and get no fictitious area. CPU runtime IDs identify entries only inside their snapshot.

## Baseline / Target Outcome
Existing Memory Insights M1–M3 is complete in dirty master; preserve all changes. Snapshot page defaults to A/B metric table, GPU inventory has object rows, CPU asset stats only aggregates. Target default Object distribution: snapshot B -> CPU/GPU domain -> type groups -> objects, area/bytes/%captured/%group, search and native inspector; A/B mode retained.

## Relevant Files
Editor/Src/Widgets/MemoryInsightsSnapshots.cpp; new MemorySnapshotTreemap.h/.cpp; existing MemoryTelemetryTypes/MemoryDebugService/ResourceMgr; Doc/architecture/memory-allocation.md.

## Milestones
1. m1-data.md: reuse existing CPU collector output and owned snapshot records, statically validate sums/coverage.
2. m2-ui.md: native Treemap and table/selection/drill/search, static acceptance.
3. m3-validation.md: one combined Debug build, necessary numerical/native Light/Dark checks, fix only material failures, archive.

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Outcomes
See progress.md.

## Known Follow-ups
Untracked CPU containers, exact GPU residency and missing object byte interfaces remain outside scope. Existing history8/32MiB; cap explicit inventories4096; unknown-size objects remain visible in list.

## Resume Protocol
Read README, progress and current milestone only; inspect source/diff; continue Next Step without repeating passed checks.

## Design References
- Unity Memory Profiler1.1: https://docs.unity3d.com/Packages/com.unity.memoryprofiler@1.1/manual/main-component.html#unity-objects-tab (type/object grouping, native/graphics distinctions and impact denominator).
- Unity largest assets: https://docs.unity3d.com/Packages/com.unity.memoryprofiler@1.1/manual/inspect-assets-that-use-most-memory.html (expand groups, descending size).
- Unreal Memory Insights: https://dev.epicgames.com/documentation/en-us/unreal-engine/memory-insights-in-unreal-engine (tag/asset/class grouping, capture comparison).
Our choice: keep CPU/GPU domains separate because current telemetry cannot attribute all CPU/GPU values to common object identities or a reliable physical sum. Treemap follows the familiar hierarchy while retaining a precise native table.
