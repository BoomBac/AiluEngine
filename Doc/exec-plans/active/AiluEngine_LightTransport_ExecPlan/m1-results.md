# M1 — Shared math implementation and evidence

## Implemented boundary

Canonical algorithms are compiled from the same physical files under `Engine/Res/Shaders/hlsl/light_transport/`.
The C++ entry is `Engine/Inc/Render/LightTransport/TransportMath.h`, namespace `Ailu::Render::LightTransport`.
The core uses ALMath vectors with explicit component semantics and no RHI, RenderGraph, GPU binding or application initialization.
Private macros are cleared; GPU buffer ABI headers were not expanded or changed.

| Shared capability | Existing GPU entry / adaptation |
|---|---|
| PCG uint32 update, random float | `pcg_hash` / `rand`; existing pixel/frame/bounce `InitSeed` remains unchanged |
| Explicit stable-ID/sample-index/seed | `InitSampleSeed`; unsigned arithmetic wraps modulo 2^32, independent of pixels |
| ONB, cosine, GGX and visible-normal GGX | `build_onb`, `sample_cosine_hemisphere`, `SampleGGX`, `SampleGGX_VNDF` |
| Roughness, GGX distribution, masking, Fresnel | old BRDF/sampling callers forward to shared math; Schlick retains five-multiply expression |
| Opaque GGX + diffuse evaluate/sample | `EvalOpaqueBRDF` / `SampleOpaqueBRDF` map logical values/results, preserve sampled half vector and VNDF/legacy profile |
| Area/solid-angle PDFs, two/three-technique MIS | existing PDF wrappers / direct shared functions; original zero/epsilon guards retained |
| Range, point distance/solid angle, spot angle, directional angular size | shared definitions used by existing light sampling |
| Material / TraceContext / SampleLightData / LightSample logical values | moved out of GPU-only `rt_common.hlsli`; no serialization or buffer ABI change |

`path_tracer_common.hlsli` no longer includes bindings implicitly. Resource-reading `path_tracer_light_common.hlsli` explicitly
includes bindings. Backend resource ownership, output targets, pass registrations and the path loop were not migrated in M1.

## Preserved limitations / follow-ups

- Glass dielectric Fresnel, reflection/transmission/BTDF, absorption, anisotropic BRDF, other GTR/GGX/raster BRDF variants,
  environment CDF, resource-backed light geometry/texture sampling and MNEE remain in their existing GPU implementations.
  They do not imply CPU parity; this stage does not replace them with Lambert or disable them.
- Legacy `PdfSpecularBRDF` / `PdfMixedBRDF` helpers retain their existing implementation; source audit found no external active caller.
  The migrated opaque evaluator uses the single shared implementation. A later unified-integrator audit must revisit legacy helpers.
- Legacy random float conversion can round to 1 at the extreme uint32 upper edge; M1 preserves that behavior.
- Supported-DXR execution and GPU image comparisons remain **Unverified / user-waived for M0–M4**. Compute numeric readback is a distinct check.

## Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M1_20261126/`.

Mandatory commands use only `cmake --build --preset build-debug`. CPU executable `LightTransportMathSmoke` is independent of Engine DLL/graphics;
it checks fixed PCG integers, fixed seed mixing, ONB/cosine/PDF, GGX/VNDF geometry, MIS/Fresnel, light attenuation/Jacobians,
opaque mixed-BSDF oracle values, sample/evaluate consistency, metal delta and grazing boundaries.

`LightTransportCompileProbe <root>/probe` cooks both the original tiny fixture and the actual production shared math/opaque includes,
serializes and strict-loads package artifacts without source fallback. `LightTransportMathGpuSmoke <root>/probe` consumes that package,
creates a real Compute PSO and dispatches/readbacks 29 values: exact uint32 RNG/flags and float comparisons using the fixed M0 tolerance
`abs <= 2e-5 + 2e-4 * abs(cpu)`.

`Test/LightTransportShaderBaseline.ps1 -OutputDirectory <root>/shader-variants-final -IncludeConsumers` compiles the 16 main permutations
plus RTXDI RayGen, DDGI software/inline and Forward VS/PS. This is shader compilation, not image acceptance.

Intermediate failures are retained: the first shader pass exposed missing explicit resource bindings after removing the implicit common include;
the first test build exposed a missing test-only `Utils.h` include, then a private serializer link dependency.
Fixes are local to the proper resource adapter/test targets; no feature was disabled and no threshold relaxed.

| Check | Result / evidence |
|---|---|
| Full Debug compilation/link | Pass, `build-debug-verified.log`; prior failed attempts retained separately |
| Independent CPU numerical cases | Pass, `cpu-math.log` |
| Actual production header package compile/strict load | Pass, `package.log`, `probe/ProductionData/`, `probe/light_transport_math_probe.ashader` |
| Real Compute numeric dispatch/readback | Pass on GTX 1050, 29 outputs, `gpu-numeric.log`, `probe/gpu-numeric.json` |
| All 21 offline shader variants/consumers | Pass, `shader-variants-final/shader-baseline.json`, 21/21 exit 0 |
| Supported hardware DXR / GPU images | Unverified; explicit user waiver D12 |

2026-11-26: final shader sweep and `git diff --check` passed. M1 is accepted with D12's explicit hardware-DXR/GPU-image waiver;
`validation.json` records the distinct evidence levels. M2 may now begin.
