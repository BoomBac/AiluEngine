# M5 results — unified path integrator

Status: **User released with known defect** on2026-11-26 (D32); [LT-001](known-defects.md) remains Open.
The measurements below retain their original Pass/Fail/Not Run state; release does not establish full production parity.
The supported-DXR continuation and its latest source/evidence scope are detailed in [m5-dxr-results.md](m5-dxr-results.md).
M0–M4's waiver is not extended; M5 has its own explicit user release. M6 may subsequently start; M6/M7 have not started.
Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M5_20261126/`.

## Baseline and validation policy

- Preserve all existing dirty M0–M4 changes. The original production shader source is frozen in `baseline-shaders/`;
  initial tracked diff and status are saved in `initial-tracked.patch` and `initial-status.txt`.
- Pre-migration CPU math, scene/BVH and Surfel reference tests passed (`baseline-cpu.json`).
- Deterministic CPU/GPU comparisons use `2e-5 + 2e-4 * abs(reference)` absolute error; integers/RNG must match exactly.
- Statistical comparisons retain the M3 bound and eight registered seeds in `m5-unified-integrator.md`.
- `LightTransportPathStateSmoke` tests sequencing with independent scene callbacks: terminal emission/depth,
  rejected coverage, retained MIS, guide values, terminal absorption, invalid bounce lighting and roulette.
- `LightTransportPathRegression.ps1` compares optimized stripped DXIL for the 16 production variants.
  Binary equality, shader compilation, compute readback, images and supported DXR are separate evidence levels.

## Current implementation and results

The portable loop is now used by CPU PathIntegrator and the production GPU TracePath wrapper. GPU bindings,
traversal, direct-light/advanced BSDF access, safe absorption and MNEE remain compile-time adapters. The old loop
has been removed. Guide capture is compiled only when requested; the existing output averaging wrapper remains.

| Check | Result | Evidence |
| --- | --- | --- |
| Shared state sequencing | Pass, 16 checks | `path-state-final.log` |
| CPU path/receiver integration | Pass, 302 checks / 0 failures | `path-cpu-final.log`, `cpu-final/light-transport-cpu-validation.json` |
| M1–M4 CPU regressions | Pass, 6 executables | `cpu-regressions.json`; M3: 55 checks, M4 pure fill: 26 checks |
| Denoiser host / RenderGraph contract | Pass, not visual acceptance | `denoiser-smoke.log` |
| Full Debug build | Pass | `build-final-guard-cleanup.log`; explicit native capture target: `build-validated-final.log` |
| Production shaders | Pass, 21/21 current-source variants/consumers | `production-shaders-final/shader-baseline.json` |
| Strict package cook/load | Pass, math and path kernels | `probe-cook-miss-fix.log`, `probe-miss-fix/` |
| Software GPU numerical execution | Pass, 128 path + 768 receiver samples; math 29 values | `gpu-path-final.log`, `gpu-math-final.log`, `numeric-final/` |
| Production Compute/BVH ordinary HDR/guides | Pass, all 8 variants, 16 spp | `production-images-run2/production-regression.json`, `comparison-0..7.json` |
| Production Compute/BVH glass/area light/grazing-normal HDR/guides | Pass, all 8 variants, 16 spp | `production-glass-run1/production-regression.json`, `comparison-0..7.json` |
| Compute PSO cache smoke | Pass, disabled/cold store/warm hit | `pso-final/`; actual input is shared-path numerical artifact, not production PrimaryRay |
| Supported DXR numerical/image execution | Original run: Not Run, tier 0. Continuation: fixed-point numeric passed on RTX5070; production images in progress | See DXR continuation below; separate historical environment from current evidence |
| Actual OIDN GPU denoising | Not Run, backend unavailable in this build | Actual guide textures and host/fallback contract passed separately |

CPU numerical results, eight fixed seeds:

- Constant-environment direct NEE red mean `0.786358296871`, analytic `0.785398185253`, SE `0.00106621437237`.
- Offset-receiver finite rectangle MIS red mean `0.436782129109`, independent 512x512 double area integral
  `0.437018729227`, SE `0.00023345064724`, absolute error `0.000236600118212`.
- Full one-scatter indirect minus M3 red mean `-0.000426758080721`, SE `0.00259804590941`; consistent with zero.
- Delta point, blocked visibility, zero/one/two real-surface scatter budgets, exact M3 delegation, replay and invalid inputs passed.

The initial CPU test failures were incorrect path-result field selection after separating radiance/irradiance units,
and an occluder fixture with its point light in front of the blocker. Both were fixed before the final passing run.
Source review additionally fixed the finite-emitter MIS origin after a synthetic receiver, preserved the production
opaque auxiliary RNG draw, and skipped empty light sampling in the new path adapter. The M3 sampling sequence is unchanged.

Software GPU dispatch/readback on GTX 1050 passed the pre-registered deterministic threshold without widening it.
The test uploads one four-triangle array and builds the independent CPU BVH oracle from those same packed values.
Camera PathRadiance covers Lambert and opaque GGX at 64 samples each; both have nonzero samples and 34 two-scatter samples.
Direct/Full/SingleBounceIndirect each cover four receiver points (interior, near edge, occluded, outside) at 64 samples.
Maximum path error was `1.19209e-7`; maximum receiver error was `4.76837e-7`. Integer RNG states match for the shared path modes;
M3 additionally compares initial/terminal hit classes, source triangle IDs, front face, distance and barycentrics.
Final measured dispatch-and-fence wall time was `2.1349 ms`; it is not a production frame-time measurement.
The GPU numerical harness uses O(N) triangle traversal, not the production GPU BVH; production traversal/image evidence
is recorded below. Initial numerical failure was a test-adapter miss sentinel interpreted as a surface;
the corrected sentinel is covered by all nonzero escaping paths. Raw readback is retained as `path-gpu-readback.bin`.
Current device enumeration reconfirms DXR tier 0 for GTX 1050, UHD 630 and the software adapter.

The exploratory optimized-DXIL comparison produced 16 nonidentical binaries. It exposed RR expression/branch differences
and an MNEE receiver-PDF mapping issue that were corrected in source. Its run overlapped incremental source fixes and is
kept as investigation evidence, not final byte-identity or image-regression acceptance (`dxil-regression/`).

## Native production image regression

`LightTransportProductionGpuAcceptance` creates a hidden native Application using the production RenderPipeline,
RayTraceGI Compute entry, Scene extraction, light tables and software GPU BVH. It does not launch or modify the user's Editor.
`production-inputs/baseline` uses the frozen pre-M5 HLSL; `production-inputs/current` contains the migrated HLSL.
Both use identical executable/Engine DLL within each before/after pair and isolated project/resource roots.
Core source hashes are in `production-inputs/inputs.json`; each run records its executable hash.

Fixed input: 128x72, camera `(0,0,-4)`, FOV 54 degrees, near/far `0.1/100`, main camera, AA None,
postprocess off, time 0, delta time 1/60, native `kMaxPathDepth=3`, RIS/resampling off, environment NEE on.
After at least three successful dispatches, temporal reset restarts actual shader sample indices at 0.
All 16 consecutive dispatches assert and record indices/seeds `0..15`, engine frames and dispatch counts.
After-render RenderGraph copy passes capture `RayTraceGI_PathTraceRaw`, and final first-hit albedo/normal when enabled.
Native DDS manifests are matched to seeded dispatch records; no tonemapped image enters numerical acceptance.

Variant bits: bit0 MNEE, bit1 power light PMF, bit2 OIDN guides. All eight combinations run without disabling
an existing transport feature to hide differences. Every baseline/current HDR scalar and guide RGBA scalar is identical:
maximum absolute error `0`, NRMSE `0`, P99 normalized error `0`, and no nonfinite output.
The comparator retains fixed tolerance `2e-5 + 2e-4 * abs(reference)` AND M0 HDR limits
`NRMSE <= 0.005` (reference RMS floor 0.01), `P99(abs(delta)/(0.01+abs(reference))) <= 0.02`.
It rejects black/vacuous output and validates guide coverage and signed mean-normal length without renormalizing the mean.
Negative controls reject altered energy, NaN and black data (`comparator-negative-controls.json`).

- Ordinary scene: red side wall, white floor/back, finite emissive panel, point light and environment.
  Variant0 raw reference RMS `0.2203620922859432`, 114517 nonblack RGB scalar samples.
- Glass scene adds a smooth IOR1.5 two-interface slab, two-sided analytic rectangle and a card with grazing shading normals.
  Variant0 RMS `0.2324226594355821`, 117150 nonblack RGB scalar samples.
- Feature observations confirm non-vacuous branch coverage: glass MNEE on/off changes raw output with max delta
  `2.6908526418036276` and RMSE `0.013407068519712876`; power PMF also changes samples in both scenes.
  Guide enable leaves raw radiance unchanged. These on/off differences are observations, not before/after error thresholds.
- All guide-enabled combinations (4..7 in both scenes) pass actual albedo/normal/coverage capture and comparison.
  This is not OIDN CUDA/other backend denoising or human live-Editor visual acceptance.

The first harness attempt selected Deferred and a SceneCamera/gizmo path in a base Application, causing a null-shader
assertion. The fixture now explicitly selects PathTracing and a main camera; no RHI assertion was suppressed.
The failed attempt remains in `production-images-run1/`. Shutdown logs also retain pre-existing reflection-type static
allocation warnings; this task does not claim leak-free shutdown or perform a memory subsystem change.

Final cleanup removed duplicate preprocessor guards only. All 16 Compute/DXR variants produce identical normalized
preprocessed code to the captured current version (`guard-cleanup-equivalence/equivalence.json`), so the image evidence
applies to the final code. Full Debug build and CPU 302/16 checks were repeated after cleanup.

## Capability matrix and limits

| Capability | CPU | Software Compute | DXR |
| --- | --- | --- | --- |
| Shared basic loop | Compiled/executed | Compiled/executed | Fixed-point compiled/executed on RTX5070 |
| Path radiance | Lambert and opaque GGX numeric checks | Same packed geometry/profile/sample checks | Same 128 samples passed CPU/Compute comparisons |
| Direct/Single/Full receiver irradiance | Executed, analytic/statistical checks | Four points x64 samples x3 modes, Lambert/constant environment | Same 768 samples passed CPU/Compute comparisons |
| Existing advanced GPU material/MNEE behavior | Explicitly outside CPU profile | Native production ordinary/glass before/after passed | Compiled, unverified execution |
| Production raw/first-hit guides | No CPU pixel output | Captured and compared | Unverified |
| Actual OIDN denoising | Not applicable | Host/fallback contract only | Unverified |

CPU material restrictions remain explicit; uniform CPU emitter selection and constant environment are not GPU power/CDF parity.
The numeric GPU probe uses O(N) triangle traversal; the independent production captures exercise the actual GPU BVH.
The four receiver locations are interior, near edge, occluded and outside; the production room separately covers color bleed.
The PSO test's legacy JSON label is hardcoded to `PrimaryRay`; `validation-final.json` records the actual numerical artifact
path/hash and this limitation. Cold cache stores once, warm cache hits once; the timings are not production performance claims.

## Reproduction and resume

All outputs below are task-relative under the evidence root. Use fresh directories; do not overwrite frozen evidence.

```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target LightTransportProductionGpuAcceptance
Test/LightTransportShaderBaseline.ps1 -OutputDirectory <fresh-F-directory> -IncludeConsumers
LightTransportCompileProbe.exe <fresh-probe-directory>
LightTransportMathGpuSmoke.exe <probe-directory>
LightTransportPathGpuSmoke.exe <probe-directory>
LightTransportPathStateSmoke.exe
LightTransportPathSmoke.exe <fresh-cpu-directory>
Test/RunLightTransportProductionRegression.ps1 -Executable <test-bin>/LightTransportProductionGpuAcceptance.exe `
  -InputsRoot <evidence-root>/production-inputs -OutputDirectory <fresh-F-directory> -Samples 16 -TimeoutSeconds 600
# Repeat in a second fresh directory with -Glass.
```

The existing inputs are sufficient to reproduce the captured old/current pair. To test a later implementation,
create another current resource root with its matching ShaderInterop headers and a fresh project/cache; retain the original baseline.
`validation-final.json` aggregates the final image/numeric/PSO scope and exact evidence paths.
For current resume instructions follow README/progress: D32 explicitly releases M5 with LT-001 retained and permits M6.

## DXR lane continuation (2026-11-26)

`LightTransportPathGpuSmoke <probe-directory> --dxr` now contains a native DXR lane. The same
`LightTransportPathProbe.hlsl` selects either software triangle traversal or `TraceRay` at compile time;
the path/irradiance algorithms, packed triangles, receivers, seeds, depth and output records are shared.
The standalone host creates a BLAS with source-order vertices, identity TLAS, global root signature,
raygen/miss/closest-hit state object and aligned shader table, then reads output after a queue fence.
AS results, scratch, vertex/instance uploads, pipeline and shader table remain owned by the context through completion.
The front-face value follows the portable world-winding convention. This is a test fixture, not the production DXR scene adapter.

Both GPU lanes validate against the CPU BVH/integration oracle. If DXR runs, a further per-record comparison checks
the registered float tolerance and exact integers/RNG, and writes `path-three-backend-results.json` only after passing.
Comparator controls separately reject changed radiance, changed RNG and NaN; controls do not establish DXR execution.
With no supported adapter, Compute/CPU still run, `path-dxr-results.json` explicitly says unsupported/not run,
and the executable and runner return **2**, distinct from success (0) and failure (1).

`Test/RunLightTransportPathDxr.ps1` compiles the DXR library and runs both lanes in a fresh F-drive directory.
It records command arguments, executable/package/DXIL/source hashes and exit status in `validation.json`.
Supply a freshly cooked Compute probe so both lanes correspond to the current shared source:

```powershell
LightTransportCompileProbe.exe <fresh-probe-directory>
Test/RunLightTransportPathDxr.ps1 -Executable <test-bin>/LightTransportPathGpuSmoke.exe `
  -ProbeDirectory <fresh-probe-directory> -OutputDirectory <fresh-F-directory>
```

Evidence availability: the earlier `LightTransport_M5_20261126/` directory recorded above was absent on this
continuation's filesystem. Those entries remain historical reports; this run cannot inspect their frozen shaders,
raw readbacks or images. New evidence belongs to `F:/AiluEngine/TestArtifacts/LightTransport_M5_Dxr_20261126_01/`.
Do not claim the old production image comparisons were rerun or reconstruct a pre-M5 baseline from current shaders.

DXC Debug validation initially rejected an `undef` in the expanded fixture loops. Using `[loop]` for the fixture's
profile/receiver loops preserves its formulas and sample order and passes both Debug and optimized DXR compilation.
Debug execution also differed after inlining the scatter adapter across `TraceRay`; preserving that adapter's
`[noinline]` boundary passed the original tolerance. The shared production loop was not changed to work around the fixture issue.
The diagnostic unvalidated DXIL is retained only as investigation evidence; acceptance compilation keeps validation enabled.

Current device enumeration reports RTX5070 (tier value12), AMD integrated graphics (11), and the software adapter (11).
`numeric-final/` passed 896 samples on RTX5070 using the Debug shader, exact integer/RNG comparison and the registered
float bounds; Compute/DXR maximum absolute error was `2.38419e-7`. Six CPU regressions passed again, including
9204 scene checks, 302 path checks, 16 state checks, 55 M3 checks and 26 M4 fill checks.
The non-neutral color-bleed extension is being validated separately after this initial fixed-point pass.

The color-bleed extension subsequently passed in `numeric-color/` and, after separating direction sampling from
full BSDF evaluation, in `numeric-direction/`. The material is `(0.7,0.15,0.05)`, environment `(0.25,0.5,1)`;
the unit receiver's single-bounce red component must exceed green and blue. Both GPU lanes pass the same 896 CPU samples,
exact RNG/hit records and fixed float bound; maximum Compute/DXR error stays `2.38419e-7`.
`build-final-math.log`, `cpu-regressions-direction.json` and `production-shaders-direction/shader-baseline.json`
record the full build, repeated six CPU regressions and 21 shader/consumer compilations for that implementation.

Production baseline recovery uses `Test/PrepareLightTransportProductionInputs.ps1` with the explicit pre-plan commit
`a1755bf8a63ee8af6bc62396a028971586c1a458`. This is a new before/after against Git-archived shaders, not the missing
pre-M5 frozen copy. Both sides use matching current native host/resources and fresh project caches; `production-inputs/inputs.json`
records source hashes. The native host/runner now support `--dxr`/`-Dxr` and verify the requested backend in graph snapshots.
The comparator rejects mismatched backend reports. Subsequent runners copy binaries and own per-case project/source caches.

### Production DXR regression investigation

`production-dxr-smoke/` completed both original Git baseline and current native DXR captures, variant0, 16 spp.
The actual backend and contiguous seed range passed, but raw HDR comparison **failed**: 621/442368 RGB scalars
exceeded tolerance, maximum absolute error `3.516465425491333`, NRMSE `0.10668973531297259`.
The P99 normalized error was small, but the registered per-value and NRMSE gates both fail; no thresholds were relaxed.
`difference-locations.json` shows sparse zero/nonzero switches, including directly visible emitter pixels.
`comparison-preview.png` is a display transform for investigation, never an acceptance input.

Isolation controls retain their own frozen source hashes:

- `production-dxr-old-loop-r2/`: current shared math plus the Git original loop reproduces the same 621-scalar failure
  against the original full Git shader tree. Comparing that control to the shared loop **passes**, max_abs `1.0430813e-7`,
  zero exceeded values (`old-loop-vs-shared-loop.json`). The failure predates the loop migration and remains a current blocker.
- `production-dxr-noinline-r2/`: retaining the production scatter call boundary still fails (393 scalars); this speculative
  production annotation was removed. It is distinct from the proven numerical-probe boundary workaround.
- `production-dxr-direction/`: removing unnecessary full BSDF evaluation from the GPU direction sampler still fails
  (345 scalars), while CPU and fixed-point DXR/Compute remain passing. This historical failure was subsequently repaired;
  see `m5-dxr-results.md` for the later operation-form repair and the separate remaining MNEE regression.
- The first two isolated-binary attempts (`production-dxr-noinline/`, `production-dxr-old-loop/`) failed before Application:
  fixture inputs made its required-empty output directory nonempty. Only this task's two processes were stopped;
  the runner now keeps inputs in a separate `fixtures/` directory. These are harness failures, not rendered evidence.

A numeric-target build attempted during the initial non-isolated capture failed in Engine's post-build DLL copy due
to the running test process. `build-numeric-color-final.log` passed after it exited; later runners use isolated binary copies.
No active Editor or user scene was modified. The HDR regression remains Open as LT-001; D32 subsequently released M5.

Current continuation supersedes the above historical pending list: hardware fixed-point/color tests and independent actual
OIDN CUDA execution have passed. Production DXR MNEE still fails. Remaining controls, exact scope, evidence and resume steps
are in [m5-dxr-results.md](m5-dxr-results.md) and `progress.md`; D32 permits subsequent M6, which has not started.
The historical waiver is not extended and the defect is not marked fixed.
