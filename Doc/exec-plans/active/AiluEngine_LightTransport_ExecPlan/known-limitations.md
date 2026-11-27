# Known limitations — Light Transport

These are explicit capability limits, not passing numerical parity results. Gate A/B/C were released by D35/D38/D42 on 2026-11-27.
User decision D43 excludes advanced glass/MNEE CPU support from M7; basic StandardSurface reference support is retained.

## LT-L001 — Native anisotropic SampleLevel parity

- Status: Open / known limitation; non-blocking for progression from M6 A to B by user decision D35.
- Observed: RTX 5070 fractional-LOD samples with max anisotropy 2/4/16 differ from the CPU ideal trilinear reference.
  Max anisotropy one agrees after normalization to trilinear. Exact driver/hardware/configuration cause is not yet established.
- CPU boundary: requests with native anisotropy greater than one fail explicitly. No silent trilinear substitution or device-specific value table.
- Evidence: `F:/AiluEngine/TestArtifacts/LightTransport_M6_20261126_01/material-gpu-01/02/03/` and `m6-a-results.md`.
- Closure: establish the sampling contract with independent/cross-adapter controls, implement the declared CPU profile and rerun the preserved cases.
  Existing numerical thresholds and failed/unsupported results remain unchanged unless a separate explicit decision is recorded.

## LT-L002 — Arbitrary sRGB border filtering precision

- Status: Open / known limitation; non-blocking for progression from M6 A to B by user decision D35.
- Observed: non-endpoint linear border colors on sRGB resources are snapped to hardware format/filter precision and can exceed the fixed 0.002 tolerance.
  CPU currently retains the supplied float value. Exact zero/one border components pass with ordinary filters.
- CPU boundary: sRGB border addressing accepts only zero/one components; other colors fail explicitly. No hard-coded RTX 5070 quantization table.
- Evidence: the same preserved sampler runs, including the arbitrary-border and endpoint controls.
- Closure: define and verify the format-dependent precision contract, implement supported behavior and rerun the original border cases.

## LT-L003 — Native cube corner sampling precision

- Status: Open / known limitation; non-blocking for progression from M6 B to C by explicit user decision D38.
- Observed: GTX1050 native TextureCube samples have 12 failed scalar components in 196 records at the original absolute tolerance 0.002;
  max abs 0.005553841591. Compute shared math and colored/black CDF checks passed. Root cause remains undetermined.
- CPU boundary: snapshot sampling retains its ideal three-face reference corner average. It is an explicit numerical reference API;
  native corner precision parity is not claimed. No device-specific lookup, relaxed threshold or silent substitute was introduced.
- Evidence: `F:/AiluEngine/TestArtifacts/LightTransport_M6B_20261127_01/lighting-gpu-01/`, `lighting-gpu-02/`, [B results](m6-b-results.md).
- Closure: establish native filtering/precision behavior with independent controls and rerun the preserved cases at the original threshold.

## LT-L004 — Unsupported DXR hardware on the current machine

- Status: Open / validation limitation; progression from B and C released by D38/D42. M7 must report actual hardware coverage separately.
- Observed: GTX1050 and UHD630 report RaytracingTier 0. Historical RTX5070 runs do not prove current B or C execution.
- Boundary: actual supported AS/TraceRay/DispatchRays checks remain NotSupported/Not Run here. Shader compilation and Compute execution are separate evidence.
- Evidence: Gate B `package/gpu-capabilities.json` and `lighting-gpu-02/numeric/lighting-gpu.json`.
- Closure: execute the relevant preserved lanes on supported hardware; do not relabel capability detection as a pass.

## LT-L005 — GPU-generated environment lacks CPU snapshot backing

- Status: **Closed for generated-environment CPU snapshot support**, implemented/validated under D45/D46 on 2026-11-27; original B restriction/release remains historical.
- Previous boundary: latlong/procedural/fallback RenderTexture outputs had no CPU backing and the adapter accepted only filled asset CubeMaps.
- Current support: explicit owner/main-thread extraction from the actual generated cube or published EnvironmentRuntimeData, after producer submission;
  synchronized GPU readback into owned linear faces/CDF, runtime rotation/intensity applied once. Defined black Engine fallback is supported.
- Device boundary: extraction of generated resources needs a live GPU; completed snapshots and the original CPU-backed asset path do not.
  No GPU-free procedural sky generator, per-frame readback/cache or silent constant-sky replacement is implied.
- Validation: complete Debug and explicit RhiValidation target, 108 CPU texture/scene/boundary checks, 55,752 lighting checks, 103 real GPU checks,
  production latlong/procedural/fallback, independent face/padding oracle, transactional failure and post-readback graph reuse passed; D3D validation errors 0.
- Evidence: [LT-L005 results](l005-results.md), `F:/AiluEngine/TestArtifacts/LightTransport_L005_20261127_01/`; original [B results](m6-b-results.md) unchanged.
- Independent limits: LT-L003 native cube precision and LT-L004/LT-L007 hardware/full-scene/visual coverage remain open.

## LT-L006 — Mirrored Engine-instance path-normal convention

- Status: Open / Gate C profile limitation; non-blocking for progression to M7 by explicit user decision D42, not a passing mirrored-instance parity result.
- Source evidence: software query and DXR payload front-face classification use the world triangle cross; GPU surface recovery transforms local
  geometric/shading normals with inverse transpose without determinant sign, then flips by that front-face bit. Negative determinant can therefore
  make the flag and recovered normals disagree. CPU world snapshots use world winding and do not retain the original local-normal transform convention.
- CPU boundary: only the new `kStandardSurface` Engine extraction explicitly rejects negative-determinant instances. Older reference profiles keep
  their established mirrored-world behavior. Manually supplied world-space triangle snapshots retain their explicit input winding contract.
- Evidence: `ray_query_software.hlsli::TraceClosest`, production DXR payload/surface recovery, `CpuTraceSceneAdapter`, and C's
  `standard-scene-03/` expected-rejection fixture. This is source/math evidence, not a measured mirrored production HDR regression.
- Closure: retain/validate the required source-normal convention in the snapshot adapter, or correct the GPU convention in a separately validated
  rendering change; then remove the rejection only after mirrored glass/front-back/medium and native GPU tests pass.

## LT-L007 — Incomplete production scene / variant / live acceptance

- Status: Open / validation limitation; remaining C gates released for progression to M7 by D42.
- Observed: five controlled frozen-B Compute HDR/guide cases passed; the full original Car/Glass/ShadingNormal Editor/Blender matrix,
  supported-DXR C execution and live visual review were not completed. The type refactor reran compilation and numeric tests, not HDR captures.
- Boundary: controlled fixtures, source audits, package loads and shader compilation are separate evidence from full-scene or visual acceptance.
- Evidence: [C results](m6-c-results.md), `LightTransport_M6C_20261127_01/` and `LightTransport_TypeMapping_20261127_01/`.
- Closure: run and review the preserved full matrix on the required environment; historical Not Run/NotSupported remain unchanged.

## LT-L008 — Advanced glass / MNEE intentionally unsupported on CPU

- Status: Explicit CPU scope exclusion by user decision D43, not an implementation defect or a promised follow-up.
- Boundary: CPU does not implement the GPU manifold solver, MNEE seed paths/caustic estimator or MNEE MIS hooks. CPU settings expose no MNEE switch.
  Existing basic rough/smooth dielectric, stochastic coverage and the single current-medium reference profile are retained as opt-in APIs.
  Nested medium stacks and colored transparent shadows are also absent; no new advanced CPU glass support is required by this plan.
- GPU boundary: existing Compute/DXR MNEE algorithms, shader keywords, resource bindings and hooks stay intact. LT-001 remains an open GPU defect.
- Evidence: `path_tracer_manifold.hlsli`, MNEE hooks in `path_tracer_core.hlsli`, CPU `PathIntegrator.cpp` and [M7 scope](m7-advanced-and-final.md).
- Revisit only under a new explicit request; no CPU MNEE solver/parity acceptance requirement remains in the revised M7 scope.

D42 releases C for progression; it does not close LT-001, repair these limits or turn historical failures into Pass.
M7 reports its own scoped audit and validation status separately; full three-backend advanced-material parity is not claimed.
