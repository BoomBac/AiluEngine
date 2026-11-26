# M3 results — single-surface irradiance

Status: **Passed with explicit waiver**. Hardware DXR and GPU image gates remain **UNVERIFIED**, explicitly waived for this run by D12.

## Pre-registered numerical checks

Registered before the M3 executable's first run:

- Analytic constant incident radiance: absolute tolerance `2e-5 + 2e-5 * abs(reference)`; zero field and unobstructed pure indirect must be zero.
- Fixed seeds: `11, 23, 37, 53, 71, 97, 131, 173`.
- Convergence samples per seed: `64, 256, 4096, 16384`.
- Independent complete one-technique finite-light reference: `1048576` samples per seed, or an explicit analytic oracle.
- Statistical comparison: absolute error must be at most `max(2e-4 + 0.02 * abs(reference), 3 * hypot(standard_error, reference_standard_error))`.
  Report the means, standard errors and absolute errors; investigate systematic bias instead of relaxing the threshold.
- Same seed/snapshot/sample ordering: exact CPU replay. Combined batch double sums: relative tolerance `1e-12`.

## Implementation / validation

- `irradiance_integrator.hlsli` contains the actual per-sample orchestration, bound through compile-time scene access.
  `IrradianceIntegrator.cpp` validates inputs, calls that sample function, copies optional diagnostics and accumulates double sums.
- `transport_step.hlsli` is also called by all three ordinary NEE terms in the existing GPU `EvaluatePathDirectLighting`.
  The full GPU path loop, MNEE, bindings, guide output and depth semantics retain their ownership and behavior.
- `CpuTransportSceneAccess` supplies uniform emitter selection, rectangle and emissive-triangle sampling/hit PDFs,
  true delta point/spot/directional lights and explicit constant environment. Nonzero source radius/angular radius fail.
- Results are linear HDR irradiance. Receiver albedo is excluded. `LambertReference` is an explicit analytic profile;
  default production requests use `OpaqueGgxSingleSurfaceScatter` and retain the shared opaque GGX BSDF.
- Final Debug build passed in `build-debug-accepted.log`; initial test-only missing `Ailu::String` / dot-cross identifiers were corrected.
- Actual shared-integrator HLSL compilation passed in `irradiance-probe-final.log`.
- 21 production shader variants/consumers compiled successfully in `shader-variants/shader-baseline.json`.
- Shared math and 12k-ray BVH oracle regression passed.
- `LightTransportIrradianceSmoke` passed **55 checks / 0 failures**. Constant pi-L, zero, initial miss/emission partition,
  initially emissive reflection, terminal emission, receiver albedo independence, positive GGX and directional/point delta,
  occlusion, PMF, stale snapshot, invalid input, replay and adjacent batch equivalence passed.
- Eight seeds at 64/256/4096/16384 spp passed with environment NEE both disabled and enabled.
  At 16384 spp, red-channel mean `1.25619230`, analytic `1.25663710`, standard error `0.00075274` (NEE enabled).
- Finite 4x4 rectangle: paired estimator mean `(0.16059747, 0.21618891, 0.19765843)` versus independent direct-area
  reference `(0.16009835, 0.21551702, 0.19704414)` (8 seeds, 1048576 reference samples per seed).
  Red-channel absolute error `0.00049911`, paired SE `0.00027523`, reference SE `0.00002407`.
  The diagnostic run recorded 16384 nonzero NEE samples, 2541 BSDF emitter hits and 2541 paired MIS samples.
  All channels satisfy the pre-registered bound; neither technique is silently discarded.
- Reports: `numeric/irradiance-summary.json`, `irradiance-convergence.csv`, `irradiance-mis-summary.json`,
  `irradiance-mis-paths.csv`. Paths in the latter three are relative to `numeric/`.
- `git diff --check` passed. GPU images/hardware DXR were not run and are not claimed as passed.

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M3_20261126/`.
M3's independent gate is closed. M4 may now be loaded; M5 remains outside this run.
