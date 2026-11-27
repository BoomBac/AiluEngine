# M6 B — Unified lights / environment

## Purpose / Scope / Non-goals

Implement the existing non-MNEE GPU light/environment profile in the CPU transport adapters using one mathematical source.
Includes finite point/spot, finite-angle sun, rectangles, emissive triangles, uniform/power selection, immutable cube/CDF inputs and sampling MIS.
Does not implement M6 C transmission/coverage/medium, GPU readback, a new renderer/service, or a CPU real-time sky renderer.

## Architecture Constraints / Baseline

- Gate A was explicitly released with LT-L001/LT-L002 retained by D35 on 2026-11-27. Those input rejections and failed artifacts remain intact.
- Preserve GPU entry points, resource ABI, draw order, CDF kernels and existing numerical operation forms. Resource loads stay in adapters.
- Default CPU reference profile retains true delta lights, uniform selection and its existing constant-environment RNG sequence.
  `CpuTransportLightProfile::kGpuUniform/kGpuPower` explicitly chooses production light semantics; environment snapshots are copied, not borrowed.
- Build light cache from one completed trace scene revision. Engine extraction records the production seven-point emissive candidate selection.
- On this resumption the recorded Gate A evidence/frozen source directory is unavailable. It was not reconstructed or represented as verified Gate A input.
  New production input copies under `F:/AiluEngine/TestArtifacts/LightTransport_M6B_20261127_01/production-inputs/` use the explicit
  Git shader baseline `b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`, identical current resources/host and the current dirty checkout.
  This comparison covers accumulated M6 changes, not a B-only comparison against a recovered Gate A checkpoint.

## Target Outcome / Relevant Files

- `light_transport/light_sampling.hlsli`: common light sample/hit/PDF/radiance, alias index and sun MIS math.
- `LightSelection.h`: the same CPU alias-table builder and weight estimate used by GPU scene upload and CPU access.
- `EmissiveTriangleSelection.h`: preserve the existing Engine seven-point candidate filter and its legacy CPU texture failure behavior.
- `environment_sampling.hlsli`, `CpuEnvironmentSnapshot.h`: cube coordinates, solid angles, Jacobian, rotations, float CDF, seamless cube sampling.
- `CpuTransportSceneAccess`, `CpuTraceSceneAdapter`, CPU path/M3 adapters: explicit profiles, cache, immutable inputs, third environment RNG draw and sun MIS.
- Existing GPU sampling/light/environment files become resource wrappers. `Texture`/snapshot adapter exposes filled cube backing without changing GPU upload ownership.
- `LightTransportLightingSmoke`, `LightTransportLightingProbe`, `LightTransportLightingGpuSmoke`: independent CPU fixtures,
  Compute/DXR pure numeric lanes and actual native cube sampling/CDF tests.
- `Test/RunLightTransportLighting.ps1`: fresh-output compile/run commands and exit-status manifest. Current checkpoint: [m6-b-results.md](m6-b-results.md).

## Milestones / Current Milestone / Progress

Gate B was explicitly released by D38 on 2026-11-27 with [LT-L003–005](known-limitations.md) retained; M6 C is now current.
The native cube numeric gate remains failed and DXR unsupported here. Detailed results remain in [m6-b-results.md](m6-b-results.md).

1. Shared light/environment math plus CPU/Engine adapters.
2. Independent CPU invariants and native Compute/DXR/cube tests.
3. Full Debug, existing reference regressions, production shader/package and targeted frozen HDR comparisons.
4. Record actual capabilities and unresolved source/resource gaps; update global progress and architecture only with verified facts.

## Decision Log / Surprises & Discoveries

- GPU registered triangle lights multiply emission constant × texture; ordinary surface material emission replaces the constant with the texture.
- GPU rectangle RNG and explicit-UV overloads currently differ in range attenuation. Preserve the distinction in resource wrappers.
- Production sun has unified-light selection, an additional dedicated NEE sample, and BSDF miss sampling: preserve three-way MIS.
- GPU environment CDF sampling consumes selection plus two jitter draws; the old constant-reference profile consumes two draws.
- GPU CDF resolution is 64; its float cumulative ordering and black-sky solid-angle fallback are part of the tested contract.
- GPU-generated environment resources may lack filled CPU backing; inspect the actual source and report unavailable capability explicitly.
- Confirmed source boundary: CubeMap assets with filled CPU mip-zero backing can be snapshotted. Latlong/procedural/fallback sources produced by
  `CubeMapGenPass` use RenderTexture and are unavailable to this adapter. No implicit readback or constant-sky substitution is allowed.
- This machine reports GTX 1050, not the RTX5070 used in historical M5/M6-A records. Hardware execution capability must be queried again.
- Restore preregistered thresholds before execution: the unvalidated draft test used `3e-5 + 3e-4` and cube `0.004`; actual tests now use
  `2e-5 + 2e-4` and cube `0.002`. Original failing raw outputs are retained.

## Validation / Acceptance Criteria

- Every light type: independent sample/eval/hit/PDF oracle, area-to-solid-angle conversion, positive finite parameters and boundary cases.
- PMF: normalization, zero-weight fallback, deterministic alias selection/frequency checks, same weight/builder semantics as production upload.
- Texture emitters: real Engine candidate membership, restored/sample UV, NEE versus terminal emission classification, PMF coherence.
- Environment: 4π solid-angle sum, CDF monotonic/last=1/black fallback, direction round trip, rotation/intensity, sample/eval PDF agreement;
  actual native TextureCube face/seam/corner sampling and GPU CDF versus CPU snapshot.
- Integrator: NEE on/off statistical agreement with fixed inputs, sun three-technique MIS, legacy reference tests unchanged.
- CPU/Compute/DXR numerical inputs are aligned. Numeric raygen without TraceRay is labelled pure-math DXR execution, not scene traversal validation.
- Debug numerical tolerances remain fixed before execution: standard shared values `abs 2e-5 + rel 2e-4`, native cube samples `abs 0.002`;
  PDF boundary singularities are explicit fixtures, not covered by widening thresholds. Production HDR uses existing comparator thresholds.
- Full production matrix and any unavailable resource/source profile remain explicit Pass/Fail/Not Run. No compiler success is called image acceptance.

## Known Follow-ups / Outcomes / Resume Protocol

LT-001 and LT-L001–005 remain Open. B is User released with known limitations, not a passing numerical parity result; D38 does not waive C/M7.
Resume from README, progress, M6 overview and this file, then inspect current diff and evidence. Preserve Gate A dirty changes and artifacts.
New B evidence root is `F:/AiluEngine/TestArtifacts/LightTransport_M6B_20261127_01/`; all tests and temporary outputs belong there.
