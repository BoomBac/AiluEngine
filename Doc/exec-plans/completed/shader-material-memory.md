# Shader and Material CPU payload statistics

## Purpose
Replace unavailable Shader/Material CPU payload sizes in Memory Insights with measured retained payload bytes.

## Scope / Non-goals
Graphics/compute bytecode, compute constant arrays and serialized root-signature bytes, persistent material parameter blocks and value arrays;
aggregate/object telemetry, native rows, snapshot metrics and JSON. No GPU residency estimates, allocation migration or general STL/COM overhead accounting.

## Architecture Constraints
ResourceMgr deduplicates objects. Material reads run on its owning thread. Graphics reads published immutable snapshots under the snapshot lock;
compute reads backend payloads under the existing element lock. Do not count references, shared frame/upload backing or driver PSO data as asset CPU bytes.
No asset serialization or artifact version changes. Existing dirty changes are retained.

## Baseline
Shader/Material object rows have unavailable byte sizes; totals include only Mesh/Texture. Existing MemoryTelemetrySmoke covers bounded object inventory.

## Target Outcome
Known payload bytes appear in aggregate, object/Treemap and exported statistics, with explicit partial-coverage notes and regression evidence.

## Relevant Files
Render/{Shader,Material}, RHI/DX12/D3DShader, ResourceMgr, MemoryTelemetryTypes, AutomationEditorService, MemoryInsights{Window,Snapshots}, MemoryTelemetrySmoke.

## Milestones
M1: Implement payload APIs and all consumers; verify material independence/shared shader deduplication, empty and compute payloads, object bounds and totals;
run Debug build and MemoryTelemetrySmoke. Acceptance: checks pass and accounting exclusions are documented.

## Current Milestone
M1 accepted; implementation and scoped validation complete.

## Progress
Payload APIs, aggregate/object telemetry, native rows, snapshot/automation exports and regression checks implemented.
Source/diff checks, Debug build and MemoryTelemetrySmoke passed. The normal AiluHeadTool build regenerated Shader.gen.h line-number macros;
no reflected fields, serialized structures or asset/artifact versions changed.

## Decision Log
Use the existing CPU payload domain rather than claiming whole-object/process memory. Retained graphics blobs are counted once by identity from published snapshots,
without holding the compile lock. Retired versions held exclusively outside the shader are outside this bounded asset view.

## Surprises & Discoveries
Material allocates at least 256 bytes per pass and also retains independent property-value copies; both are real allocations.
The repository ExecPlan template path does not currently exist; this compact plan follows the required sections directly.

## Validation
Source/diff checks passed (git diff with submodules excluded, because the existing DirectXTex submodule metadata is inaccessible).
`cmake --build --preset build-debug`: passed (Engine and Editor compiled/linked).
`cmake --build --preset build-debug --target MemoryTelemetrySmoke`: passed; this target is excluded from ALL by the existing test configuration.
`MemoryTelemetrySmoke --out F:/AiluEngine/TestArtifacts/ShaderMaterialMemory/20261202`: passed, 39 checks / 0 failures.
Checks cover aligned Material blocks plus independent property-value storage, instance ownership, shared Shader/registration deduplication,
known zero, real graphics stage blob totals, a compiled DX12 ComputeShader, aggregate totals and bounded CPU object rows.
Fixture values: graphics bytecode 8,379,940 bytes; Material used/capacity 1,372 bytes; compiled compute used 103,128 bytes.
Report JSON parsed successfully: 42 Shader/ComputeShader objects = 35,901,956 bytes; 9 Materials = 6,428 bytes in this isolated startup fixture.
Logs and telemetry_smoke_report.json: F:/AiluEngine/TestArtifacts/ShaderMaterialMemory/20261202.
Native UI rows and automation exporters compiled; visual/native-input acceptance and live automation RPC export were not run for this data-only extension.

## Known Follow-ups
General object/container/reflection overhead, PSO recipe/closure caches, externally retained retired shader versions and driver-managed shader/PSO memory
remain outside this measured payload subset.

## Outcomes
Shader and Material no longer report unavailable CPU payload in the ResourceMgr object inventory. Aggregate totals, native breakdown, object/Treemap,
snapshot metrics and automation JSON consume the measured bytes. Shared frame/upload pools and referenced assets remain independent domains.

## Resume Protocol
Task complete. For follow-ups, read this file and the CPU object payload section in memory-allocation.md; preserve the existing unrelated dirty UI/telemetry changes.
