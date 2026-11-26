# Light transport

## Shared mathematical core

`Engine/Res/Shaders/hlsl/light_transport/` is the canonical source for portable transport algorithms.
`shared_math.hlsli` owns PCG, explicit sample seeding, ONB, cosine/GGX/VNDF sampling, PDFs, MIS,
Fresnel and light attenuation/conversion mathematics. `opaque_bsdf.hlsli` owns the opaque GGX plus diffuse evaluator and sampler.
C++ includes the same physical files through `Engine/Inc/Render/LightTransport/TransportMath.h`, in namespace
`Ailu::Render::LightTransport`. HLSL exposes their functions through the existing sampling/BRDF entry points.

The C++ compatibility layer uses actual ALMath vector types and component operations; it does not emulate GPU resources.
Private compilation macros are removed at the end of each include. Logical transport records are value types,
not the GPU buffer ABI. `ShaderInterop.h` and `ShaderFeatureInterop.h` remain the authoritative GPU boundary layouts.

The math core has no Renderer, RHI, RenderGraph, asset manager, application lifecycle or mutable global owner.
Callers own inputs, RNG states, results and scheduling. Pixel/frame seeding remains an existing GPU wrapper;
explicit stable ID/sample index/seed initialization supports callers without a screen.
The legacy uint32-to-float RNG conversion is preserved, including possible rounding to 1 at its upper edge.

The old `sampling.hlsli`, `brdf.hlsli` and path-light helpers forward migrated capabilities to this core.
Advanced glass/transmission, resource-backed light sampling, environment CDF access and MNEE remain in their existing GPU files.
They are not evidence of CPU feature parity. GPU entry points, resource bindings, depth semantics, temporal accumulation,
denoiser guides and render ownership remain with their existing Feature/backend.

## CPU trace scene

`CpuTraceScene` owns an explicit static world-space snapshot: triangles, material/light values, stable source IDs and BVH arrays.
It reuses the Engine-owned `BVHBuilder`; standalone tests compile that source alongside the trace scene and link only `Ailu::Math`.
Construction is transactional, queries are const, and a caller-provided snapshot revision tags surface hits.
Callers serialize construction/replacement against queries; independent readers may share a completed immutable snapshot.

Triangle closest/any queries use masks, normalized world rays and `[t_min,t_max)`, preserve original IDs across BVH reordering,
and distinguish world-winding geometric normals from front-face-oriented shading normals. `LoadSurface` restores attributes from
the original triangle and barycentrics without a second trace. Geometry hits do not invent material or analytic-light behavior.

`CpuTraceSceneAdapter` is the Engine-facing extraction boundary, not a service owned by Scene or Renderer.
Owner-thread callers copy mesh streams, transforms, material properties, lights and GUID mappings into one extraction token.
Unsupported reference inputs fail explicitly. This avoids retaining mutable ECS, mesh, material, asset or proxy-cache pointers
inside the pure query core. No new runtime singleton, GPU resource or asset/serialization schema is required.

## Single-surface irradiance

`irradiance_integrator.hlsli` owns the single-sample orchestration: initial cosine ray, surface recovery,
light and environment NEE, complementary BSDF terminal ray, emitter classification and MIS.
Compile-time access macros bind it to an explicit scene context; they do not select a backend inside the ray loop.
The CPU wrapper validates requests, records requested diagnostics and accumulates float sample estimates into double sums.
`transport_step.hlsli` also supplies the contribution operation used by the existing GPU PathTrace direct-light loop.
The single-surface entry remains available for the M3/M4 reference workflow. Its scene queries and BSDF math
remain independent of the GPU resource bindings.

The result is linear HDR irradiance, independent of receiver albedo. Pure single-bounce indirect includes exactly one other
surface scatter, excluding the initial miss, direct analytic-light hit and initial surface emission. An initially emissive
surface still reflects; a terminal emitter or environment supplies incident radiance after the scatter.
LambertReference is an explicit analytic fixture profile. OpaqueGgxSingleSurfaceScatter uses the shared opaque BSDF;
its glossy contribution is not described as pure diffuse scattering.

`CpuTransportSceneAccess` borrows a completed immutable trace scene during synchronous integration and owns emitter lookup data.
It supports uniform emitter selection, finite rectangles/emissive triangles, true delta point/spot/directional lights and an
explicit constant environment. Nonzero point source radius and sun angular radius fail explicitly. GPU power-light sampling,
environment CDFs, textured materials, transmission and MNEE are not CPU parity claims.

## Shared path integration

`path_types.hlsli` defines portable value records; `path_integrator.hlsli` owns the CPU/HLSL path loop.
Compile-time adapters supply closest hits, surface direct-light/BSDF evaluation, null-event ray offsets,
terminal miss contributions and optional medium/MNEE operations. The loop owns depth and terminal-segment
sequencing, coverage rejection, emission MIS, throughput updates, roulette and first-hit guide values.
`PathTrace/path_tracer_core.hlsli::TracePath` keeps its existing signature and writes guide results through
the existing averaging/output function. Existing GPU bindings, traversal, advanced materials, environment
sampling and MNEE remain GPU adapters; this is not evidence that CPU supports those advanced features.

`PathIntegrator` exposes synchronous CPU path radiance and receiver irradiance requests using the same loop.
It borrows an immutable `CpuTransportSceneAccess`, validates inputs and accumulates sample results in double precision.
Receiver modes start with an explicit synthetic unit-BSDF surface, so incident irradiance excludes receiver albedo.
Receiver NEE includes delta lights, while cosine continuation pairs finite-emitter/environment hits with their MIS
competitors. Direct and indirect partitions classify contributions by real surface scattering, excluding the
synthetic receiver from the public scatter budget. SingleBounceIndirect retains the M3 single-surface entry.
FullIrradiance permits additional opaque surface scatters within the explicit budget.

The CPU profile remains static, untextured opaque material with uniform emitter selection and explicit constant
environment. Requests do not select a backend inside the ray loop or create a production GPU Surfel integration pass.
Standalone numerical probes can bind test-owned triangle buffers without changing Scene, Renderer or Surfel ownership.
The opaque sampler exposes direction-only sampling and a full sampler composed with the same evaluator. The GPU compatibility
wrapper consumes directions before its existing evaluation step; it does not compute an unused full BSDF weight during sampling.

## Surfel reference fill

`SurfelReferenceFill` consumes a fixed CPU point span and produces an owned complete candidate. Stable IDs are explicit;
the Surfel Feature uses point indices tied to `SurfelDebugSource::PointRevision()`. Geometry/ID hashes exclude lighting.
ManualConstant and AnalyticGradient are artificial irradiance sources with sample count zero. CpuReference uses the M3
single-bounce integrator, defaults to 4096 samples per point, and enforces a bounded total request of 16777216 samples.
The gradient is `max(0, offset_rgb + scale_rgb * dot(world_position, axis))`; invalid arithmetic fails before publication.

`SurfelGIFeature` owns configuration, applied result and operation status. Explicit synchronized owner-thread operations
build a temporary immutable scene snapshot when needed, calculate the candidate, validate point revision/identity and publish
lighting to both Debug 64B and runtime 48B CPU records. Existing upload paths own GPU buffer creation and lifetime.
No new GPU integration, per-frame reference computation, reconstruction or Placement algorithm is introduced.
The reference result contains its applied settings; editing requested settings does not relabel old data as a new result.

CSV/JSON are debug exports, not assets. They contain geometry, stable IDs, irradiance, actual sample counts, mode/profile,
seed, point/scene revisions and reproducible coefficients. JSON stores 64-bit revisions/hashes as decimal strings.
Editor controls and the explicit `render.surfel_reference` command are thin clients of the same Feature operations.
Reference configuration and provenance remain runtime CPU data; component serialization and GPU layouts are unchanged.
The Deferred path binds the runtime Surfel buffer, but `SampleSurfelIrradiance` in `deferred_lighting.hlsl` currently returns false.
It is a user-owned reconstruction hook. Reference fill does not implement it; raw Debug disks and exported values expose the filled data.

## Build and validation boundary

Standalone CPU tests link `Ailu::Math` and include the canonical algorithms without loading the Engine DLL or initializing graphics.
GPU numerical probes use a separate D3D12 executable. Production shader cooking resolves shared includes during compilation,
serializes DXIL/root signatures and loads strict package artifacts without source fallback.
The path probe's optional DXR lane owns its source-order triangle BLAS/TLAS, pipeline, shader table and fenced readback.
Unsupported hardware is a distinct exit status, not a successful three-backend comparison.

`LightTransportOidnGpuAcceptance` is an independent opt-in target using the existing CUDA/DX12 interop module. It can load
native production HDR/guides and execute the actual SDK without changing Engine's OIDN build option. Its CPU image loading
and upload are acceptance-tool behavior, not a claim about the production RenderGraph's residency or image quality.

`RayTraceGI::GetViewSampleIndex` is an owner-thread, read-only diagnostic for the RNG frame index bound to a view's
current path dispatch. Native production regression uses it with dispatch counts and ImageCaptureService native DDS
manifests to verify exact sample ranges. Capture passes read the actual raw HDR and first-hit guide resources after rendering;
they do not substitute a separate transport implementation or alter the sampling state.

CPU numerical tests, offline shader compilation, actual Compute numeric readback, image comparisons and supported-DXR execution
are distinct validation levels. Execution plans record the tested levels and explicit waivers; compilation is not image acceptance.
