# LT-L005 — Generated environment snapshot support

## Outcome

**LT-L005 is closed for generated-environment CPU snapshot support.** Latlong conversions, procedural sky and the Engine black fallback can now
be extracted from their actual published GPU cube into owned CPU texels/CDF. Basic CPU integration consumes that snapshot without retaining GPU resources.
This is explicit owner/main-thread extraction after producer submission; it needs the graphics device once, not a GPU-free CPU sky renderer.
Native cube corner precision LT-L003 and all other named limits/defects remain independent. M7 final acceptance and plan archival are still pending.

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_L005_20261127_01/`.
All prior A/B/C/type-refactor/M7 dirty changes were preserved. No commit or third-party edit was made.

## Changes / ownership

- `CpuTextureSnapshotAdapter` adds generated `RenderTexture` and `EnvironmentRuntimeData` overloads. The runtime overload pins the published sky source
  for the call, routes CPU-backed assets through their existing extraction, and reads generated resources explicitly. It copies raw mip-zero radiance;
  runtime rotation/intensity are stored once as metadata. Six temporary readbacks use RAII/AL_FREE; the committed snapshot changes only after complete success.
- DX12 `D3DRenderTexture::ReadBack` implements the existing virtual interface. It synchronizes pending rendering/lazy creation, validates dimensions,
  face/slice/mip/format/copy usage, uses actual D3D12 copy footprints, removes row padding, fences the copy and returns AL_ALLOC-owned bytes.
  The selected source subresource finishes in tracked Common state. Queue/command/COM lifetime remains local or existing fence-retained state.
- `EnvironmentSystem` explicitly clears all six fallback faces to black in its existing initialization command, so snapshots and GPU consumers see defined radiance.
- Tests cover mock/transaction boundaries and real production generation. No shared transport formula, GPU ABI, MNEE algorithm, asset schema or Surfel UI changes.

The generated overload must be called on the owner/main thread after the producer graph has been submitted, while its source is stable.
Producer readiness is a caller precondition; readback alone cannot prove an unsubmitted producer ran. Do not invoke it inside render recording or on a worker.
No per-frame callback, permanent backing store, global snapshot cache or automatic scene/profile fallback is added.
The original asset-backed overload and completed snapshots continue to work without a graphics device. The old asynchronous readback wrapper is not this feature's entry point.

## Validation

| Check | Actual result | Evidence |
| --- | --- | --- |
| Complete Debug build | Pass after correcting two test-only namespace qualifications | `build-debug-02.log` (first diagnostic retained in `build-debug-01.log`) |
| Explicit GPU validation target | Pass, `cmake --build --preset build-debug --target RhiValidation` | `build-rhi-validation.log`, `gpu-binary.json` |
| CPU texture/scene/generated boundaries | Pass, 108 checks (80 existing + 28 added), no GPU dispatch | `cpu-texture-01/texture-snapshot.json` |
| CPU lighting/environment regression | Pass, 55,752 checks | `cpu-lighting-01/`, `cpu-lighting-01.log` |
| Actual GPU sky/cubemap lane | Pass, 103 checks, executable exit 0 | `gpu-sky-02/result.json`, `sky-cubemap.json`, `sky-cubemap.csv` |
| Native six-face order/row padding | Pass, independently labelled R11G11B10 faces with 16-byte source rows padded to D3D12 alignment | same CSV checks 80–81 |
| Original native source oracle | Pass, three production source routes × six faces, 90 independently read packed pixels; CPU green snapshot agrees | same CSV, `sky-cubemap-pixels.csv` |
| Production latlong path | Pass, nonuniform 8×4 Texture2D through CubeMapGenPass to 32 cube, retained directional variation, raw texels unchanged by runtime transform | same CSV checks 82–91 |
| Actual procedural environment | Pass, EnvironmentSystem transmittance/multiple-scatter/sky-view LUTs and production 512 cube; nonblack radiance, owned snapshot/CDF sampling after owner destruction | same CSV checks 92–97 |
| Actual Engine fallback | Pass, missing texture selects Engine fallback; every texel of all six faces is black | same CSV checks 98–99 |
| Failure transaction / return to rendering | Pass, invalid source preserves previous snapshot and RenderGraph reuses the GPU cube after readback | same CSV checks 100–103; CPU failure cases also passed |
| D3D12 validation | 0 errors under the existing validation filters; complete message evidence via info-queue polling, GBV disabled | `gpu-sky-02/result.json`, raw `debug_messages.log` |

The first GPU attempt used a stale `RhiValidation.exe`: that target is excluded from default `all`, and its 77 old checks did not exercise the new code.
`gpu-sky-01/` and its exit 3 are preserved as an invalid attempt for this feature, not counted as support evidence.
After the explicit target build, `gpu-sky-02` executed the new 103-check suite and exited 0; its binary timestamp/hash are recorded.
Raw pipeline-cache/clear-value warnings and harness shutdown diagnostics remain in the logs; zero actionable D3D validation errors is not a blanket leak/visual claim.

## Reproduce / use

Use fresh F-drive directories. `RhiValidation` owns an isolated hidden application/project/resources; it does not require a user Editor session.

```powershell
cmake --build --preset build-debug
cmake --build --preset build-debug --target RhiValidation
$bin = 'F:/AiluEngine/artifacts/out/test/bin/x64/debug'
$out = 'F:/AiluEngine/TestArtifacts/<fresh-L005-run>'
& "$bin/LightTransportTextureSnapshotSmoke.exe" "$out/cpu"
& "$bin/LightTransportLightingSmoke.exe" "$out/lighting"
& "$bin/RhiValidation.exe" --case SKY-CUBEMAP --output "$out/gpu" --iterations 1 --warmup 0 --no-statistics
```

For the existing API call example and lifecycle contract see [usage/capability guide](m7-usage-and-capabilities.md#生成环境的显式cpu提取).
`BuildCpuTransportSceneAccess` copies the environment supplied through options, so later integration does not borrow the original RenderTexture or runtime.
The Inspector's M4 constant-environment workflow is unchanged; this is an explicit C++ snapshot capability.

## Remaining / resume

LT-001, LT-L001–004 and LT-L006–007 retain their previous status; LT-L008 remains the user-excluded CPU advanced-glass scope.
No new native cube precision, supported-DXR, full original scene matrix or live visual acceptance is claimed by this readback test.
Resume M7 independent acceptance from README/progress and this supplement. Original M7 hash-reuse observations describe the earlier source checkpoint;
this supplement's new implementation is covered by its own build/tests, `source-checkpoint.json` and `validation-final.json`.
All validation processes have ended; no background GPU/build task remains to resume.
