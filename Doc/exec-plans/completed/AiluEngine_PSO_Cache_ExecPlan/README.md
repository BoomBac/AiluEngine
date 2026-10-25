# AiluEngine PSO Cache / Artifact ExecPlan

> 状态：**M1/M2/M3 PASSED / M4 BLOCKED_BY_EXTERNAL_EVIDENCE / 用户指定归档** | 创建：2026-10-25 | 阶段：**M1 → M2 → M3 → M4，严格顺序验收**
>
> 建议落点：`Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/`。
>
> **交给 Codex / Claude 的入口**：每轮先读 `README.md`（首次）和 `progress.md`，再只读当前 `mX-*.md` 与其列出的源码。一次执行一个 `TX.Y` 子任务；改动、构建、验证并记录证据后才做下一项。当前 Milestone 不通过绝不进入下一个。

## Lightweight Agent Execution Contract

1. **首先检查实际源码**：`git status --short`、`git rev-parse HEAD`、`AGENTS.md`、当前构建 preset 和现有 RHI ExecPlan 的状态。此计划基于 GitHub `BoomBac/AiluEngine` 2026-10-25 检索内容（索引 commit `50f49cc8fe0d6b128c23d86b602b3820274f4831`），不替代实际工作树。与实际代码不一致时记录差异并更新 `progress.md`，不得猜测 API。
2. **不要并行覆盖 RHI ExecPlan 改动**：现有 `Doc/exec-plans/active/AiluEngine_RHI_ExecPlan/` 涉及 `GraphicsContext`、RHI 提交和寿命；先检查其当前状态/未提交修改，再确定可安全编辑范围。冲突则 `BLOCKED`。
3. 每个 `TX.Y` 只修改当前任务要求的最小文件集，附真实 `command / exit code / test case / output path / commit`；没有运行的标记 `NOT RUN`，禁止伪造 PASS。
4. 每阶段的 **Acceptance Criteria 全部通过** 才能把阶段标记 `PASSED`。后续文件只作实施参考，不可提前编码后续阶段。
5. 性能优化不得掩盖绘制丢失、PSO Key 冲突、GPU Fence 未完成即释放、Shader Hot Reload 使用过时对象等正确性问题。
6. 如实际命令不可用，在本阶段用 `cmake --list-presets` / 工程说明探测并记录；不得把示例命令假定为可运行命令。
7. 用现有代码风格：局部变量 `lower_snake_case`、成员 `_lower_snake_case`、静态成员 `s` 开头、常量 `kCamelCase`、类型/函数 `CamelCase`，源码 160 列内；避免扩大格式化 diff。

### 可直接交给 Codex 的启动指令

```text
请按 Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/README.md 执行。
先检查 AGENTS.md、当前工作树和 progress.md，仅读取当前 Milestone 文档与涉及的源码。
一次只完成当前里程碑的一个 TX.Y 子任务，给出准确改动、构建/测试命令与退出码、结果证据，更新 progress.md。
必须通过本阶段全部 Acceptance Criteria 才能进入下一阶段；不可自行扩增至 Vulkan、通用资产系统或整套 RHI 重写。
```

## Purpose

修复当前 Graphics PSO 缓存键与创建/热重载路径中的潜在正确性和生命周期问题，并逐步建立：

- **L1 Runtime PSO Cache**：可靠身份、同 Key 创建去重、Ready/Pending/Failed 状态、受控同步等待与对象寿命。
- **L2 PSO Recipe Artifact**：跨机器可携带的、规范化的 PSO 重建描述和 Shader Artifact 引用；运行时收集实际需求、在启动和打包时预热。
- **L3 DX12 Driver Cache**：`ID3D12PipelineLibrary` 复用机器本地驱动编译成果，失效后可靠回退普通创建。

目标顺序是 **Key 正确性 → Runtime 正确性 → 驱动缓存 → Recipe/打包**，而不是仅新增保存 PSO Blob 的函数。

## Scope

- Graphics PSO Key/规范化序列化、所有影响 Native PSO 的字段、Shader Variant 字节码与 Root Signature 内容身份。
- `GraphicsPipelineStateMgr` Runtime 查找、创建、并发去重、热重载替换、绘制丢失语义、GPU/CPU 生命周期。
- DX12 Pipeline Library 初始化、Load/Store/Serialize、错误/驱动失效回退、Graphics 和 Compute 创建入口接入。
- Recipe 收集、加载/验证、启动预热、已有 Shader Cook / Package Manifest 轻量集成、统计与回归测试。
- 必要的 Frame Debugger/性能计数修正（不重写 UI）。

## Non-goals

- 不扩展 Vulkan/Metal，不引入 Shader 编译服务、分布式缓存、SQL DB、通用 Artifact Framework。
- 不预编译 Shader×Variant×RT×Blend 的笛卡尔积，不保证零等待编译；通过优先级、预算与显式等待管理。
- 不替换现有 Shader Artifact 序列化、Reflection、Root Signature Pool 或整个 ResourceMgr。
- 不重写 RayTracing Pipeline State、RenderGraph 录制架构、Compute Shader 上层状态管理。
- 不将驱动二进制写入跨机器的 Package / Git / Google Drive；驱动缓存仅为机器本地可丢弃加速物。

## Architecture Constraints

1. **身份分层**：逻辑 Shader/Pass/Variant 身份 ≠ 实际编译内容身份；现有 `ShaderArtifactKey::Hash()` 只代表请求/编译配置，不能单独当作 DXIL 内容 Hash。PSO 的稳定 Key 需覆盖真实 Stage Bytecode、Root Signature 及可能影响资源绑定解释的 Shader runtime metadata，再加完整 Native PSO 静态状态。
2. **Canonical Key**：固定宽度、固定顺序、固定枚举语义的字段序列化后算稳定 128-bit hash；禁止 `memcpy(POD struct)` 作持久化格式、禁止放入指针、`PipelineStateHash<T>` 的运行时下标或进程随机种子。命中必须可通过完整描述等价校验（至少 Debug）。
3. **不可变 Key**：构建请求时确定；`UploadImpl()`、热重载完成回调中不能擅自修改已在 Map 中的 Key。运行时可额外拥有 generation/revision 来过滤异步过期请求。
4. **Native 创建字段一致**：Key 所涵盖的状态必须与创建 `D3D12_GRAPHICS_PIPELINE_STATE_DESC` / `D3D12_COMPUTE_PIPELINE_STATE_DESC` 的字段保持一致。包括拓扑类型、RT/DS 格式、输入布局、Shader 阶段、Sample Mask/Desc、Flag 等；动态 Stencil Ref、实际 IA primitive topology 等不应错误地成为 Native PSO 专有静态状态。若当前只支持固定 MSAA，明确使用固定值并测试。
5. **单次创建**：同 Key 并发请求只有一个 Producer；所有等待者共享 Pending/Ready/Failed；驱动创建不得在全局 Map 锁内执行。
6. **正确性优先**：异步尚未完成时不能假装 Draw/Dispatch 成功。允许延迟绘制的 Pass 必须可再次请求；一次性预览和必须执行的任务要有 prewarm、等待或完成后重试。
7. **寿命明确**：录制/提交期间持有的 PSO、Root Signature、Shader 字节码与描述符数据必须有安全所有权；GPU 引用以实际提交 Fence 和既有 KeepAlive 策略管理，而非依赖原始指针或帧号。
8. **缓存可丢失**：Driver Library 或 Recipe 不存在/损坏/版本失配时均恢复到正确但可能更慢的创建路径。磁盘读写需临时文件加原子替换；I/O 失败不能阻止 Editor/Player 正常渲染。
9. **与现有架构协作**：复用 `ShaderArtifactCache`、`ShaderArtifact`、`D3DRootSignaturePool`、`BuildPipeline`/`PackageManifest`，必要时新增独立 PSO Recipe Store，不把 PSO 强行包装为带 Guid 的 Asset。
10. **严格门禁**：每个阶段的功能回归、Debug/Release 构建及测试证据必须独立确认；在 GPU 无法测试的环境只可完成编码，不能宣称阶段已验收。

## Baseline（静态阅读，未运行）

- `GraphicsPipelineStateObject::ConstructPSOHash()` 把 Shader 与小位宽状态编号压入 `ALHash::Hash<128>`；Topology 写入被注释，RT 状态仅 4 bit；实际枚举值来自 `PipelineStateHash<T>::GenHash()` 运行时索引，而不是跨进程内容 Hash。
- `D3DGraphicsPipelineState::UploadImpl()` 创建 `ID3D12PipelineState` 后再写 `_hash`；需核查异步/Map 插入时序。`PipelineStateHash<T>::Get()` 在锁外返回 Vector 引用，需验证插入重分配并发风险。
- `GraphicsPipelineStateMgr` 使用 `_pso_library`、`FindReadyPSO()`、`CreatePSO()`、`ProcessCompiledShader()` 和 `_update_pso`；`CreatePSO()` 可落到 `CreateResourceSync()`。`FindReadyPSO()` 返回原始指针；热重载中替换 Map 条目。
- `CommandRecordingContext::FindMatchPSO()` 在命令录制期间查找/创建；PSO miss 的 Draw 可能被跳过，`AssetPreviewGenerator` 使用 `PSOMissCount()` 决定是否重绘。
- `GraphicsPipelineStateMgr::BuildPSOCache()` 枚举多个硬编码 Shader Pass，启动入口在 `ResourceMgr.cpp`。
- `GraphicsShaderVariantArtifact` 已有 Stage Bytecode、bindings、Input Layout、Root Signature Blob/Hash。`ShaderArtifactCache` 已持久化并验证依赖，含严格 Package 模式。
- Compute PSO 在 `D3DComputeShader` 中由 `CreateComputePipelineState()` 创建，独立于 Graphics Manager；不宜直接把上层管理强行统一。
- `BuildPipeline/ShaderCook.cpp` 已生成 Cooked Shader Artifact，`PackageManifest.h` 持有 Shader Variant 文件记录。
- `CommandRenderingStatesData` / Frame Debugger 已有 PSO lookup/miss/dirty 记录；必须验证计数含义后再比较命中率。

> 以上是基于所查源码的候选风险与现状，不意味着已经在 DX12 Debug Layer 下复现。实施以本地最新 HEAD 为准。

## Target Outcome

- 相同 Native Graphics/Compute PSO 内容生成相同稳定 Key，影响 Native PSO 的任一字段变化都会令 Key 变化；不同运行次序/重启不影响结果。
- 多线程重复请求不会重复创建；热重载旧版本不污染新缓存，录制中/在途 PSO 无悬空引用；一次性绘制结果不会默默丢失。
- DX12 Driver Library 命中可以省略普通 PSO 创建；不存在、驱动变化、格式错误和不支持时完全可用且有诊断数据。
- 实际场景的 PSO Recipe 可采集、保存、校验、再加载和预热；Player 可选携带跨机器 Recipe，但不分发 Driver Blob。
- Debug/Release、Editor/Player、普通 Shader/Compute Shader 与 Shader Reload 的回归证据齐全。

## Relevant Files

主要文件（先确认实际位置；以下均相对仓库根目录）：

- `Engine/Inc/Render/{GraphicsPipelineStateObject.h,PipelineState.h,ShaderArtifact.h,ShaderArtifactCache.h,Shader.h,RenderingStates.h}`
- `Engine/Src/Render/{GraphicsPipelineStateObject.cpp,PipelineState.cpp,ShaderArtifact.cpp,ShaderArtifactCache.cpp,Shader.cpp}`
- `Engine/Inc/RHI/DX12/{D3DGraphicsPipelineState.h,D3DShader.h,D3DContext.h,D3DRootSignaturePool.h}`
- `Engine/Src/RHI/DX12/{D3DGraphicsPipelineState.cpp,D3DShader.cpp,D3DContext.cpp,D3DRootSignaturePool.cpp}`
- `Engine/Src/Render/GraphicsContext.cpp`, `Engine/Src/Framework/Common/ResourceMgr.cpp`
- `Engine/Inc/BuildPipeline/PackageManifest.h`, `Engine/Src/BuildPipeline/{ShaderCook.cpp,PackageManifest.cpp,BuildPipeline.cpp}`
- `Editor/Src/Render/AssetPreviewGenerator.cpp`, `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`, `Engine/Src/RHI/DX12/D3DContext.cpp`
- `Test/` 中现有 DX12、Shader Artifact、Package Smoke 工程与构建脚本；`Doc/exec-plans/active/AiluEngine_RHI_ExecPlan/`。

## Milestones

| Stage | 文件 | 交付物 | 必过门禁 |
|---|---|---|---|
| M1 | `m1-key-correctness.md` | Canonical `PsoKey`、完整 descriptor、基础测试/基线 | KEY-01..KEY-09 |
| M2 | `m2-runtime-lifecycle.md` | State machine、Single-flight、线程安全与 GPU 寿命 | RUN-01..RUN-10 |
| M3 | `m3-dx12-library.md` | `D3DPipelineCache`、Graphics/Compute 接入、失效回退 | LIB-01..LIB-09 |
| M4 | `m4-recipe-prewarm-package.md` | Recipe Artifact、采集/预热、Package 集成与统计 | REC-01..REC-10 |

## Current Milestone

**M4 — PSO Recipe Artifact, Auto Prewarm & Package**；当前处于 `T4.5` 的最终验收审计，状态为
`BLOCKED_BY_EXTERNAL_EVIDENCE`。REC-01..REC-07 已通过；REC-08、REC-09 和 REC-10 仍有外部证据缺口。

## Progress

唯一执行状态在 `progress.md`。每一步附命令、退出码、具体测试及证据路径；未运行记录 `NOT RUN`。

## Decision Log

- D001：PSO Key 使用 canonical content，不复用 `PipelineStateHash<T>` 运行时编号作为磁盘身份。
- D002：Graphics Runtime Manager 不在 M1 被推翻；M2 提供最小 Single-flight 状态机。
- D003：DX12 Pipeline Library 是可选加速层，任何缓存失效必须回退普通创建。
- D004：Compute 仅在 M3 接入共用 Native Cache，上层生命周期后续再重构。
- D005：Recipe 是跨机器可携带的描述/依赖，不保存 native Driver Blob。
- D006：先采集真实用到的 PSO，不穷举全部组合。

## Surprises & Discoveries

- 静态检查：现有 PSO 位域容量限制和缺失 Topology；不把它们直接称作已发生渲染错误，M1 必须用 Key case 确认。
- 静态检查：原始指针与 Map 替换并存，热重载和并行记录存在潜在悬空引用；M2 检验并消除。
- 静态检查：`ShaderArtifactKey::Hash()` 不随 HLSL 内容自动变化；PSO 必须依赖实际编译产物身份。
- 静态检查：Compute PSO 不经过 Graphics Manager，磁盘层抽象必须位于 DX12 后端共用路径。

## Validation

全局最低规则：每个阶段在当前 Windows DX12 环境执行可重复的 Debug/Release 构建与有关测试；验证 Shader Hot Reload、Editor 常规渲染、Compute Dispatch、一帧一次的资产预览、并行命令录制和现有 Frame Debugger。测试需记录 GPU/Driver、构建 SHA、输入、退出码。新增路径出现 DX12 Debug Layer error 即不能验收；性能指标须与 M1 同一场景、同一构建比较，不以主观流畅代替数据。M3/M4 另有磁盘缓存清除/损坏/重新启动场景。

## Known Follow-ups

- 多后端 Pipeline Cache、RayTracing State Object 缓存、远端分布式 DDC、Cache LRU、编译预算自适应、驱动 blob 跨设备分发、编辑器高级可视化等均不在本轮；只有验证现实需要后再立项。

## Outcomes

M1、M2、M3 已有实现和独立验收结果；M4 已完成 T4.1–T4.4，并完成 T4.5 的大部分实现与本地主机验证。
M4 的最终 Outcome 仍未闭合，实际证据和阻塞原因以 `progress.md` 为准，禁止将部分证据升级为阶段 PASS。

## Resume Protocol

1. `README.md`（初次或仅重读 Constraints）→ `progress.md` → **当前单个** `mX-*.md` → 其列出的源码。
2. 核查 HEAD、dirty files、当前 T 编号和已知 Blockers；复现最近一次 Validation。
3. 执行一个 T 并验收；更新 `progress.md` 的 Current Task/Next Step/Decision Log/Validation。
4. 当前阶段所有 Case PASS 后才进入下一 M；失败维持本阶段并记录 `BLOCKED` 或 `IN_PROGRESS`。

## M1 outcome — 2026-10-25

M1 已完成全部验收，implementation commit: ec39307ebee5d8947ab23a57d295d38d5ccdacb5。
后续 M2、M3 已完成并验收；M4 的实现和证据状态详见 [progress.md](progress.md) 与
`m4-recipe-prewarm-package.md`，当前仍受外部证据门禁阻塞。
