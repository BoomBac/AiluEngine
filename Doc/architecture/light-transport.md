# Light transport

## Shared mathematical core

`Engine/Res/Shaders/hlsl/light_transport/` is the canonical source for portable transport algorithms.
`shared_math.hlsli` owns PCG, explicit sample seeding, ONB, cosine/GGX/VNDF sampling, PDFs, MIS,
Fresnel and light attenuation/conversion mathematics. `opaque_bsdf.hlsli` owns the opaque GGX plus diffuse evaluator and sampler.
C++ includes the same physical files through `Engine/Inc/Render/LightTransport/TransportMath.h`, in namespace
`Ailu::Render::LightTransport`. HLSL exposes their functions through the existing sampling/BRDF entry points.

`Engine/Inc/Render/ShaderInteropTypes.h` owns the C++ `Ailu::Render` aliases for HLSL-style `float2`, `float3`, `float4`, `float4x4`, `int4` and `uint`.
ShaderInterop and LightTransport reuse that mapping; HLSL uses its native types. The shared algorithms and CPU adapters use `float2`/`float3`/`uint`,
with explicit imports into the LightTransport namespace for qualified C++ callers. These are actual ALMath types, not separate vector implementations
or preprocessor type macros. The C++ compatibility layer supplies component operations; it does not emulate GPU resources.
Private compilation macros are removed at the end of each include. Logical transport records are value types,
not the GPU buffer ABI. `ShaderInterop.h` and `ShaderFeatureInterop.h` remain the authoritative GPU boundary layouts.

The math core has no Renderer, RHI, RenderGraph, asset manager, application lifecycle or mutable global owner.
Callers own inputs, RNG states, results and scheduling. Pixel/frame seeding remains an existing GPU wrapper;
explicit stable ID/sample index/seed initialization supports callers without a screen.
The legacy uint32-to-float RNG conversion is preserved, including possible rounding to 1 at its upper edge.

The old `sampling.hlsli`, `brdf.hlsli` and path-light helpers forward migrated capabilities to this core.
`material_eval.hlsli` owns resource-independent Standard Lit path-material evaluation. CPU/GPU adapters supply decoded texture samples;
emission textures replace the surface emission color, while registered triangle-light radiance retains its separate existing light semantics.
`light_sampling.hlsli` owns resource-independent finite light sampling, hit/PDF, selection-index and sun MIS mathematics.
`LightSelection.h` supplies the alias-table builder and weight estimate to both CPU access and the GPU scene upload.
GPU light wrappers retain resource loads and the existing rectangle RNG versus explicit-UV range-attenuation distinction.
`path_bsdf.hlsli` owns the existing isotropic rough/smooth dielectric, opaque/glass mixture, Fresnel/refraction/TIR,
sampled-half-vector/PDF behavior, continuous/delta classification, shading-normal fallback, origin offset and Beer-Lambert mathematics.
GPU wrappers keep resource loading and conditional RNG draws; smooth glass consumes its event draw only after selecting the glass branch.
MNEE remains in its existing GPU adapter. Shared source is not evidence of complete CPU feature parity.
Advanced glass/manifold caustic estimation and MNEE are GPU-only capabilities; CPU settings expose no MNEE switch or solver.
CPU advanced glass support is outside the approved scope. The existing opt-in basic dielectric/coverage/single-medium reference is retained,
without nested-medium tracking or colored transparent shadows. Callers must not use a basic CPU trace as an advanced GPU-material parity oracle.
GPU entry points, resource bindings, depth semantics, temporal accumulation,
denoiser guides and render ownership remain with their existing Feature/backend.

## CPU trace scene

`CpuTraceScene` owns an explicit static world-space snapshot: triangles, material/light values, stable source IDs and BVH arrays.
It reuses the Engine-owned `BVHBuilder`; standalone tests compile that source alongside the trace scene and link only `Ailu::Math`.
Construction is transactional, queries are const, and a caller-provided snapshot revision tags surface hits.
Callers serialize construction/replacement against queries; independent readers may share a completed immutable snapshot.

Triangle closest/any queries use masks, normalized world rays and `[t_min,t_max)`, preserve original IDs across BVH reordering,
and distinguish world-winding geometric normals from front-face-oriented shading normals. Legacy profiles align authored shading normals
to winding; the explicit StandardSurface profile retains the authored shading hemisphere to match the GPU path. `LoadSurface` restores attributes from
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
Its default reference profile supports uniform emitter selection, finite rectangles/emissive triangles, true delta point/spot/directional
lights and an explicit constant environment. Nonzero point source radius and sun angular radius fail explicitly in that profile.
Explicit `kGpuUniform`/`kGpuPower` profiles add production finite point/spot, finite-angle sun, alias PMFs and registered textured emitters.
The Engine extraction adapter records the same seven-point textured-emitter candidate membership as GPU scene extraction.
Registered emission is constant times texture; an unregistered surface still uses the surface material's texture-replacement semantics.

`environment_sampling.hlsli` owns cube direction/UV, solid-angle/Jacobian, rotation, float CDF normalization/search and PDF mathematics.
`CpuEnvironmentSnapshot` owns six decoded linear mip-zero faces and a CDF; transport access copies an explicitly supplied snapshot.
CDF environment sampling consumes selection plus two jitter draws; the legacy constant environment keeps its two-draw sequence.
The Engine snapshot adapter accepts filled CPU-backed `CubeMap` inputs without GPU access. Explicit generated-environment overloads accept a
single cube `RenderTexture` or `EnvironmentRuntimeData`: on the owner/main thread after the producer graph is submitted, they synchronously read
the actual six mip-zero faces through `RenderTexture::ReadBack`, decode owned linear texels and build the same CPU CDF. Runtime rotation/intensity
remain snapshot metadata and are applied once by evaluation, not baked a second time. Extraction retains no GPU/asset/runtime pointer.
This supports generated latlong/procedural/fallback outputs using the actual producer results; it does not implement a GPU-free CPU sky generator.
Only explicit extraction needs the graphics device. Subsequent CPU integration and the original asset-backed extraction remain independent of it.
The DX12 readback compacts copy-footprint rows, waits for the GPU and restores tracked Common state; callers must not read an unsubmitted producer
or mutate the published source while extracting. This is not a per-frame operation or a global backing cache. Engine fallback faces are explicitly black.
CPU cube sampling uses the three-face reference corner average. Native corner sampling has not passed the M6 B numeric gate;
these opt-in APIs do not establish full environment or three-backend parity. MNEE remains unsupported on CPU.

## Shared path integration

`path_types.hlsli` defines portable value records; `path_integrator.hlsli` owns the CPU/HLSL path loop.
Compile-time adapters supply closest hits, surface direct-light/BSDF evaluation, null-event ray offsets,
terminal miss contributions and optional medium/MNEE operations. The loop owns depth and terminal-segment
sequencing, coverage rejection, emission MIS, throughput updates, roulette and first-hit guide values.
`PathTrace/path_tracer_core.hlsli::TracePath` keeps its existing signature and writes guide results through
the existing averaging/output function. GPU bindings, traversal, environment resource access and MNEE remain backend adapters;
the explicit CPU material profiles below define their supported capabilities.

`PathIntegrator` exposes synchronous CPU path radiance and receiver irradiance requests using the same loop.
It borrows an immutable `CpuTransportSceneAccess`, validates inputs and accumulates sample results in double precision.
Receiver modes start with an explicit synthetic unit-BSDF surface, so incident irradiance excludes receiver albedo.
Receiver NEE includes delta lights, while cosine continuation pairs finite-emitter/environment hits with their MIS
competitors. Direct and indirect partitions classify contributions by real surface scattering, excluding the
synthetic receiver from the public scatter budget. SingleBounceIndirect retains the M3 single-surface entry.
FullIrradiance permits additional real surface scatters within the explicit budget.

`CpuTransportJobs` is an explicit JobSystem adapter; it does not change the serial integrator APIs or initialize a global job pool.
Its synchronous parallel entry points divide a sample range into fixed-order chunks (default 256 samples), keep at most twice the worker count
in flight (capped at 128), join each wave, observe every `WaitHandle` exception and reduce partial sums in chunk order.
The same sample indices, seed initialization and shared path loop are used. Total and partition accumulation use double-precision CPU sums;
floating-point grouping differs slightly from the serial accumulator. This does not change per-sample GPU formulas.

The asynchronous Surfel CPU fill takes owned point/settings values and a `shared_ptr<const CpuTraceScene>` with matching revision;
it never captures `Scene`, `SurfelGIFeature`, UI or Editor objects. A leaf processes at most 256 samples for one point. Bounded lane continuations
submit the next leaf without a waiting coordinator job, so a JobSystem waiter that steals work can execute only one bounded leaf at a time.
Workers write their assigned partial slot; final point order and chunk order determine the double-precision reduction and stable output.
Cancellation stops scheduling future leaves; already running leaves finish, and `Cancel` does not join or wait.
Progress/completion callbacks can run on a worker and are notification/data sinks only; UI mutation and Feature publication stay on the owner thread.

`CpuTraceSceneProfile::kStandardSurface` and `ECpuIrradianceProfile::kStandardSurface` are paired explicit opt-ins for the existing
transmission/coverage model. Snapshot values include opacity, IOR, transmission and absorption; material evaluation happens once at the restored UV
and is carried by the transport hit. Engine extraction uses the same reflected `Material::GetFloat`/`GetPathTracerSigmaA` access as production
scene preparation for IOR, transmission and attenuation. New inputs and samplers remain validated; the Engine adapter retains its nonzero-anisotropy rejection.
StandardSurface Engine extraction also rejects negative-determinant transforms: the current GPU local-normal recovery and world-winding front-face
conventions disagree for those instances, and the world-only CPU snapshot cannot reproduce that convention safely. Legacy reference extraction is unchanged.
Only alpha-blend surfaces multiply base texture alpha by material opacity. Alpha-test surfaces are opaque to this path, matching its current GPU behavior.

The shared loop rejects uncovered surfaces before depth/guide/emission handling, retains prior MIS and current medium across null events,
and retains the existing bounded segment count. The CPU path adapter flips raw geometric normals on backfaces, then uses the same shading-normal
fallback and geometric offset as GPU. StandardSurface primary/subsequent/shadow rays respect the production minimum `t_min = 0.001`;
explicitly larger caller primary minima remain honored. Shadow visibility remains geometric TraceAny, including glass and partial coverage.
There is no colored transparent shadow implementation.

Medium state starts as air, changes to material sigma on a front-face transmission and to zero on a back-face transmission, and stays unchanged
on reflection. This is the existing single-current-medium approximation, not a nested medium stack. StandardSurface SingleBounceIndirect uses the
shared path loop with the synthetic receiver plus one real scatter, excluding its direct partition; the older low-level M3 entry rejects this profile
explicitly. The default Surfel/reference entry remains on its original opaque profile.

The default Engine extraction profile remains static, untextured opaque material with uniform emitter selection and explicit constant
environment. An explicit `kTexturedOpaque` C++ extraction profile adds owned CPU texture mips for base color, roughness, metallic and surface emission.
`CpuTextureSnapshotAdapter` reads the exact filled ordinary/imported CPU backing and uses the existing DirectXTex decoder for supported
float/normalized/BC color formats. Resolved texture format owns RGB sRGB decoding; alpha stays linear. Integer/depth/typeless formats,
missing mip data and non-finite texels fail explicitly. No GPU readback or global texture residency/cache is introduced.
Completed scene construction deep-copies all texture and material data; extraction records texture pixels, format semantics and slot sampler state in its revision.
Texture sampling uses explicit LOD zero plus request-owned manual mip bias and native sampler bias, with point/bilinear/trilinear and explicit address modes.
Native anisotropic SampleLevel parity and arbitrary sRGB border precision have not passed the numeric gate and are explicitly rejected by scene/sampler validation.
The sRGB border profile accepts exact zero/one components; absent resource channels retain the GPU zero/one defaults during border sampling.
Nonzero constant emission with an emission texture requires the explicit GPU-light profile and is rejected by default reference transport access.
Texture-only emission with a zero constant stays outside that light table and is evaluated by the terminal surface material path.
This opt-in does not widen the existing Surfel Inspector/reference extraction profile or claim complete CPU/GPU feature parity.
Requests do not select a backend inside the ray loop or create a production GPU Surfel integration pass.
Standalone numerical probes can bind test-owned triangle buffers without changing Scene, Renderer or Surfel ownership.
The opaque sampler exposes direction-only sampling and a full sampler composed with the same evaluator. The GPU compatibility
wrapper consumes directions before its existing evaluation step; it does not compute an unused full BSDF weight during sampling.

## Surfel reference fill

`SurfelReferenceFill` consumes a fixed CPU point span and produces an owned complete candidate. Stable IDs are explicit;
the Surfel Feature uses point indices tied to `SurfelDebugSource::PointRevision()`. Geometry/ID hashes exclude lighting.
ManualConstant and AnalyticGradient are artificial irradiance sources with sample count zero. CpuReference uses the M3
single-bounce integrator, defaults to 4096 samples per point, and enforces a bounded total request of 16777216 samples.
The gradient is `max(0, offset_rgb + scale_rgb * dot(world_position, axis))`; invalid arithmetic fails before publication.

`SurfelGIFeature` owns configuration, applied result and operation status. Submission runs on the owner thread: it validates the request,
copies point/settings data and builds a temporary immutable CPU trace snapshot when needed, then accepts a `CpuSurfelFillJob` without waiting
for its trace leaves. The request ID, point revision, scene weak lifetime/edit revision and immutable snapshot revision identify that request.
Worker completion enqueues owner-thread work through `MainThreadDispatcher`; progress updates a thread-safe data sink. Neither holds a Feature pointer.
The worker validates snapshot revision; the owner polls the request and checks request ID, point identity/revision and scene lifetime/edit revision, then transactionally
publishes the complete successful candidate to both Debug 64B and runtime 48B CPU records. A stale/failed/cancelled result never partially publishes.
Cancellation/reset/scene replacement requests cancellation and prevents later publication; they do not synchronously join in-flight leaves.
`EngineRuntime` drains JobSystem work before destroying the pool. Feature/Scene owners may retire earlier because leaves retain their own inputs.
Existing upload paths own GPU buffer creation and lifetime.
No new GPU integration, per-frame reference computation, reconstruction or Placement algorithm is introduced.
The reference result contains its applied settings; editing requested settings does not relabel old data as a new result.

CSV/JSON are debug exports, not assets. They contain geometry, stable IDs, irradiance, actual sample counts, mode/profile,
seed, point/scene revisions and reproducible coefficients. JSON stores 64-bit revisions/hashes as decimal strings.
Editor controls and the explicit `render.surfel_reference` command are thin clients of the same Feature operations. Fill reports accepted/pending
immediately, exposes completed/total sample progress for CPU reference and sends completion/failure notification; Manual/Gradient remain tiny jobs
with zero ray-sample progress. Automation polls status by request ID instead of blocking on a full bake.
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
