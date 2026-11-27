# M6 C — BSDF / coverage / medium checkpoint

## Outcome

2026-11-27 release addendum: user decision D42 releases Gate C with the remaining gaps recorded as LT-L004/LT-L006/LT-L007.
D43 explicitly excludes advanced glass/MNEE CPU support. M7 may proceed under its revised scope; raw results below remain historical observations.
The following unaccepted-state description records the checkpoint before that release, not the current progression gate.

At the pre-release checkpoint, implementation and available CPU/Compute/targeted HDR gates were complete; **C was unaccepted and M7 had not started**.
Supported-DXR, mirrored-instance parity and full scene/variant/live acceptance remain independent gaps. D38 released B only;
LT-001 and LT-L001–006 remain Open, and LT-L006 was not released by D38.

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M6C_20261127_01/`.
The frozen production baseline is the verified Gate B current source/resources, copied after checking all 81 B source hashes with zero drift.
This run does not substitute Git b1fc for the dirty B checkpoint. `production-inputs/inputs.json` records the actual before/after shader hashes.

## Changes

- `path_bsdf.hlsli` is the common C++/HLSL source for rough/smooth dielectric, Fresnel/TIR/refraction, mixture/PDF, sampled half-vector reuse,
  delta eta-squared weight, medium absorption, geometric offset and shading-normal fallback. GPU wrappers preserve entry points and RNG draw order.
- `kStandardSurface` is an explicit paired scene/integrator profile. Older profiles keep their opaque restrictions and reference behavior.
  Standard material evaluation uses restored UVs and is carried on the CPU transport hit; no second trace/material evaluation is needed by the path adapter.
- Engine extraction matches production reflected getters for IOR/transmission and attenuation. Base alpha controls stochastic coverage only for alpha blend;
  alpha test remains opaque to the path tracer. Default Surfel UI/reference selection is unchanged.
- CPU path uses incident-side geometric normals, the existing shading-normal fallback, production offsets and minimum ray interval 0.001.
  Coverage null events retain depth/MIS/medium. Glass reflection retains medium; front/back transmission enters/exits the existing single current medium.
- StandardSurface high-level SingleBounceIndirect uses the canonical loop and one real scatter. The legacy low-level M3 entry rejects advanced snapshots explicitly.
- Native test host adds an explicit ShadingNormal fixture flag; room and glass defaults remain unchanged. No material asset schema, GPU layout or MNEE migration.

## Validation

Standard numeric gate: `abs 2e-5 + rel 2e-4`; integer RNG/scatter diagnostics must match exactly. Original production HDR comparator thresholds are unchanged.
Paths below are relative to the evidence root.

| Check | Result | Evidence |
| --- | --- | --- |
| Full Debug build | Pass after C++ compatibility/namespace fixes, test-only namespace corrections and mirrored-input rejection | `build-debug-05.log` |
| Production harness with explicit normal fixture | Pass | `build-production-shading-normal.log` |
| CPU dielectric/path oracles | Pass, 49 checks: independent Fresnel/Snell/Beer, sampled BSDF/PDF, TIR, actual glass enter/exit, eta cancellation, coverage endpoints/null-depth | `dielectric-cpu-02/dielectric-cpu.json` |
| Actual Engine StandardSurface extraction | Pass, 13 checks: reflected getters, scalar/texture values, opacity, ownership/revision, evaluated hit and explicit mirrored-source rejection | `standard-scene-03/standard-surface-scene.json` |
| Shared BSDF Compute | Pass, 24 records; max abs 4.577636719e-5 under the mixed gate; D3D12 debug errors 0 | `dielectric-gpu-01/numeric/dielectric-gpu.json` |
| Advanced CPU/Compute path composition | Pass, 4 scenarios ×64 samples; 2304 radiance components, max abs 1.192092896e-7; RNG and scatter counts exact | `standard-path-01/standard-path-compute.json` |
| Legacy CPU regressions | Pass, 8/8 including B lighting/environment (55,752 checks) | `cpu-regressions.json` |
| Legacy Engine scene/texture/Surfel regressions | Pass, 3/3 including 80 texture/cube checks and 14 fixed surfels | `engine-regressions.json` |
| Final production shader/consumer compilation | Pass, 21/21 | `runtime-shaders-final/shader-baseline.json` |
| Strict package and old Compute math/path | Pass, actual cook/strict load, 29 math values and 896 fixed path/receiver samples | `package.log`, `package/gpu-numeric.json`, `package/path-gpu-results.json` |
| Frozen-B production Compute HDR/guides | Pass, all five cases: room 0/7, glass 0/5, authored normal 4, 128×72, 16 spp, sample indices 0..15; HDR and available guides identical | `production-runs.json`, `production-{room,glass,shading-normal}/` |
| DXR | NotSupported on GTX1050, tier 0; numeric runner exit 2, not a successful three-backend run | `dielectric-gpu-01/validation.json` |
| Full original acceptance / live visual review | Not Run | Controlled fixture/HDR checks do not replace the original Editor/Blender scenes or live acceptance |

The advanced Compute path adapter intersects test-only procedural planes; its CPU oracle uses actual CpuTraceScene triangle BVH queries.
Both consume the canonical path loop and BSDF. This verifies algorithm/adapter composition, not production GPU BVH or supported hardware AS traversal.

The deterministic glass-exit sample is chosen from a fixed PCG sequence using an independent normal-incidence Fresnel oracle before integration.
Its observed radiance is `[0.8187432885, 0.3351702690, 0.1372091919]`, versus analytic
`[0.8187432460, 0.3351702514, 0.1372091898]` after the declared geometric offset; exiting eta weights cancel and only the interior segment absorbs.
Coverage uses 8 seeds ×1024 samples, expected visible red 0.5, observed 0.5102539062, standard error 0.005603849824;
the preregistered gate is five standard errors plus 0.005. Zero/full opacity endpoints are deterministic fixtures.

## Discoveries and corrections

- First C++ build caught an unclosed private namespace and HLSL scalar-to-vector implicit conversions. Fixed without changing the math or limits.
- The first smooth-delta CPU test accidentally used its earlier oblique vector with a normal-incidence expected direction. Corrected the input;
  the separate Snell/Fresnel oblique oracle remains, and thresholds were not changed. Original failing logs remain preserved.
- Fake Engine shader property lists alone do not make `Material::GetFloat` work; it reads the reflected cbuffer binding layout.
  The actual Engine fixture now builds that layout. CPU standard transmission extraction was corrected to match the production getter.
- Alpha-test queue is not a cutoff operation in this GPU path. Nonzero anisotropy remains an explicit Engine extraction restriction;
  the shared model is the existing isotropic BSDF. No anisotropic or transparent-shadow behavior was invented.
- Final source/math review found negative-determinant GPU instances classify facing from world winding while recovering normals without determinant sign.
  StandardSurface extraction now rejects that unvalidated source convention explicitly ([LT-L006](known-limitations.md)); the legacy mirrored snapshot path remains intact.
  The last change is CPU extraction/its boundary test only. It does not change the shader, renderer or native host used by the five HDR comparisons.

## Remaining gates / resume

No supported DXR execution is available here; mirrored-instance source-normal parity, the complete original scene/variant matrix and live visual acceptance have not passed.
Preserve NotSupported/Not Run and all earlier B failures. Do not start M7 without completing or explicitly releasing C's gates.
Resume from README, progress, M6 overview, C plan and this checkpoint; use fresh F-drive output subdirectories.
`validation-final.json` is the aggregate; `source-checkpoint.json` contains 93 source/test files. No background validation process remains to resume.

```powershell
cmake --build --preset build-debug
$bin = 'F:/AiluEngine/artifacts/out/test/bin/x64/debug'
$out = 'F:/AiluEngine/TestArtifacts/<fresh-C-run>'
& "$bin/LightTransportDielectricSmoke.exe" "$out/cpu"
& "$bin/LightTransportStandardSurfaceSceneSmoke.exe" "$out/engine"
& Test/RunLightTransportDielectric.ps1 -Executable "$bin/LightTransportDielectricGpuSmoke.exe" -OutputDirectory "$out/gpu"
& Engine/Ext/Packages/dxc/bin/x64/dxc.exe Test/LightTransportStandardPathProbe.hlsl -T cs_6_3 -E Main -D SHADER_DXC=1 `
    -I Engine/Res/Shaders -Zi -Zss -Od -Qembed_debug -Fo "$out/standard-path.dxil"
& "$bin/LightTransportStandardPathGpuSmoke.exe" "$out/path" "$out/standard-path.dxil"
```
