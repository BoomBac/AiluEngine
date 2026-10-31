# M14 — RenderGraph, Assets, Editor & External Interop Migration

> 状态：TODO | 前置门禁：M13 PASSED | 当前文件只供 M14 执行 | 2026-10-31 计划，未运行验证

## Purpose

让 RenderGraph、Immediate、Material、Texture Asset、Editor、外部图形 SDK 全部使用相同的 RHI 类型契约，不破坏现有渲染功能。

## Scope

- RG Texture/Buffer 描述、Attachment Load/Store、RelativeExtent、Import/Export、State Access 和 ResourcePool 接口迁移。
- Material/Shader/Compute/ImGui/UI/Editor/Swapchain 使用新资源 View/Binding 并保留兼容性。
- FSR/Streamline/OIDN/DXR/PIX/RenderDoc NativeInterop 回归。
- 复用原计划 `archive/m6-rendergraph-integration.md` 的 RG01..RG10。

## Non-goals

不重写 RenderGraph DAG/Transient Pool 算法、不新增新渲染特性、不美化编辑器界面、不修改每个 Shader 以适应新 API。

## Architecture Constraints

- RG 只描述 logical resource/pass attachment/access；RHI 只接受物理绝对 Desc。
- Transient pool equality 使用 canonical resource desc，不能混入 clear/load/viewport-relative fields。
- Import/Export 必须明确所有权、Fence、初末状态及 External SDK 对 Native Resource 的占用。
- 任何可见画面差异需关联 baseline shader state/format/clear/bindings 排查，不能改 shader 规避 bug。
- 必须在测试中同时出现 RenderGraph 与 Immediate 路径，二者共用状态机。

## Baseline

RenderGraph 已有 Pass Builder/DAG/Transient Resources/Import-Export；高层 Texture/Buffer 旧构造仍可能混有 Clear/Load、材质资源 SetTexture。原计划 M6 要求所有路径共用 Fence/State/Descriptor 约定。

## Target Outcome

所有实际业务入口使用新 RHI contract 或薄适配，RenderGraph 资源使用与 Direct Immediate/External Resource 不分裂；运行真实编辑器、多场景、多窗口无错误且基准稳定。

## Relevant Files

`Render/RenderGraph/RenderGraph.h` 及实现、`Render/{Texture.h,Buffer.h,Material.h,Shader.h,Renderer.h,CommandBuffer.h}`、`Editor/`、`RHI/DX12/{FsrRuntime*,Streamline*,D3DSwapchain.*,OidnGpuInteropD3D12*}`、`archive/m6-rendergraph-integration.md`、`contracts/validation-matrix.md`。

## Milestones / Current Milestone

完整阶段次序见 `README.md`。**当前仅 M14**；M13 的成功验证证据必须可查。跨阶段问题记入 Known Follow-ups 而非抢跑。

## Implementation Steps

### T14.1 RG 编译与 Resource Contract 接缝
1. 建立 RG 表：Pass 创建参数、ResourceDesc、ResourceViewDesc、AccessType、Attachment LoadStore、Width Scale、ResourcePool Key 与 Physical lifetime。
2. 将 RG Texture 相对尺寸计算在图编译或执行前规范化；将每个 pass 的 Load/Store/Clear 放到 Attachment。
3. Import/Export 对 NativeHandle owner/State/Fence 做显式转换；Pool 按 canonical Desc+Equal 复用，不受 Pass 内容影响。

### T14.2 业务路径迁移（按可运行阶段）
1. Compute/RG-only 示例→普通 3D Lit Scene→Bloom/TAA/Depth/Cloud/Fog→PathTracing/RTXDI/DXR→ImGui/UI/Editor。
2. Material/Shader setter 内用新 View/Sampler/Binding 适配；资产内部 CPU 像素/文件加载继续在 Render/Assets 层。
3. 处理 Editor viewport resize、多窗口焦点/关闭、窗口极小化、热加载材质和 Shader revision 更新。

### T14.3 外部互操作
1. FSR、Streamline、OIDN、PIX、RenderDoc、DXR 逐项清点实际配置和运行条件。
2. Native Escape Hatch 必须包含 handle 类型、ownership、状态协议、Fence；释放/native callback 前后状态清楚。
3. 无法在本机运行的可选 SDK 记录 Not Configured，而非 Pass；若它们是用户项目关键路径则阻塞阶段。

### T14.4 原 M6 全部用例集成回归
1. 按 `archive/m6-rendergraph-integration.md` 的 RG01..RG10 逐条运行、比较与记录。
2. RenderGraph 与 Immediate 对同资源交错访问、UAV、Depth/Resolve、多 command list、Bindless 等全路径回归。
3. CPU/GPU 时序、资源数量、barrier count、Descriptor/PSO 命中统计与 M0 基线对照，找回退原因。

## Tests / Validation

| ID | 验证 | 预期 |
|---|---|---|
| RG-01 | 相对尺寸/资源池视口变化 | 创建资源规格准确 |
| RG-02 | RG 与 Immediate 读写同资源 | 状态/Barrier 一致 |
| RG-03 | Imported Swapchain/External Texture | ownership/state/fence 正确 |
| RG-04 | Transient Alias/Recycle 压测 | no premature reuse / Hash collision |
| RG-05 | Depth/GBuffer/Bloom/TAA/Cloud/Fog | 画面与基线相符 |
| RG-06 | PathTracer/RTXDI/DXR | 纹理绑定/AS sync 正确 |
| RG-07 | Editor/ImGui 多窗口/Resize/HotReload | 无崩溃/stale descriptor |
| RG-08 | Material/Shader default sampler & view | 老资产无需修改、效果不变 |
| RG-09 | FSR/Streamline/OIDN/PIX/RenderDoc 当前配置 | 支持者回归或明确阻塞原因 |
| RG-10 | 原 RG01..RG10 全项 | 每项 PASS 且日志留存 |
| RG-11 | 1000+ frame GPU stress | 无 memory growth/deadlock |
| RG-12 | CPU/GPU perf 比对 | 不超过 M0 冻结阈值 |

## Acceptance Criteria

- [ ] RG-01..12 与原计划 RG01..RG10 通过；缺外部 SDK 要求有明确执行决策。
- [ ] 所有新/旧桥接职责边界可读，RenderGraph 资源描述与 Pass 行为分离。
- [ ] 画面差异、CPU/GPU 性能、GPU 内存有带环境信息的基准证据。

## Progress

执行者在 `progress.md` 记录 T14.x 状态、实际改动文件、使用的构建命令、测试运行环境、输出日志位置、耗时与 Commit。没有 Windows 编译/ GPU 证据不标记 PASSED。

## Decision Log

可能触发大量 Shader/Asset 端的源码引用；优先改“桥接边界”而非全局 include 迁移以减少回归面。

## Surprises & Discoveries

外部 SDK 需要 Native ID3D12Resource 与特殊 barriers；应提供隔离良好的 Interop Scope，而不是把原生类型重新渗回 public RHI。

## Known Follow-ups

M15 最终清理旧 API、确认所有类型只有一处 Owner 并归档迁移文档。

## Outcomes

此文档编写时**未实施代码、未跑测试**。阶段结束后由执行者在 `progress.md` 填写实测 Outcome、回退策略与后续影响。

## Resume Protocol

`README.md → progress.md → 本文件 → 本文件引用的 contracts → 相关源码`；只执行 `progress.md` 的下一未完成 T14.x。所有 Acceptance Criteria 满足后将 M14 标记 PASSED，才允许进入 M15。
