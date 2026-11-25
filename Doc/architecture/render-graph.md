# RenderGraph Architecture

## Purpose

本文档定义 AiluEngine RenderGraph 的长期使用边界。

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

`THashableResourcePool` uses a descriptor hash to choose a bucket, then compares the stored descriptor before reuse.
`FrameResourceManager` keeps returned Buffer/Texture leases unavailable until the owning frame slot's submitted
fence completes. CPU frame age cannot release an active lease. RenderGraph compares full descriptors when replacing
a named transient resource; equal hashes alone do not establish resource compatibility.

Texture pool identity uses the canonical physical RHI description, excluding attachment clear/load/store, names and CPU
readability. The legacy Render DTO still carries those caller policies; each lease refreshes them rather than inheriting
the previous user's values. `RenderPassAttachmentDesc` expresses the policy separately from physical allocation.

`RDG::RelativeExtentDesc` resolves positive finite scales against the current viewport, rounding dimensions upward.
The explicit `CreateResource(desc, relative, viewport_width, viewport_height, name)` overload records the resolved absolute
extent; callers redeclare with the current viewport after resize. The old DTO's `_fixed_size` bit/union never drove a
relative-size calculation and remains compatibility data, not a signal to reinterpret ordinary integer dimensions as floats.

适合：

- intermediate render target；
- temporary buffer；
- pass-local working resource。

## Access declaration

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

`Export` returns a borrowed physical resource; it does not transfer ownership. Exporting a transient keeps its existing
graph/frame-pool lease until `EndFrame`. The caller cannot retain that borrow across pool reuse. Imported wrappers must
survive graph recording; native command references use the existing submission fence. Query the physical description
when a legacy `TextureDesc` cannot represent a resource, such as 1D or multisampled textures.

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

Scene RenderPass 的入口是 `OnRecordRenderGraph`；IRenderPass/RenderPass 不再提供传统 `BeginPass/Execute/EndPass` GPU 提交回调。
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

Renderer owns a `RenderGraphTextureDebugger` for its lifetime. The component owns preview and thumbnail requests, generation checks,
freeze state, and GPU preview targets. Renderer keeps the Editor-facing forwarding API and passes the active camera, graph, and
graphics context explicitly. The component records the selected preview followed by thumbnails after presentation passes have been
recorded and before graph execution. Graph callbacks retire before the component is destroyed.

Editor uses `SetRenderGraphDebugEnabled`, value snapshots from `GetRenderGraphDebugSnapshots` / `GetRenderGraphCompileStats`,
and bounded preview/thumbnail request methods. Renderer no longer exposes a mutable GetRenderGraph reference to Editor/automation.
Selections and freeze requests use stable ViewId rather than borrowing a Camera or Graph from a previous View.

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
