# M13 — Device / Queue / Context / Swapchain & Capability Boundary

> 状态：TODO | 前置门禁：M12 PASSED | 当前文件只供 M13 执行 | 2026-10-31 计划，未运行验证

## Purpose

把过宽的 GraphicsContext 收敛成少量有职责的 GPU 服务边界，让 Device 创建资源/视图/管线、Queue 提交、Swapchain 管窗口呈现、ShaderCompiler/Capture 保持独立。

## Scope

- DeviceFactory/CreateTexture/CreateBuffer/CreateSampler/CreateView/CreatePipeline、Caps/FormatCaps。
- Queue Submit/Wait/Fence 与多个窗口的 swapchain lifecycle。
- 保持 `GraphicsContext` facade 兼容，逐类转发调用；逐步把 SDK/ShaderCompiler/Capture 从它拆出。
- 执行旧计划 `archive/m5-rhi-boundaries.md` 的 `BND-01..08`。

## Non-goals

不引入过大继承体系；不要求一口气改掉所有 Renderer 的 `GraphicsContext::Get()`；不重写 CommandRecorder 和 RenderGraph。

## Architecture Constraints

- Facade 迁移不能改变 Fence 生命周期/渲染线程归属/Window 消息线程。
- DeviceCapabilities 报告真实硬件能力（Sampler/Format/MSAA/Descriptor count、AS/RT），不要填 hard-coded true。
- Queue 以提交顺序和完成值为准，FrameSlot 与 Fence 不可混用。
- 支持现有 multi-window backbuffers，任何 Resize 只能在安全帧边界应用。
- Public Device 不暴露 `ID3D12Device*`，但 NativeHandle Escape Hatch 保留测试 SDK 条件。

## Baseline

`GraphicsContext.h` 直接承载 Present、Resource、ShaderCompileAsync、Capture、Fence、ReadBack、多个 Window、GPUTimer 和 Command Submit。原计划 M5 明确了拆职责的可测目标，存于 `archive/`。

## Target Outcome

具备合理 Device/Queue/Swapchain 边界和能力查询；公共 RHI 完整覆盖 Create→Submit→Fence；旧 GraphicsContext 作为薄 facade；多个窗口 resize 和 external SDK 不回退。

## Relevant Files

`Render/GraphicsContext.h`、`RHI/DX12/{D3DContext.h,D3DSwapchain.h,D3DCommandBuffer.h,D3DResource.h}` 及 `.cpp`、`Render/Renderer.h`、`Editor/`、`archive/m5-rhi-boundaries.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M13**；M12 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T13.1 按原 M5 做 API 审计
1. 读取 `archive/m5-rhi-boundaries.md` 并沿其 Step 1 列出 GraphicsContext 各方法的使用者与调用线程。
2. 标记 Create/Submit/Present/Compile/Capture/GPUTimer/Resource Pool/Readback 的职责；选最小接口数方案。
3. 保留旧 Facade，标出每个 forwarding route、同步要求、对跨帧返回值的依赖。

### T13.2 Device / Queue / Capabilities
1. `RHIDevice` 负责 CreateResource/View/Sampler/Pipeline 与 Capability 查询；同类型 Create 路径遵循 Normalize/Validate 规范。
2. `RHIQueue` 负责 CommandList Submit/Wait/Fence/Poll；把 `D3DContext` 中平台职责委托到原来的组件，不重做可运行调度。
3. `DeviceCapabilities` 从 DX12 Feature/Format 的 Query 构建；显式 feature disabled 的单元负测通过。

### T13.3 Swapchain / Service
1. `RHISwapchain`/WindowAdapter 管 Present/Backbuffer/Resize，Import 资源 owner/initial/final state 与 Fence 明确。
2. ShaderCompileAsync、Capture/PIX/RenderDoc、GPUTimer 维持独立 service；GetContext Wrapper 继续调用新路由。
3. 多窗口、焦点切换、后台编辑器、resize during GPU work 运行验证，避免 deadlock。

### T13.4 原 M5 BND Gate 全量复跑
1. 按 `archive/m5-rhi-boundaries.md` 的 BND-01..08 补证据和 bug 回退点。
2. `GraphicsContext::Get` 热路径 profiling，记录 wrapper cost；释放 old method 的时点统一留 M15。
3. 增加无 DX12 RHI public header 的 dependency checker 和最小 Device smoke test。

## Tests / Validation

| ID | 用例 | 预期 |
|---|---|---|
| DEV-01 | Device 创建 Texture/Buffer/Sampler/View/PSO | 资源由唯一 Device 管理 |
| DEV-02 | DeviceCaps+FormatCaps Query | 与 DX12 CheckFeatureSupport 一致 |
| DEV-03 | Single/Multiple Queue submit/wait/fence | 完成顺序正确 |
| DEV-04 | 多窗口 Present/backbuffer swapchain resize | 无死锁、无 stale view |
| DEV-05 | Shader Async Compile 与 Capture Service | 旧入口功能不回退 |
| DEV-06 | Backbuffer Import native handle | owner/fence/late release 正确 |
| DEV-07 | 旧 GraphicsContext facade 所有方法 | 可用且有迁移记录 |
| DEV-08 | 原 BND-01..08 | 每项 PASS 且日志完整 |
| DEV-09 | GPU debug + long churn | 无泄漏、无生命周期错误 |
| DEV-10 | CPU hot path/frame performance | 与 M0 基线对照通过 |

## Acceptance Criteria

- [ ] DEV-01..10 与归档 `BND-01..08` 全通过。
- [ ] Public API 可从新 Device/Queue/Swapchain 表达典型执行；GraphicalContext 旧 Facade 仅转发而非再承担新职责。
- [ ] 多窗口、Editor/Resource/GPUTimer/Capture 路径不回归。

## Progress

执行者在 `progress.md` 记录 T13.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

如果需要更多虚接口层级应先提出具体第二后端需求与调用成本证据，不允许“现代化”凭空加多级服务抽象。

## Surprises & Discoveries

用户已经有多窗口 RenderWindowCtx / Per-window Fence 处理，特别容易被错误地压回单窗口抽象。

## Known Follow-ups

M14 清理 RenderGraph/Asset 接缝，M15 才彻底删除旧 facade 接口。

## Outcomes

此文档编写时**未实施代码、未跑测试**。阶段结束后由执行者在 `progress.md` 填写实测 Outcome、回退策略与后续影响。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T13.x。所有 Acceptance Criteria 满足后将 M13 标记 PASSED，才允许进入 M14。
