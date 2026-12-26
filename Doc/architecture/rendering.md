# Rendering Architecture

## Purpose

Object instance cache keys use full-width `ObjectId`; see [object-identity.md](object-identity.md). Shader/pass/variant selection is explicit,
without a shader-only ID counter or packed ShaderHash. Camera RuntimeId, shader snapshot identity/revision and canonical PSO keys remain separate.

本文档描述 AiluEngine 当前主要 rendering data flow，并明确新旧路径。

Environment cubemap generation initializes its six camera constant buffers with no exposure-history texture and scalar
pre-exposure 1: generated radiance is independent of the active view exposure. SSAO bilateral blur kernels each bind/read
the normal GBuffer and camera depth texture explicitly; the Gizmo billboard pass declares and binds fog accumulation when available. These reads
must remain in RenderGraph so resource lifetime and transitions cover the actual shader accesses.
The cubemap generation pass owns a validated builtin cube mesh Ref throughout recording/execution; callbacks do not
depend on locking a mutable global weak mesh snapshot at draw time.

### Punctual light transport and photometric profiles

Local surface Point/Spot direct lighting applies the shared base height-fog light-to-point Beer-Lambert transmission once, after the geometric shadow gate. The resolved per-view base enable is owned by VolumetricFog (`_HeightFogLayer0.w`, zero when unavailable or base debug-disabled); legacy M4 excludes its legacy global base, hybrid uses the authored layers and shell. Camera-prefix compositing remains separate. Local volumes, aerosol and atmospheric-proper light-ray extinction are not substituted with this analytic approximation.

An optional LM-63 Type C IES profile (asset identity and an owner-group AssetRef) provides measured angular candela. The imported immutable float atlas has a typed photometric header; owner scene preparation checks readiness/metadata, derives the rotated local -Y/C0 +X/C90 +Z frame and retains the texture snapshot for the fenced frame. Independent appended scene-CB arrays preserve existing punctual light stride. Absolute mode uses measured cd/683 times authored tint and multiplier; relative mode normalizes to authored peak cd or integrated lm/W. No extra texture sample for unassigned profiles, no double cone normalization. The raster PBR/simple, local Froxel and lit snowflake paths share one angular lookup. Wide distributions require Point's cube-shadow; Spot profiles must fit its existing authored cone and 90-degree shadow frustum. Unready, incompatible, invalid or unsupported profiles fall back to the legacy light with diagnostic. Ray/path tracing and area/directional IES are not covered by this first raster implementation. Explicit finite emitter near-field photometry is not modeled.

### Mesh stream ingestion

Mesh::CreateFromStreams borrows four tightly packed little-endian float32 attribute streams and per-submesh uint32 index byte ranges
only for the call. It copies directly into Mesh-owned arrays under explicit vector component-layout assertions; input alignment is not assumed.
Index range protection is fused into per-submesh bounds observation before BVH or GPU access. Existing derived-data/index-reorder behavior is retained.
Vertex/IndexBuffer CPU backing remains independently owned for asynchronous uploads and geometry snapshots; neither buffer borrows packet storage.
Blender Live Link keeps its existing wire layout. Full numeric scans are opt-in through AILU_BLENDER_LIVE_LINK_VALIDATE_MESH_DATA=1 at Plugin load,
default off; structural/count checks and the required index access protection remain enabled. This is separate from GPU-ready or visual acceptance.
Live Link snapshot ingestion requests raster-ready Mesh buffers without eager software BVH generation, including prototypes.
Software-tracing consumers use Scene::EnsureSoftwareRayTracingData; delayed index reordering is synchronized into existing IndexBuffers on the owner thread.

### Standalone window presentation

`RenderPipeline::SetWindowPresentation(true)` opts into presenting the primary camera output to the main Application
window. Player enables it before rendering; Editor leaves it disabled and consumes presentation textures through its
views. Offscreen rendering skips window UI/presentation commands.

This path records UI after scene output is ready. The renderer's final texture already has SRV preparation; the window
command buffer samples it into the current backbuffer. Native UI seeds its sRGB composite from the same scene texture
and uses load actions for subsequent widgets, preserving the scene beneath controls. Existing RHI submission and
swapchain state tracking own transitions and presentation; no ImGui backend is required.

Standalone mesh/material previews (`AssetPreviewViewport3D` and `AssetPreviewGenerator`) bind a camera constant buffer
with no exposure-history texture and scalar pre-exposure 1. Their output does not inherit the active Scene camera's
exposure or interpret a zero-initialized bindless index as an exposure texture. This contract is independent of material
shading and does not establish visual acceptance of a particular asset.
Opaque/alpha-tested Standard Lit viewport and snapshot previews select ForwardLit's `forward_standard_lit_preview`
pass, sharing its shading and property metadata while enabling depth writes. Standalone previews have no depth prepass,
so the production transparent pass (depth writes off) cannot resolve concave self-occlusion there. Transparent material
previews retain pass 0; custom preview shaders retain their own state. Existing active-shader ownership is unchanged.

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
- `Engine/Inc/Render/RenderViewRequest.h`
- `Engine/Inc/Render/Features/RenderFeature.h`
- `Engine/Inc/Render/RenderGraph`
- `Engine/Inc/Render/GraphicsContext.h`

### Postprocess exposure

`PostprocessSettings::_color_grading` stores optional analytic Color Grading in the existing Volume/document hierarchy.
`ToneMappingPass` captures these settings by value and applies the grade after its sole display-exposure/pre-exposure
conversion, before None/ACES/AgX/Standard and the existing Output Gamma. Metering remains upstream of Bloom and grading.
The grade uses scene-linear Rec.709 RGB: Bradford LMS white adaptation, linear filter, log-luminance contrast around 0.18,
saturation and HDR luminance-weighted RGB Lift/Gamma/Gain. Grading Gamma is a midtone brightness multiplier, separate
from the existing post-tonemap output Gamma. Disabled and fully neutral grades bypass all grading math. No additional
pass, texture, history or render dependency is introduced. Settings are reflected and exposed through the Volume's
native Inspector and Automation paths `_settings._color_grading.*`; missing fields retain neutral defaults.
Implementation details and unverified visual/performance limits are recorded in
`Doc/performance/2026/2026-12-16-color-grading.md`.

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
PostprocessStack; manual/legacy inputs retain their known scalar P. Vendor runtime/resource-format and image acceptance remain open. Sky, IBL, emissive,
and UnitlessLegacy calibration also remains open.

## Current high-level flow

### Benchmark scene preparation snapshots

Renderer offers an opt-in `FrameScenePreparationStats` snapshot for test collectors. It reports the actual prepared primitive count and
the number of executed SceneRenderPreparation calls for a Scene and graphics frame; it adds no stage timers. Normal rendering leaves
collection disabled. A collector queries by the graphics frame ID saved before rendering, because Present advances that counter before
Application's after-update callback. Snapshots and `FrameViews()` are borrowed render-owned observations and require serialized recording
or an equivalent existing synchronization boundary. The RenderGraph compile statistics accessor describes the last View graph, rather
than a sum over all Views in the frame.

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
without fogging the captured background a second time. Standalone asset previews retain ordinary shading.

This first model has no physical refraction offset, glass thickness/absorption or ordered multilayer transmission;
all glass samples the same pre-transparent snapshot. Shadow maps still use the existing opaque/alpha-test caster policy.

Postprocess overlays (PickBuffer, selection outline, GizmoPass and EditorDebugPass) explicitly load their existing
final color/depth attachments before drawing. They preserve the scene independently of transient texture load defaults.
When postprocessing produces a larger color output (DLSS SR), `PostprocessOverlayDepth` point-samples the scene depth
into a matching DSV. Depth-tested overlays use `RenderPassContext::FinalDepthHandle()` and the final color dimensions;
the original scene depth and render viewport remain at the scene input resolution. This avoids DX12 clamping the
overlay viewport to the smaller scene depth attachment.
WireFramePass also uses the final color/depth handles, matching their viewport and explicitly loading both attachments.
Pure Wireframe initializes color/depth through WireframeClear even without a sky. It bypasses Lit features, HZB and
postprocessing because it has no GBuffer, depth-copy or motion-vector producers. Sky passes read/load attachments only
when preserving earlier geometry; their clear mode declares writes without reads of uninitialized targets.
The overlay depth copy uses its own `postprocess_overlay_depth.hlsl` shader/pass 0, leaving the shared Blit shader
unchanged. Shader pass metadata must be declared inside the `//info begin` / `//info end` block.
Depth/stencil comparison text uses `Never`; the old `Nevel` constant and the Shader Tools `//info bein` marker alias are removed.
`Scripts/MigrateAssetSpellings.py` converts older HLSL metadata offline without changing code identifiers or ordinary comments.
AiluShaderTools schema, parser, normalization, completion and TextMate metadata scope use the same canonical contract.


Each View starts with value-initialized `RenderGraphResources`, so its first Graph cannot select another View's temporal output.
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

Editor 和 Player 都使用 `RenderPipeline`。Pipeline 持有唯一的 `Scope<Renderer>`，`GetRenderer()` 返回借用指针。
它负责 FrameResource slot、主相机/Preview、
CaptureJob 队列、独立输出 Pass、Game HUD 与 Native UI/Present 的调度。Scene extraction 和单 View Graph 仍由 Renderer 处理。

调用链为 `Application` → `RenderPipeline` → `Renderer::RenderView` → RenderPath/RenderFeature → RenderGraph → GraphicsContext → RHI。
新增 RenderPath 时，在 `Renderer::ResolveViewConfig` 和 `ResolveRenderPath` 决议路径，在 Renderer 中记录该路径的基础 Pass，并通过 `SupportsView` 声明 feature 支持条件。
SceneRenderPreparation 继续提供场景数据，RenderGraph 继续消费 Pass 的显式资源访问。

### Removed legacy scene representation

旧的 `RenderObject` / `VisibilityObject` / `ViewEntity` / `FramePacket` scene cache 与其 ECS callback 已删除。
`SceneRenderPreparation` 从 ECS 构造 `ScenePrimitive`，是唯一有效的场景提取路径；`RenderPipeline` 不再维护额外的 render-object queue。

常规 Camera、Preview、Offscreen 与 Cubemap face 都经 `Renderer::RenderView(RenderViewRequest, ...)` 构建并执行独立 Graph。
不存在 Renderer 直接 `Render(Camera, Scene)`、静态 TaskPass 队列或 Graph 关闭时的传统 Camera/TempRT 回退。

### View requests and captures

`RenderViewRequest` 持有 Camera 值快照与输出 `Ref<RenderTexture>`，携带 Scene identity、source camera ID、ViewId、
purpose/feature settings、提交序号和目标 array slice。值快照由 `Camera::CreateRenderSnapshot` 创建，默认保留逻辑 Camera RuntimeId；
普通 authoring copy/assignment 仍分配新的 RuntimeId。TAA/Exposure 按 RuntimeId、ViewId、reset revision 和帧连续性判断历史，
不比较每次快照的地址。临时 Camera 不会以栈指针进入延迟队列。

`LightingSystem` 在 Scene RenderData/main thread 调用 `SubmitCapture`，只收集 CaptureJob。
Pipeline 先取得有界 CPU frame credit、建立当前 FrameResource slot 并准备 Scene，再处理仍匹配 active Scene identity 与有效性谓词的
捕获，再处理主 Camera 与 dirty Preview。旧 Scene 请求被丢弃；输出 wrapper 由请求持有，native GPU resource 的在途生存期由 RHI packet/fence 管理。

Cubemap request 展开为六个 View：每面使用独立透视 Camera 快照、ViewId、View CB 和目标子资源，关闭后处理/AA/SR，
共享覆盖整个六面录制范围的 ShadowSet，仅首面录制其 shadow maps。各面 Graph 的 FinalBlit 显式写相应 base-mip array slice。
`CaptureGraphCompletion` 在最后一面的 FinalBlit 之后向同一 Graph 注册 Filter 或 SH Projection/Readback，读取该输出的最新版本；
Filter 声明完整六面读及 radiance/prefilter 输出 mip/slice 范围。Environment 消费新滤波版本，Graph handle 不跨帧保存。

前五面 Graph、末面与后继 Graph Pass 按同一 DIRECT queue FIFO 提交；底层 queue-state overlay 负责跨 Graph 状态转换。
这建立 GPU 工作顺序，但不是 CPU 等待 GPU 完成。`CaptureJob::_on_recorded` 只报告记录/排队结果；真正的回读完成由提交 fence 后的
ReadbackBuffer callback 表示。StaticDiffuseProbe 的 worker 仅复制 SH 数值，dispatcher 回主线程后校验 Scene identity、当前 bake state、
group、规格/位置、取消/重启状态与旧 baked-data 引用。Clear/取消立即使旧 bake state 失效，迟到回调不能恢复已清除的结果；
LightingSystem::StaticSystemTypeId 由 Engine 唯一实现并导出，使 Editor 的取消入口与 Engine 场景系统查找使用同一 ID。

发布前先保存本地 Asset candidate 文档；新 URI 再以 SaveAssetDB(Project, candidate) 仅持久化 GUID/path/type 索引，成功后才注册。
已有 Asset 的指针/GUID 保留，只有保存成功才替换数据并显式 AssetRegistry::Publish，使稳定 handle 与 Asset 对象一致；
保存失败取消本次 bake，保留旧对象、引用与 Scene revision，不保存其他 dirty 文档。下一遍烘焙从已经发布的上一遍结果继续。

### Output passes and Game UI composition

非 Scene 的纹理预览通过 `AddOutputPass(Ref<RenderPass>) / RemoveOutputPass` 注册到 Pipeline 实例，替代一次性静态裸指针队列。
Pipeline 持有 owner，在相机正式执行前构建输出 Graph，再调用 `UIRenderer::Prepare`。
注销发生在 main thread，图形资源的在途 native 使用仍依赖既有 RHI fence 协议。
Graphics Analyzer 的 3D 纹理预览使用所选相机 Graph 的 Before/After access observer；旧 Texture3DView / Show3DTexture 入口已移除，
不再由旧窗口注册全局 output pass。通用 VolumeTexturePreviewPass 保留为 Engine 渲染 helper，复用实际网格 bounds、显式 mip、
单次 exit-face 光线积分和浮点目标；它的 premultiplied color/alpha 使用 One/OneMinusSrcAlpha 混合。密度积分为 32 步调试近似，
不能将累计 radiance/transmittance 再解释为密度。XYZ raw slice 与体积积分的含义分离。

Game HUD widgets 由 GameUIService 持有，目标是 Pipeline 的 LDR sRGB `GameViewOutput`：

1. Camera Graph 发布 display-linear 输出；`GameOutputScene` 输出 Graph 显式读取它并写 GameViewOutput，硬件完成 sRGB 编码。
2. 随后的 native `GameUI` command stage 在同一 DIRECT FIFO 上将输出转为 RTV、以 Load 绘制 HUD，再转为 AllShaderResource。
   Widget renderer 保留自身的纹理/缓冲资源协议，未伪装为只有一个目标依赖的 Graph Pass。
3. Native UI/window capture 在上述提交之后录制/提交；Player 从 `GetGameViewTarget()` 选取当前场景/HUD 输出，
   Editor GameView 使用同一目标。主窗口捕获读取 UI 合成后的 backbuffer 并恢复 RTV state。Application/RHI 负责 ImGui、Present/EndFrame。

Game HUD 或 window presentation 存在时，UI 录制串行；其余 Editor UI 允许 CPU 并行录制，但 join 后才提交其 command buffer。
SceneView 继续读取 Camera 原始输出，不包含 Game HUD。Offscreen 跳过 native UI/window presentation。

Renderer presentation 按稳定 ViewId 缓存，规格变化替换资源；闲置超过 120 帧淘汰，64 项的回收目标不强制驱逐本帧仍在使用的 View。
GameViewOutput 按尺寸复用，非当前输出闲置超过 120 帧后回收，避免历史尺寸永久累计。Editor `RenderView` 对当前显示纹理持有
`Ref<Texture>`，`SetSource` 更新 Image 前取得该引用；暂停或隐藏的视口仍可消费旧图，Renderer cache eviction 不代表 UI 已停止消费。
native GPU 对象释放仍依据实际 fence，不以 CPU 帧龄替代 GPU completion。

## Renderer

当前 `Renderer` 负责较多职责：

### Scene extraction

Renderer 按 Scene identity 持有 `SceneRenderPreparation`。该组件负责场景提取、Primitive 与材质索引、静态探针缓存、灯光数据以及
向当前 `FrameResource` 上传数据。它提供 `SceneRenderData` 供裁剪任务和渲染路径消费，GPU 缓冲仍由帧资源持有。
同一 Scene/frame 只准备一次；跨帧重新提取，闲置 Scene owner 超过 120 帧后淘汰。视图裁剪等待结束及可见蒙皮准备后刷新 Primitive 和裁剪结果的顶点缓冲。
每视图的灯光阴影绑定在 ShadowSet 准备之后写入独立 View 缓冲，不修改基础 Scene 常量。

`SceneRenderPreparation::Prepare` copies the scene's `WindFieldSnapshot` by value into `SceneRenderData::_wind_field`. `PrepareScene` writes it into the existing `CBufferPerSceneData` (`b2`) `_WindDirectionAndSpeed`, `_WindGustAndTurbulence`, `_WindAdvectionCur` and `_WindAdvectionPrev` float4 slots; inactive wind leaves all four slots zero. The existing global per-scene constant-buffer binding makes these fields available to graphics and compute shaders without adding a wind RenderFeature, pass, texture or extra binding.

Foliage is the first GPU consumer of this global wind contract. `foliage_common.hlsli` evaluates bend/gust/flutter from the global scene slots and the integrated current/previous advection and gust phase, so speed changes do not rewind phase and the MotionVector pass compares the same current/previous snapshot values. `FoliageRenderer` owns no time-based wind state; `FoliageComponent::_wind_strength` maps to the per-object local strength multiplier (`_FoliageWindOverride.x`). Foliage materials expose `_HeightScale`, `_WindStrength`, `_WindFlutter` and `_WindSpatialFrequency`; `_WindParams`, `_WindDirection` and the retired component direction/speed fields were removed and the project vegetation assets were migrated to the new schema.

### GPU-driven foliage, multi-LOD and historical HZB

`FoliageRenderer` defaults to the GPU-driven path while keeping the M1 CPU chunk path available through
`SetGpuDrivenEnabled(false)`. CPU coarse chunk culling still bounds the candidate work; `foliage_cull.hlsl` then runs
`FoliagePrepare` once and `FoliageCull` per component chunk item. `FoliageCull` performs per-instance frustum/distance
checks, stochastic LOD selection, optional historical-HZB occlusion, and writes compact `uint` indices into
`_FoliageVisibleIndices` (`4B` per instance; `FoliageInstanceData` remains `32B`) while atomically incrementing the
per-bucket argument count.

`FoliageGpuBucketDesc`/`_FoliageBatchArgs` represent each active `(layer, LOD)` bucket. Arguments are stored as five
`u32` words so the count field is a plain `InterlockedAdd` target; D3D12 `ExecuteIndirect` reads the same 20-byte
`D3D12_DRAW_INDEXED_ARGUMENTS` records. `CommandBuffer::DrawIndexedIndirect` exposes multi-command `max_command_count`
and an optional `count_buffer`; `FoliageRenderer` currently submits one single-command indirect draw per bucket with no
count buffer. Each bucket binds `_FoliageInstances` and `_FoliageVisibleIndices`, while `FOLIAGE_INDIRECT` indexes the
visible slice through `_ObjectID` (the bucket's reserved `_visible_offset`). D3D12 `SV_InstanceID` does not include
`StartInstanceLocation`; the per-object base is carried explicitly instead of relying on that field.

`FoliageLayerDesc::_lods` accepts up to four `FoliageLodDesc` entries with independent mesh/material/submesh,
`_screen_relative_transition`, `_max_distance` and `_cast_shadow`. Legacy `_mesh`/`_material`/`_submesh_index` remain the
LOD0 compatibility fields and are synchronized by `NormalizeFoliageLayerLods`; old `.almap` layers without `_lods`
migrate to LOD0 when deserialized, and `.ailufoliage` v2 payloads preserve LOD descriptors while v1 payloads remain
readable. Main-view LOD selection uses the projected screen-relative radius with a seed-derived jitter for stochastic
transitions; shadow views use LOD0 and skip historical HZB.

The main view consumes the previous frame's HZB because `HZBPass` runs after GBuffer (`kAfterGbuffer`). `Renderer` keeps
one persistent `RendererHZBHistory_<view_id>` texture per view (`kRGFloat`, half-resolution `float2` min-max mip chain),
imports it into the RenderGraph, and exposes `RenderViewContext::_hzb_history_valid` only when a contiguous previous
frame rendered at the same dimensions. `FoliageRenderer` additionally checks camera/projection continuity and disables
historical HZB on the first frame, cuts, resizes or toggle-off. `hzb.hlsl` stores `(nearest, farthest)` per texel; under
`_REVERSED_Z`, `.x` is the maximum depth and `.y` is the conservative minimum (farthest) depth used by occlusion tests,
and the 2x2 reduction uses offsets `(0,0),(1,0),(0,1),(1,1)`. SSR consumes the same min-max HZB contract. Shadow views
use only light-frustum/distance culling.

Foliage instance data is uploaded with `GPUBuffer::SetPersistentData`: the static instance buffer version is reused by
command recording across frames, whereas a transient frontend frame upload page can be retired and reused after its
frame slot cycles. `FoliageRenderer::ReadBackViewGpuStats` provides a blocking test/inspection readback of cull counters
and per-bucket indirect arguments.

Foliage cutout passes (GBuffer, ShadowCaster, MotionVector and DepthOnly in `foliage_lit.hlsl`) use deterministic alpha cutoff (`clip(alpha - _AlphaCulloff)` via `ApplyFoliageAlphaTest`). `TextureImporter` prepares transparent color textures (`ETextureContent::kColor`) with multi-source RGB dilation into `alpha == 0` pixels and linear-light alpha-weighted mipmaps; cutout textures (low mid-alpha fraction) also apply per-mip coverage-preserving alpha scaling against threshold `0.5` so sparse grass blades preserve coverage at medium/long range without black mip bleed or static stipple noise. `Camera::_anti_aliasing` defaults to `EAntiAliasing::kTAA` (cubemap probe snapshots keep `kNone`).

主要步骤：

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

`_scene_primitives` 已被多处实际消费，包括 Editor picking、DDGI 和 ray-tracing scene proxy。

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

每个 view 的 Camera layer mask 按 `(primitive_layer_mask & camera_layer_mask) != 0` 过滤；CustomVP 只跳过 Frustum 检查，不跳过 layer 过滤。
Shadow view 使用 `EngineConfig::ShadowCaster` mask。新的 view/culling 功能接入这条路径。

`BeginScene()` 依次准备视图目标和曝光设置，解析场景及相机数据，选择并排序 Pass，绑定视图资源，等待场景系统，再录制 RenderGraph。
`RenderView()` 使用请求快照构建单 View Graph，接入输出/捕获尾部 Pass 后 Execute，并调用 EndFrame；失败返回空输出。

### Systems and passes

Renderer 当前直接拥有：

```text
EnvironmentSystem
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

Feature 的运行时启用覆盖有三种取值：按默认策略、显式关闭、显式开启。Editor 与自动化可设置或清除覆盖，
Renderer 在视图准备时结合管线和相机用途决定实际调度。Raster 默认调度 SSAO 和体积雾，正交视图跳过体积雾。
Path Tracing 默认调度 RayTraceGI，RTXDI 需要显式启用。Path Tracing 模式下显式关闭 RayTraceGI 时回退到 Raster。
探针视图跳过上述四项，也不会因探针自身的调度限制修改 RayTraceGI 的 denoiser 激活状态。
体积雾积分 Pass 在 RenderGraph 声明写入后发布累积纹理版本，合成、透明物体、Sprite 和 Gizmo 读取该版本。
每次 Graph 使用全新的 `RenderGraphResources`。DDGI 在自身更新 Pass 之前准备 deferred lighting 的 atlas 和 probe data 绑定。
探针或同帧后续视图可采样已存在的 atlas，探针更新仍由 DDGI 按每帧一次的策略控制。
自动化 `render.list_features` 的 `active` 表示请求值，
`override` 为布尔值或 null。执行状态以该视图的 RenderGraph Pass 为准。

Renderer 的注册表保存 Feature 的注册 ID、视图策略和所有权。内置条目由 Renderer 持有，外部条目借用实例。
借用方在渲染录制空闲时注册和解除借用，并在销毁实例前完成所需的渲染及 GPU 同步。Editor 在项目回滚或关闭时，
通过现有渲染线程停止入口和 GPU 等待完成 Picking、Debug 的解除注册。
RayTraceGI 的实例保留反射设置，shader 和 GIPass 在首个启用 Path Tracing 的非探针视图创建。当前变体准备失败时，
该视图使用 Raster。重新启用复用已创建的资源。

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
- terrain（扩展方向；当前 GpuTerrain prototype 不调度）；
- ray tracing feature；
- sprite rendering 等。

未来 plugin system 若允许渲染插件接入，优先考虑注册/注销 RenderFeature 或更高层 factory，而不是 plugin 直接修改 Renderer 内部容器。

当前 `VolumetricFog` temporal light history 按 `RenderViewContext::_view_id` 保存在 feature 实例内，每个常规 View 有独立
的双缓冲 3D light texture 和上一帧相机参数。相机切换、cut、投影/深度范围变化及 temporal 重新启用会使 history
失效。Cubemap face 使用独立 scratch texture，并明确关闭 temporal reuse。

Froxel XY dimensions are derived from the current renderer viewport using the feature's configurable pixel tile size;
Z slicing uses the runtime depth of the froxel textures. A viewport or quality layout change recreates the light,
accumulation, and per-camera history textures, which resets temporal history.

### Screen Space Reflections (SSR)

`SSR` is a built-in `RenderFeature` registered with default-active=false; Editor and Automation can enable or override it
at runtime. `SupportsView` admits only camera, deferred, lit, non-cubemap, non-debug-voxel views. Water and forward
transparent materials are outside this standard deferred SSR path.

Data flow:

- `SSRPreparePass` (event 250) sets `RenderGraphResources::_ssr_active`. `DeferredLightingPass` then passes
  `_SkipSpecularIBL = 1` into `CalculateLightPBR`/`AmbientLighting` and omits only the `PrefilterEnvTex` specular IBL
  term; direct lighting, diffuse IBL/GI, AO and emissive remain unchanged.
- `SSRPass` (453) runs after `MotionVectorPass`, `TerrainMotion` and `FoliageMotion` (450-452) and before
  `TAAOpaqueSnapshot` (456), so opaque lighting, sky and fog are available as a snapshot and the result enters TAA/SR and
  forward transparent passes. The graph records `SSR_CopyColor` (color-target snapshot), `SSR_Trace`, optional
  `SSR_SpatialDenoise`, optional `SSR_Upsample` and optional `SSR_TemporalAccum`; every read/write is an explicit
  RenderGraph declaration.
- `SSR_Trace` rejects pixels with far depth, roughness above `_max_roughness`, negative subsurface specular data, or no
  F0/metallic, then Hi-Z marches min-max `(closest, farthest)` `_hzb` (`kRGFloat`, half-resolution mip0..N-1) and validates full-resolution hits against
  `_depth_tex` with `_REVERSED_Z` signed checks. Smooth pixels (`roughness < 0.08`) use deterministic reflection;
  rougher pixels use GGX VNDF sampling with frame-index jitter. Hit radiance is converted from the current pre-exposed
  target to SceneLinear by dividing the current pre-exposure. Confidence combines edge vignette, camera-facing fade,
  roughness fade and hit validity; output is RGBA16F `(radiance * confidence, confidence)`.
- `SSRSpatialFilter` runs a normal/plane-distance/roughness bilateral filter over trace resolution with adaptive radius
  (3x3 for `< 0.25`, 5x5 otherwise; smooth mirrors bypass blur). For half-resolution tracing, `SSRUpsample` performs a
  full-resolution bilateral upsample using full-resolution geometry.
- `SSRTemporalAccum` keeps two footprint-exact RGBA16F SceneLinear history textures per `Camera::RuntimeId()` inside the
  SSR feature. History use requires a contiguous rendered frame, unchanged view ID, dimensions, projection/camera pose,
  exposure mode, camera reset revision and temporal enable state; it is invalidated on cut, resize, skipped frames,
  disabled temporal/debug and explicit reset, and idle cameras older than 120 frames are evicted. Reprojection uses
  surface motion vectors plus the TAA-aligned previous/current jitter difference; 3x3 neighborhood variance clipping,
  normal/plane/roughness discontinuity rejection and history confidence clipping limit ghosting.
- `SSR_Resolve` (454) additively blends `lerp(PrefilterEnvTex, SSR, confidence) * EnvBRDF * AO * GetPreExposure()` into
  `_color_target` (`One, One`), restoring energy conservation with the skipped specular IBL when the SSR texture is absent
  or confidence is zero. The split additive path is quantized by the existing R11G11B10 color target; measured
  off/on differences are target-quantization budget, not a second lighting term.
- Debug mode 1 outputs SSR radiance, mode 2 confidence and mode 3 HZB mip/step/hit debug values through `SSR_Debug`
  (600), overriding the final color for inspection.

### Surfel GI CPU Buffers, Debug Host & Surface Identity

The legacy GPU Surfel GI placement, spatial grid, ray-traced lighting, two-bounce, visibility bounds, and deferred gather algorithms have been removed.
`SurfelGIFeature` provides CPU static placement, a runtime structured buffer and independent Debug visualization. `DeferredLightingPass` binds the runtime
Surfel SRV/count and exposes `SampleSurfelIrradiance`; this hook currently returns false, preserving `DDGI -> Static Diffuse Probe -> Environment IBL`.

- `SurfelDebugSource` stores at most 4,096 CPU-authored `SurfelDebugData` (64-byte) records and allocates GPU buffers (`SurfelGI_DebugFixturePoints` / 1-element `SurfelGI_DebugDummyPoint`) only on demand when debug visualization is active.
- `Engine/{Inc,Src}/Render/Features/Surfel/` owns the Debug host and CPU static reference placement. The component Inspector explicitly rebuilds
  a snapshot after joining pending render recording; scene extraction, longest-edge candidate subdivision and seeded spatial rejection never run per frame.
  Extraction reads retained Mesh CPU vertices/indices from enabled opaque StaticMeshComponent instances, excluding dynamic/kinematic rigid bodies,
  missing/transparent/alpha-test materials and skeletal geometry. GUID-sorted instance/submesh groups, world-edge geometric normals and bounded CPU
  candidate/work/final counts define the reference result. A failed rebuild preserves the previous valid snapshot; it never commits truncated points.
- The host owns the accepted CPU metadata and a weak Scene lifetime identity, without retaining Mesh pointers. A camera view of a different/expired Scene
  invalidates the snapshot. Placement spacing/seed/budgets are session settings; geometry changes require an explicit rebuild. Debug disk radius only
  changes visualization data. The checksum hashes stable index/position/normal and CPU surface/source metadata field by field, excluding disk radius.
  Debug upload reuses SetPersistentData and the existing RenderGraph SRV imports; the Debug buffer has no UAV or GPU placement writer. New indices start
  with zero lighting history. The Debug buffer is not consumed by GI lighting or reconstruction.
- Each successful CPU rebuild also creates a separate 48-byte `Surfel` snapshot (`ShaderFeatureInterop.h`): position, float spacing, normal, surface ID,
  zero irradiance and zero sample count. `SurfelGIFeature` owns its SRV/UAV buffer and uploads only a dirty snapshot, independently of Debug draw flags.
  A feature-owned prepare pass publishes buffer/ref/count into the per-view context before DeferredLighting, which declares the SRV read and binds
  `_SurfelBuffer` (t25) / `_SurfelCount`. Disabled, empty or unsupported views use a persistent one-element zero SRV with count zero. Scene changes clear
  the CPU snapshot and runtime buffer; failed rebuilds retain the previous valid snapshot. The 64-byte Debug buffer is never bound as runtime Surfel data.
  Future lighting writers must declare UAV writes and publish the resulting RenderGraph version before deferred sampling; no GI algorithm is supplied.
- `SurfelDebugPass` is enqueued only when an enabled `SurfelGIComponent` enables disk, coverage, or 16px tile-grid visualization, running `surfel_debug_coverage`, `surfel_debug_disk`, and `surfel_tile_grid` without DXR.
- `SurfelGIComponent` and `SceneSurfelGIComponentDocument` preserve legacy serialized fields for `.almap` / prefab compatibility; legacy algorithm parameters have no runtime effect and are marked inactive in the Inspector.
- `DeferredGeometryPass` still writes `_SurfacePrimitiveIdentity` (`R32_UINT`, primitive index + 1) alongside the GBuffer attachments.

## RenderPass

RenderPass 通过 `OnRecordRenderGraph` 注册工作单元；传统 `Execute/BeginPass/EndPass` 接口与其业务实现已删除。
独立 preview 也是资源声明完整的 Graph Pass，平台 widget/Present 保留清晰命名的后 Graph command stage。

新的 pass 应尽量：

- 显式声明输入/输出；
- 通过 RenderGraph 获取资源；
- 避免隐藏的跨 pass mutable state；
- 只在必要时使用全局 resource binding；
- 保持 record 与 lifetime 可追踪。

### Dormant prototypes

`GpuTerrain` and `VoxelGI` keep their feature types/authoring settings, including GpuTerrain's reflected properties.
Their former direct-command prototypes never implemented OnRecordRenderGraph and produced no output in the Graph-only renderer.
They now explicitly return false from SupportsView; the unconsumed legacy pass implementations and Terrain initialization submission are removed.
A resource-declared implementation and its runtime validation remain separate follow-up work. They are not active rendering capabilities.

## Frame, Scene, View and Graph contexts

### Render frame identity

Main reserves a monotonic submission ID through `GraphicsContext::ReserveSubmissionFrame` before scene or UI-only frame setup. Zero is valid;
mode toggles and Worker stop/restart do not reset the sequence, and an aborted reservation is never reused. Skipped logic ticks do not reserve IDs.
`Application::GetFrameCount` remains the logic tick; `GraphicsContext::GetFrameCount` remains backend progress for diagnostics/legacy maintenance.
Neither the swapchain image index nor a queue fence is a render submission ID.

`RenderFrameContext` carries the ID, FrameResource borrow, fenced slot and FrameAllocator borrow. Main prepares `NewFrame(frame_id)` and binds
that context before draw recording. Renderer copies it into each view/pass; Camera preparation, temporal features and frame caches use that ID.
CommandBuffer acquisition/Clear freezes its recording context before a joined UI job can use it. Its material cache key, slot and allocator therefore
come from one snapshot. Standalone previews have no submission ID; their frontend retains a private CPU snapshot allocator and persistent upload owners
through ordered immediate recording/submission. Native GPU owners still retire against the actual queue fence.
Background resource-only command buffers have no frontend snapshot allocation authorization. An explicit standalone Begin used for draws must also prepare and bind frame resources.

Worker groups capture the consuming ID; pending Prelude is assigned at Begin, and legal post-terminal resource work remains next-frame Prelude.
Frontend statistics are sealed under the producing ID and backend statistics under the consuming ID. Capture source IDs are copied at recording;
manifest `engine_frame_domain` distinguishes submission IDs from standalone legacy backend progress. Capture timeout accounting uses backend progress
separately, including when source and progress values differ. ViewCapture retains the previous output's source ID across its deferred readback.

FrameResource Active/SetActive are Engine-owned exported functions, so native consumers share the same Main-only borrow. Destruction clears that borrow.

CPU submission capacity defaults to one. `EngineConfig::_enable_inter_frame_streaming` is opt-in and requires a running, nondeferred async Worker;
when enabled it admits at most two CPU frames through the same protocol. Single-thread and intra-frame modes retain capacity one; Graphics Jobs is
independent. Scene, offscreen and UI-only use the shared reservation before slot/setup work. CPU record indices never select the three GPU lifetime slots.
M5 acceptance of the opt-in path is recorded separately from the default behavior; the setting remains disabled by default.
The Main producer and oldest backend consumer have separate identities; next-frame resource Prelude cannot cross an earlier terminal. Exact-ID waits
and finite admitted-frame drains replace the normal previous-frame completion boolean. Main may prepare N+1 while Worker consumes N; N completion
never clears Main's producing context. `LastSubmissionFrameId` means the last successful Seal,
not CPU/GPU completion. Inter-frame CPU lead is available only through the explicit opt-in setting.

Each slot occupation has a FrameTicket (submission/allocation ID, slot index, monotonically increasing slot epoch). NewFrame waits for matching prior
CPU completion and that ticket's actual submitted queue fence before returning transient handles or resetting allocator/upload/constant-buffer storage.
It never samples the latest global CPU fence to infer ownership. Present and offscreen EndFrame attach a one-shot callback before their internal native
submit; the callback records that submission fence. Worker publishes CPU completion only after terminal processing, jobs, cleanup and Registry read scopes
finish, outside its protocol lock. Failure pins the generation until teardown; zero and device-removal sentinel fences cannot authorize reuse.

Frontend uploads close before terminal admission and seal before Worker Seal. Main-only active-slot accessors do not authorize background uploads;
joined frontend jobs use their frozen ticket. Standalone/post-terminal constants use persistent owners, and graphics/compute/DXR decoding retains exact
native upload pages until the list's actual GPU fence. UI's shared identity object buffer is initialized once; transformed drawers keep per-slot buffers.
RG pool handles may remain held across frames. Returning a live handle requires an active release ticket and no future caller use; the handle becomes
available only after that release ticket completes on CPU and GPU. Each manager lease carries a nonzero identity, so an old handle copy cannot return a
new lease after the same resource pointer is reused. Main performs pool maintenance; Worker cleanup requests it without mutating the pool.

The separate legacy RenderTexturePool issues globally unique opaque lease IDs rather than physical Object IDs. Frame-owned leases retire only at
that ticket's CPU completion and actual terminal fence. Standalone terminal admission seals an explicit lease list, so later acquisitions are untouched.
Release requests and safe cancellation do not prove retirement. A started submit without its callback fence remains pending/pinned; stale lease returns
cannot free a later lease of the same physical texture. Persistent registrations use a separate Object-ID index. Main periodically deletes only completed,
inactive allocations, with Ref destruction outside the pool lock. No global unused-RT sweep or latest-CPU-fence inference authorizes reuse.



`RenderingData.h` declares `RenderFrameContext`, `SceneRenderData`, `RenderViewContext`, `RenderGraphResources` and their composed
`RenderPassContext`. There is no active `RenderingData` type or compatibility overload. Renderer creates a local pass context per RenderView;
each cubemap face receives fresh View and Graph state. Context Camera pointers borrow the request-owned value snapshot only through synchronous Graph recording.
The shared ShadowSet spans all six cubemap recordings; deferred native callbacks capture their required values/resources rather than borrowing either CPU object.

Scene preparation is cached by Scene identity and engine frame. It owns the environment snapshot and base Scene constants; request flags live in View constants.
Shadow-patched Scene constants and area-light buffers are separate per Scene/View/frame slot. FrameResource retirement follows the existing frame-slot fence.
View identity combines Scene identity, Camera RuntimeId, purpose and cubemap face. Output, culling and feature history owners use that identity or validate it
alongside camera-local storage. Graph handles are invalidated at Graph end; histories retain actual owned resources, never handles from another Graph.

Gizmo world/screen lines and texture quads use dynamic CPU-visible vertex buffers with vertex bindless SRVs disabled: their shaders consume input-assembler
attributes. Gizmo owns geometry groups indexed by the active FrameResource slot and by Submit order within the frame. NewFrame waits for the slot
matching prior CPU ticket and actual final GPU fence, then releases completed native readers before reuse; each Submit in one frame takes a separate group, preserving snapshots from earlier Views. Frame identity comes
from RenderPassContext and must match the actual producer when one exists. Texture quad buffers are created lazily. SetData retains its ordinary ownership/capacity checks and copy-on-write fallback; this does not
authorize overwriting live geometry or bypassing actual GPU fences. Mesh/instanced-mesh buffers and texture SRVs retain their existing paths.

Global Shader/ComputeShader bindings remain sequential recording state. Renderer explicitly rebinds Scene/View buffers before each View; commands capture bindings
at dispatch/draw recording. This does not authorize parallel scene recording or deferred requests borrowing stack Cameras; Pipeline owns capture scheduling.

Draw and compute dispatch snapshots include resource readiness in their validity. A pending upload must not leave a required root binding unset while the draw/dispatch
continues. Geometry submission also checks vertex/index/indirect buffers. DDGI allocates its probe resources before testing readiness and only advances its update
frame after scene/probe buffers are ready. Feature owners must keep temporal validity separate from allocation and from recording a skipped GPU operation.

FrameResource 首次创建 primitive-index、Scene material/primitive/GI/static-probe 结构化缓冲，以及 View area-light 缓冲首次创建/扩容时，
使用 `GPUBuffer::CreateSync` 先建立本次录制需要的 native allocation/views。一次性 Capture 不能依靠下一帧重试来补齐这些输入：
若按异步创建方式留待以后就绪，安全的 readiness 检查可能跳过它唯一一次 Lighting dispatch。
无 initial data、无 normalized counter 的新缓冲创建只涉及 CPU allocation/views，可立即 ready（created fence 0）；
Append/Indirect 等 normalized descriptor 含隐式 Counter 时仍保留实际 GPU counter 初始化 fence。
后续 `SetData` 仍生成既有 command-local immutable upload version；异步工厂、transient pool 和 frame-slot/fence 退休协议未改，
此处不新增全局 WaitForGpu，也不把 GPU 初始化或数据上传当作已经完成。详见 [RHI allocation readiness](rhi-dx12.md#allocation-only-buffer-readiness)。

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

`RenderPassContext` 是 pass/feature 与 renderer preparation 之间的数据桥梁；字段应放到对应的 Frame/Scene/View/Graph 作用域。

新增共享 per-frame rendering data 时先判断：

```text
Is it scene-level?
Is it view-level?
Is it feature-local?
Is it GPU resource?
```

Feature 自己拥有历史资源；不要增加隐式的全局 CurrentCamera/CurrentScene 上下文。

## Directional shadow near-plane coverage

Directional surface shadow filtering in `shadow.hlsli` statically selects PCSS with `AILU_DIRECTIONAL_SHADOW_PCSS=1` (default),
or the existing fixed-radius 16-tap PCF with `=0`. PCSS defaults to a 32-tap blocker disk (including an explicit center tap)
and a 32-tap comparison-filter disk. `AILU_DIRECTIONAL_PCSS_BLOCKER_SAMPLES` and `AILU_DIRECTIONAL_PCSS_FILTER_SAMPLES`
allow static overrides (at least two blocker taps and one filter tap). A 32+64 override is a higher-quality option;
the former 64+128 configuration is retained only as a reference budget. No runtime quality branch or new resource is needed.
Separate interleaved-gradient-noise rotations decorrelate their distributions
per raster pixel. Pixel coordinates are reconstructed with the current view VP and `_ScreenParams.zw` (width/height;
`.xy` contains reciprocals). Seeds do not use frame index; TAA can further reduce spatial sampling grain.
The casting light's existing `_LightParam0` supplies
`LightData::_angular_radius` in degrees (an angular radius, not diameter); PCSS uses `tan(radians(clamp(angle, 0, 5)))`.
The former fixed `AILU_DIRECTIONAL_PCSS_TAN_HALF_ANGLE` macro is no longer used.
The orthographic matrix's depth-row length converts device-depth differences to world distance; the cascade sphere radius
converts world penumbra size to UV. This applies to camera cascades and the shared single-orthographic probe path without
new CPU constants, resources or runtime keywords. Volumetric lighting retains `ApplyCascadeShadowHard`.
PCSS evaluates world-position derivatives before divergent cascade selection and derives the receiver-plane depth gradient
for the selected orthographic map. Blocker depths are compared at snapped texel centers against that plane; separation is
measured relative to the plane rather than the center pixel. Filter comparisons correct each tap's depth and conservatively
bias for the hardware 2x2 footprint. The existing PCF radius is the minimum reconstruction footprint for sub-texel penumbrae
in distant cascades. Nearly singular receiver-plane gradients fall back to zero; geometry discontinuities and extreme grazing
angles remain limitations of derivative-based correction. PCSS converts depths with `DeviceDepthToLogic` and compensates
the static LESS comparison sampler under reversed Z.
Samples outside the selected map are treated as lit; no neighboring cascade is sampled to extend its coverage.
Highcourt's scoped image comparisons and small-displacement limitations are recorded in
`Doc/performance/2026/2026-12-16-directional-pcss-sampling.md`; subsequent budget selection is documented in
`Doc/performance/2026/2026-12-16-directional-pcss-budget.md`. They do not establish full-scene temporal acceptance.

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
factor is unchanged. There is no separate non-RenderGraph TAA resolve path.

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

## Asset snapshot lifetime

Scene extraction retains each unique Mesh/Material exact Object once in the existing FrameResource on the caller before parallel primitive jobs.
The frame clears that ownership only at its existing fenced reuse boundary. ECS mesh/material fields remain explicit instance versions; they change at owner
instantiation/edit/reload boundaries. SpriteRenderer's registered identity follows current via AssetRef and resolves a local snapshot; procedural sprites/materials
have mutually exclusive Ref owners. Shader-bearing feature/pass AssetRefs retain local exact snapshots for complete recording scopes, without per-draw pin creation.
Material bindings own their Shader/Texture exact snapshots plus binding-time dependency pins; same identity epoch refresh reuses demand. Runtime worker transient
bindings keep exact snapshots and never create owner pins or perform Catalog IO. Native command sidecars and RHI queue/fence retirement remain required after CPU
Object/cache release. RenderDefaults owns explicit built-in pins; generated resources retain their concrete creator owners.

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

`SceneRenderPreparation` owns the material-index namespace in `PrimitiveData` and uploads it to the matching current-frame material buffer.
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

Editor picking 等 pass 消费对应 View 的 `RenderPassContext` / `ScenePrimitive` 数据；Selection 的实体 ID 只在匹配的 active Editor Scene 中解释。

Picking 的 GPU readback 在 worker 上完成，只在该处复制 packed 值。通过 `Application::_dispatcher` 投递到主线程后，
才重新核对已渲染 Scene identity、解析 alive entity 并调用 Selection/UI 完成函数；回调不借用 SceneView 或 readback 映射地址。

Engine rendering core 不应依赖 Editor pass。

Editor-specific feature/pass 应位于 Editor，并通过 Engine 提供的扩展点接入。

## Current pressure points

### Renderer hard-coded feature ownership

Renderer 当前仍硬编码大量 feature pointer。

长期可以进一步 registry/factory 化，但普通功能任务不要顺手全面重构。

### View-scoped state

`RenderPassContext` 显式组合 Frame、Scene、View 和 Graph 数据。Renderer 不长期保存当前 Camera/Request/PassContext。
不要把 temporary graph handles 或短命 view 状态放到跨帧共享容器。同步借用与未来 Capture 请求所有权仍是两个不同边界。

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

SceneDrawSubmission exposes the existing queued draw producer/emitter from DrawSubmission.cpp to Engine and Editor passes.
GBuffer and opaque DynamicMotion use state-compatible instancing with the existing primitive indirection table. PickBuffer uses
kSubmissionOrder and merges only adjacent compatible opaque draws, preserving the original object order and depth-tie picking result.
Transparent items carry PreserveOrder and cannot instance; DynamicMotion retains transparent depth ordering. Pick's fixed 64-slot geometry
template cache borrows pointers only during the current queue recording and validates geometry ID, buffers, submesh and material.
All indirection indices are uploaded before the first draw snapshot; subsequent uploads retain normal buffer-version/COW ownership and fence retirement.

Shader caches MotionVector pass lookup including a missing pass and resets it during PreProcessShader. Material caches motion variant hashes
per pass in two bounded slots for rigid and CPU_DEFORM layouts; active keyword hash changes invalidate a hit, and ConstructKeywords recreates
the cache when shader metadata is rebuilt. Layout is inspected on each lookup. These caches are runtime state, use existing shader publication
and material ownership boundaries, and add no serialized asset fields.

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

## Historical texture capture transport

FrameCapture's optional historical texture path reuses `ImageCaptureService` with a memory sink. It records explicit Before/After copies at the
selected compiled pass boundary, waits for the native readback fence, and uses the existing background pool to publish owned CPU image values.
Its immutable linear RGBA32F results outlive RenderGraph transient texture reuse; no mapped readback pointer, live Texture pointer or deferred Graph
resolve is exposed to Editor consumers. MetadataOnly remains the default. Thumbnail and full-history capture operate on explicitly staged mip/slice
ranges with separate readback, CPU-image and GPU-preview payload budgets. GPU-preview byte accounting is logical image payload rather than physical
allocation/aliasing telemetry. GPU timestamps reliably associated with captured pass identities are currently unavailable.

The Editor main/UI thread creates its own preview upload from completed CPU pixels and waits for Texture readiness through the normal RHI path.
Display conversion uses private upload backing; it cannot mutate the retained historical image. Pending and rejected slots expose their actual
state without sampling a live target. S7 JSON v1 continues to export metadata only. An empty memory sink preserves ImageCaptureService's default
disk DDS/PNG encoding and manifest route; live sequence exports and composed-window screenshots remain separate capture sources.

## Main-window capture boundary

Editor automation render.capture_window uses ImageCaptureService to read the main window backbuffer
AFTER native UI composition in RenderPipeline's UI command buffer. RenderGraph pass captures do not
include dock-panel UI. The pipeline owns an atomic pending session ID; ImageCaptureService retains
session/readback lifetime and status. Capture restores render-target state before normal presentation.
editor.activate_panel activates an already registered reflected DockWindow via DockManager; it changes
panel focus, not scene data. Window capture transport completion does not establish text/glyph correctness.

PNG encoding follows the readback format: RGBA8/BGRA8 sRGB input preserves encoded RGB bytes without another gamma
transfer or Reinhard mapping. Linear UNORM input clamps to SDR and applies sRGB transfer once. Float/half HDR input
applies Reinhard only when `ImageCaptureSequenceDesc::_tone_map_hdr` is true, then applies sRGB transfer; alpha remains linear.
Main-window PNG capture requests `_tone_map_hdr=false`, ordinary scene capture keeps the default true, and the manifest
records the option. DDS output remains native. PNGs from before this format-aware correction are not exact palette
baselines. This changes exported pixels, not live UI rendering or scene tone mapping.

## FSR camera identity and animated water

FSR uses Camera's nonserialized process-local RuntimeId, allocated through one exported Engine function. Copy and assignment
of complete authoring camera state allocate a new temporal generation; self-assignment preserves it. CreateRenderSnapshot preserves the logical runtime identity
(or accepts an explicit stable identity for a render-only source); cubemap snapshots derive independent face identities. This identity is distinct from
persistent scene GUIDs and the camera history-reset revision. Quality sizes come from the locked SDK query before camera
matrix preparation; manual RenderScale applies to spatial fallback and does not multiply active SR sizes.

The WaterTest water shader uses the existing scene primitive root constants and primitive buffer for world transforms.
Its PER_OBJECT_CB variant retains the non-scene preview path. Forward and shadow vertices share the same world-space wave;
the shader does not generate deformation motion vectors or an FSR reactive mask.


## Live Editor views and temporal cache lifetime

During PIE, GameView keeps the main camera as the current view. A visible SceneView owns a separate render target and submits the Editor Scene
camera through the existing preview-camera path; both views consume the same completed Scene data. Play/Simulate previews render continuously,
while Edit-mode selected-camera previews retain dirty/revision-based refresh. If a capture temporarily makes the preview camera current, the
pipeline does not enqueue that same camera twice. Play-mode SceneView rendering does not enable authoring gizmos or Scene mutation.

TAA history is keyed by the camera's process-local RuntimeId. Setup tracks the last global render frame in which each camera was used and evicts
non-current entries idle for more than 120 frames, matching the existing frame-resource retention scale. Erasing the four history texture owners
uses normal native submission/fence retirement; active camera history and contiguous-frame reprojection rules are unchanged. A discarded PIE
camera therefore cannot leave a permanent history set in the persistent Renderer.

## Independent authoring view policy

RenderRequest can explicitly select Deferred Lit rendering and override uncovered background color and legacy manual exposure for an isolated
authoring view. Defaults preserve the current scene/environment/shading policy. The background is selected by opaque device depth in deferred
lighting, so actual meshes still provide occlusion and soft-particle depth. The exposure override supplies `exp2(exposure_ev)` to the existing
ToneMapping stage; it does not multiply VFX color in a separate preview shader. VFX preview uses an owned-Scene capture request through the
same Renderer/RenderFeature/RenderGraph path, with camera, seed, exposure, AA and resolution fixed in the capture metadata.


## Independent Scene asset instances

Registered Scene assets are pure SceneAssetDocument data. SceneMgr creates each eager instance independently after preparing its resource closure; Renderer
continues consuming normal ScenePrimitive/ViewRenderData and does not load Scene documents or inspect streaming state. Play retains the current editing
snapshot's exact/procedural bindings but rebuilds its own Mesh/BLAS/TLAS caches rather than sharing mutable Scene GPU buffers. Clearing caches sets the new
instance dirty so normal owner update rebuilds them. SceneMgr's Ref-owned retirement queues stay alive through RenderPipeline's previous-recording join;
clearing CPU owners never substitutes for the existing native-resource fence retirement.

### Skinning cache owner retirement

SkinningSystem's active runtime selection is a borrowed pointer, not a cache owner. Its destructor detaches only its own selection and joins outstanding
CPU skin jobs before the cache arrays are destroyed. Retiring an inactive old owner leaves a newer active owner selected; private preview CPU generations
never replace the runtime selection. Beginning a new runtime generation first invalidates the previous selection, so a failed preparation cannot expose it.
Scene retirement still joins the render recording reader at the existing boundary. CPU task completion is separate from GPU completion, and released native
buffers continue through RHI fence retirement.

## Terrain raster geometry

`TerrainRenderer` is a Renderer-owned RenderFeature. `SceneRenderPreparation` extracts exact CPU TerrainAsset snapshots, full Entity/Scene identity,
translation-only transforms, conservative height bounds, previous translation and instance epoch. CPU TerrainAsset and TerrainQuery contain no GPU resources.
The feature caches R32_FLOAT heights, cell-centered RGBA8 weights, typed layer texture demand
and static full-source bounds/geometric error by exact source version.
GPU readiness is checked separately from Registry publication. Failed/pending replacement can use the previous complete version with observable stale status.

Every camera/probe and shadow view selects its own bounded patch list from the cached CPU LOD forest. A shared logical 16-cell grid uses integer source loads,
canonical h00-h11 triangles and consistent coarse-edge height interpolation. Selection balances adjacency before culling;
capacity failure cannot silently create holes.
Directional shadow culling permits the same near-plane pancaking as its VS while retaining the four side planes and far plane.
Shadow lists never inherit main-camera culling.

Terrain GBuffer/depth records after ordinary GBuffer and before depth copy/lighting. Four-layer PBR follows the current attachments and material bindings;
VS height/patch reads and PS layer/weight reads are declared in RenderGraph. Shadow, motion, Editor ID/selection
and diagnostic lit wireframe use the same geometry.
Per-view packets/materials/buffers have concrete ownership and frame-resource retention; native release follows existing submission/fence retirement.
Topology/source changes or nonconsecutive terrain draw frames invalidate camera temporal history, while continuous translation uses the preceding transform.
Editor pick readback retains the
existing recorded index-to-full-Entity validation rather than treating a GPU integer as persistent identity.

The supported route is deferred lit camera/probe raster. Path tracing, voxel debug and pure wireframe report unsupported Terrain capability. Terrain writes
no ScenePrimitive identity and provides no claimed geometry participation in DXR/PathTracing/Surfel/DDGI traces.
See [terrain.md](terrain.md) for canonical data, LOD and status contracts. Source implementation is distinct from build,
actual image/native validation and milestone acceptance recorded by the Terrain ExecPlan.

### Environment-authored cloud regions

The active Environment can author up to four world-XZ cloud footprints, each with a soft edge, base altitude, thickness, coverage, type and density. Zero regions retains the existing feature/debug behavior, and the explicit cloud-fog trial presets take precedence over scene authoring. Authored clouds are scheduled on deferred perspective camera views. The active Environment settings are copied into the runtime render snapshot and packed by the cloud feature; region editing does not trigger a sky/IBL rebuild.

CloudMain, local solar self-shadow and the planar cloud solar atlas sample the same medium. Overlapping regions combine with maximum density (not stacked extinction). As with the existing atlas, below-cloud receivers use a shared projected ground transmittance; it does not describe partial paths from inside a cloud. The scene-integrated horizontal wind displacement (scaled by Wind Global Cloud Speed Scale) advects shape and detail for authored regions. By default (`_cloud_coverage_wind_advection` off, preserving existing scenes) region bounds, altitude, imported coverage and paint stay fixed in world space, and wind moves only cloud detail. When the opt-in flag is enabled with Coverage Texture, the active base coverage (after optional source remap) also moves with the same offset: inside the map it samples the observed base directly, and at the boundary it feathers into the shared synthetic fallback over a noise-varied width capped at 1.35 * 2300 m, without wrapping or extending border pixels. Region bounds and altitude remain fixed, so a clear gap moves with its cloud band. Painted overrides are baked separately as fixed-world affine coefficients (RG = retain base, add coverage; neutral (1,0)) and composited as saturate(retain * moving + add), keeping hand-painted holes world-anchored. In that mode low-sun self-shadow retains the geometric region clip but drops the obsolete fixed map-domain cap. Procedural weather presets and the Congestus reference advect their weather and density together. Missing/disabled global wind and a zero cloud scale give stationary density. The sparse cloud reprojection path remains disabled; it does not currently carry cloud motion. The default path allocates no cloud resources until an authored region or explicit trial is rendered.

### Local Volumetric Cloud

1. Import an OpenVDB float grid named density via Asset Browser, or import the native .ailuvolume directly.
2. Select an entity and add Rendering > Local Volumetric Cloud. Pick the imported resource under Density Volume and start at Density Multiplier 1.
3. Place and rotate the entity with the usual Transform gizmo. The pivot is the center of the imported active domain. Blender X/Y/Z becomes engine X/Z/Y. The entity scale converts source units to world meters: use uniform 1000 for Crown over Hollow, authored in km.
4. A directional sun illuminates the volume. No Weather Map is needed. Disable the component to remove it. v1 renders only the first enabled instance with an assigned asset, positive strength and a Transform (lowest entity ID).
5. Density is straight from the 3D texture, with a sub-voxel boundary fade. Overlapping background and local clouds use maximum density. Camera, sun self-shadow and ground-visibility atlas are evaluated against the same instance; local volume does not advect with Wind Global. Single-mip native volume preview; engine cooking and multi-Hero scheduling are not part of v1.

Local volumes can opt in to **Follow Global Wind** (off by default). Weather-relative
motion comes from the scene's integrated XZ cloud displacement; the cloud speed
scale affects only new integration steps. Disabling scene wind freezes the current
displacement. Enabling local following starts at its authored transform, and
turning following off returns to that transform. Authoring bounds and the gizmo
remain at the base pose. The translated world-to-volume affine is shared by camera
rays, self-shadowing and the solar atlas; the VDB grid itself never wraps or warps.
A NOAA region only advects as a whole when its coverage-wind option is enabled;
painted coverage overrides and region boundaries remain fixed in world space.

### Punctual fog incident transmittance

Point and spot froxel source evaluates the same finite range and spot cone as surface lighting, then actual geometric shadow, then the incident transmittance of the authored base height medium. The path is light-to-sample, not the camera prefix; the per-cell integration still uses source = incident * phase * sigma_s/sigma_t and extinction once. Planar hybrid uses the exact shared two-layer exponent integral; spherical hybrid clips the light segment to the same atmosphere shell as EvaluateFogMedium and uses the existing bounded radial-chord integral. Legacy non-M4 uses its original .01 density scale and [-10,10] exponent clamps. Zero/disabled base medium returns unit transmittance. M4 without hybrid and local-only debug exclude base medium consistently. With hybrid and local/aerosol scattering, base incident attenuation is applied once to all source contributions; incident extinction of those additional volumes/aerosols and atmospheric proper is not solved by this change. There is no new texture, pass, or generic light raymarch; ordinary surface lighting is unchanged.

### Screen HDR Glare

ScreenGlareSettings is a reflected, scene-authored optional postprocess (default disabled; missing legacy property remains disabled), independent of existing Bloom and sun LensFlare. The source is clean pre-bloom radiance in pre-exposed HDR, with scene-linear threshold/knee converted once using current pre-exposure, before ToneMapping. Quarter-resolution ghost prefilter, regular/reversed/warped ghosts, chromatic displacement, star, streak and progressive normalized wide halo are gated by each component strength; zero total strength returns before loading any shader or allocating resources. The Art-directed redistribution toggle redistributes star/halo only and does not imply whole-lens energy conservation. Inspector and automation fields share authored settings; no new default visual effect.
