# M5 continuation — supported DXR and OIDN evidence

Current global status is maintained in `progress.md`. This supplement records the 2026-11-26 RTX5070 continuation;
the original M5 CPU/Compute report remains in `m5-results.md`. On2026-11-26 the user explicitly released M5 with
known defect [LT-001](known-defects.md) (D32). The production regression remains Open; failed/not-run tests stay unchanged.
This release allows subsequent M6 work and does not claim complete test acceptance. M6 has not started.

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M5_Dxr_20261126_01/`.

## Environment and baseline

- Current enumeration: RTX5070, driver `32.0.16.1742`, reported DXR tier value12; AMD integrated graphics reports11.
  The earlier GTX1050/tier0 blocker does not describe this machine.
- The old `LightTransport_M5_20261126/` evidence directory was absent. Its results remain historical reports;
  this continuation cannot inspect its frozen shaders or reproduce its exact pre-M5 resource snapshot.
- `PrepareLightTransportProductionInputs.ps1` archives shaders and interop headers from the explicit pre-plan commit
  `a1755bf8a63ee8af6bc62396a028971586c1a458` and freezes current sources. This new comparison covers the mathematical
  migration as well as the M5 loop; it is not presented as recovery of the missing frozen copy.
- Both sides use the same native host/DLL set and generated scene, camera, resolution, actual seeds0..15 and16spp.
  Source hashes are in each `production-inputs*/inputs.json`. Runs own their binary, source and project/cache copies.

## Fixed-point DXR lane

`LightTransportPathGpuSmoke <fresh-probe-directory> --dxr` runs Compute/CPU first, then selects supported hardware
and creates a source-order triangle BLAS, identity TLAS, raygen/miss/closest-hit state object, aligned shader table,
DispatchRays and fenced readback. The context owns AS/scratch/vertices/instances/pipeline/table through completion.
The same HLSL file selects traversal at compile time; the shared algorithms, RNG, packed inputs and outputs remain common.
An additional per-record Compute/DXR comparator checks float tolerances and exact integer/RNG fields.

The four receiver points cover interior, near edge, occluded and outside positions. Material `(0.7,0.15,0.05)` against
environment `(0.25,0.5,1)` additionally requires red single-bounce irradiance to dominate at the unit receiver.
This checks reflected color independently of receiver albedo. Both path BSDF profiles reach two scattering events.
The test uses source-order triangles for hardware AS, an independent CPU BVH and test-owned software traversal;
it is not a production GPU Surfel pass or a general advanced-material parity claim.

`RunLightTransportPathDxr.ps1` records compile/run status and hashes. Exit0 means pass, exit2 unsupported, exit1 failure;
unsupported never creates a three-backend pass report. Comparator controls reject changed energy, RNG and NaN.
DXC Debug fixture loops use `[loop]`; the proven DXR scatter adapter boundary uses `[noinline]` only in the test shader.

| Check | Result | Evidence |
| --- | --- | --- |
| CPU/Compute/DXR fixed points and color bleed | Pass,896 samples, exact RNG; GPU max_abs `2.38419e-7` | `numeric-checkpoint-final/` |
| GPU mathematical probe | Pass,29 values | `math-gpu-checkpoint-final.log` |
| CPU mathematical/scene/path/M3/M4 tests | Pass;9204/302/16/55/26 checks plus math | `cpu-regressions-checkpoint-final.json` |
| Real Scene extraction and Placement/reference fill | Pass | `scene-adapter-final/`, `surfel-scene-final/` |
| Denoiser host/RenderGraph contract | Pass; excludes actual SDK execution | `denoiser-contract-final.log` |
| Compute PSO disabled/cold/warm | Pass; cold stores, warm hits | `pso/` |
| Full Debug build | Pass after withdrawing diagnostic changes | `build-checkpoint-final.log` |
| Production shader/consumer compilation | Pass,21 variants/consumers on final stable source | `production-shaders-checkpoint-final/shader-baseline.json` |

`validation-checkpoint-final.json` aggregates the final CPU/numeric/build/shader gates, actual OIDN result, production
passes/failures and not-run combinations. It also verifies that the three restored integrator files byte-match the
retained `production-inputs-legacy-ops` snapshot. Formatting, PowerShell parsing and `git diff --check` passed for the
new test/tool sources; this is source validation, not an additional GPU gate.

The PSO executable's old `PrimaryRay` JSON label is not its actual input: `pso/actual-input.json` identifies the numerical
probe artifact/hash. These timings are not production performance measurements. The old denoiser smoke binary initially
failed to load against the current Engine; explicitly rebuilding its target resolved that stale-binary failure.

## Mathematical migration repair

The first original-Git/modern-shader DXR comparison failed621/442368 RGB scalars, max_abs3.5164654, NRMSE0.1066897.
With the same current mathematics, old versus shared loops passed at max_abs1.0430813e-7, isolating that failure to the
earlier mathematical migration. The repair preserves the old GPU operation forms in the canonical C++/HLSL source:

- `reflect` through the compatibility layer; VNDF two-component dot and `lerp`;
- original half-vector reciprocal-square-root and diffuse/delta division forms;
- BSDF PDF `lerp`; GPU direction sampling consumes the shared direction-only entry, while the full CPU/probe sampler
  composes it with the same evaluator. No second sampling algorithm is retained.

`production-dxr-legacy-ops/` then passed the original Git baseline for ordinary variant0 with every HDR scalar identical.
Glass variant0 passed at max_abs2.3841858e-7, zero exceeded values (`production-dxr-glass-group1/`).
Ordinary variants4 and6 also passed with identical HDR and actual albedo/normal guides.

The diagnostic `production-dxr-nan-diagnostic/` changes only test copies to mark pre-clamp nonfinite radiance.
The original shader copy marked8149 paths across16 frames. This is a pre-existing robustness follow-up, not a new threshold,
baseline, quality acceptance or proof that production path intermediates are finite. The normal production output still uses
its existing final clamp. Unvalidated DXIL and failed exploratory captures are retained only as investigation evidence.

## MNEE regression isolation and checkpoint

Ordinary variants1/5 failed2854 values; variant7 failed60. Guide comparisons passed. Glass variant1 also failed.
Final shared BSDF mathematics with the original entire core file passed ordinary MNEE variant1 exactly
(`production-dxr-mnee-old-loop/`). That file also restores the original direct-light expression, so this control alone
does not distinguish the M3 NEE helper from the M5 GPU loop adapter.

The following controls all completed capture and failed the unchanged HDR threshold. They did not fix the regression.

| Control | Failed RGB scalars | Evidence |
| --- | --- | --- |
| Narrow adapter arguments / remove unused partition observers | 2854 (variant1),60 (variant7) | `production-dxr-adapter-1/`, `production-dxr-adapter-7/` |
| Remove redundant NEE guard | 2854 | `production-dxr-nee-contract-1/` |
| Accumulate direct before sampling bounce | 2854 | `production-dxr-direct-order-1/` |
| Restore only original direct-light function in a test copy | 2854 | `production-dxr-raw-nee-control-1/` |
| Carry backend hit in the invocation-local hit value | 2854 | `production-dxr-local-hit-1/` |
| Opaque-only test copy omitting manifold state hooks, retaining MNEE direct traversal | 2854 | `production-dxr-opaque-hook-control-1/` |

Test-copy overrides have a separate `control.json` recording their hash and superseding the generated current-core hash
in `inputs.json`. The opaque-only control is diagnostic only; it is not production acceptance or permission to disable MNEE.

All speculative structure/guard/ordering changes were withdrawn. Final `path_types.hlsli`, `path_integrator.hlsli` and
`path_tracer_core.hlsli` match `production-inputs-legacy-ops/current/`, which produced the passing ordinary0/4/6 and glass0
captures. The canonical mathematical operation-form repair and new real validation tools remain. There are no production
test processes left running; no MNEE permutation was removed from the production source.

`mnee-difference-shape.json` checks all952 failing pixels:495 are baseline zero/current nonzero,457 are the reverse,
and none have positive energy on both sides. This is consistent with the earlier nonfinite-intermediate investigation,
but does not establish the cause of an individual pixel. Next instrumentation must record the first nonfinite stage,
RNG and hit values in both original and shared cores rather than assuming harmless floating-point drift.

Speculative production scatter `noinline` and value/PDF-output experiments did not fix the failure and were withdrawn.
A genuine evaluator `noinline` experiment (`production-dxr-eval-boundary-r2/`) triggered a driver compiler breakpoint;
that annotation was withdrawn. The earlier similarly named evaluator run lacked the expected annotation in its frozen
hashes and is only a repeat of the direction-sampler control, not evidence about that annotation.

## Actual OIDN CUDA execution

`LightTransportOidnGpuAcceptance` is an independent, explicitly enabled test target; Engine's `AILU_WITH_OIDN_GPU=OFF`
configuration is unchanged. The existing installer downloaded the official pinned2.5.1 runtime to `oidn-runtime/` and
verified SHA256 `f11f91bc072a5e3a564515724cb72ab8fcfbc445c84a84c197ff9b16cc01396f`.

The harness reads real native raw captures, constructs their16-sample linear mean, loads the captured accumulated guides,
and uploads float4 planes into the existing CUDA/DX12 shared interop owner. It executes the RT filter, waits for CUDA/DX12
completion, reads RGB back, rejects nonfinite/black/unchanged output and checks the real D3D12 Debug queue.
Only RGB is checked; SDK output alpha padding is not treated as meaningful data.

Guided and color-only baseline/current pairs passed on RTX5070, actual GPU request1 in each process, Debug errors0,
and before/after filtered RGB max_abs0 (`oidn-comparison.json`). The first guided run's filter/transfer/readback elapsed
34.97ms excludes runtime initialization and is not a frame-time claim. Native images are CPU-loaded by this standalone
acceptance tool; the interop module's `HDR_CPU_bytes=0` log does not describe the whole test harness.
This establishes SDK execution and input/output regression, not live Editor quality acceptance or enabling the production
RenderGraph OIDN backend in the user's OFF configuration.

## Resume

Read README, progress and m5-unified-integrator, then this supplement. Reproduce ordinary variant1 with the final
`production-inputs-legacy-ops` sources and the saved `production-dxr-room-group1/baseline-1` capture. Instrument matching
failed pixels in test copies of the original/shared core with stage, RNG, hit and first-nonfinite values. Preserve the
ordinary0/4/6 and glass0 passes and the fixed-point gate while fixing the production failure. Ordinary2/3 and glass2..7
were not run in this continuation; finish all8 ordinary and glass combinations after the repair. The historical Compute
matrix was not recaptured here. Preserve every prior directory. D32 permits M6 to proceed with LT-001 explicitly retained;
the above diagnostic work is its defect follow-up, not an unwaived prerequisite to M6.
