# M6 C — BSDF / opacity / transmission / medium

## Purpose / Scope / Non-goals

Move the existing non-MNEE GPU rough/smooth dielectric and opaque-mixture BSDF into one C++/HLSL source, then expose it through explicit
CPU material/scene/integrator profiles. Include stochastic alpha coverage, front/backface and shading-normal rules, ray offsets,
and the existing single-current-medium Beer-Lambert behavior.

Do not add nested-media tracking, colored transparent shadows, alpha-test semantics absent from the production path, new anisotropic shading,
MNEE migration, a CPU sky renderer, Editor UI, serialized asset fields or GPU ABI changes. Preserve all GPU entry points and MNEE hooks.

## Architecture Constraints

- Existing source is the behavior oracle. Preserve numerical operation forms, lobe/PDF/MIS rules, delta eta-squared weight and RNG draw order.
- Snapshot geometry/BVH remains the same. New material capability is an explicit `CpuTraceSceneProfile::kStandardSurface` opt-in;
  default M2/M4 and `kTexturedOpaque` retain their strict opaque boundaries.
- `ECpuIrradianceProfile::kStandardSurface` selects full existing material behavior. LambertReference must not silently shade transmission as Lambert.
- Coverage rejection is a null event: preserve previous MIS/medium state and real scatter depth. Segment cap retains existing GPU semantics.
- Production shadow rays use TraceAny geometry, including glass/partial coverage; do not invent transparent-shadow traversal.
- CPU path adapter orients geometric normals toward the incident side for the production BSDF/offset contract. Raw CpuTraceScene keeps winding normals.
- Medium state is the existing front-face enter/material sigma, back-face exit/zero scheme. No nested stack is introduced.
- Legacy low-level single-surface M3 entry explicitly rejects standard-surface snapshots; the high-level SingleBounceIndirect profile uses the shared
  path loop with a synthetic receiver and one real scatter. Existing M3/M4 entry behavior/RNG remains unchanged.

## Baseline / Target Outcome

D38 explicitly released Gate B with LT-L003–005 on 2026-11-27. LT-001/LT-L001–005 remain Open; no C or M7 waiver was given.
Actual HEAD is `b1fc386c34d97d5f3a5db327aa6b3ac4a8182526` with accumulated A/B dirty changes preserved.
Gate B's 81-file checkpoint was verified with zero source drift before C edits. Its frozen `production-inputs/current/` was copied to
`F:/AiluEngine/TestArtifacts/LightTransport_M6C_20261127_01/production-inputs/baseline/`; current inputs are refreshed after implementation.

Target: CPU full-path/receiver integration consumes the same BSDF, coverage, medium and offset math as production GPU; old reference tests remain valid.
Numeric, production HDR, supported-DXR execution and live visual acceptance are reported separately. Unsupported hardware is not a pass.

## Relevant Files

- `light_transport/path_bsdf.hlsli`, existing `shared_math.hlsli` / `opaque_bsdf.hlsli`: shared logical BSDF and transport helpers.
- GPU `sampling.hlsli`, `PathTrace/path_tracer_material.hlsli`, `path_tracer_core.hlsli`: compatibility/resource wrappers and orchestration.
- `CpuTraceScene.{h,cpp}`, `CpuTraceSceneAdapter.cpp`, `CpuTransportSceneAccess.{h,cpp}`: owned material fields and explicit extraction/visibility profile.
- `PathIntegrator.cpp`, `IrradianceIntegrator.{h,cpp}`: full material access, null/medium adapter and legacy boundary.
- `LightTransportDielectricSmoke`, `LightTransportDielectricCases`, `LightTransportDielectricProbe`, `LightTransportDielectricGpuSmoke`: independent
  CPU invariants/path fixtures and actual Compute/DXR numerical execution. CMake and runner register reproducible validation.

## Milestones / Current Milestone / Progress

Current sub-gate outcome: implementation and available local validation complete; user explicitly released C under D42 on 2026-11-27.
Remaining evidence/capability gaps stay in [known-limitations.md](known-limitations.md). See [m6-c-results.md](m6-c-results.md);
M7 now proceeds under D43 with advanced glass/MNEE CPU support excluded. Historical test failures/unsupported outcomes are unchanged.

1. Extract shared BSDF/medium/offset math and preserve GPU wrappers.
2. Extend owned CPU snapshot/profile and path adapters; maintain explicit rejection in older reference entry points.
3. Add independent double-precision oracles and real path fixtures; run focused checks, then batch `build-debug`.
4. Run existing CPU/Compute regressions, production shader/package and frozen-B HDR comparisons. Record missing/failed gates accurately.

## Decision Log

- D38 is progression authorization, not repaired native cube sampling or a passing DXR test.
- GPU path only uses base alpha for alpha-blend stochastic coverage; alpha-test cutoff is not added as a CPU-only behavior.
- Keep one canonical shared implementation; resource loading, RNG sequence orchestration and optional MNEE remain in adapters.

## Surprises & Discoveries

- Both existing Compute and DXR shadow visibility are geometric TraceAny; glass/partial coverage do not create colored transparent shadows.
- Existing smooth glass uses conditional draws (lobe, then Fresnel event only for glass); eager four-draw sampling would change production RNG.
- Raw CPU surface normals and GPU path incident-side geometric normals differ; orient at the path adapter boundary, preserving raw scene queries.

## Validation / Acceptance Criteria

- Independent double Fresnel/refraction/TIR and Beer-Lambert oracles; normal/grazing, front/backface, rough/smooth, mixture/delta PDF fixtures.
- Shared CPU/Compute fixed inputs, including sampled lobe/half-vector reuse and RNG diagnostics. Pure math DXR is labelled separately from AS traversal.
- CPU actual path fixtures: zero/partial/full opacity, null events at terminal depth, emission/environment termination, sigma enter/exit and finite offsets.
- New profile is transactional, owns texture/material values, tracks revision, and does not widen old strict extraction or reference paths.
- Preregistered ordinary shared-value tolerance is `abs 2e-5 + rel 2e-4`; explicit singular boundaries use analytic classification, not widened tolerance.
  Statistical fixtures state their seed/sample budget and confidence gate before execution. Production HDR keeps the existing comparator thresholds.
- Full Debug plus focused legacy CPU/Compute/package and shader/consumer regression. Production before/after uses frozen verified Gate B inputs.
- Glass/ShadingNormal acceptance and three-backend HDR remain independent required evidence; unsupported hardware and unrun scene matrices stay explicit.

## Known Follow-ups / Blockers / Outcomes

LT-001 and LT-L001–007 remain Open; D42 releases C for progression, not numerical/full-scene parity. Current machine Gate B query was GTX1050/UHD630
with DXR tier 0; this remains a known validation gap. LT-L008 records the user-excluded advanced CPU glass scope.
LT-L006 is a newly recorded C boundary: negative-determinant Engine instances fail explicitly under StandardSurface while the source-normal convention
is unresolved. Older opaque/reference profiles keep their mirrored-scene contract. D42 releases progression with this limitation retained.
Local results: 49 CPU checks, 13 Engine checks, 24 BSDF Compute values, 256 advanced CPU/Compute paths with exact RNG/scatter,
8 legacy CPU and 3 Engine regressions, 21 shader/consumer compiles, strict package and five frozen-B HDR/guide cases passed.

## Resume Protocol

Read README, progress, M6 overview and this file; inspect actual dirty source and C evidence. Do not reload unrelated milestone documents.
All temporary outputs belong under `F:/AiluEngine/TestArtifacts/LightTransport_M6C_20261127_01/` in fresh subdirectories.
Preserve B raw failures and `validation-final.json` as historical observations; update release status in project documents, not in old artifacts.
