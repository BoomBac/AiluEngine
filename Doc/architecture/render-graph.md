# RenderGraph Architecture

## Purpose

本文档定义 AiluEngine RenderGraph 的长期使用边界。

RenderGraph ImageCapture 的每帧 manifest 可包含 `view_state`：在所选 pass 录制时复制所属 view 的 camera position、stable/render VP、
stable projection 和 view/camera ID，经同一个 readback 回调按 capture index / submission frame 关联。后台只持有值，不持有 Camera 或 frame borrow。
没有 Camera 的独立图路径写 null。它用于逐帧诊断，是 CPU recording snapshot，不是 GPU 常量读回，也不单独证明像素差异的原因。

主要代码：

```text
Engine/Inc/Render/RenderGraph
Engine/Src/Render/RenderGraph
```

RenderGraph 是 rendering layer 的资源和 pass 调度系统，不是 GPU resource manager 的替代品。

## Responsibilities

RenderGraph 负责：

```text
pass declaration
resource import/create
read/write declaration
dependency construction
compile
resource lifetime within graph
resource state/barrier planning
execution ordering
graph validation/debug information
```

底层 GPU resource、descriptor、queue/fence 等仍由 GraphicsContext/RHI 管理。

## Resource model

RenderGraph 中必须区分：

### Imported resource

资源在 graph 外部已经存在。

Graph 只接管当前 graph execution 所需的访问/状态语义，不默认拥有其长期生命周期。

典型例子：

- persistent texture；
- frame resource；
- externally managed buffer；
- presentation/output target。

### Graph-created/transient resource

由 graph 描述创建并在 graph lifetime 内调度。

`THashableResourcePool` hashes a canonical creation key and compares the complete key before reuse; a hash match alone
does not establish compatibility. `FrameResourceManager` keeps returned Buffer/Texture leases unavailable until the
owning frame slot's submitted fence completes. CPU frame age cannot release an active lease. RenderGraph stores the
canonical create request for each transient resource and compares it when replacing a named resource.

Texture pool identity is the canonical physical `RHI::TextureDesc` plus the single-group-array topology bit. Lease policy
(`TextureLeaseDesc`) carries readability, sRGB authoring state and `RenderPassAttachmentDesc` separately; reuse refreshes
the lease metadata instead of inheriting the previous user's values. Buffer creation identity includes its physical RHI
description, default SRV/UAV view requests, counter-creation policy and upload stride, so wrappers with different view
or upload requirements do not alias. Render authoring descriptors are converted to these canonical requests at the
creation boundary.

`RDG::RelativeExtentDesc` resolves positive finite scales against the current viewport, rounding dimensions upward.
The explicit `CreateResource(desc, relative, viewport_width, viewport_height, name)` overload records the resolved absolute
extent; callers redeclare with the current viewport after resize. The old DTO's `_fixed_size` bit/union never drove a
relative-size calculation and remains compatibility data, not a signal to reinterpret ordinary integer dimensions as floats.

适合：

- intermediate render target；
- temporary buffer；
- pass-local working resource。

## Access declaration

`RenderGraphBuilder` 的普通 Read/Write/WriteAfter、范围访问、资源分配与 global texture 读取实现在 `RenderGraph.cpp`，调用者链接匹配的 Engine。
公共头保留 ResourceAccess、资源池句柄和创建描述符等值契约；消费者边、producer/version 与实际访问记录仍由同一套 Builder 操作更新。

Pass 在 record/setup 阶段应显式声明：

```text
Read
Write
ReadWrite when truly required
```

不要仅在 Execute 内部突然访问一个未声明资源。

资源访问声明是以下功能的依据：

- dependency；
- state transition；
- barrier；
- validation；
- compile cache；
- lifetime analysis。

## Resource identity

不要仅用资源名字假设 identity。

对于 imported resource：

```text
logical graph name
```

和：

```text
actual GpuResource pointer/handle
```

是不同概念。

同名 external resource 在不同 frame 可能重新绑定到不同实际对象。

`Import` uses the actual wrapper identity, and texture mip/array/depth metadata comes from `GetPhysicalTextureDesc`,
including physical textures created by the RHI Device. A 3D mip has one array subresource; W slices are not array layers.
Logical versions of one graph handle share a physical allocation, so overlapping incompatible accesses in a single pass
are rejected even when their logical versions differ. Non-overlapping mip/array accesses remain valid.
`Builder.Read` declares a logical input version. Preserving RTV/UAV contents uses the matching `kWriteRTV`/`kWriteUAV` access;
it must not claim an SRV sample merely to retain a producer dependency. Passes performing occlusion depth tests also declare
and bind the actual depth attachment, with a command-local Load override when its existing contents must survive.
A pass that only tests depth/stencil declares `kReadDSV` instead of the writable `kDSV`. Combined `kReadDSV | kReadSRV`
expresses simultaneous depth/stencil attachment read and shader read for one logical input version, with no new writer.
The graph maps it to DepthRead | AllShaderResource; the command binds a read-only DSV and must not clear or write it.

`Export` returns a borrowed physical resource; it does not transfer ownership. Exporting a transient keeps its existing
graph/frame-pool lease until `EndFrame`. The caller cannot retain that borrow across pool reuse. Imported wrappers must
survive graph recording; native command references use the existing submission fence. `GetTextureCreateDesc` returns
the stored canonical physical key and current lease policy; `GetPhysicalTextureDesc` returns only the RHI physical
description. There is no graph `GetTextureDesc` authoring-DTO query, since reconstructing that DTO would lose authoring
hints. Use the physical query for resources such as 1D or multisampled textures that the old DTO could not represent.

因此 compile/cache 逻辑必须明确区分：

- graph topology/configuration 是否改变；
- external binding 是否改变；
- resource descriptor 是否改变。

## Compile and cache

RenderGraph compile optimization 的目标是避免 topology 没变化时重复执行高成本分析。

但不能因为“graph structure 没变”就跳过所有 per-frame binding/state work。

可缓存内容和每帧内容应分开：

```text
Topology / pass dependency
Resource logical lifetime
Static validation results
```

vs.

```text
Imported physical resource binding
Current resource state
Frame-specific resource handle
Dynamic dimensions/configuration when changed
```

具体 cache 规则以当前 RenderGraph 实现为准。

## Resource state and barriers

RenderGraph barrier 规划必须与底层 `GpuResource` / RHI state tracking 一致。

修改状态系统时至少考虑：

```text
whole resource vs subresource
graphics/compute/copy queue
initial state
imported resource state
read-after-write
write-after-read
write-after-write
UAV ordering
implicit/promotion rules if backend relies on them
```

不要在 RenderGraph 和 RHI 中各自维护互相矛盾的“真实状态”。

应明确谁负责：

```text
logical required state
```

以及谁负责：

```text
actual backend transition/submission
```

## Pass execution

RenderGraph pass 的 Execute/record code 应只依赖已经声明的数据和 context。

Scene RenderPass 的入口是 `OnRecordRenderGraph`；RenderPass 不再提供传统 `BeginPass/Execute/EndPass` GPU 提交回调。
Graph 内的 executor 接收当前 RenderGraph、CommandBuffer 与 RenderPassContext，只录制当前 Pass 的命令。
`RenderGraph::Execute` 返回 bool：编译或资源准备失败返回 false；true 表示本轮 CPU pass 录制及 command 入队完成，
不表示 GPU 已执行、所有 shader/resource readiness 检查均实际发出了 draw/dispatch，或输出数值/图像已通过验收。
调用者在处理记录结果后仍调用 EndFrame；CPU 回读结果以实际提交 fence 完成后的 ReadbackBuffer callback 为准。

一次性捕获尤其需要区分 Graph 成功与输入 readiness：缺失一个首次异步创建的 Scene/View buffer，可能使安全的 draw/dispatch
快照直接跳过 GPU 工作，而整个 Graph 仍返回 true。FrameResource 的 Scene/primitive-index 与 View area-light 结构化缓冲
在首次创建/扩容时同步建立 native allocation/views，避免把本次捕获的必要 allocation 推迟到下一帧。
这不放宽 readiness 检查，也不等待所有 GPU 工作完成；counter 初始化和后续版本化上传继续遵守各自实际提交 fence。

避免：

- 隐式读取另一个 pass 的 mutable global；
- 在 execute 时创建无法追踪的跨帧 resource；
- 通过名字查找未声明依赖；
- 在 graph 外偷偷执行影响 graph resource state 的 command。

### Capture and output boundaries

Pipeline 将 CaptureJob 在当前 FrameResource slot 建立后展开为多个 RenderView；每个 Cubemap face 有独立 View/Graph 状态。
FinalBlit 用 `WriteRange` 声明单个 base-mip face。第六面 Graph 在 FinalBlit 后接入 Filter 或 SH Projection/Readback，
显式读取最新 cubemap 版本和实际六面范围；SH Readback 声明对 Reduce 输出的 CopySrc 读取。
Environment diffuse/specular 消费者在 Filter 注册后重新取得输出版本，不能保留先前 import 的 v0 来代替 producer 依赖。

六个 View Graph 按同一 DIRECT queue FIFO 提交；GpuCommandWorker 可并行录制 native list，但按排队顺序提交。
跨 Graph 状态由底层 queue-state overlay 接续，不以 CPU RenderView 返回或 Graph EndFrame 作为 GPU completion。
CaptureJob 持有 Camera 值快照与输出 Ref；Graph executor 仅在同步 CPU 录制范围内借用 View/Shadow 数据，
native packet 保留独立的资源/数值快照直到提交及 fence 退休。ViewId、Scene identity、source camera ID、request sequence 和 array slice
写入 Debug snapshot，便于对应一次多 View 捕获的来源与顺序。

Pipeline 实例拥有输出 Graph 与通过 AddOutputPass 注册的 Ref<RenderPass>，VolumeTexturePreview 用它发布纹理预览。
GameOutputScene Graph 声明 scene SRV → LDR sRGB output RTV。随后 native GameUI command stage 显式将该输出转为 RTV、
Load 绘制 widgets，再恢复为 AllShaderResource；native UI/window capture/Present 通过同一提交调度边界消费输出。
Widget 的自有资源协议与平台 Present 不强制伪装为 Scene Graph Pass。详见 [Rendering architecture](rendering.md)。

## Static resource reads

长期静态纹理/缓冲也应通过显式 graph import/read 表达。

“它不会变化”不代表“它不需要 resource dependency/state declaration”。

## Validation

RenderGraph validation 应尽可能在 Debug 下捕获：

- undeclared access；
- invalid handle；
- read before producer/import；
- conflicting usage；
- missing/invalid resource binding；
- state mismatch。

不要为了绕过 validation 在 feature 中增加隐藏路径。

## Debug and image capture

### Resource Lifetime diagnostics

Graphics Analyzer 的 Resource Lifetime 页面消费 `RenderGraphDebugSnapshot::_resources` 的只读值，覆盖 texture 与 buffer。
Compiler 在既有 lifetime 分析中记录每个 handle version 的实际读/写两端点；resource ID 聚合所有 versions 的 inclusive 区间。
Imported 的 graph-visible interval 不表示外部对象的物理 lifetime；Export 是 borrowed resource，不转移池 lease ownership。
同 ID 的 versions 只占一个逻辑资源条目。Editor 的 `ResourceLifetimeModel` 复用这些区间，并索引原始 pass access/boundary/version/range。
`GraphicsAnalyzerModel` 统一导航 Events / Resources / Graph / Resource Lifetime，色带选择可保留当前 pass，而访问选择定位声明记录。

`Renderer::SetRenderGraphLifetimeDebugEnabled` 仅在 Live Lifetime 页面可见时启用额外资源快照；active frame capture 也保留该元数据。
关闭时新增路径仅检查 atomic gate，不遍历资源或分配 lifetime DTO。捕获预算包含资源名及 version vector 的深数据。
页面不保留 Graph/ResourceNode/GpuResource 裸指针；跨帧 Live 资源色带选择只在相同 View/scene 且名称、类型唯一匹配时接收新 handle。

大小为描述符 payload 的 **Estimated Size**：纹理复用 format footprint（mips、block compression、array、3D、MSAA），buffer 使用请求字节数。
Total Resource Size / Peak Live Memory 与曲线只统计 graph-created transient（含 exported transient），排除 imported；大小未知时明确标识 incomplete。
这些数字不表示资源池容量、native allocation padding、heap capacity 或驻留 VRAM。Allocation size/alignment 没有 telemetry 时为 Unknown。
当前不提供 heap offset、physical slot、aliasing 节省量或 memory planner 结果。UI 使用原生控件与可见行列裁剪的自绘时间轴。

Renderer owns a `RenderGraphTextureDebugger` for its lifetime. The component owns preview and thumbnail requests, generation checks,
freeze state, and GPU preview targets. Renderer keeps the Editor-facing forwarding API and passes the active camera, graph, and
graphics context explicitly. The component records the selected preview followed by thumbnails after presentation passes have been
recorded and before graph execution. Graph callbacks retire before the component is destroyed.

Editor uses `SetRenderGraphDebugEnabled`, value snapshots from `GetRenderGraphDebugSnapshots` / `GetRenderGraphCompileStats`,
and bounded preview/thumbnail request methods. Renderer no longer exposes a mutable GetRenderGraph reference to Editor/automation.
Selections and freeze requests use stable ViewId rather than borrowing a Camera or Graph from a previous View.

`IsDebugTextureColorFormatSupported` in public `DebugTexturePreviewTypes.h` is the shared Live color-format admission helper used by Engine and Editor.
Its 26 formats cover R/RG/RGBA 8-bit UNorm/SNorm, R/RG/RGBA 16-bit UNorm/SNorm/Float, R/RG/RGB/RGBA 32-bit Float, RGBA8/BGRA8/BGRX8
sRGB variants, linear BGRA8/BGRX8, R11G11B10Float and RGB10A2Unorm. It also admits all 21 declared uint/sint colors and 14 BC1–BC7 variants.
Multisampled previews remain unsupported. Single-sample uncompressed 3D color textures have a separate access-boundary preview contract below.
Admission still requires a sampled source usage, backend typed-SRV shader-load capability and a renderable preview target; it is not a readiness guarantee.

Live previews and thumbnails render into linear RGBA32Float targets and use typed Texture2D.Load instead of requiring filtered sampling support.
Integer SRVs use uint4/int4 shaders, with uint divided by its component type maximum and sint mapped from its complete type range to 0–1.
This is a display mapping; exact integer inspection uses separately retained raw component bits. BC SRVs use hardware float decoding.
Scalar colors expand to RRR1, RG retains RG01, and signed/HDR values survive this intermediate target. Native sRGB typed views decode RGB during Load;
the shader's format flag prevents a second manual decode, while alpha remains linear. Display channel, exposure and color-space interpretation are
presentation parameters. The 64 MiB preview limit uses the actual target pixel payload, width × height × 4 × sizeof(float), with aggregate thumbnail
targets counted at the same 16 bytes/pixel. It does not measure physical heap overhead or residency.

Explicit mip/slice selection passes the flattened SRV view index through indexed CommandBuffer::Blit and the explicit-view SetGlobalTexture overload.
Array textures and cube faces use separate float/uint/int array passes with a matching Texture2DArray SRV; the selected physical layer appears
as layer zero in that view. Ordinary 2D textures use the Texture2D pass. The debugger checks the graph's legacy texture dimension as well as its
physical descriptor, including imported Tex2DArray resources with only one physical layer. Existing per-mip/per-layer/face view contracts remain intact.
These previews retain ordinary RenderGraph ReadRange/state/queue lifetime and introduce no replay or synchronous GPU-idle wait.

Live 3D previews require an explicit application pass/access. `RenderGraphTextureDebugger` registers a generation-guarded boundary observer;
`RenderGraph::Execute` submits its independent command buffer immediately before or after the original compiled command, in the same DIRECT FIFO.
The observer temporarily reads only the selected mip and restores its compiled required/final state before the following application pass.
It retains the preview color/depth owners through normal native command/fence ownership and never resolves transient pointers from Editor UI.
The existing Texture3D full-volume SRV for one mip is bound explicitly, with shader LOD zero; W is a voxel coordinate, never an array layer.
Typed float/uint/sint XYZ planes use Load and opaque presentation. Filterable float/normalized inputs additionally support orbit slices and a density volume.
Their three programs live in a separate `blit_volume` shader asset, shared through AssetSystem's existing asset cache. The original eight-pass Blit and
packed shader/pass hash ABI remain unchanged; separate debugger instances reuse the same Shader identity and own private material instances.
Volume integration requires the producer's explicit `EVolumeTextureAlphaInterpretation::kDensity` metadata; storage format and resource name do not
establish that meaning. Unspecified data and accumulated radiance/transmittance can be inspected as raw slices but cannot be integrated as density.
VolumetricFog tags its raw source-function/extinction light and accumulated radiance/transmittance separately. These value-only snapshot tags do not
change the S7 offline JSON v1 schema. Freeze retains the last 2D projection, rather than a historical GPU volume.
For the same 3D source/access/mip and target layout, camera, voxel-coordinate and density-gain edits retain the last recorded preview and its actual frame.
They do not cancel already-recorded same-source poses or recreate the drawer/targets. Record snapshots the latest desired view each frame; callbacks own
their view constants/material instance. Mode/extent and source/access/mip changes still invalidate the appropriate request generation before publication.
Volume has an explicit positive debug density multiplier (API default1), applied only to extinction inside integration. It never rescales source RGB,
slice values or captured voxel alpha. This visual transfer setting does not reconstruct fog in world space.
`SetResourceDebugName` changes only the current graph node's diagnostic label. Fog assigns stable current/history role labels to its two raw-light
buffers, so frame-to-frame ping-pong does not invalidate the expected-name guard. Physical texture names, handles, versions and Before/After capture
identity remain intact; the history buffer carries the same explicit source-function/extinction semantics as the current buffer.

The independent ImageCapture bridge accepts optional ViewId and pass declaration record filters for future live PNG exports.
Defaults retain the existing pass-name/name-ordinal/camera-ordinal selection. An explicit View filter bypasses the legacy camera
ordinal counter; matching still verifies the complete pass name and selected resource name/access index. This bridge does not
retain historical pixels or identify a future repeated execution of the same View from a captured execution ID.

Frame metadata capture starts in `RenderPipeline::Render` after joining the previous render frame and before recording any output/view graph.
Low-level hosts that bypass the pipeline explicitly call `FrameCaptureService::BeginFrame` before enqueueing commands; the backend no longer
arms a new capture at frame end. Worker finalization remains after all native recording jobs have joined.

`RenderGraphSnapshot.h` holds shared value DTOs. During an active capture, the session retains every graph execution, including repeated ViewIds,
and the finalized `FrameCapture` retains immutable snapshot references and its source frame index. Execution IDs come from a process-wide monotonic
counter, so separate graph objects cannot collide. Pass identity uses execution ID and declaration record index; sorted index is presentation order.
Queued capture metadata owns the graph snapshot and scalar pass index instead of borrowing Graph/CompiledPass/resource nodes after `EndFrame`.
Resource instance addresses are opaque numeric diagnostic values, never dereferenced by capture consumers.

`CapturedTextureCapture` prepares bounded image slots from the captured graph snapshot. Selections identify ViewId plus its execution ordinal in
the requested frame, pass declaration/access index, input Before or output After, and explicit mip/slice ranges; expected names guard declaration
drift. The recorded identity contains the actual graph execution ID and resource handle version. MetadataOnly allocates no image/readback/upload
work; FullOutputHistory captures only staged ranges (16 selections / 64 results). FullFrame automatically enumerates every application texture
Before/After access and its complete declared mip/layer range across all captured executions, excluding debugger-internal passes. It needs no selections
and admits at most 4096 results. A whole-access rejection retains one terminal result at its base subresource; the Editor displays that reason across
the unavailable access range. Unsupported descriptors/formats,
discarded outputs, uninitialized inputs and missing selections carry explicit terminal reasons instead of fabricated pixels.

FullFrame is a single captured frame's pass-boundary texture state, not per-draw or multi-frame history. Each output gets a new copy. Inputs share the
most recent unchanged image for the same graph handle ID/mip/layer, or capture imported initial contents when first observed. Planning walks actual
sorted pass execution order, processing all inputs before outputs. Every declared write invalidates affected cached contents, including internal-debugger
and discarded writes. No image sharing crosses graph executions. Shared results keep independent qualified identities and retain the original copy slot
until its terminal publication; cancelling a consumer does not cancel the source transport. Readback/CPU bytes are charged once per actual copy,
while result-slot metadata and the 4096-result cap still account for every observed access.

Historical copies are inserted into the selected compiled pass's command sequence immediately before/after its executor, before the pass's final
state transitions. They use the compiled subresource state for restoration. They are not appended preview passes: a later WriteAfter of the same
physical texture cannot substitute for the selected boundary. Source resources and native readback buffers remain retained through the actual GPU
fence; the existing ImageCapture background pool then compacts rows and converts supported pixels into independently owned immutable RGBA32F.
Integer images retain a second four-component uint32 payload for exact uint/sint picking and reserve its CPU bytes before recording.
BC transport uses block-row footprints while reporting logical mip dimensions; DirectXTex decodes one 4×4 block at a time without a full-resolution
intermediate image during thumbnail conversion. Float/normalized/BC picks report decoded linear values, and thumbnails identify the sampled source coordinate.
FrameCapture metadata can finalize while image slots are pending. Editor uploads consume these CPU values independently of the transient texture
pool or subsequent graph executions.

For a supported uncompressed 3D color source, one captured mip retains the complete CPU volume (including a 1x1x1 tail), with array_slice zero.
Readback conversion validates row and slice strides. Thumbnail bounds resample XY only, retaining all Z samples. CPU reservation includes the entire
RGBA32F volume, its optional exact integer sidecar, one maximum-sized XYZ plane and its retained RGBA32F CPU upload backing;
GPU payload reservation covers one maximum-sized plane.
The Editor replaces that plane when its axis/index changes. Plane picks map back to original source XYZ, while projection/integral views do not claim
a unique voxel. BC/depth 3D sources remain explicitly unsupported; supported 2D BC and integer capture paths are unchanged.

Image preflight reserves separate GPU-preview payload, aligned source-readback and retained-CPU-image budgets before recording copies; defaults are
64/128/128 MiB for staged modes. FullFrame reserves only source-readback and retained CPU budgets; GPU previews are uploaded on demand by Editor,
with an independent bounded cache rather than a reservation for every historical image. Thumbnail conversion bounds the retained/output dimensions on CPU after reading the selected source mip, so a small thumbnail does
not imply a small source readback. These accounting limits are not measurements of physical heap residency or peak transient CPU allocations.
Reliable per-captured-pass GPU timestamps and physical allocation/aliasing history remain unavailable; compiled logical lifetimes and CPU recording
times do not provide either measurement.

Captured dependency snapshots come from the same resource-version producer/consumer relationships used by Compile. They preserve resource identity
and access ranges even when scheduling deduplicates pass pairs; WriteAfter dependencies without a GPU read are marked ordering-only. Preview passes
carry an explicit internal-debugger flag. Imported initial versions have no producer edge, and terminal outputs remain in the pass access list.
Capture-only dependency growth and retained snapshot copying reserve the session budget before allocation; rejection marks capture truncation.
With no active capture, no capture snapshot copy, dependency vector, or capture writer is created. The existing latest-per-view live snapshot path
continues independently and is not a historical frame source. The S7 offline JSON v1 exporter retains its existing format and semantics.

需要验证某个 pass/resource 输出时，使用 repository render capture skill。

Capture 完成只证明数据被写出，不自动证明：

- capture 的是正确 resource；
- frame 连续；
- resource 内容正确；
- temporal behavior 正确。

## Change checklist

修改 RenderGraph 时检查：

- graph topology；
- imported binding；
- compile cache invalidation；
- descriptor/dimension changes；
- access declaration；
- barrier；
- subresource；
- frame resource；
- capture/debug tooling；
- multi-thread record path。

## Frame callback ownership

EndFrame releases pass executor captures before returning pooled passes. Debug pass snapshots retain declaration metadata,
but do not retain live executors. Native command packets own copied callbacks independently until recording/submission;
external GPU owners must use explicit lifetime/fence records beyond the graph frame.

WireFramePass binds the declared RenderGraph color/depth handles directly. It does not rely on the removed, never-initialized Renderer RTHandle cache.
The inactive VolumetricFog MaxZ shader is no longer loaded or retained; active fog passes and their graph access declarations are unchanged.

### Owned Scene captures

`RenderPipeline::SubmitCapture(Ref<const Scene>, ...)` queues an independent Scene owner alongside the camera/output snapshots. Recording uses
that retained Scene rather than the active Scene; the request generation predicate still guards cancellation. The reference overload continues
to reject jobs after the active Scene identity changes. Callers collect on the owner thread and keep the Scene's completed state stable until
recording, then use existing command packet and GPU fence ownership for submitted resources. VFX authoring preview uses this path and the same
RenderGraph feature as game playback, without installing a temporary active Scene or a second renderer.
