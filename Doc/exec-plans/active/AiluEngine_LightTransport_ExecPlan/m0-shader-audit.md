# M0 — Path Tracing Shader Audit

This is a source-only audit of the current checkout (`a1755bf8a63ee8af6bc62396a028971586c1a458`). No shader was compiled and no Editor/GPU test was run in this subtask.

## Entry points and call graph

- Compute entry and variants are in `Engine/Res/Shaders/hlsl/ray_trace/PathTrace/raytrace_gi.hlsl:1-42`; it includes `sampling.hlsli`, declares `PrimaryRay`, `PATH_TRACER_MNEE`, `PATH_TRACER_POWER_LIGHT_SAMPLING`, and `PATH_TRACER_OIDN_GUIDES` variants, and its trace dispatch calls `TracePath` at line 909.
- `Engine/Res/Shaders/hlsl/ray_trace/PathTrace/Raytracing.hlsl` is the library wrapper (lines 8-49 include shared declarations and the DXR backend). DXR raygeneration `MyRaygenShader` is defined in `path_tracer_dxr_backend.hlsli:236-248`; it seeds RNG from pixel and frame index and calls `TracePath` using `kMaxPathDepth`.
- Shared transport loop is `Engine/Res/Shaders/hlsl/ray_trace/PathTrace/path_tracer_core.hlsli:27-118,134-248,250-413`. It performs unified-light and optional environment NEE, BSDF sampling, MIS, roulette, emission/environment evaluation, coverage null events, optional OIDN guides and optional MNEE.
- Compute backend (`path_tracer_compute_backend.hlsli:51-139`) reads GPU scene buffers and uses software BVH traversal for closest/segment/occlusion. DXR backend (`path_tracer_dxr_backend.hlsli:153-213`) uses `TraceRay` for segments, primary rays and visibility; scene buffers are still read to restore triangle/material/light data.
- A separate general ray-query family (`ray_query.hlsli:4-33`) selects software by default and includes `ray_query_dxr.hlsli` under `AL_RAY_QUERY_DXR_INLINE`. `ddgi.hlsl:2` exposes the `ProbeTrace` × inline-DXR multi-compile. This is not the PathTrace core/backend selector.
- `sampling.hlsli` consumers include the two PathTrace entry files, their material/environment/light helpers, and `RTXDI/rtxdi_main.hlsl:5`; `gi_ray_lighting.hlsli` includes `material_sampling.hlsli`, not `sampling.hlsli`. Thus `sampling.hlsli` has an additional RTXDI consumer that M1 must preserve.

## Behavior contracts observed

- `TracePath` traces segments from depth 0 through `depth == max_depth`, evaluates miss environment/directional lights and surface emission before checking the depth stop (`path_tracer_core.hlsli:271-309,335-350`). Consequently `max_depth=1` includes first-hit direct lighting and one sampled bounce's terminal emission/environment; it is not a pure single-indirect irradiance oracle.
- The active PathTrace limit is `kMaxPathDepth = 3u` in `path_tracer_common.hlsli:12`. `rt_common.hlsli:18` separately defines `kMaxDepth = 9` for legacy/debug visualization; it is not the PathTrace bounce limit.
- Compute `PrimaryRay` traces one path sample per dispatched pixel, jitters its primary ray using the initialized RNG (`raytrace_gi.hlsl:897-909`), and RayTraceGI increments one Reference sample per dispatch (`RayTraceGI.cpp:927`). DXR traces one ray per pixel at pixel center without primary-ray jitter (`path_tracer_dxr_backend.hlsli:239-246`). Fixed comparisons must record this sampling difference; the current DXR raygeneration has no spp loop.
- For opaque continuous lobes, throughput weight is `f * abs(n·wi) / pdf` (`path_tracer_core.hlsli:186-200,212-235`). Direct-light contribution is `Li * f * cos / light_pdf * MIS` (`:27-118`). PDFs are solid-angle densities at the evaluated receiver; finite area-light sampling converts area density using distance squared and emitter cosine (`path_tracer_light_common.hlsli:198-231`). Unified-light selection PMF is multiplied into sampled-light PDF (`:33-64`); directional lights have a separate sampling loop (`:77-95`).
- Directions are normalized at primary ray creation and sampled bounce/refraction construction; traversal APIs accept origin/direction/max distance. Path offsets use geometric normal and fixed scale with grazing compensation capped at 1/64 world unit (`path_tracer_material.hlsli:88-105`). Imported shading normals are interpolated and oriented in surface restoration; the core falls back to geometric normal if shading normal faces away from `wo` (`path_tracer_core.hlsli:352-357`).
- Material RGB/emission, light radiance and environment samples are accumulated directly in linear shader space; tone mapping is downstream. Scene light extraction calls `GetRadiometricLightColor` (`Engine/Src/Render/RayTracing/SceneRayTracingProxy.cpp:219`) while emissive colors are copied into the unified-light cache (`:141-151,283-291`). A calibrated absolute radiometric unit is not declared in this shader contract; use fixed known values for M0 oracle scenes and do not label arbitrary scene values as SI radiance.

## Capability boundaries / risks

- Current GPU path includes opaque/alpha coverage, base/roughness/metallic/emission texture sampling, rough BRDFs, smooth dielectric reflection/refraction, Beer–Lambert medium absorption, unified analytic/triangle lights, emissive hits, environment cubemap evaluation and optional environment CDF NEE. Relevant material paths: `path_tracer_material.hlsli:10-56,67-105`; environment sampling and solid-angle PDF: `path_tracer_environment.hlsli:57-75,97-170`.
- Optional compile-time switches are MNEE, power-weighted light sampling, and OIDN guides as declared in `raytrace_gi.hlsl:39-41` and DXR `Raytracing.hlsl:14-16`. Compute additionally uses `PrimaryRay`; shader feature/profile is selected by shader packaging and runtime configuration. M0 still needs an actual packaged permutation inventory and compiler/runtime confirmation.
- CPU M3/M4 basic static opaque profile must explicitly exclude texture-dependent material response, alpha/null coverage, transmission/absorption, environment CDF and MNEE until implemented. Missing CPU support must be reported rather than interpreted as white texture/black environment/ignored lights.
- There are two transport-related implementations in `raytrace_gi.hlsl`: ReSTIR DI helpers reuse `EvalBRDF`/`SampleBRDF` but own their direct-light estimator; the full PathTracing entry invokes `TracePath`. Keep any shared-math migration compatible with this caller too.
- DXR, software traversal, and inline DXR are distinct compile/runtime routes. A device with no DXR capability can only validate gating/software behavior; it cannot establish hardware DXR parity.

## DXC compile route

Engine compile settings are defined by `D3DShader.cpp:1645-1672` and `D3DRayTracingShader.cpp:657-670`: compute `PrimaryRay` uses `cs_6_1` (`cs_6_5` only for the separate inline-query keyword), while the DXR shader uses `lib_6_3`. Three independent binary feature groups produce eight permutations for each relevant entry. DXC argument assembly is in `D3DShaderCompiler.cpp:440-488`: include directory is the source's parent, compute passes `-E PrimaryRay`, and DXR library compilation omits an entry point. Runtime Debug adds `-Zi -Zss -Od -Qembed_debug`; release adds `-O3`. Both receive `SHADER_DXC=1`; DXR additionally receives `AL_SHADER_INTEROP_CBUFFER_AS_STRUCT=1`. `AL_PACKAGE_SHADER_INTEROP=1` is conditional on a packaged `../ShaderInterop.h` next to the asset source; that file is absent in the source checkout, so the normal source include route uses `Engine/Inc/Render/ShaderInterop.h`.

Equivalent direct DXC compile probes, repeated once per three-feature bit mask, are:

```powershell
$shader_root = 'Engine/Res/Shaders/hlsl/ray_trace/PathTrace'
$dxc = 'Engine/Ext/Packages/dxc/bin/x64/dxc.exe'
# Compute: include only the macros enabled by the mask (0..7).
& $dxc "$shader_root/raytrace_gi.hlsl" -I $shader_root -E PrimaryRay -T cs_6_1 `
  -Fo 'F:/AiluEngine/TestArtifacts/LightTransportM0/compute_000.dxil' `
  -Zi -Zss -Od -Qembed_debug -D SHADER_DXC=1
# Add any combination of: -D PATH_TRACER_MNEE=1, -D PATH_TRACER_POWER_LIGHT_SAMPLING=1,
# -D PATH_TRACER_OIDN_GUIDES=1. Repeat for all 8 masks, with distinct output names.

# DXR library: same 8 macro combinations, no -E, using the library shader model.
& $dxc "$shader_root/Raytracing.hlsl" -I $shader_root -T lib_6_3 `
  -Fo 'F:/AiluEngine/TestArtifacts/LightTransportM0/dxr_000.dxil' `
  -Zi -Zss -Od -Qembed_debug -D SHADER_DXC=1 -D AL_SHADER_INTEROP_CBUFFER_AS_STRUCT=1
```

These direct commands test DXIL compilation and include resolution. They do not run the engine's reflection-driven binding/root-signature and PSO creation. DXR root signature generation occurs after compile in `D3DRayTracingShader::GenerateRootSignature()` (`D3DRayTracingShader.cpp:798`) using reflected resources and an initialized device. Therefore package/runtime compile and PSO validation remain separate acceptance checks.

## M0 disposition

Source audit complete. Compile, shader package, fixed-scene numeric baseline, and DXR/software runtime acceptance remain to be completed by the primary M0 work; this report does not mark those acceptance items passed.
