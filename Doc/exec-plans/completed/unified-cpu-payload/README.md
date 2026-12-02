# Unified CPU asset payload accounting

## Purpose
Provide one lightweight optional CPU payload capability and support every currently registered asset type.

## Scope / Non-goals
The 21 production asset handlers, their runtime types/subtypes, generic type/object aggregation, snapshots and automation exports.
Fully migrate existing Mesh/Texture/Shader/Material fields and pair getters to generic type statistics and the named capability. No compatibility adapters.
No GPU residency estimates, allocator migration,
general Object virtual method, serialization-based measurement, asset format changes or unrelated refactoring.

## Architecture Constraints
Implement ICpuPayloadProvider only on owners with measurable data. CpuPayloadUsage separates used/capacity, known zero/unavailable and static coverage notes.
Count owned arrays/bytes and nested retained storage; never follow referenced assets or add shared pool backing. Query only under existing owning-thread/lock rules.
Reflection's first engine base stays unchanged; capability is a secondary non-reflected base. Generated files are updated only by AiluHeadTool.
Preserve all prior dirty changes. All test artifacts go under F:/AiluEngine/TestArtifacts/UnifiedCpuPayload/20261202.

## Baseline
ResourceMgr hardcodes Mesh/Texture/Shader/ComputeShader/Material. Other asset object sizes are unavailable. Prior Shader/Material smoke: 39 checks passed.

## Target Outcome
Every registered asset runtime type implements the capability, ResourceMgr uses one capability dispatch, and future types automatically appear in generic totals,
per-type/object rows, Treemap and export once they implement the interface. Coverage limitations remain visible.

## Relevant Files
Framework/Common/{CpuPayload,ResourceMgr,MemoryTelemetryTypes}; registered owners in Assets/Animation/Audio/Input/Graph/Scene/Render;
MemoryInsights snapshot/overview consumers; AutomationEditorService; MemoryTelemetrySmoke and focused asset provider fixtures.

## Milestone Overview
M1: inventory and capability contract, source-level acceptance (m1-contract.md).
M2: providers, generic telemetry/consumers and regression validation (m2-providers.md). Do not enter M2 until M1 source checks pass.
Both milestones accepted. Focused Debug target, 87-check runtime regression, normal build-debug and source/JSON audits passed.

## Global Rules
Build the relevant excluded MemoryTelemetrySmoke target with the Debug preset, run it, then complete the ordinary build-debug for Editor/remaining consumers.
No GPU rendering/visual acceptance is implied by data tests.
Parallel agents own disjoint provider files; only the root edits common contract, aggregation, consumers, docs and test entry point.

## Known Follow-ups
Implementation-specific node/bucket/COM/driver overhead and externally retained versions may remain outside known payload, with explicit coverage notes.

## Resume Protocol
Task complete. For follow-ups, read README.md, progress.md and the relevant provider matrix in m2-providers.md, then inspect current source/diff.
Do not overwrite earlier dirty changes or rely on chat for task state. Stable extension rules are in Doc/architecture/memory-allocation.md.
