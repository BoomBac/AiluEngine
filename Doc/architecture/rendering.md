# Rendering Architecture

## Purpose

本文档描述 AiluEngine 当前主要 rendering data flow，并明确新旧路径。

Environment cubemap generation initializes its six camera constant buffers with no exposure-history texture and scalar
pre-exposure 1: generated radiance is independent of the active view exposure. SSAO bilateral blur kernels each bind/read
the normal GBuffer explicitly; the Gizmo billboard pass declares and binds fog accumulation when available. These reads
must remain in RenderGraph so resource lifetime and transitions cover the actual shader accesses.
The cubemap generation pass owns a validated builtin cube mesh Ref throughout recording/execution; callbacks do not
depend on locking a mutable global weak mesh snapshot at draw time.

### Standalone window presentation

`RenderPipeline::SetWindowPresentation(true)` opts into presenting the primary camera output to the main Application
window. Player enables it before rendering; Editor leaves it disabled and consumes presentation textures through its
views. Offscreen rendering skips window UI/presentation commands.

This path records UI after scene output is ready. The renderer's final texture already has SRV preparation; the window
command buffer samples it into the current backbuffer. Native UI seeds its sRGB composite from the same scene texture
and uses load actions for subsequent widgets, preserving the scene beneath controls. Existing RHI submission and
swapchain state tracking own transitions and presentation; no ImGui backend is required.

### PathTracing denoiser contract

`GIPass` owns an instance-local `PathTracingDenoiserHost`. The independent reflected `EPathTracingDenoiser` setting
defaults to None; missing properties in existing assets retain that constructor default. Backend/mode switches,
history reset, target recreation and shader asset revision changes invalidate its generation. Input/output contain
GPU graph handles, generation, backend identity, dimensions and SPP; no CPU image contract is required.
The None path creates no SDK resources. The optional OIDN CUDA backend initializes on the background task pool,
packs current Reference HDR to shared buffers and publishes a separate double-buffered HDR preview only after
CUDA and DX12 Unpack complete. Unsupported/OFF configurations retain the original source. Debug GI captures
one selected handle for both setup Read and execute Blit;
temporal Debug1-5 keep priority over a backend output. Reference history is never overwritten by this host.
Quality and SPP cadence are reflected settings. Diagnostics are copied under a feature-local mutex for UI readers.
Feature activation is virtual; RayTraceGI sends an atomic activation notification and revision to invalidate work
without mutating the render-owned backend from UI. Sessions retire through the DX12 context before graphics shutdown.
The standalone DX12/OIDN interop and synthetic RenderGraph smoke executables are separate validation paths.

`RayTraceGI::_denoiser_use_guides` optionally enables first-hit guides for OIDN Reference previews; it defaults
to false for existing assets. Compute and DXR use the same `TracePath` hook after stochastic coverage acceptance
and before reflection/refraction. Each sample stores illumination-independent albedo (glass uses one) and a unit,
incident-facing world-space shading normal, then averages both over the same Reference samples. Misses and analytic
emitters contribute zero; alpha tracks surface coverage. The accumulated normal remains a signed vector mean,
not a renormalized or display-encoded normal. Guide activation changes reset Reference history and denoiser generation.
Guide textures are owned by GIPass and exist only while the optional Reference path is enabled; None/Realtime bypass it.
The private Pack pass snapshots color/albedo/normal into separate float4 planes of one shared input buffer; CUDA
imports that allocation once. Guides are stochastic, so the RT filter uses `cleanAux=false`. Feature changes retire
the old session before creating a new filter. Color-only remains the default pending scene quality acceptance.

主要入口：

- `Engine/Inc/Render/RenderPipeline.h`
- `Engine/Inc/Render/Renderer.h`
- `Engine/Inc/Render/RenderingData.h`
- `Engine/Inc/Render/Features/RenderFeature.h`
- `Engine/Inc/Render/RenderGraph`
- `Engine/Inc/Render/GraphicsContext.h`

### Postprocess exposure

`PostprocessStack` selects the upscaled, TAA, or scene HDR color and records histogram metering before Bloom.
`AutoExposurePass` builds a 64-bin log2-luminance histogram from sparse samples, clips configured percentiles,
and adapts exposure in EV space. Average metering counts samples evenly; center-weighted metering weights center
samples more heavily. Target EV limits and independent brighten/darken rates are configured by the Postprocess Volume.
Older settings that omit the directional rates use the legacy shared adaptation speed. Per-camera R32_FLOAT ping-pong
textures hold the adapted EV on the GPU. The pass
does not read exposure back to the CPU. `ToneMappingPass` declares the EV texture as an SRV dependency and applies
`exp2(EV)` to the post-Bloom HDR input; Legacy Manual continues to use the existing scalar exposure. Manual Physical
uses the camera's physical exposure multiplier. Priority modes solve shutter, aperture, or ISO virtually for the
current frame, without mutating serialized camera settings. In RenderGraph views, Physical modes pre-expose scene HDR
color before writing it: Manual Physical uses its configured multiplier, while automatic modes sample the previous
stable per-camera EV history texture through the camera bindless SRV. The current frame's adapted EV is produced only
after scene rendering, so it becomes the next frame's pre-exposure. Histogram metering removes the prior EV;
ToneMapping applies current display exposure divided by current pre-exposure. TAA rescales history between the two
pre-exposure values and invalidates history when the exposure mode changes. Bloom filters the full HDR input without
a brightness threshold and composites in the pre-exposed domain. Each upsample loads the existing finer mip and blends
it equally with the filtered coarser mip, preserving constant-color gain independently of pyramid depth. Both the sampled
coarser mip and the finer RTV's existing contents are declared graph dependencies. Final composition remains additive
(`source + intensity * bloom`), so a uniform input has gain `1 + intensity`. Probe rendering and Legacy Manual keep P=1.
Physical exposure converts SceneLinear luminance to approximate cd/m² through
`AutoExposureSettings::_scene_luminance_to_cd_m2`. The default 683 reverses the fixed 683 lm/W factor used when
photometric light inputs are converted to radiometric shader values; Manual Physical applies this scale before its
EV multiplier, while Auto measures in cd/m² and converts the resulting multiplier back to the SceneLinear domain.
The coefficient is configurable and affects Physical modes only. This is a source-derived white-light approximation,
not a measured calibration for sky, IBL, emissive, or legacy contributions; gray-card and light-domain validation is
recorded separately in the active Physical Camera ExecPlan.

When enabled in the active Postprocess Volume, `DepthOfFieldPass` follows exposure metering and runs before Bloom
and ToneMapping. It reads the upscaled/TAA HDR color plus device depth, converts depth to linear eye distance using
the active camera near/far planes, and derives a bounded circle of confusion from sensor height, focal length,
aperture, and focus distance. The default is disabled; a zero maximum CoC bypasses the effect. The pass owns six
materials and records half-resolution signed-CoC/color prefiltering, separable foreground-support dilation, separate
far/near polygonal gathers, and full-resolution composition. RGBA16F intermediates retain signed CoC and premultiplied
foreground coverage; the final output retains the existing HDR/pre-exposed domain. Each gather uses 256 deterministic
area-uniform polygon samples and layer-conditioned color reconstruction. Near support extends across sharp-pixel
boundaries; visible non-near neighbors approximate the background behind near edges before coverage composition.
Fully occluded surfaces cannot be recovered from screen-space inputs. There is no DOF temporal history. SceneView
and Camera Inspector expose focus distance and aperture even in Legacy exposure mode because those lens values
also control depth of field.

`LensFlarePass` is owned by `PostprocessStack` and runs after depth of field, before Bloom, when the active
Postprocess Volume enables `LensFlareSettings`. The settings contain a serialized list of Ghost/Halo elements,
including per-element placement, shape, intensity, color, and chromatic-aberration parameters. The pass uploads
that list to a structured GPU buffer, reads the SunVisibility output, and additively writes flare contribution
into the current HDR CameraColor using RenderGraph RTV load/store access; it creates no intermediate color target.
It issues one procedural instanced draw using a structured buffer with a 64-byte record per element. `LensFlareVS`
generates each quad from the no-jitter projected sun position and per-element placement/radius data, with
aspect-corrected dimensions. `lens_flare.hlsl` evaluates Ghosts as soft discs and Halos as Gaussian annuli; Ghosts
can use a circular or rotated N-blade aperture profile and select Gaussian Aperture, Soft Rim, or Multi Lobe
programmatic brightness profiles. Off-axis Ghosts can stretch or compress along the optical axis and intersect their
aperture with a shifted pupil mask for cat-eye clipping; both controls default to zero. Ghost-specific parameters
default to the prior Gaussian appearance, and Halo evaluation remains unchanged. The normalized profile radius and
edge width control shape, and chromatic aberration offsets the profile radius per color channel.
This is a screen-space artistic approximation,
not a physical lens simulation. SunVisibility tests 32 samples over the projected sun disk with texel-addressed depth
loads using the depth texture's own dimensions. The setting defaults off, so existing Postprocess Volumes keep their prior output.

The layered DOF path has Debug build, runtime shader, named-pass capture and controlled image validation;
see the Physical Camera M7 execution record. Motion, vendor upscaling and GPU performance remain unverified for DOF.
The wider exposure/SR path still requires runtime visual acceptance. The RenderGraph DLSS/FSR bridge records the SR
input domain and P. GPU-auto
inputs are normalized to scene-linear before vendor evaluation and restored to the frame's pre-exposed domain before
PostprocessStack; manual/legacy inputs retain their known scalar P. The non-RenderGraph path keeps P=1 and does not
enqueue the RenderGraph SR bridge. Vendor runtime/resource-format and image acceptance remain open. Sky, IBL, emissive,
and UnitlessLegacy calibration also remains open.

## Current high-level flow

### Raster thin glass

Standard Lit transparent materials with `_Transmission > 0` use straight screen-space background transmission
in `forwardlit.hlsl`. Live Link routes transmissive materials to the transparent queue independently of alpha;
manually authored materials must use the Transparent surface type. Coverage alpha remains independent of transmission.

When a visible transparent material has transmission, `ForwardPass::OnRecordRenderGraph` records a
`ThinGlassSceneColor` HDR snapshot immediately before `TransparentPass`. The graph owns this per-view transient;
the forward pass explicitly reads it and binds `_ThinGlassSceneColor`. This works with TAA disabled
and never reads from its active color render target. The snapshot includes earlier opaque, cloud and Sprite passes.

Transmission reduces the diffuse lobe and composites tinted background throughput with IOR-based dielectric reflection.
IOR=1 produces no dielectric reflection. Ordinary shading retains existing BRDF defaults. Surface fog is applied
without fogging the captured background a second time. Asset previews and the legacy non-RG path retain ordinary shading.

This first model has no physical refraction offset, glass thickness/absorption or ordered multilayer transmission;
all glass samples the same pre-transparent snapshot. Shadow maps still use the existing opaque/alpha-test caster policy.

Postprocess overlays (PickBuffer, selection outline, GizmoPass and EditorDebugPass) explicitly load their existing
final color/depth attachments before drawing. They preserve the scene independently of transient texture load defaults.
When postprocessing produces a larger color output (DLSS SR), `PostprocessOverlayDepth` point-samples the scene depth
into a matching DSV. Depth-tested overlays use `RenderingData::FinalDepthHandle()` and the final color dimensions;
the original scene depth and render viewport remain at the scene input resolution. This avoids DX12 clamping the
overlay viewport to the smaller scene depth attachment.
The overlay depth copy uses its own `postprocess_overlay_depth.hlsl` shader/pass 0, leaving the shared Blit shader
unchanged. Shader pass metadata must be declared inside the `//info begin` / `//info end` block.

`RenderingData` value-initializes its graph handles so the first frame cannot select an unproduced temporal output.
Overlay consumers receive the depth version written by the producer (`GetTexture` after registration), rather than
the creation-time v0 handle, which has no producer. A graph validation failure can skip one-time environment work;
this must be fixed at the invalid access rather than hidden by changing the SkyView update schedule.

当前主要路径可以概括为：

```text
Application
  ↓
RenderPipeline
  ↓
Renderer
  ↓
Scene extraction / material / light / view preparation
  ↓
ScenePrimitive / PrimitiveData / ViewRenderData
  ↓
RenderFeature / RenderPass
  ↓
RenderGraph
  ↓
GraphicsContext
  ↓
RHI / DX12
```

`RenderPipeline` 负责 frame/camera-level orchestration。

`Renderer` 负责单个 renderer 的 scene/view preparation 和 pass/feature orchestration。

RenderGraph 负责 pass/resource dependency、资源访问和执行计划。

GraphicsContext/RHI 负责 GPU execution。

## RenderPipeline

当前 `RenderPipeline` 负责：

- renderer ownership；
- camera list；
- frame resources；
- preview camera；
- per-frame setup；
- UI record coordination；
- render thread frame pending state；
- invoking `Renderer::PrepareFrameViews`；
- invoking `Renderer::Render`。

### Legacy/transitional structures

`RenderPipeline` 仍保留：

```text
RenderObject
VisibilityObject
RenderNode
ViewEntity
FramePacket camera data
_render_objs
_visiblity_objs
CollectViews
CullView
UpdateRenderObject
UpdateVisibilityObject
ProcessPendingRenderObjects
```

但当前 `RenderPipeline::Setup()` 中旧的 collect/update job 路径已被注释掉。

当前正常 frame path 会调用：

```text
Renderer::PrepareFrameViews
Renderer::Render
```

因此：

**不要基于上述旧 RenderPipeline scene representation 开发新的 rendering feature。**

它们应视为 legacy/transitional code，除非任务明确是删除、迁移或兼容。

### Game UI output composition

Game HUD widgets are regular `UI::Widget` instances owned by `GameUIService`; they are marked with
`Widget::SetGameUI(true)` and bound to a dedicated LDR sRGB `GameViewOutput` surface owned by `RenderPipeline`.

Per frame, after camera rendering:

1. `RenderPipeline` blits camera target 0 (display-linear presentation texture) into `GameViewOutput`.
2. `UIRenderer::RecordGameUI` submits only game widgets into `GameViewOutput` in layer order with the
   render-target load action set to `kLoad`. The pass uses a dedicated `GameUI` command buffer.
3. The editor overlay pass (`UIRenderer::Record`) skips game widgets; the editor GameView displays
   `RenderPipeline::GetGameViewTarget()`, which is `GameViewOutput` while game UI exists and camera target 0 otherwise.
4. The packaged Player seeds its backbuffer from `GameViewOutput`, so Editor Play and Player share scene
   encoding, HUD layering and blending semantics.

The game widget pass must not run in the same command buffer that samples `GameViewOutput`, and UI record is
executed serially whenever game UI exists (the editor normally records UI in parallel with camera rendering).
`SceneView` continues to display raw camera target 0, so editor-only gizmos/scene views never include the HUD.
Game UI uses a 1:1 viewport-sized layout in the first milestone; design-resolution scaling belongs to the
UI scaler work.

## Renderer

当前 `Renderer` 负责较多职责：

### Scene extraction

包括：

```text
BuildScenePrimitives
PrepareScene
PrepareSceneRenderData
PrepareMaterial
PrepareLight
```

核心 CPU-side scene representation 包括：

```text
ScenePrimitive
PrimitiveData
PrimitiveGIData
SceneRenderData
ViewRenderData
```

`_scene_primitives` 已被多处实际消费，包括 Editor picking、DDGI、SurfelGI 和 ray-tracing scene proxy。

这是当前应优先扩展的 scene rendering representation。

### View preparation and culling

Renderer 负责：

```text
PrepareViews
PrepareFrameViews
DispatchViewCulls
Cull
shadow set culling
```

新的 view/culling 功能优先接入这条路径，而不是旧 `ViewEntity`。

### Systems and passes

Renderer 当前直接拥有：

```text
EnvironmentSystem
StaticDiffuseProbeSystem
ShadowSystem
```

以及大量 concrete pass / feature。

这说明 Renderer 目前仍是较重的 orchestrator。

新增可选功能时优先考虑：

```text
RenderFeature
→ one or more RenderPass
→ RenderGraph record
```

不要无必要继续扩张 `Renderer` 的具体 feature 成员列表。

## RenderFeature

`RenderFeature` 是当前较合理的可选渲染扩展点。

The Streamline DLSS and optional FidelityFX FSR DX12 backends share one temporal-mode resolver and RenderGraph SR
feature. The resolver selects the effective mode and render size before `PrepareRenderFrame`, so jitter and frame
resources use the selected input dimensions. The pass evaluates SR after color/depth/motion-vector production and
before postprocessing; postprocessing reads the upscaled color handle and derives source dimensions from the graph
texture description. TAA history is invalidated while either SR mode is active. The pass records a spatial upscale
fallback before native SDK evaluation. Both vendor callbacks consume a value snapshot captured during graph recording;
DLSS captures the no-jitter projection/reprojection matrices, camera basis, dimensions, quality and reset revision as
well as frame index, jitter and exposure. Deferred native recording does not retain or reread the Camera. DLSS viewport,
failure and history identity use the existing Camera runtime identity, independently of serialized or content identity.
The engine motion texture stores current-minus-previous UV displacement. DLSS uses a negative unit scale when camera
motion is already present, converting to the previous-minus-current displacement passed to NGX; FSR similarly uses a
negative render-size scale for pixel-space motion. The source texture keeps its existing engine-wide convention.
Scene View's camera settings expose FSR beside DLSS in the upsampling selector;
The camera stores a shared super-resolution mode (Off, DLSS or FSR) and quality (Quality, Balanced, Performance
or Ultra Performance). DLSS maps the shared quality to its supported modes; FSR supports all four qualities. The
selected FSR quality drives the SDK render-resolution query and resulting dispatch dimensions.
When a SceneView temporal upscaler changes resolution, its postprocess overlay depth is rasterized at presentation
resolution with a command-local stable camera snapshot. It prefers existing opaque/alpha-test DepthOnly passes;
when a material has no such pass, a depth-writing opaque GBuffer pass is replayed with no color targets bound.
The latter preserves the material's vertex deformation and pixel clip; discarded MRT-output warnings are expected.
The depth attachment keeps the scene depth/stencil format, and the snapshot uses presentation screen dimensions.
The original camera binding is restored after recording. This keeps stable grid/gizmo occlusion independent of
jittered low-resolution silhouette coverage; merely offsetting a point-sampled depth copy cannot remove that quantization.
Views whose opaque materials provide neither a depth-writing DepthOnly pass nor a depth-writing GBuffer pass retain
the depth-copy fallback, sampled with the UV jitter offset; that fallback cannot guarantee stable silhouette occlusion.
This extra depth work is limited to the eligible SceneView SR path; it does not add TAA or change the vendor color input.
Validation includes FSR/DLSS dispatch, independent camera/object MV directions, native state replay, Main/Scene output,
two-theme native selector interaction and scoped InfoQueue/GBV. Exact binaries, fixture coverage and remaining gates
are recorded in the active FSR ExecPlan; this is not a general material/animation or performance certification.

适合：

- SSAO；
- TAA；
- DDGI；
- Surfel GI；
- terrain；
- ray tracing feature；
- sprite rendering 等。

未来 plugin system 若允许渲染插件接入，优先考虑注册/注销 RenderFeature 或更高层 factory，而不是 plugin 直接修改 Renderer 内部容器。

当前 `VolumetricFog` temporal light history 按 `Camera::HashCode()` 保存在 feature 实例内，每个常规相机有独立
的双缓冲 3D light texture 和上一帧相机参数。相机切换、cut、投影/深度范围变化及 temporal 重新启用会使 history
失效。Cubemap face 使用独立 scratch texture，并明确关闭 temporal reuse。

Froxel XY dimensions are derived from the current renderer viewport using the feature's configurable pixel tile size;
Z slicing uses the runtime depth of the froxel textures. A viewport or quality layout change recreates the light,
accumulation, and per-camera history textures, which resets temporal history.

### Surfel reconstruction

`SurfelGIFeature` owns transient geometry and lighting pools. The 96-byte C++/HLSL `SurfelData` includes a persistent
target radius; it is not reflected or serialized scene data. Maintenance preserves zoom-out detail, limits refinement
to `0.97^(60*dt)` radius reduction, and delays finer grid indexing until the current radius fits its 0.7-cell bound.
Birth/retirement and lighting histories remain attached to the existing point.

The GBuffer pass also writes `_SurfacePrimitiveIdentity`, a single-sample R32_UINT attachment containing the current
primitive index plus one. Zero denotes no supported surface. Identity uses the same raster sample, depth and alpha test
as normal/depth data; candidate creation uses integer `Load`, never filtered or adjacent-pixel identity. Transparent and
custom shaders without this output do not create owned surfels. This attachment is transient and reset between graphs;
views without a GBuffer skip candidate/coverage work. An MSAA identity resolve is not implemented by this single-sample path.

`ScenePrimitive::_entity_identity` preserves the complete ECS handle including generation; `_entity_id` remains a legacy
32-bit GPU/skinning index. `SurfelSurfaceOwners` belongs to the feature and maps full entity/submesh/component-kind keys
to reusable slots with generations. Scene weak lifetime tokens distinguish clones and address reuse. Mesh/draw geometry,
vertex/index content revisions, skin version and surface-visibility revisions invalidate the old generation.
Standard opaque material radiometry preserves geometry anchors; alpha/custom properties, shader identity, keywords, culling and surface type are conservative visibility revisions. Exhausted generation slots are not reused. These identities are transient, not serialized asset fields.

Surfel candidates (72 bytes) retain owner slot/generation; committed points store local position/normal and transform revision.
An owner snapshot (160 bytes per entry) updates rigid anchors and inverse-transpose normals before grid construction/query.
Radius scales by the ratio of transform Frobenius norms; mirror, singular and nonfinite transforms are rejected. Deleted,
disabled, replaced or deformed owners recycle immediately rather than retaining a visual fade for nonexistent geometry.
Skinned points currently invalidate/resample on revision changes; they do not follow bone-local anchors.

Owner and primitive-to-owner tables use retained immutable upload versions (`SetPersistentData`), including publication after
asynchronous buffer creation. Command recording retains the selected version through the existing fence protocol. Unchanged
snapshots do not dispatch a pool update. Pending changes survive resource/shader readiness waits; queries stay disabled until
the required owner kernel is ready. Manual placement pauses do not pause ownership updates. The RT geometry cache remains
feature-owned and synchronized through its existing proxy; changing scenes resets surfel identity/pools, not shared mesh geometry.

Deferred reconstruction blends all supported cascades with a broad C1 radial kernel. Its radius floor is six base cells
(7.5 for fallback), independent of finer placement. Query bounds use the same floor. Coverage describes estimator support,
not occlusion: normalize interior estimates, blend the all-cascade fallback, and fade only at the outer support boundary.
Plane/normal rejection still separates surfaces. Confidence includes the lighting/contribution weight so a lone newborn
or retiring point cannot cancel its fade through normalization. Inherited lighting hands over to its sampled estimate
above 256 traced samples. Static history uses an unbiased running mean. The displayed estimate follows that target with a
`1-0.75^(60*point_dt)` response; traced estimates and inheritance donor data remain separate. This short filter reduces
low-SPP update jumps without feeding filtered output back into tracing. `point_dt` is the time since that point's last actual ray update,
bounded to one second for response evaluation; it does not assume every point receives service every frame.

`SurfelLightingChanges` consumes the existing extraction snapshots once per feature update, rather than scanning Scene/ECS again.
It compares full entity/part keys, accepted transforms, geometry revisions, material revisions, unified lights and environment state.
Ordinary opaque standard-material changes mark old/new world bounds expanded by the maximum GI ray distance. Finite analytic lights
mark old/new ranges expanded by that distance. The GPU also includes the surfel ray-origin bias. These domains describe possible
one-bounce dependencies, not just the changed object's own points. Geometry/transform/alpha/custom-material changes, directional lights,
environment changes and unbounded triangle lights conservatively mark all points because remote shadow dependencies are not bounded
by the changed object's AABB. More than 16 regions falls back globally; this fits the existing 1024-byte compute constant-buffer limit.

A marked point retains its displayed estimate and lifetime sample count, drops the obsolete inherited seed, and uses a bounded
64-ray history count for subsequent updates. The responsive blend is `1-(15/16)^(60*point_dt)`, matching the previous nominal
60 Hz/four-ray response. This estimate is exponential, not an unbiased static sample mean. Unaffected points keep their full accumulation.
The 80-byte lighting record separates lifetime samples, effective history count, progressive sequence cursor, cursor wrap epoch,
last update tick/sequence and relative estimate change. Each 20-bit sequence block gets a different scramble instead of restarting
  an identical finite sequence. History limiting never restarts the primary ray sequence. A point stays responsive until its lighting record is recycled or fully cleared; stationary noise
after a change remains a quality tradeoff, not a claim of unlimited convergence.
Surfel hit-light selection and reflected-sky sampling use the same absolute ray cursor and wrap epoch as the primary sample,
so regrouping a fixed sample stream into different rays/update does not reseed those secondary random streams from render frame numbers.

Scene/pool changes, sampling-distance or compute-artifact compatibility changes, and re-enabling lighting perform a full clear.
Shader readiness checks preserve pending work; queries are gated while lighting kernels are unavailable or a required full clear has not been recorded. A failed recompile may retain the previous compatible Ready artifact under the shader system's existing contract; that case
continues tracing and does not clear history. A successfully published different artifact triggers the compatibility clear.
Merely replacing an asynchronous TLAS object does not erase all history. CPU/HLSL
record layouts must still match the application binary; arbitrary hot edits to a structured-buffer stride are not a supported migration.
`RequestLightingStats` requests a feature-local asynchronous snapshot of reset reasons/count, current domain, affected/unaffected valid
points, retained-history point count, mean history-count retention ratio and oldest update age.
The retention ratio averages per-point new/previous history counts using 10-bit fixed point; it is not a sum of lifetime traced rays. Automatic snapshots also run every 300 graphics frames. Readback callbacks
retain only shared snapshot storage protected by a mutex, not the feature or Scene; there is no synchronous per-frame GPU readback.
Snapshot frame numbers and reason bits delimit the evidence; a later no-change snapshot is not a cumulative count of earlier local changes.
For responsive points the bounded history count is diagnostic: elapsed time determines the actual estimator weight, so that count does not
represent a fixed effective sample size when update intervals or rays/update differ from the nominal 60 Hz/four-ray case.

Surfel presentation time belongs to the feature. It consumes the existing per-scene `_DeltaTime.x` snapshot once per graphics frame,
not once per view. It stores fractional ticks on the CPU and publishes a wrapping uint32 clock at 4096 ticks/second. Birth and retirement
use a `32/60` second transition; the old geometry frame word now stores its transition tick, without changing the 96-byte geometry stride.
Unsigned subtraction preserves short elapsed intervals across clock wrap. First use, pool recreation and return after absent graphics frames
discard elapsed catch-up; finite contiguous dt is clamped to [0, 0.25] seconds. Scene simulation pause does not pause Editor presentation time.
Maintenance applies radius decay at most once per graphics frame. A camera cut can change placement targets but cannot multiply ray budget.
Placement binds its common compute parameters at the first executing pass for each view; individual dispatches retain binding snapshots.
Kernel-specific depth/normal inputs and maintenance dt are still set at their consuming passes. When manual placement is paused, no owner
update or grid rebuild is pending, and the previous mutating frame's deferred frees have been drained, placement only clears frame statistics.
Pool recreation re-arms this cleanup; spawning, migration and owner updates keep bookkeeping active, including one following drain frame.
At zero spawn-coverage threshold, every candidate would fail the shader's coverage predicate, so candidate generation is skipped;
maintenance, owner updates and required grid rebuilds still run under their existing conditions.
Coverage is recorded only when spawning or the coverage debug view consumes it. Each grid's clear/count/local-prefix/block-prefix/final-prefix/fill kernels
share one RenderGraph pass (`Surfel Grid Build` / `Surfel Query Grid Build`), declaring the union of their resources and preserving the original UAV barriers
between all six dispatches. Later consumers still declare their SRV or indirect-argument access across pass boundaries. Frame-state clear
and indirect-range preparation share `Surfel Frame Prepare`; its successor still declares the UAV-to-indirect-argument state transition.
Deferred-free flushing and counter reset also share a pass with an intervening UAV barrier. These groups preserve the dispatch work and order.
Sample maturity remains tied to 256 actually traced rays; elapsed time, scheduling and inherited estimates never increment that count.

Lighting scheduling remains `updates/frame * rays/update`; existing assets retain those units and limits. A GPU-owned cursor reserves
`ceil(budget/2)` active-list positions for background service (all positions when the budget covers the list). A bounded three-bucket append
queue fills the remaining slots with newborn/invalidated points, then visible points whose relative estimate change exceeds 5%, then other
eligible points. Priority candidates exclude the reserved span, so each point is traced at most once per scheduling operation. Invalid or
retiring reserved positions can leave budget unused; actual work never exceeds the declared cap. No full-pool sorting or synchronous readback
is used. Queue storage is three uint indices per capacity slot plus six state words, owned and retired with the feature's existing GPU pools.
RenderGraph declares schedule/state/lighting/frame-state UAV accesses and barriers before lighting consumes the selected indices.

For a fixed active list of N positions and background reservation F, every eligible position receives service within `ceil(N/F)` successful
scheduling operations, even under a sustained urgent backlog. That fixed-list bound is not a guarantee under arbitrary insertion/removal churn.
Asynchronous budget diagnostics report eligible/updated/backlog, actual primary GI rays, instantaneous primary rays/second, maximum age in updates and seconds,
and a logarithmic p95 age upper bound. Budget and invalidation snapshots have separate frame stamps because their callbacks may arrive out of order.
The primary-sample counter does not count the hit-light shadow or reflected-sky visibility queries performed inside each sample.
The implementation contracts above do not certify cross-frame-rate or visual acceptance; current M3 evidence and remaining gates are tracked
in the Surfel GI Reliability ExecPlan.

The pool is renderer-owned and holds one Scene lifetime identity at a time; ordinary cameras in `RenderPipeline` share that renderer.
GI finite-light shadow queries reconstruct the segment from the offset surface origin to the actual sampled emitter position.
A small absolute/relative endpoint epsilon replaces shortening the full segment by 2%, which could skip opaque blockers next to an emitter.
The shared helper is used by Surfel GI and DDGI; the PathTracer's separate direct-light implementation is unchanged.
Receiver reconstruction runs in `Surfel Visibility Gather`, producing a graph-local RGBAHalf irradiance/validity texture consumed by deferred lighting.
It reads the current depth/normal attachments, feature pools and query grid, plus the declared inline AS/BLAS inputs or software scene buffers.
The legacy non-graph deferred path disables this texture-dependent GI query and retains its existing environment/DDGI fallback.
AS updates are recorded once per graphics frame before placement can trace donor segments; changing the Scene lifetime resets that guard.

`Surfel Visibility Bounds` builds a conservative complete binary hierarchy from the current GPU indexed Float3 position streams and transforms.
It declares the actual position/index resource reads, inflates bounds for transform arithmetic and reduces them with intervening UAV barriers.
A power-of-two leaf capacity L uses 64L bytes of graph-local storage. Unsupported packed-position layouts, invalid bindless inputs or nonfinite positions
produce unknown bounds; they never certify visibility. A support is certified clear only after a complete negative bounds traversal, bounded to 64 node visits.
A bounds intersection or exhausted traversal falls back to a segment ray test. Primary and fallback reconstruction share at most 16 such checks per pixel;
unverified supports are rejected and counted, rather than treated as visible. All certified or individually validated supports retain the existing spatial kernel
and merged tangent-plane moments; reconstruction has no hard top-k truncation. For an immature compatible field, relative support weights remain geometric. A common confidence from the wide geometric field's actually retained history
blends toward the original noninherited sample-maturity weight between 512 and 1024 samples. This avoids relative SPP reweighting while the field is still
converging, while retaining newborn-point confidence in an established field. This history scalar neither contributes irradiance nor certifies visibility;
inherited estimates retain unit maturity weight. Guide candidates are selected geometrically, without ranking by SPP.

A first scan forms a continuous C1 guide from certified neighbors within a fixed 1.5-base-cell world radius. At most eight unknown guide candidates
can share the same segment-ray budget, with their visibility results reused by reconstruction. Guide confidence uses active history bounded by actually traced
samples; discarded responsive history cannot masquerade as a long estimator history. Confidence blends from 1024 to 4096 active samples and from eight to
sixteen effective guide supports. Insufficient local redundancy retains the original wide estimate, rather than treating one nearby point as a resolved detail.
The fixed bandwidth and continuous spatial weights avoid nearest-guide membership and camera-driven radius refinement becoming a detail switch.
The RGB range kernel uses a 3% relative scale with a 0.001 absolute floor; query bounds stay unchanged.
Donor inheritance independently validates up to four compatible owner/generation/normal/plane candidates and never inherits from an untested segment.
Visibility counters are separate from the primary GI-ray budget; asynchronous readback retains shared diagnostic state rather than capturing the feature owner.

These contracts describe current implementation, including bounded degradation; they do not establish material completeness, final visual acceptance or a
120 Hz performance result. Validation, withdrawn experiments and remaining milestone gates are tracked in the active Surfel GI Reliability ExecPlan.

Surfel placement snapshots up to four prepared 2D cameras, sorted by runtime identity. Their position bounds define one shared grid center;
placement and deferred queries both bind that center. Radius demand takes the finest of the prepared views and lighting visibility priority
uses their frustum union. Geometry maintenance and lighting scheduling each run at most once per graphics frame. Graph callbacks record
serially before the next camera begins; each dispatch/draw captures its bindings. Graph handles remain local to that view's graph execution.
Explicit probe requests and cubemap faces skip Surfel work. More than four prepared cameras bypass Surfel for that frame, preserving the
1024-byte compute constant-buffer contract rather than truncating the view set or overrunning the snapshot.

Screen candidate blue-noise coordinates rotate with graphics frame index, so a tile does not repeatedly choose the same spacing-rejected pixel.
The authored spacing, radius, noise strength and spawn/ray caps are unchanged.

A fixed 4096-entry, 32-byte hit queue stores at most the first existing primary GI ray hit for each scheduled surfel, without adding rays.
It carries owner slot/generation and local position/normal; the next spawning frame checks the current owner and transforms the anchor
before entering the same candidate claim/commit and occupancy path as screen candidates. A pending DXR proxy swap suppresses hit emission.
When hit emission is disabled, the shader does not access the hit queue or owner tables; lighting binds explicit nulls and omits those graph accesses.
The CPU publishes zero pending hits in that case.
Donor inheritance requires the same owner/generation as well as the existing normal/plane/history checks. No valid donor retains the normal
birth/maturity fade rather than seeding an unrelated surface. Geometry/lighting/candidate strides remain 96/80/72 bytes.

The optional authored `SurfelGIComponent::_two_bounce` setting defaults to false. Single mode keeps the existing estimator and allocations.
Its first-order scene-linear irradiance E1 includes surface emission, direct-light NEE at the primary surface hit, and reflected sky;
primary environment misses remain zero because direct environment illumination belongs to IBL. Mesh emitters also participate in NEE,
so E1 already contains emission paths with zero or one intervening diffuse reflection. The bounded extension adds the next reflection,
not another copy of the first reflected-emitter path. Receiver albedo / PI and camera pre-exposure are applied only by the existing deferred consumer.

Two-bounce mode snapshots the pre-update E1 pool and current geometry, traces the existing primary rays, and queries that immutable E1
field at surface hits. It never queries the combined field. The extra cosine-sampled irradiance is diffuse albedo (clamped to [0,1])
times queried E1, minus PI times the original sample's triangle-emitter NEE radiance. The shared GI helper returns that NEE partition
without selecting another light or tracing another shadow ray. This removes overlapping emitter paths; nonmesh lights and reflected-sky
paths keep their original responsibilities. The separate E2 history uses elapsed-time bounded estimation and display filtering.
Finite signed correction samples are retained in that history; presentation clamps the sum E1 + E2 to nonnegative irradiance.
Clamping E2 separately would bias the signed NEE cancellation upward.

The secondary world-space query reuses the shared visibility, support weighting and tangent-plane reconstruction helpers, with local
primary/fallback support scales 1/1.5. Two-bounce camera reconstruction uses the same local scales; single mode retains 4/5. Both retain the same 16-segment shared
primary/fallback visibility cap. Bounds recording is reused by name only inside the current graph, with the latest produced handle;
no graph handle is cached across cameras or frames. Ray-hit queries explicitly bind pool/grid/time/bounds and trace resources, independently of GBuffer state.

`SurfelGIFeature` owns four optional structured buffers: E1 snapshot (80 bytes/slot), geometry snapshot (96), E2 history (32), and combined
presentation lighting (80). This is 288 additional bytes per capacity slot, or 72 MiB at 262144 slots, excluding unchanged baseline pools.
Snapshot, lighting update and composition declare their graph accesses explicitly. Optional buffers must be physically ready before use.
Mode/capacity changes recreate the pools through the existing resource/fence lifetime protocol. Scene/reload/compatibility resets and any
M2 change domain conservatively invalidate the entire E2 history; changed owner/generation/transform/anchor or zero real E1 history also
invalidates that slot. E2 is not a placement donor. Single mode releases the optional wrappers; recorded native uses retire by their fences.
The new bool uses normal reflection generation and constructor defaults for missing fields. The explicit scene document, serializer/asset handler and
prefab instantiate/refresh mappings also carry it; component reflection alone does not cover .almap persistence. Existing geometry/E1/candidate strides are unchanged.
Runtime/reference/cost acceptance is scoped by M6 of the active Surfel GI Reliability ExecPlan; these implementation facts do not certify arbitrary scenes or hardware.

Five GPU budget words track frame stamp, successful births, live offscreen cached points, cumulative cache evictions and offscreen births this frame.
CAS reservations bound total births by the authored per-frame spawn cap. Offscreen work uses at most one quarter of both that cap and pool
capacity, and returns reservations after quota/allocation failure. Maintenance classifies every point against the prepared frustum union, including previously screen-born points. It promotes cached points
entering a frustum and moves departing points into the quarter-pool cache; quota or capacity pressure recycles those points through the existing deferred free list. Camera exploration therefore
cannot grow the pool or hit queue beyond their declared allocations. This policy is not a general LRU cache or a geometry-coverage guarantee;
M4 early disk-coverage failures, their fixes and the remaining acceptance gates are recorded in the active reliability plan.

Gathering accumulates weighted tangent-plane moments across all cascades. A local linear fit corrects the sample-centroid
bias at the receiver; sparse, collinear or poorly conditioned neighborhoods retain the normalized constant estimate.
The sample-confidence gate mixes 87.5% of the effective-count 4–6 ramp with 12.5% of the 4–5 ramp, retaining redundant support
for weak occlusion contrast while correcting centroid drift. Conditioning, extrapolation and weighted irradiance-variance bounds remain in place. The bound is continuous as a point's weight approaches zero. This adds local shader arithmetic, not persistent
GPU fields or a wider filter footprint. Spatial filtering and residual view dependence still exist; the scoped static
regression does not establish dynamic-geometry, dynamic-lighting or multi-view correctness.

## RenderPass

RenderPass 表达渲染工作单元。

新的 pass 应尽量：

- 显式声明输入/输出；
- 通过 RenderGraph 获取资源；
- 避免隐藏的跨 pass mutable state；
- 只在必要时使用全局 resource binding；
- 保持 record 与 lifetime 可追踪。

## RenderingData

### Volumetric fog composition

`VolumetricFog` owns the injection/integration pass and a separate `VolumetricFog_Composite` pass.
Injection/integration runs after deferred lighting, before sky/composition, and publishes the written RenderGraph handle.
The accumulation texture stores integrated scattering in RGB and transmittance in alpha. Composition runs after sky
and before transparency, samples the current view depth (sky uses the full volume), and blends `scattering +
transmittance * destination`. Deferred lighting does not sample fog. Transparent materials sample the same
accumulation texture at each fragment's screen UV and positive view depth. The shared
`volumetric_fog_common.hlsli` helper uses the camera near plane and fog far plane to map that depth to the froxel
boundary, matching opaque composition. Straight-alpha shaders apply fog to straight RGB before blending;
premultiplied-alpha shaders scale scattering by layer opacity. The RenderGraph imports the persistent fog
accumulation texture and declares reads for the transparent geometry and sprite passes. The opaque/sky full-screen
composite remains before transparency, so each layer is fogged once at its own depth and is not included in a later
full-screen fog composite.

Fog extinction is evaluated per froxel as
`0.01 * _fog_density * exp(clamp(-(world_y - _fog_height) * _height_falloff, -10, 10))` per meter and stored in
`_VolumetricLight.a`. `_height_falloff = 0` gives uniform fog. Injected lighting is treated as a unit-albedo source
function; integration multiplies it by slice opacity, without dividing by extinction. A small-optical-depth series
avoids loss of scattering precision near zero extinction. `_fog_distance` (default 50 meters) bounds the froxel domain
independently of the camera far plane. Generation and composition share the same clamped domain; distant geometry and
sky sample the last slice. A changed domain near/far rejects temporal injection history for the next dispatch.
The feature's `_debug_extinction` option visualizes the stored alpha through the existing voxel debug draw path.

Light injection adds low-frequency environment in-scattering from the environment diffuse SH L0 coefficient to
the directional-light source term. It uses the environment IBL enable/intensity and the independent
`_ambient_intensity` feature property. The environment source is isotropic and enters before froxel extinction and
integration, so `_ambient_intensity = 0` restores the directional-only source path.

`RenderingData` 是 pass/feature 与 renderer preparation 之间的重要数据桥梁。

新增共享 per-frame rendering data 时先判断：

```text
Is it scene-level?
Is it view-level?
Is it feature-local?
Is it GPU resource?
```

不要把所有数据都塞进一个全局 RenderingData。

## Directional shadow near-plane coverage

`DrawShadowView` sets `_ZBufferParams.z = 1` in the shadow-only camera buffer for directional views, including
camera cascades and probe orthographic shadows. Other shadow views leave it zero; point shadows retain their
near/far values in `.xy`. `shadow_caster.hlsli` uses the flag to pancake vertex depth onto the light near plane:
`min(z, w)` for reverse Z and `max(z, 0)` otherwise. XY, world position, far clipping, alpha testing and CPU
caster culling remain unchanged. This preserves projected coverage when an otherwise visible caster crosses
the fixed-margin light near plane, without extra scene traversal, draws, resources or shader variants.
It does not include casters entirely outside the CPU shadow frustum.

## Camera matrices and jitter

`Camera` owns the single projection jitter used by the current raster view. It stores both the stable no-jitter projection
and the current render projection. `GetProj()` returns the render projection; `GetProjNoJitter()` returns the stored stable
projection. `GetViewProj()` retains its compatibility meaning and returns the stable current VP. New code that needs an
explicit meaning should use `GetViewProjNoJitter()` or `GetViewProjJittered()`.

The per-camera constant buffer follows the same contract:

```text
_MatrixVP             current jittered render VP
_MatrixIVP            inverse of _MatrixVP
_MatrixVP_NoJitter    current stable VP
_MatrixVP_Pre         previous stable VP
```

Call `Camera::MarkTemporalHistoryReset()` after a camera cut or teleport to make the next render frame use its current stable VP
as the previous VP, preventing a one-frame camera-motion spike.

Camera culling uses the stable no-jitter VP. Camera render-ray corners are derived separately from the jittered VP and feed
the screen-ray constants used by volumetric clouds. Perspective and orthographic camera jitter both store projection-space
NDC displacement in `Camera::_jitter.xy`; `Camera::_jitter.zw` stores the corresponding top-left-origin texture-UV delta.
Perspective editor screen/world conversion uses the stable projection so picking and gizmo interaction do not follow
sub-pixel render jitter. A custom view/projection supplied through `SetViewAndProj()` has zero jitter and identical stable
and render matrices.

`RenderPipeline::Render()` prepares each registered camera through `Camera::PrepareRenderFrame(frame_index)` after waiting
for the previous render worker and before view/culling preparation. This refresh samples projection jitter from the graphics
frame index and updates render VP/ray corners without
rebuilding stable projection, view or culling planes. It is independent of input/controller updates, including idle 2D
views. History advances only at this synchronized boundary, once per supplied render frame index, using a per-camera
last-rendered stable VP snapshot. Controller matrix rebuilds, `LookTo()` and `SetViewAndProj()` do not advance history.
The first rendered view and an explicitly reset view use previous=current; skipped render frames retain the last rendered
VP. Cubemap face cameras are prepared at their synchronized render entry. Custom view/projection cameras retain zero jitter.
Orthographic Camera width defaults to 10 world units; AA continues to default to None.

When `VolumetricClouds` is registered as a renderer feature, its tiled temporal pass runs at event 455, after
`MotionVector` (450) and before Sprite (460) / forward transparency (475). `CloudMain` uses Camera's jittered render-ray
corners. Cloud history reprojection uses no-jitter MotionVector data plus the previous-minus-current Camera UV jitter;
invalid history is seeded by a full-resolution Cloud dispatch before tiled reuse resumes. Resize, camera/projection
discontinuity, render gaps, camera changes and Cloud parameter changes invalidate this history. The feature is currently
not added to `Renderer::_features` by default, so this temporal Cloud path remains opt-in.
Cloud explicitly reads the environment system's `_rg_handles._sky_view_lut` at record time; no sky-LUT global slot is
required. Missing inputs or skipped history-producing work prevent composition and history commit.

## TAA blended responsiveness

The native RenderGraph TAA feature records `TAAOpaqueSnapshot` at event456, after MotionVector450 / Cloud455 and before Sprite460
and forward transparency475. The pass captures its source handle at record time and copies the pre-blend HDR color into
a transient RG texture. `TemporalAA` compares the composed input against that snapshot; a component difference above
0.001 HDR marks a responsive pixel. This is color-affecting coverage, rather than a material-ID or geometric coverage mask.

Each camera's TAA history owns two R8_UNORM responsive textures alongside its two color textures. The resolve writes
every current mask pixel, explicitly reads the previous mask/snapshot in RG, and rotates both histories after dispatch.
Current responsive coverage and the expanded, reprojected previous coverage return raw current color, protecting both
blended content and newly uncovered background. Alpha-test deferred coverage remains in core TAA. The global history
factor is unchanged. The legacy non-RG resolve binds the resources but disables this snapshot-based policy.

Core clipping retains RGB luminance/coverage behavior and independently clamps history Co/Cg to the current 3x3 chroma
envelope. This rejects stale colors without coupling tiny R11G11B10 chroma quantization differences to luminance rejection.
The policy does not supply transparent object velocity; changes below the mask threshold still use ordinary TAA.

`billboard.hlsl` intentionally removes projection jitter for stable blended rasterization. Perspective matrices remove
the shader-side `[0][2]`/`[1][2]` offsets; orthographic matrices remove `[0][3]`/`[1][3]`. Actual Editor GizmoPass icons
write final color after postprocess; pre-TAA billboard behavior is a separate supported test path.

## RayTraceGI camera temporal contract

RayTraceGI camera-change detection uses `Camera::GetViewProjNoJitter()`, so Halton camera jitter does not reset temporal
history or reference accumulation. Its current GBuffer/depth reconstruction uses the jittered inverse VP from the current
camera view. The DXR path builds its camera constants from that same view and keeps previous VP stable/no-jitter.

Realtime RTGI reprojection combines no-jitter MotionVector data with Camera's top-left-origin UV jitter delta:
`history_uv = current_uv - motion + previous_jitter_uv - current_jitter_uv`. Reservoir validation, primary denoise taps
and clamp-neighbor centers derive from this corrected history location. Reference accumulation averages independent samples at a fixed output pixel, including sky pixels;
raster depth/normal rejection and jitter reprojection do not apply. Real camera movement resets its progressive mean. Camera identity, cuts, resize/target recreation, history signatures and
`Camera::MarkTemporalHistoryReset()` invalidate RTGI history. Camera exposes a monotonically increasing reset revision so
TAA and RTGI independently observe explicit resets even after PrepareRenderFrame consumes the pending Camera flag.

RTGI's GIPass runs at kAfterMotionVector (455), producing opaque scene color before TAAOpaqueSnapshot456 and Sprite460.
Persistent raw/history/debug outputs are RenderTexture resources, and reservoir/surface buffers use CreateSync so resize
resources exist before their first dispatch. History validity, previous UV jitter and ping-pong rotation commit after the
actual primary/denoise dispatch; skipped primary work cannot commit denoise history. These are single-camera resources;
the M7 fixture does not establish multi-camera isolation or interactive acceptance.

## Frame resources

### Path tracer emissive hits

Blender Live Link sends optional `transmission` and `ior` parameters for the primary Glass/Refraction/Principled
closure, including materials converted by native channel baking. Old messages default to transmission 0 and IOR 1.5.
Layered extra reflection lobes and spatially varying transmission/IOR are explicit conversion approximations.
Path material glass classification uses the metallic value after texture sampling, rather than a texture multiplier.
Transient `MaterialData` reuses its reserved opacity-texture word for scalar base alpha, retaining the 92-byte stride.
Transparent surface alpha is stochastic null coverage, separate from physical dielectric transmission. Null crossings
preserve previous BSDF MIS state and do not consume BSDF depth; total traversal is bounded by max depth plus 17 segments.
This coverage support applies to path continuation. Shadow-ray coverage and full Blender closure matching are not implied.

SceneRayTracingProxy extracts mesh lights using Renderer ScenePrimitive indices. Its `_PathLightLookup` uint buffer
contains a four-word header (primitive count, directional count, analytic count, primitive-table start), original
light-index lists for directional and analytic lights, per-primitive triangle-table offsets, and triangle-to-light
indices. Non-emissive primitives/filtered triangles use UINT32_MAX; instance-specific tables distinguish shared meshes.
The proxy updates the lookup with the unified lights; RayTraceGI registers its RenderGraph read and binds it for
Compute PrimaryRay and DXR. This is transient runtime data and does not change serialized/reflected asset layouts.

DXR path rays reuse their nearest scene hit for emissive triangles, then read the corresponding light and its actual
uniform/alias selection PMF for emission MIS. Emissive surfaces retain BSDF scattering, and terminal-depth surface
emission is evaluated. Only finite analytic lights require separate software intersection; miss rays iterate the
directional index list. Compute PrimaryRay retains the full finite-light intersection fallback until its software BVH
has equivalent hit coverage. The full unified-light list and alias NEE sampling remain available to other GI consumers.

Path tracer bindless mesh and texture reads use `NonUniformResourceIndex`: hit instances, material texture handles
and sampled-light resources can differ between rays in the same wave. This applies to both DXR and Compute tracing.

Renderer owns the material-index namespace in `PrimitiveData` and the matching current-frame material buffer.
Compute and DXR path tracing consume that same buffer; DXR declares its RenderGraph read explicitly.
SceneRayTracingProxy owns acceleration structures, geometry resources and light data, but does not rewrite material
indices or maintain a second material table. Common material upload includes coverage alpha and transparent flags.

Continuous path BSDFs additionally sample each directional light directly, using the small directional lookup list.
The directional NEE, unified-light NEE and BSDF miss techniques use a three-way power heuristic with their actual
PDFs. This prevents the sun from receiving rare, large NEE weights when the unified list contains many mesh emitters.
Delta paths retain their ordinary emission-hit treatment. Finite light sampling and its alias table stay unchanged.

### TAA accumulation and presentation coordinates

TAA color histories remain on each frame's jittered raster grid. History reprojection uses the stable MotionVector
plus `previous_jitter_uv - current_jitter_uv`. The `TemporalAA` pass publishes this accumulation as
`_taa_history_color`; it is not a stable screen image. `TemporalAAStabilize` reads the completed accumulation and
samples `stable_uv + current_jitter_uv` with the existing bicubic filter into a separate transient UAV. Its output is
`_taa_color`, consumed by PostprocessStack/Bloom/ToneMapping. The presentation image never feeds back into history.
Policy A current and reprojected previous responsive coverage, plus the stabilization filter footprint around current
coverage, retain current pixels, including billboards intentionally rasterized without jitter. Previous coverage is read
only with valid history. The legacy path uses a feature-owned, per-camera presentation
texture allocated only when that path executes; dimension/format changes release it with the histories.
Core/history regression captures use `_taa_history_color`; screen stability acceptance uses `_taa_color` and final
ToneMapping output. Passing the history reprojection oracle alone does not prove stable presentation.

Renderer/RenderPipeline 使用 frame-slot/frame-resource 结构。

任何 per-frame GPU/CPU 临时对象都必须考虑：

- frames in flight；
- previous/current frame；
- render thread；
- GPU completion。

不能因为 CPU 已进入下一帧就复用 GPU 仍在使用的数据。

## Editor rendering

Editor picking 等 pass 会消费同一套 `RenderingData` / `ScenePrimitive` 数据。

Engine rendering core 不应依赖 Editor pass。

Editor-specific feature/pass 应位于 Editor，并通过 Engine 提供的扩展点接入。

## Current pressure points

### Renderer hard-coded feature ownership

Renderer 当前仍硬编码大量 feature pointer。

长期可以进一步 registry/factory 化，但普通功能任务不要顺手全面重构。

### Duplicate historical rendering representation

RenderPipeline legacy `RenderObject/ViewEntity` 与当前 Renderer scene/view representation 共存。

新代码必须选择当前 Renderer 路径。

### Scene/render coupling

Scene 中仍存在 GPU scene/BVH/BLAS/TLAS 数据。

新 renderer-only cache 应谨慎决定 ownership，不继续无条件放入 Scene。

## Change checklist

Standard Lit exposes independent `_RoughnessTex` and `_MetallicTex` scalar maps. Both sample red in linear data space;
the resulting roughness/metallic equals the sample multiplied by `_RoughnessValue`/`_MetallicValue`, respectively.
Without a map the scalar stands alone. Forward/deferred and shared Compute/DXR material evaluation use this contract;
GI metallic evaluation uses the same factor. Sampler-mask bits are 8 for roughness and 64 for metallic.
Inspector rows derive from shader metadata, and property-ID texture assignment maintains these flags and asset GUIDs.
Transient CPU/HLSL `MaterialData` stores two independent bindless handles and has a 128-byte stride.
Standard Lit volume attenuation uses only `_AttenuationColor` and `_AttenuationDistance`; the legacy scalar
`_Absorption` property and loader/setter compatibility have been removed. Cloud/fog absorption is independent.

Blender Live Link exports/imports `roughness_path` and `metallic_path` separately, including baked material graphs.
Connected scalar images are converted to Non-Color red-channel maps and use factor 1, since Blender replaces socket
defaults with linked values. Baked maps also use factor 1. Old externally stored packed maps require re-export or
reassignment to the separate slots; bundled empty packed slots have been migrated.

修改 rendering 时检查：

- current vs legacy path；
- ScenePrimitive/PrimitiveData consistency；
- view culling；
- material revision/cache；
- feature lifetime；
- RenderGraph resource access；
- frame resource lifetime；
- main/render thread；
- Editor picking/debug paths；
- ray tracing consumers；
- visual validation。

## Volumetric fog and punctual lighting

`VolumetricFog` owns froxel textures, structured local-volume upload and per-camera lighting history.
`LocalFogVolumeComponent` stays scene-owned and uses `TransformComponent::GetRenderWorldMatrix()`.
The first 8 valid enabled Box/Sphere volumes contribute additive extinction and RGB scattering coefficients.
Box coordinates are [-.5,.5], Sphere radius is 1, and edge fade is in normalized local coordinates.
Zero-scale volumes are skipped. Global height fog and local coefficients are evaluated once per froxel.

`VolumetricFog_LightInject` writes RGBA16F medium (RGB sigma_s, A sigma_t) and lighting
(RGB albedo-weighted source function, A current extinction). Local dispatches reuse Renderer per-scene Point/Spot
arrays and shadow textures, changing only lighting RGB. Bounds use a conservative position/range sphere,
projected view AABB, logarithmic depth and jitter guard slices. Near intersections cover full XY.
The default budget is 8 local lights within the existing Renderer limit of 4 Point + 4 Spot.
Punctual fog has an independent `_local_light_intensity` gain (default 0.25), in addition to the existing
lighting intensity. This does not change surface attenuation, directional/environment lighting or extinction.
`_local_light_supersampling` defaults to fixed 2 x 2 x 2 stratified spatial quadrature within each froxel;
depth samples are uniform in linear view depth. It avoids relying on temporal history to integrate narrow
Spot cones near the source. Disable it for the original single jittered sample reference/cheaper mode.
The default depth resolution is 192 slices, with an unchanged 8-pixel XY tile; both remain authorable.
Each light has a dispatch snapshot and an explicit lighting UAV barrier; medium writes also have a UAV barrier.
A full-volume reference path remains available through `_bounded_local_lights=false`.

Volumetric fog is a perspective-only feature. `VolumetricFog::AddRenderPasses` returns early for
`ECameraType::kOrthographic`, writes `_volumetric_fog_enabled = 0` into that camera's `CBufferPerCameraData`, and
the fog passes/composite are not enqueued. `Renderer` also skips importing the accumulation texture for ortho
cameras, so sprite/transparent shaders take the no-fog path instead of multiplying a 2D scene by height-fog
transmittance. Perspective SceneView and 3D game cameras keep the normal froxel path.

Temporal filtering runs after local-light accumulation. Medium changes, light-data changes, quality/configuration
changes and camera cuts invalidate history; extinction is always current-frame data. Integration reads lighting
as a UAV and writes S/T accumulation; composition stays after sky and before transparency.
Point shadow sampling separates the light slot (bias data) from the cube-array shadow slot.
Default compute cube-array bindings expose the full main SRV. Surface shadow entry points keep their signature.

Debug authoring provides medium selection/extinction, transformed volume bounds and per-light froxel bounds.
`_jitter_enabled=false` is a deterministic validation setting; production defaults to enabled.
`VolumetricFogSmoke` verifies conservative jittered bounds, optional JSON compatibility, disabled entity cloning,
prefab property overrides/revert and native volume DDS capture. GPU timings include `VolumetricFog_LocalLights` separately from total injection.

## MotionVector deformation and variant contracts

MotionVector UV0 is TEXCOORD0; previous local positions are TEXCOORD1 (float3). Its alpha clip uses material alpha
multiplied by sampled albedo alpha, matching GBuffer. The draw selects CPU_DEFORM from the vertex layout without
changing shared Material keywords. The legacy object-motion attachment loads existing camera motion and scene depth.

SkinningSystem owns current/previous position buffers per mesh and entity. Changed poses rotate outputs once per frame;
stationary, initial and discontinuous submissions bind current positions as previous. CPU and Compute paths share this
history contract. GPU vertex-stream changes invalidate view versions and refresh native DX12 views before state/binding.

Material resource bindings and frame constant blocks resolve against the actual draw variant. Global slot caches rebuild
on variant/layout changes; constant blocks include variant/layout versions and canonical material values.
Draw capture reads the recording-thread-owned binding cache through a draw-local command override table, then copies resolved
values into the immutable frame snapshot. Command overrides never mutate that cache. Passes without a per-material CBV skip
material constant-block preparation; command/global CBVs retain their existing snapshot order and priority.
Standard Lit's uploaded `_SamplerMask` comes from the current texture-use state. Its uploaded `_MaterialID` keeps the
existing mapping (checker = 2, otherwise = 0), after canonical/serialized values are copied into the variant layout.

## Imported camera view basis and projection

Camera defaults remain local +Z forward/+Y up with the ordinary symmetric projection. Optional local view axes,
projection X reversal, NDC projection offset and aspect lock support imported camera conventions without changing
entity transforms or child hierarchy. Scene camera documents persist these settings; old documents retain defaults.
The historical FovH API/_fov_h field is consumed as a vertical field of view by BuildPerspectiveFovLHMatrix.

RecalculateMatrix applies the configured local axes to the camera rotation, then builds the ordinary view and
projection with optional X reversal and off-center offsets. Culling planes are oriented away from the frustum
interior, including reflected screen axes. Screen/world conversion uses the configured projection for imported
orthographic cameras. OutputSize and SetPixelSize preserve source aspect when locked. Camera updates use the
TransformSystem's cached world rotation, avoiding quaternion extraction from a scaled world matrix.

The Editor preview fits a locked camera's source aspect inside its existing preview bounds. This changes preview
texture/display dimensions, not the source projection. Existing native camera defaults and preview ratio remain unchanged.

Camera render scale multiplies the camera output dimensions for internal GBuffer, depth, and color resources. The final presentation blit restores output dimensions using the camera's bilinear or point upsampling choice; a scale of 1 preserves the original dimensions.

## Path tracer GGX sampling

Compute and DXR share `ray_trace/sampling.hlsli`. `SAMPLE_BRDF_VNDF_GGX` defaults to 1 for Heitz 2018
visible-normal sampling; setting it to 0 before inclusion selects the legacy NDF control. The numeric switch
controls opaque specular and rough dielectric sampling together with their evaluation/MIS PDFs.
VNDF reflection has direction PDF `D(h) * G1(wo) / (4 * abs(n.wo))`. Dielectric transmission uses the same
conditional microfacet-normal PDF followed by the existing refraction Jacobian and Fresnel lobe probability.
Normals face the incident path direction at both front-face and back-face hits. Rejected directions terminate
the sample without resampling or renormalization. BSDF values, discrete mirror events and random streams retain
their existing contracts; switching the sampler requires shader recompilation and fresh reference accumulation.

Compute and DXR preserve authored corner normals, including Blender Live Link smooth/split normals. Before BSDF
evaluation and sampling, the shared path core falls back to the oriented geometric normal when the interpolated
shading normal faces away from the incoming ray. This prevents a front-facing smooth surface from returning zero
solely because its shading normal crosses the view hemisphere at grazing angles; ordinary smooth shading is retained.

Texture sampler ownership, material overrides and per-view mip bias are documented in `texture-sampling.md`.
# Authored light units

`ECS::LightData` stores RGB color separately from scalar intensity, authored intensity unit, range, source radius,
angular radius, spot cone, and area dimensions. `Scene/LightUnits.h` converts the authored values when `Renderer`
and `SceneRayTracingProxy` extract their GPU light data.

Directional lights accept lux or radiometric W/m2. Point and spot lights accept candela, lumen, or radiometric W;
analytic area lights accept lumen, candela, or radiometric W. Photometric values use a fixed 683 lm/W efficacy when
converted to radiometric shader values. This is an RGB approximation because the renderer does not track a light's
spectral power distribution. Blender Live Link preserves Blender's W and W/m2 radiometric values.

Each light can enable a blackbody color-temperature filter in Kelvin. It multiplies the authored RGB tint while
normalizing the estimated linear RGB luminance, so changing temperature changes chromaticity without changing the
authored intensity. The conversion uses an RGB approximation rather than spectral radiometry.

Point and spot lights use inverse-square attenuation softened by source radius near the emitter. A positive range
adds a smooth support window without scaling source power; zero range is unbounded. Analytic area lights use the
same support window. Old scene and prefab light records are recognized through a per-light schema version and
retain an explicit legacy intensity unit during migration.

Analytic area rendering currently uses rectangular geometry. Although disc shape is stored in scene data, raster
and RT area-light geometry do not yet represent a true disc. Blender `scene.unit_settings.scale_length` is also not
applied; imported scene coordinates are interpreted in engine length units.


## Tone mapping and shared exposure

Postprocess-enabled views run the shared ToneMapping pass after temporal resolve/super-resolution and HDR Bloom.
Exposure is a linear multiplier applied once before the selected transform. `None=0` keeps the exposed HDR values
without curve compression; `ACES=1` retains the existing ACESFilm approximation; `AgX=2` uses the Rec.709 Minimal AgX
approximation with scene-linear input and display-linear SDR output; `Standard=3` clamps exposed RGB to SDR.
ACES remains the authored default. Artist Gamma defaults to 1 and is applied after the view transform in encoded
sRGB, then decoded back to display-linear for the existing final output encoding. Blender exposure EV becomes
the linear multiplier `2^EV`; Gamma is not folded into material or light values.
No effective global Postprocess Volume resolves to None, exposure 1 and Bloom off, but still records ToneMapping.
A camera with postprocessing explicitly disabled bypasses the stack.

ToneMappedColor retains the existing R11G11B10_FLOAT target and FinalBlit handoff. Minimal AgX's final pow(2.2)
linearizes its fitted display response; it is neither an artist gamma adjustment nor an additional sRGB/PQ encoding.
This path does not implement full Blender OCIO/Looks or select a display output color space based on RT format.
Exact sRGB encode/decode helpers use HLSL 2021 `select(condition, true_value, false_value)` in the DXC path;
their low-light segments are covered by the Standard/Gamma GPU regression.


## Blender source display settings and raster area lights

Blender Live Link `scene_display_v1` sends view transform, display device, Look, exposure EV and Gamma during
Full Sync and on settings changes. The plugin owns a global Postprocess Volume on its imported source root,
priority 100, Bloom disabled. It supports Standard and Minimal AgX with sRGB and Look None. Unsupported display
settings disable that source volume and issue a warning; full OCIO/Looks are not implemented. Other authored
volumes remain independently owned and normal volume priority rules apply.

Raster LTC area lights use `_RasterAreaLights`, a structured SRV with 160-byte entries, instead of the legacy
four-entry scene cbuffer array. Renderer extraction builds the full area list. FrameResource owns geometrically
growing buffers per scene/view and frame slot; each view uploads shadow indices after its shadow-set selection.
Deferred and forward RenderGraph passes explicitly read the imported buffer. Empty lists bind a sentinel entry
with active count zero. The old cbuffer area array remains reserved for ABI compatibility.

Area lighting count is independent of shadow capacity: the additional spot/area shadow budget remains eight
slices. Lights beyond that budget illuminate without shadows. Existing directional, point and spot raster arrays
remain bounded (2/32/4); extraction skips excess entries with a warning instead of writing beyond their arrays.


Point raster illumination has 32 entries in the shared ShaderInterop cbuffer. Shader traversal derives its maximum
from the same shared definition; volumetric-fog hashing, local-light draws and bounds use the corresponding CPU
capacity instead of a hardcoded four. Point-shadow resources retain four cube maps via the independent
`kMaxPointShadowLightNum` budget. Additional point lights illuminate without shadows after that budget is used.
The scene cbuffer remains 256-byte aligned, sizeof-derived, and compile-time bounded to the DX12 64KiB limit.

## Raster surface orientation and source environment

Deferred and forward standard surfaces share face orientation after tangent-space normal evaluation. Backfaces invert
the shading normal and bitangent using `SV_IsFrontFace`; geometric winding and imported mesh data remain unchanged.
Material integer property restoration applies `_cull` to the actual raster state, so saved double-sided materials retain
backface visibility after reloading instead of reverting to the shader's default cull mode.
Point and spot irradiance helpers already contain radiometric RGB, so callers apply it once. Rectangle radiance
normalization uses the transformed quad area, shared by raster and RT extraction.

LTC metal F0 blends dielectric F0 with base color using metallic. Live Link preserves Principled IOR and Specular IOR
Level as a constant dielectric F0; linked spatial values retain the existing approximation boundary. `_UseSourceDielectric`
defaults to zero for existing materials. Deferred geometry stores resolved dielectric F0 in `_GBuffer3.a`; RGB remains
environment irradiance. Forward shading resolves the same value directly.

`world_environment_v1` / WorldUpsert 26 imports separate scene-linear HDR lighting and camera-background textures.
The source root owns its EnvironmentComponent and durable texture assets. EnvironmentSystem owns the runtime references
and declares both imports through RenderGraph. Existing empty background GUIDs retain the cubemap sky path. A separate
background samples latlong with longitude wrap and latitude clamp, independently of diffuse/specular IBL selection.
Texture sky preserves existing color/depth and draws only at far depth with depth writes disabled.
Both texture GUIDs participate in scene serialization, prefab restoration and runtime asset dependencies.

Procedural sky display and environment baking use separate shader passes. `sky_atmosphere.hlsl` retains the main
`SkyAtmosphere` pass at index zero with its depth/stencil contract, and appends `SkyAtmosphereCubemap` using the same
VS/PS with Always comparison, no depth writes and no stencil. Cubemap generation binds color attachments only.
Both RenderGraph and immediate generation resolve the named source pass for each recording rather than caching its
index across shader reloads. A custom material without that named pass can use pass zero only when its state is
color-only; invalid source states are rejected before recording. This does not alter the main sky's stencil masking
or relax RHI attachment validation.

UI paint/cache shaders, deferred lighting, Bloom upsampling and voxelization explicitly use Always comparison with depth writes disabled.
Depth sampled as an SRV does not require a DSV. CloudBlit also uses a color-only attachment; its pixel shader filters foreground using logical
depth and blends only the sky contribution. Both cloud composition paths bind their depth SRV explicitly, and RenderGraph declares that read.
The grid keeps its depth-tested `plane_grid` pass for 3D and selects `plane_grid_2d` for the color-only 2D branch in both recording paths.
Main sky, geometry, shadow, picking and the `SV_Depth` postprocess copy retain their actual depth/stencil attachment contracts.

The Blender exporter evaluates two World branches on temporary CPU scenes with Raw, exposure zero and Gamma one.
It supports Is Camera Ray branching; other linked Light Path outputs and World Volume report an unsupported diagnostic.
The current representation is 512x256 latlong, reconstructed from six 128x128 faces, and is an environment approximation.
World edits invalidate the cached export; exposure/Gamma changes only update display settings. No source blend or global
preferences are saved. Existing EnvironmentSystem selection rules still choose the lowest enabled environment entity.

## Main-window capture boundary

Editor automation render.capture_window uses ImageCaptureService to read the main window backbuffer
AFTER native UI composition in RenderPipeline's UI command buffer. RenderGraph pass captures do not
include dock-panel UI. The pipeline owns an atomic pending session ID; ImageCaptureService retains
session/readback lifetime and status. Capture restores render-target state before normal presentation.
editor.activate_panel activates an already registered reflected DockWindow via DockManager; it changes
panel focus, not scene data. Window capture transport completion does not establish text/glyph correctness.

Main-window PNG capture sets `ImageCaptureSequenceDesc::_tone_map_hdr=false`: the composed UI backbuffer is already
display-referred linear color, so encoding clamps to SDR and applies sRGB transfer without a second Reinhard mapping.
The capture manifest records `tone_map_hdr`. Ordinary scene PNG captures keep the default `true` and their existing HDR
preview mapping; DDS output remains native. Main-window PNGs produced before this correction are not an exact sRGB
palette baseline. This changes exported pixels, not the live UI rendering or scene tone mapping.

## FSR camera identity and animated water

FSR uses Camera's nonserialized process-local RuntimeId, allocated through one exported Engine function. Copy and assignment
of complete camera state allocate a new temporal generation; self-assignment preserves it. This identity is distinct from
persistent scene GUIDs and the camera history-reset revision. Quality sizes come from the locked SDK query before camera
matrix preparation; manual RenderScale applies to spatial fallback and does not multiply active SR sizes.

The WaterTest water shader uses the existing scene primitive root constants and primitive buffer for world transforms.
Its PER_OBJECT_CB variant retains the non-scene preview path. Forward and shadow vertices share the same world-space wave;
the shader does not generate deformation motion vectors or an FSR reactive mask.
