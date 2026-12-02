# Progress

## Current Milestone
M2 accepted; M1/M2 complete.

## Progress
Production registry has 21 asset handlers. CpuPayloadUsage/ICpuPayloadProvider contract and M1 source acceptance complete.
All three provider families implemented with focused test headers. Root migrated Shader/Material and all common collection/consumers to the named capability.
Old pair getters and category-specific CPU DTO/export fields removed. Source scan finds no remaining old API consumers.
Focused Debug target compiled after correcting a const reflection query. First runtime run: 87 checks / 6 render-fixture failures;
ownership review confirmed the expected values omitted retained Object name buffers. Fixture expectations corrected; rerun passed: 87 checks / 0 failures.
Normal build-debug passed, including Editor compilation/linking and all default build targets.

## Decision Log
Use an optional secondary capability rather than changing Object. Named usage returns static coverage notes with checked addition; no measurement-triggered I/O or mutation.
User explicitly requested full migration with no compatibility: old pair getters and type-specific aggregates removed.
One capture owns CpuPayloadContext; WidgetAsset/WidgetAssetDocument use shared-node identity claims to avoid cross-owner alias double counting.
Font is included through the existing ResourceMgr default-font owner key, without inventing Object IDs or scanning global UI caches.

## Surprises & Discoveries
Font is a non-Object resource outside the asset handler registry; inspect its ownership separately rather than pretending it has an Object identity.
Object's formatted default name can retain an external string allocation even for a short name. Empty owner payload is therefore not necessarily zero;
tests use real name baselines and growth/release deltas rather than assuming SSO.

## Validation
M1 source checks passed (all registrations mapped; first public base retained by AiluHeadTool parser). M2 build/smoke passed.
Source audit found all 21 handler return types covered by capability static_asserts. No old pair API or classified CPU field consumers remain in Engine/Editor/Test.
Initial compile failure: Engine/Assets/WidgetAsset.cpp const GetType; fixed with a documented read-only static metadata query (generated API has no const overload).
Focused Debug target passed. MemoryTelemetrySmoke passed 87 checks with all provider families and generic ownership/unknown/type totals covered.
JSON report parsed and generic type/object/count/byte totals cross-checked successfully. Full Debug consumer build passed.
Final fixture captured 74 objects across 6 loaded runtime types, all measured, 50,159,286 used / 50,558,568 capacity bytes; this is an isolated startup fixture,
not a claim about the user's running project. All 21 handler types are covered by capability assertions and provider family tests.
Source coverage audit passed (21 handler types, zero missing capability assertions, zero old pair/query/classified aggregate consumers).
Test artifacts: F:/AiluEngine/TestArtifacts/UnifiedCpuPayload/20261202, including coverage-audit.json, telemetry_smoke_report.json,
memory-smoke-final.log, build-memory-smoke-final.log and build-debug.log. Initial failed logs are retained separately.
Final diff check passed. AiluHeadTool regenerated affected reflected header line macros normally; no generated files were manually edited.
No full Editor launch, live automation RPC export or native/theme visual/input acceptance was run for this data extension.

## Blockers
None.

## Next Step
No required implementation work remains. Future asset types implement the optional capability and add ownership/capacity/reference regression coverage.

## Outcomes
Unified capability and generic telemetry fully replace old pair getters and category-specific CPU fields, with no compatibility adapters.
All registered runtime asset types plus inherited texture/mesh variants and the auxiliary default Font have measured provider support.
Generic Overview, snapshot/Treemap details/metrics and automation JSON consume type/object rows; unknown data retains availability reasons and shared Widget
nodes are attributed once per capture. Stable architecture and extension guidance updated. No asset wire format changes, commits or pushes were made.
