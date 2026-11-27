# M6 Gate A — Material / texture checkpoint

## Status

**User released with known limitations (D35, 2026-11-27).** CPU implementation, Debug build and selected production regressions pass;
GPU sampler parity still has the preserved failures. The user explicitly released Gate A and instructed continuation into Gate B.
[LT-L001/LT-L002](known-limitations.md) remain Open with explicit CPU rejection. C and M7 have not started; M5 LT-001 remains Open under D32.

Baseline: `b1fc386c34d97d5f3a5db327aa6b3ac4a8182526` (`master`, clean at resume).
Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M6_20261126_01/`.

## Implemented behavior

- `CpuTextureSnapshot` owns decoded linear RGBA mips and source channel/sRGB semantics. Scene construction deep-copies texture data;
  owner-thread Engine extraction deduplicates textures within one snapshot and hashes pixels, sampler state and format semantics into its revision.
- `Texture2D::TryGetCpuMipData` reads the filled backing used by GPU upload, including explicit imported offsets/sizes. Missing mips fail explicitly.
  `CpuTextureSnapshotAdapter` reuses DirectXTex for supported normalized/float and BC color formats, with RGB sRGB decode and linear alpha.
  Integer/depth/typeless formats, non-finite data and unavailable backing fail without replacing the last valid result.
- `material_eval.hlsli::EvaluatePathMaterialSamples` is shared by CPU and production GPU `CreatePathMaterial`. It retains the GPU parameter clamps,
  scalar texture channels, opacity and emission replacement semantics. GPU bindings and `MaterialData` ABI are unchanged.
- Explicit `CpuTraceSceneProfile::kTexturedOpaque` permits albedo/roughness/metallic/surface-emission snapshots in the C++ API.
  Default M2/M4 extraction and Surfel Inspector reference behavior keep their strict profile. This is not a claim that Editor controls expose M6 features.
- CPU path/M3 adapters restore UVs and evaluate the same material at scattering and terminal surfaces; diagnostics preserve those UVs.
  Request-owned manual material mip bias is passed through transport access. Receiver irradiance and original fixed-point semantics are retained.
- GPU registered triangle lights use constant × texture, while ordinary surface emission uses texture replacement.
  Gate A rejects nonzero-emission textured triangle-light registration; exact production lookup/filtering belongs to Gate B.
  Zero-constant texture-only emission stays outside that table and uses terminal surface emission.

## Declared sampler boundary

Point, bilinear and trilinear sampling implement explicit LOD, native plus manual bias, clamp/repeat/mirror/border and missing-channel defaults.
Native anisotropic requests with max anisotropy greater than one fail explicitly. The CPU sRGB border profile accepts only exact zero/one components;
arbitrary sRGB border precision also fails explicitly at scene validation. These limitations block full Gate A parity; they are not silent fallbacks.

The initial independent GPU oracle incorrectly ignored native sampler mip bias. The first run is retained unchanged, and the corrected oracle
adds it. The [Microsoft functional specification, sections 7.18.9.1 and 22.4.18](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm)
describes format-dependent border filtering precision and honors native bias for `sample_l`. The existing architecture bias contract remains valid.

## Validation

All numerical tolerances were fixed before execution: CPU samples `2e-5`, CPU material `4e-5`, GPU samples `0.002`, GPU material `0.004`, finite-only.
Production HDR thresholds remain the existing `LightTransportProductionCompare.py` thresholds (`2e-5` absolute plus `2e-4` relative).

| Check | Result | Evidence |
|---|---|---|
| `cmake --build --preset build-debug` | Pass, final test classification also compiled | `build-debug-03.log`, `build-debug-04.log`, `build-debug-05.log` |
| CPU material / sampling / actual textured scattering and terminal paths | Pass, 83 checks | `material-cpu-final.log`, `material-cpu-final/material-cpu.json` |
| Real Texture2D backing, decoders, mip/format/metadata, Material sampler and ECS extraction | Pass, 62 checks | `texture-snapshot-02.log`, `texture-snapshot-02/texture-snapshot.json` |
| M1–M5 CPU regressions | All eight groups Pass on final source | `cpu-regressions.json`, `cpu-final.json`, `cpu-final/` |
| Optimized production Compute/DXR compile, 16 variants | Compile Pass, binaries differ | `shader-regression/path-regression.json`, exit 2 denotes nonidentical DXIL, not compile failure |
| Debug production shader variants and consumers | Pass, 21 variants/consumers | `runtime-shader-variants/shader-baseline.json` |
| GPU texture/material probe, first 384 queries | Fail, retained | `material-gpu-01/`, raw readback and per-query CSV |
| Expanded sampler probe, 560 queries | Fail / partial support, retained | `material-gpu-03/`: 369 admitted cases pass, 191 unsupported diagnostics; 103 GPU-vs-ideal sample failures, 73 material-vs-ideal-sample failures, isolated GPU material evaluator 0 failures |
| Strict shader package and three-backend fixed-point regression | Pass | `package/`, `math-gpu.log` (29 values), `path-three-backend-02/` (896 samples, max_abs 2.38419e-7) |
| Production Compute ordinary variant 0, 16 spp | Pass, HDR exactly identical | `production-compute-room-0/comparison-0.json`; no guides for this variant |
| Production DXR ordinary variant 4 / glass variant 5, 16 spp | Pass, HDR/albedo/normal exactly identical | `production-dxr-room-4/comparison-4.json`, `production-dxr-glass-5/comparison-5.json` |

Production smoke uses native 128×72 HDR and guides, exact seeds/sample indices 0..15, and manifest/frame-continuity checks in the existing comparator.
These three selected configurations do not establish the full Compute/DXR variant matrix, dedicated Car/ShadingNormal/Glass acceptance, full textured DXR numeric parity
or live visual acceptance. The glass MNEE comparison is against this round's `b1fc386c` baseline, so it does not close LT-001 relative to its original baseline.

First GPU run: RTX 5070, D3D12 Debug errors zero; 77 sample failures, 49 material-vs-oracle failures, 18 CPU sample failures.
Of the GPU sample failures, 18 came from the incorrect native-bias oracle and 48 from anisotropic LOD 0.25; remaining failures involve sRGB border precision.
Raw results must not be relabelled Pass after fixing the oracle. Expanded probes also isolate shared material arithmetic against actual GPU sample values.

Final expanded run retains all 560 queries and fixed tolerances. CPU and GPU material evaluation pass for every admitted case;
the independent GPU material evaluator also passes all 560 actual sample values, isolating the remaining discrepancy to filtering.
The anisotropy matrix confirms max anisotropy one matches trilinear; its 36 cases are admitted after the same normalization as the Engine adapter.
Higher anisotropy has fractional-LOD differences and remains rejected. All 15 arbitrary sRGB-border cases are marked unsupported, including values
that happen to be within tolerance. Border endpoint controls with ordinary filters pass. The report still returns failure for unsupported inputs;
no case was dropped and no tolerance was widened. `material-gpu-01/02/03` preserve the successive original, corrected-oracle and final-classification runs.

`source-hashes.json` and `source-tree/` freeze the 25 changed/new Engine/Test files used by the final checks.
Added/new code has zero lines over 160 columns; `git diff --check --ignore-submodules` passes.
`validation-final.json` summarizes the final result without relabelling failed/unsupported tests. All owned processes are stopped and the common GPU/desktop lease is released.

Build failures were limited to the new vector type qualification and missing test-side PipelineState/TransformSystem link sources; both were fixed.
The new Engine fixture also had display/property names reversed; corrected fixture then passed. Logs retain each original failure.
`Texture.gen.h` was regenerated by the normal build for shifted source lines; no reflection or serialized property schema changed.

## Resume

1. Resume from this Partial checkpoint; there are no running captures/builds to take over. Expanded sampler probes and strict package/three-backend tests are complete.
2. Resolve the native anisotropic/precision support gaps or obtain an explicit scoped decision; do not silently substitute trilinear or widen tolerances.
3. Complete the remaining production matrix against the frozen `b1fc386c` baseline after resolving the sampler gate; selected smoke comparisons do not establish the full matrix.
4. D35 releases progression to B with the two sampler limitations retained. This is a user release, not numerical parity Pass; B/C retain independent gates.
