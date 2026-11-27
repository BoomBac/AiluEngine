# M6 B — Lighting / environment validation checkpoint

## Outcome

**User released with known limitations (D38).** On 2026-11-27 the user explicitly released B and requested M6 C.
LT-L003 native cube, LT-L004 DXR hardware and LT-L005 GPU-generated environment remain Open; the numeric outcome below remains Fail/NotSupported.
Gate A's D35 release and LT-001/LT-L001/LT-L002 remain unchanged. This release is not a C/M7 waiver.

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M6B_20261127_01/`.
This is a new run on GTX 1050 (driver 551.61). Historical RTX5070 evidence is not evidence of supported-DXR execution here.
The recorded Gate A frozen inputs are absent on this machine. `production-inputs/` was prepared from Git
`b1fc386c34d97d5f3a5db327aa6b3ac4a8182526` and current dirty source/resources; it is an accumulated-M6 comparison, not recovered Gate A input.

## Implementation

- Shared finite point/spot, rectangle, triangle and finite-angle sun sample/hit/PDF/MIS math; shared alias table construction and weight estimate.
- Explicit `kGpuUniform`/`kGpuPower` CPU light profiles; reference profile retains its existing delta-light restrictions and constant-sky RNG sequence.
- Owned cube mip-zero/environment CDF snapshot, shared cube/rotation/Jacobian/search math, and production environment wrappers.
- Engine extraction records production seven-point textured-emitter membership. Registered emitter radiance remains constant times texture;
  unregistered surface emission still follows material texture-replacement semantics.
- CPU fixtures, native Compute/DXR numeric harness, native TextureCube/CDF fixtures, real CubeMap/ECS extraction tests and a repeatable runner.
- Fixed HLSL reserved local names (`point`/`triangle`) in the new probe and the Windows `small` macro collision in the extracted alias builder.
  GPU numeric probe is independent of the Engine DLL; no Renderer/Scene lifetime or GPU ABI changes were added by this continuation.

## Validation

All paths below are relative to the evidence root. The restored preregistered thresholds are `abs 2e-5 + rel 2e-4` for standard values,
and `abs 0.002` for native cube samples. The unvalidated draft's looser values were corrected before running the numeric probes.
No failed input, threshold or baseline image was removed or changed to obtain a pass.

| Check | Result | Evidence |
| --- | --- | --- |
| Full Debug build, first attempt | Fail: Engine alias-table header collided with Windows `small` macro; subsequently fixed | `build-debug-01.log` |
| Full Debug build after fixes | Pass; second attempt additionally found a test-only `Color::kBlack` typo, fixed to `Colors::kBlack`; final build and production harness passed | `build-debug-03.log`, `build-production-harness.log` |
| CPU light/environment first run | Pass, 6568 checks; environment NEE mean 0.3499273062 versus analytic 0.35, standard error 0.0003514372 | `lighting-cpu-01/lighting-cpu.json` |
| Expanded CPU fixtures | Pass, 55,752 checks including resolution-64 CDF and finite-sun analytic energy | `lighting-cpu-02/lighting-cpu.json` |
| Real CubeMap / ECS textured emitters | Pass, 80 checks: owned six-face extraction, missing-face transaction, candidate inclusion/exclusion, UV, radiance and sample/hit PDF | `engine-cpu/LightTransportTextureSnapshotSmoke/texture-snapshot.json` |
| Existing Engine scene / Surfel reference extraction | Pass, 2/2; 14 fixed surfels, unchanged legacy reference profile | `engine-cpu.json` |
| Existing CPU math/scene/irradiance/Surfel/path-state/path/material | Pass, 7/7 | `cpu-regressions-01.json` |
| Production Debug shader variants and consumers | Pass, 21/21; compile only | `runtime-shaders/shader-baseline.json` |
| Lighting Compute numeric, first run | Pass, 100 records under the original mixed absolute/relative gate | `lighting-gpu-01/cpu.csv`, `lighting-gpu-01/compute.csv` |
| Native cube, first run | Fail, 12 scalar components in 196 records; max abs 0.005553841, record 153 X | `lighting-gpu-01/cube-cpu.csv`, `lighting-gpu-01/cube-native.csv`, `lighting-gpu-01.log` |
| Native cube/CDF complete report | Fail overall: cube 12 failed scalars, max abs 0.005553841591; colored and black CDF 0 failures, max abs 5.960464478e-8; D3D12 debug errors 0 | `lighting-gpu-02/numeric/lighting-gpu.json` |
| Hardware DXR | NotSupported, tier 0; native lighting run returns 1 because cube failed, not 2 | `lighting-gpu-02/validation.json`, `package/gpu-capabilities.json` |
| Strict package / existing math and path numeric | Pass: actual DXIL cook/strict load, 29 math values, CPU/Compute path/receiver samples with color bleed | `package.log`, `package/gpu-numeric.json`, `package/path-gpu-results.json` |
| Targeted production Compute HDR, room | Pass, variants 0/2/5, 128×72, 16 spp, sample indices 0..15; raw HDR max abs 0; variant 5 albedo/normal guides also identical | `production-room/production-regression.json`, `production-room/comparison-{0,2,5}.json` |
| Targeted production Compute HDR, glass | Pass, variant 5, 128×72, 16 spp, sample indices 0..15; raw HDR and albedo/normal guides identical | `production-glass/production-regression.json`, `production-glass/comparison-5.json` |
| Live visual acceptance | Not Run | Numerical/HDR comparisons are distinct from live acceptance |

## Remaining gaps

1. **Native cube corner numeric mismatch.** Keep the ideal CPU filtering and original `0.002` threshold. The failure is not waived.
   The official [D3D functional specification, §7.18.12](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm#sec-7-18-12)
   permits two missing-corner-tap weighting rules. An offline split-two hypothesis did not explain these observations overall
   (max abs about 0.03949 versus the three-face model's 0.00555); it is not a demonstrated cause or a reason to hard-code a device rule.
2. **Environment source availability.** Filled CPU-backed CubeMap assets can be extracted; latlong/procedural/fallback environments generated
   into RenderTexture cannot. The API does not silently substitute a constant sky, perform GPU readback or claim a CPU sky renderer.
3. **DXR and baseline evidence.** GTX1050 and UHD630 both report tier 0. No historical supported-DXR result or absent Gate A source snapshot
   can satisfy the corresponding B gate on this machine.
4. **Scope of fixtures.** Native cube/CDF tests use explicit 4×4 faces; CPU tests additionally check production CDF resolution 64.
   The numeric raygen does not trace rays or build an AS. The finite-sun fixture checks the three-technique estimator against an analytic Lambert
   integral; toggling `_environment_nee` does not disable the sun's own unified/dedicated NEE techniques.

The expanded finite-sun means are 0.3777955063 and 0.3777718991 versus analytic 0.3777983626;
their respective standard errors are 1.134870482e-5 and 1.410213537e-5. The registered gate is five standard errors plus 0.0005.
The standard Compute probe includes near-singular large PDFs: max absolute difference is 8.3359375, within its predeclared relative gate.
It must not be described as an absolute-only micro-error pass. DXR error values in the native report are unexecuted placeholders when status is NotSupported.
The source checkpoint contains 81 source/test files and hashes in `source-checkpoint.json`; it includes pre-existing A/B dirty changes.
The targeted HDR checks are not the complete variant/scene/DXR matrix, dedicated Car/ShadingNormal acceptance or live visual acceptance.
Final aggregate: `validation-final.json`. All test/capture/build processes started for this checkpoint have ended.

## Reproduction / resume

```powershell
cmake --build --preset build-debug
$bin = 'F:/AiluEngine/artifacts/out/test/bin/x64/debug'
$run = 'F:/AiluEngine/TestArtifacts/<new-task-directory>'
& "$bin/LightTransportLightingSmoke.exe" "$run/lighting-cpu"
& "$bin/LightTransportTextureSnapshotSmoke.exe" "$run/texture-snapshot"
& Test/RunLightTransportLighting.ps1 -Executable "$bin/LightTransportLightingGpuSmoke.exe" -OutputDirectory "$run/lighting-gpu"
```

The runner returns 1 for any numeric failure, 2 only when all executed numeric checks passed but DXR is unsupported, and 0 for all lanes passing.
Read README, progress, M6 overview, B plan and this checkpoint before continuing. Resolve B's failing/unsupported gates and source capability
boundary before entering C; a user release must be explicit and must preserve the failed and Not Run results.
