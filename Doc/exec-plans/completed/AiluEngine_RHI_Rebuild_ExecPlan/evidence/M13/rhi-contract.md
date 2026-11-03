# M13 RHI boundary contract

2026-11-02。本文记录当前源码边界与调用约束，不是测试通过记录；阶段状态和实际证据由 `progress.md` 管理。

## Ownership and interface shape

`D3DContext` 是 native Device、生产 DIRECT Queue、submission Fence、window contexts、worker、PSO compiler 与 timer 的唯一组合 owner。
`RHIDevice`、`RHIQueue`、`RHISwapchain`、`Render::GraphicsServices` 是它的普通非虚成员，只持有 `D3DContext&`；获取的服务引用不得越过 context lifetime。
这不是新的 backend factory、全局 service locator、resource registry 或 queue scheduler。公开服务头不包含 DX12 SDK 头；实现留在 `RHI/DX12`。

`GraphicsContext` 继续保留旧虚接口。新服务集中职责，旧接口按下面的实际 route 转发；frontend packet translation、readback、frame scheduling 仍在现有位置。
`Material`、Scene/ECS、RenderGraph pass、Shader 文件/变体编译不能成为 Device/Queue 核心输入。

## Device creation and migration seams

`RHIDevice` 检查自己属于当前已初始化 active context。Texture/Buffer 描述先验证再规范化，native 创建继续验证实际 device support。
`CreateTexture` 使用 `D3DDeviceTexture` 和 `CreateCommittedTexture`，精确保留物理 desc 的维度、extent、mip、sample、usage 与 mutable/cube 权限；
不借用会补 usage 的 legacy DTO，也不自动创建默认 SRV 或 bindless publication。绑定必须显式提供 typed ViewHandle。
Buffer、typed views、sampler、pipeline 复用已有 backend 创建、缓存和验证实现。

Texture/Buffer 的返回类型仍是已有 `Render::Texture` / `Render::GPUBuffer` wrapper；Graphics pipeline 输入仍是 owned immutable
`Render::GraphicsPsoRequest`，DX12 入口要求其持有实际 shader snapshots、bytecode 和 root signature。不能把裸公共 PipelineDesc 误写为已具备独立 shader ownership。
`CreatePipeline` 当前只提供 Graphics PSO；Compute/DXR 仍使用已有路径。以上是迁移接缝，不代表 M14 资产拆分或完整多后端实现已经完成。

`AdoptGpuResource` / `GpuResourceRegistry` 继续唯一持有 wrapper；服务返回的 Ref 使用原 release→retire→Fence 协议。
同步 native 创建仍经 `D3DContext::CreateResourceSync`，不自行发布 registry slot。创建返回的 owning pointer 可用于原 immediate 路径，
handle 通过 registry Resolve 可见则仍需现有 `GpuResourceRegistry::Sync` 安全点；不得在任意 producer 线程调用 Sync 来提前发布。
ViewHandle 保留 device、owner generation、physical version 和 view index；命令录制继续保留对应 descriptor/native resource 至提交 Fence 完成。

Capabilities 在 native Device 初始化后由 `CheckFeatureSupport` 生成，默认不宣告可选特性。Binding/heap tier、DXR/inline-ray、sampler 支持来自实际 query；
descriptor limits 是该 tier/API 保证的支持规模，不是 allocator 剩余槽位或 adapter 物理极限。Format/MSAA 继续按 format/dimension/aspect 查询现有 cache。

## Queue, command recording and fences

`RHIQueue::Type()` 当前只能是 Graphics；生产实现只使用一个 DIRECT queue。外部 SDK 的 private queue/fence 交接不构成公共多队列实现或多队列验收。
`Submit` 委托 `D3DContext::SubmitCommandBuffersImpl`，保留原 submit mutex、Queue State overlay/initial barriers、native Execute、Signal、成功后 commit、
descriptor owner 和 command resource retention。返回值是实际 submission Fence，不是 frame count、FrameSlot 或 per-window backbuffer Fence。
空有效列表返回当前 Fence；执行后 Signal 失败仍使用既有 pin/stop 协议，不能伪造完成或回收 owner。

`SubmittedValue` / `CompletedValue` / `IsComplete` 是该 submission Fence 的查询。新 `Queue::Wait(value)` 显式拒绝大于已提交值的未来 Fence，
并检查完成状态；旧 `GraphicsContext::WaitForFence` 直接保留 `WaitForFenceImpl` 语义，没有套用这个新拒绝条件。
`WaitIdle` 对 native queue 发出并等待一个 Fence，只覆盖已经提交的工作，不替代停止/排空尚未消费的 frontend packets。

RenderGraph 和 Immediate 仍共享 `D3DCommandBuffer`、状态跟踪和此提交路径。RenderGraph 声明经 frontend packets 解码；Immediate 在原 main-thread
同步点执行 registry sync/录制。Graph 不拥有第二套 Queue State 数据；Device 创建不会跳过原 upload/submit readiness 协议。

## Window and swapchain lifecycle

`RHISwapchain` 是现有多窗口 collection 的借用服务，不是把所有窗口压成一个 swapchain。Register/Unregister 是 owner-thread lifecycle 操作，
调用前 frontend 必须 quiescent；mutex 或 GPU wait 不会自动停止另一线程仍在生成/录制的 packets。
每个 RenderWindowCtx 持有自己的 swapchain、backbuffer Fence、event 和 RTV allocation；共享的是生产 DIRECT queue。

`Backbuffer(window)` 返回现有 swapchain wrapper 的 Ref，语义上是借用：调用方必须在 resize/unregister 前释放 Ref、view/native 引用，
不能以延长 shared_ptr 生命周期来承诺旧 backbuffer 可继续使用。命令已录制的 native references 则由原提交 Fence 保留并在安全点回收。
Swapchain native backbuffer 导入使用 Present 初态；重建后更新 physical version，旧 ViewHandle 失效，window discovery 条目不能暴露已注销 target。

Resize 请求仅记录尺寸；零尺寸忽略，超过支持范围显式拒绝。Apply 必须位于无活跃录制的帧边界：等待该窗口 GPU工作→回收已完成命令引用→
清旧 view/backbuffer refs→ResizeBuffers→重建 native buffers/RTV 与 Present state。Unregister 则先 drain 已提交 queue 和 tracked refs，移除 discovery，
再释放 window state。RenderWindowCtx 析构显式归还 RTV allocation 并关闭 event；调用该析构的生命周期路径必须先完成上述 drain。

## Shader, capture, timer and native SDK escape hatch

`GraphicsServices::CompileShaderAsync` 只把原 Shader/Compute/DXR 对象交给既有 worker pending-update queue；真正 preprocess/compile/Material 更新仍在原 EndFrame
同步点。没有新增 ThreadPool、编译 cache、Shader owner 或对象 lifetime 协议。调用方仍负责源 Shader 对象在原消费边界前有效。
PIX/RenderDoc request 转发原 backend implementation；timer 返回 context-owned 借用指针。这些不属于 Device 资源创建。

FSR/Streamline、ImGui secondary queue 等 native integration 仍使用明确的 DX12 backend SDK escape hatch。
`D3DContext::GetDevice`、native command list/callback、external state/fence 交接不会进入公共 Device API。直接 native callback 必须声明实际资源 access、
initial/final state 与 external signal/wait，保留 GPU lifetime；不能把 NativeHandle 当成绕过状态/owner/Fence 的许可。

## Source and verification boundary

依据：`Engine/Inc/RHI/{Device,Queue,Swapchain}.h`、`Render/GraphicsServices.h`，`Engine/Src/RHI/DX12/D3D{Device,Queue,SwapchainService,GraphicsServices,Context,DeviceTexture,Swapchain}.cpp`，
以及 `GpuResourceRegistry`、`D3DTextureViewCache` 的当前实现。调用者/线程审计见同目录 `api-audit.md`。
本文仅完成源码核对；编译、GPU debug、真实多窗口、SDK/Capture、性能与阶段验收须分别引用实际执行证据，不能由本文推导为 PASS。
