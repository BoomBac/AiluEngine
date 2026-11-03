# M13 — Device / Queue / Context / Swapchain & Capability Boundary

> 状态：PASSED（D102关键正确性；D033/D036/D101适用） | 前置门禁：M12 PASSED（USER_RELEASED，D090） | 本轮仅 M13，M14未启动 | 2026-11-02，实际验证见 progress.md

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

D101（2026-11-02用户最新要求）：Capture使用实际Editor自动化命令验收，旧facade请求、真实文件、有效回放和恢复仍需证据；不再要求真实菜单点击。
工具无法提供Debug消息时明确记录不可用，由独立正常Debug/GBV验证补证，不把transport成功当作零验证错误。

- [x] DEV-01..09及BND-01..08关键正确性验收完成；DEV-10性能按D036延期，不写实测PASS。D033与D101适用，原失败/环境边界保留。
- [x] Public API可从Device/Queue/Swapchain表达典型执行；旧Facade保留兼容转发，业务decoder边界见API审计，不宣称整个资产层已分离。
- [x] 多窗口、Editor/Resource/GPUTimer/Capture关键回归通过；最终Capture为真实自动化命令/文件/回放，不冒充真实点击或RDC零消息错误。

## Progress

执行者在 `progress.md` 记录 T13.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

如果需要更多虚接口层级应先提出具体第二后端需求与调用成本证据，不允许“现代化”凭空加多级服务抽象。

## Surprises & Discoveries

用户已经有多窗口 RenderWindowCtx / Per-window Fence 处理，特别容易被错误地压回单窗口抽象。

## Known Follow-ups

M14 清理 RenderGraph/Asset 接缝，M15 才彻底删除旧 facade 接口。

## Outcomes

2026-11-02 D102：M13关键正确性验收通过并停止。核心798与最后仅捕获窗口选择增量的C9分版本；12项核心运行、D033分层LIFE、native View73/19GPU、消息35×2/dummy4、最终PIX/RDC命令/文件/回放、真实RenderThread DXR/Compute12连续帧及native Queue13×2通过。原100k GBV FAIL、D036性能延期和M11/M12历史放行边界保留；M14未启动。证据见`evidence/M13/boundary-resume.md`与最终summary/manifest。以下为历史轮次。

2026-11-02 D099：同类color-only附件状态修复及本次关键正确性验收通过。新08596DAD DLL完整Debug构建通过；定向Debug/GBV各119检查，12无DSV/3带DSV实际PSO、3缺DSV负测及云16pixels/48RGB通过；实际Editor240连续帧/0验证错误、exit0、前台截图已查看，九文件恢复。M13其余Capture/可见交互/支持DXR硬件证据仍不齐，不进入M14。见`evidence/M13/color-only-fix.md`，以下为历史结果。

2026-11-02 D098：按用户要求仅修改deferred_lighting Shader metadata，关闭深度写入并移除Stencil，保留深度SRV输入。源码检查及全量Debug构建通过；隔离Baseline3D Editor越过原deferred_lighting错误，后续default_ui无DSV却启用深度状态导致exit1/no screenshot。九文件恢复，无遗留进程；视觉与其他M13验收未完成，不进入M14。证据见`evidence/M13/deferred-lighting-fix.md`；以下D097为历史结果。

2026-11-02：T13.1审计与T13.2/T13.3实现完成；D095的1FB0BAD4 DLL核心矩阵保留。D097用户授权的sky双Pass修复已完成，新61159003 DLL完整Debug与定向Debug/GBV各135/180pixels通过；实际Editor已越过sky，随后在deferred_lighting附件冲突处失败。真实PIX/RenderDoc、可见窗口/焦点与支持DXR硬件验证仍未齐。M13保持BLOCKED，不进入M14。版本边界见progress.md D097及evidence/M13/sky-cubemap-fix.md。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T13.x。所有 Acceptance Criteria 满足后将 M13 标记 PASSED，才允许进入 M14。
