# M14 — RenderGraph, Assets, Editor & External Interop Migration

> 状态：PASSED（D106，2026-11-03，关键正确性） | 前置门禁：M13 PASSED（D102） | 当前文件只供 M14 执行 | 仅关键正确性验收，性能按 D036 延期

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

- [x] 适用 RG-01..11 与原 RG01..RG10 的关键正确性通过，确切映射/版本见 `evidence/M14/validation.md`；OFF SDK 明确 Not Configured。
- [x] 新/旧桥接职责边界、物理资源与 pass attachment policy 分离可核查；保留现有薄适配，无新隐式 owner。
- [x] 实际 Editor/效果/受控Cloud旧新图像、native资源/fence有界性与环境证据齐全，所有保留失败有明确处置。
- RG-12 完整性能矩阵按 D036/本轮关键验收范围延期，不记性能PASS；Cloud完整低信号质量仍FAIL，受控旧新2110输出完全相同，不构成此次迁移回归。

## Progress

T14.1–T14.4 已完成并按 D106 关闭。核心 C057 的22项运行矩阵、CPU10、RG1000帧/32000 GPU pixels与分层LIFE通过；最终C53完整Debug/Player、GBV增量及实际场景通过；Editor-only最终F27 DSV增量单列。实际Editor各240帧、32业务效果帧、DXR12帧、PIX/RDC真实文件与原生回放及恢复均通过。严格summary=`PASSED_KEY_CORRECTNESS`，failures=[]、blockers=[]。完整数据/重现入口/版本边界见 `evidence/M14/validation.md` 及F盘summary/manifest。

## Decision Log

D106：最终严格聚合为 PASSED_KEY_CORRECTNESS，failures/blockers 均为空；M14 按关键正确性关闭，M15 未启动。实际选中路径补齐
SelectBuffer 的 FinalDepth 声明/Load/绑定，不修改 Shader。Cloud 旧/新受控输出完全相同，原低信号完整质量 FAIL 保留；性能 D036、
OFF SDK 和不可用 RenderDoc 消息证据不改写为通过。完整版本、失败处置和回放证据见本阶段 validation。

可能触发大量 Shader/Asset 端的源码引用；优先改“桥接边界”而非全局 include 迁移以减少回归面。

D103：沿用现有 RHI owner/state/Fence、command-local attachment load override 与显式 clear。ResourceAccess 的旧 load/store/clear
展示字段没有执行消费者，未将其宣传为可用 pass attachment API。当前 FSR/Streamline/OIDN_GPU 未配置；实际 native callback 与
支持的 capture/DXR 路径分别验证。性能按 D036 延期，完整性能矩阵不是本轮关键正确性门禁。

## Surprises & Discoveries

源码核实外部 SDK 已有原生 callback、resource retention、外部 Fence 和退出态协议；不新增计划草案中的 Interop Scope。
首次静态 fixture 在 EndFrame drain 启动上传之前取 baseline，导致 3→64 首帧断言失败。修正后明确记录 bootstrap 3→63，
保留原门限，1000 帧仅增加 3 个池资源。首次业务 fixture 缺 NewFrame、旧 denoiser CPU fixture 缺 TimeMgr 初始化，
均只修测试初始化；原失败和 denoiser 旧 DLL 同断言对照保留。

## Known Follow-ups

Cloud完整信号质量门槛仍FAIL（旧/新受控2110输出完全一致），默认Editor未注册Cloud；OFF外部SDK未来启用需实测。性能D036、历史100k GBV错误、M0原始证据缺失及allocator警告保留。未执行下一阶段清理，不借M14扩大删除或抽象范围。

## Outcomes

M14 PASSED（D106，仅关键正确性），无剩余关键正确性阻塞。实现、实际调用修复、编译/运行/图像/回放与恢复证据闭环；Cloud完整质量及性能不宣称PASS。所有原dirty保留，未提交，本轮停止，M15 TODO/未启动。

## Resume Protocol

`README.md → progress.md → 本文件 → evidence/M14/validation.md → F盘validation-summary.json / delivery-manifest.json`。M14已关闭；下一阶段需新的执行指令，本轮不读取/执行M15。旧失败和版本边界保留，不重复无变更已通过用例。
