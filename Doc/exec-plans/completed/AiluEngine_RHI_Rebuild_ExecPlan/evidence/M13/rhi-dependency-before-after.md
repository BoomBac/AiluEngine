# M13 dependency and forwarding routes

2026-11-02。Before 是 M13 边界引入前的职责聚合；After 是本轮当前源码，不表示所有 Render/Asset 调用已经迁移。
图中的箭头是调用/依赖，owner 约束见 `rhi-contract.md`。这里只记录静态结构，不声明性能或运行验收结果。

## Before

```mermaid
flowchart TD
    FE[RenderPipeline / RenderGraph / Material / Shader / Editor] --> GC[GraphicsContext legacy virtual facade]
    GC --> CTX[D3DContext: frontend translation + resource orchestration + queue + windows + tools]
    CTX --> WORK[GpuCommandWorker / CommandBuffer packets]
    WORK --> REC[D3DCommandBuffer native recording]
    CTX --> RES[Existing texture / buffer / PSO owners]
    REC --> SUB[Context queue state resolve / Execute / Signal]
    CTX --> WIN[RenderWindowCtx / D3DSwapchainTexture]
    CTX --> TOOL[Shader update queue / PIX / RenderDoc / timer]
    RES --> DX[Native DX12 device / descriptors]
    SUB --> DX
    WIN --> DX
```

唯一的 native Device/Queue/Fence 组合 owner 原来就是 D3DContext；M13 没有因拆分调用入口而转移这些 ownership。

## After

```mermaid
flowchart TD
    FE[Existing frontend / Editor / Shader callers] --> GC[GraphicsContext compatibility facade]
    NEW[Explicit new callers] --> DEV[RHIDevice: create / format / caps]
    NEW --> QUE[RHIQueue: submit / completed / wait]
    NEW --> SW[RHISwapchain: window collection / resize / present]
    NEW --> GS[Render::GraphicsServices: shader request / capture / timer]
    GC --> QUE
    GC --> SW
    GC --> GS
    GC --> FEI[Existing packet translation / upload / readback / frame scheduling]
    DEV --> OWN[Existing registry-owned resource wrappers / owned PSO request]
    OWN --> FACT[DX12 factories / typed view cache / sampler cache]
    OWN --> FEI
    FEI --> REC[D3DCommandBuffer + existing recorder/state tracker]
    REC --> QUE
    QUE --> SUB[D3DContext private submit / wait implementation]
    SW --> WIN[D3DContext private window / present implementation]
    GS --> TOOL[Existing worker update queue / native capture / timer]
    FACT --> NATIVE[Context-owned DX12 device / DIRECT queue / Fence / window state]
    SUB --> NATIVE
    WIN --> NATIVE
    TOOL --> NATIVE
```

Device/Queue/Swapchain/GraphicsServices 均为 context 内非虚成员，借用 context 引用；图中多个入口不表示多个 native owner。
旧 CreateResource/Sync 尚保留资源上传编排；新 Device 通过这些旧编排使用同步创建，而不是旧 CreateResource 反向调用 Device。
Frontend `ProcessGpuCommand` 继续解析 Material/Mesh/Shader，未搬入 Device。

## Actual route table

| Concern | Existing entry | Current route / implementation | Ownership or compatibility seam |
|---|---|---|---|
| Physical Texture | New Device::CreateTexture | D3DDeviceTexture → CreateCommittedTexture; CreateResourceSync publishes readiness | Exact physical desc, no implicit default view/bindless; existing registry |
| Buffer | New Device::CreateBuffer | D3DGPUBuffer → existing factory/upload | Render wrapper retained; existing registry |
| View / sampler | New Device::CreateView/CreateSampler | Wrapper typed view cache / DescriptorMgr sampler cache | Existing owner/version/Fence retention |
| Graphics PSO | New Device::CreatePipeline | Owned D3DGraphicsPsoRequest → D3DGraphicsPipelineState → CreateResourceSync | Requires existing shader snapshots; no new Compute/DXR creation API |
| Native submit | ExecuteRHICommandBuffers | Queue::Submit → Context::SubmitCommandBuffersImpl in D3DQueue.cpp | Same state overlay, submit mutex, Execute/Signal/retire |
| Queue idle | WaitForGpu | Queue::WaitIdle → Context::WaitForGpuImpl | Does not drain unconsumed frontend packets |
| Specific Fence wait | WaitForFence | Legacy direct WaitForFenceImpl; new Queue::Wait checks future value first | Old future-wait semantics preserved |
| Windows / present | Register/UnRegisterWindow, ResizeSwapChain, ApplyPendingSwapChainResizes, Present | Swapchain service → Context private window implementations | Multi-window state and per-window Fence retained |
| Shader requests | CompileShaderAsync three overloads | GraphicsServices → existing worker SubmitUpdateShader | Same raw Object lifetime / EndFrame compilation boundary |
| Capture / timer | TakeCapture/PIX/RenderDoc, GetTimer | GraphicsServices → original native request implementation / context timer | Borrowed timer, no new capture owner |
| Readback / packet decode / frame loop | ReadBack, ProcessGpuCommand, EndFrame, ExecuteCommandBuffer | Existing Context/worker/recorder implementation | Remains explicit facade orchestration, not claimed fully extracted |
| Native SDK | Existing DX12 integrations and callbacks | Backend-native device/list/external-state/fence escape hatch | SDK synchronization stays backend-specific |

`GraphicsContext::Device/Queue/Swapchains/Services` expose borrowed references. Public service headers use SDK-free types/forward declarations;
they intentionally retain forward-declared Render resource/request migration seams. This is reduced include coupling, not complete Render/Asset independence.
Production Queue still has only Graphics/DIRECT. No new dynamic backend selection, pure interface hierarchy or multi-queue scheduler was introduced.

## Verification scope

Source route review supports these diagrams and table. API usage/thread counts are in `api-audit.md`; actual build/test outputs and unresolved acceptance evidence belong to `progress.md`
and their task artifact paths. No measured wrapper overhead, multi-window pass, native SDK pass or performance improvement is asserted here.
