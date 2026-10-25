# M1 — Stable PSO Identity & Key Correctness

> 当前第一阶段。**仅处理 PSO 描述、稳定身份与可执行基线。** 不在本阶段实现异步管理器、磁盘 Driver Cache 或 Recipe。

## Purpose

为 Graphics PSO 建立完整的规范化描述与稳定 Key，消除位域容量、Topology 漏项、运行时状态 ID 不稳定及 Shader 内容变更时 Key 复用等风险。保留旧录制路径行为以隔离风险。

## Scope / Non-goals

- 包含 Graphics PSO 所有创建参数与 Shader/RootSignature/Binding layout 内容身份；统一 Key 生成点、`D3DGraphicsPipelineState` 创建时校验；建立 CPU-only Key Tests、GPU 对照和性能基线。
- 暂不改变 `FindMatchPSO()` 同步创建策略、Manager Map 并发策略、Graphics/Compute 创建所有权；这些归 M2/M3。旧 Key 仅允许作临时兼容过渡，最终不可作为真实 Map/文件身份。
- 不改变 Shader `.ashader` 文件版本，除非验证确实需要；优先计算/缓存加载后有效载荷的 content digest。

## Architecture Constraints / Baseline

- 旧 `StateHashStruct` 把 shader、input、blend、raster、depth、RT 压入指定位宽；Topology 被注释。`PipelineStateHash<T>::GenHash` 只返回注册索引，不能持久化。
- 当前 `D3DGraphicsPipelineState::UploadImpl` 使用 `D3D12_GRAPHICS_PIPELINE_STATE_DESC`，写 `SampleMask=UINT_MAX`, `SampleDesc.Count=1`；`_hash` 在创建完成后重算。
- `D3DGraphicsPipelineState::UploadImpl` 使用本地 `Vector<D3D12_INPUT_ELEMENT_DESC>`、Shader root signature/bytecode 生成 native descriptor；所有指针数据的寿命只覆盖原生创建同步调用。将来异步创建必须另行快照（M2）。
- **Key 和 Native descriptor 必须同源**：影响原生 PSO 的字段须参与 hash；不参与的运行时绑定状态不能混入。对 `StencilRef` 等动态状态写明不计入 Key 的依据。

## Target Outcome

- 新 `PsoKey` 的跨进程结果稳定，热重载 DXIL/RootSignature/Bindings 改变后获得新 Key。
- Runtime Cache key 不存在小位宽溢出、Shader Pass/Variant 混用、Topological Type 漏判、不同 RT/DS 格式冲突。
- M1 完成后仍采用原有创建同步/异步方式，渲染输出和 Shader reload 行为不退化，并为 M2 提供不可变 Key/Desc 契约。

## Relevant Files

`Engine/Inc/Render/GraphicsPipelineStateObject.h`, `Engine/Src/Render/GraphicsPipelineStateObject.cpp`, `Engine/Inc/Render/PipelineState.h`, `Engine/Src/Render/PipelineState.cpp`, `Engine/Inc/Render/ShaderArtifact.h`, `Engine/Src/Render/ShaderArtifact.cpp`, `Engine/Inc/Render/Shader.h`, `Engine/Src/Render/Shader.cpp`, `Engine/Inc/RHI/DX12/D3DGraphicsPipelineState.h`, `Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp`, `Engine/Inc/Render/RenderingStates.h`, `Test/` 现有相关测试和构建文件；对照 `Doc/exec-plans/active/AiluEngine_RHI_ExecPlan/progress.md`。

## Milestones / Current Milestone / Progress

本文件属于 M1，现已 PASSED。状态与逐项证据见 `progress.md` 和 `m1-validation-report.md`；M2–M4 未开始。

## Implementation Blueprint

### T1.1 — Baseline / API 审计（先做，不修改主要生产代码）

1. `git status --short`、`git rev-parse HEAD`、`cmake --list-presets`；读 `AGENTS.md`，确认测试可执行 target、当前 RHI Plan 和未提交文件，记录 `progress.md`。对撞其他计划时 BLOCKED，不得覆盖。
2. 从 `CommandRecordingContext::{ConfigureShader,ConfigureTopology,SetRenderTargetState,FindMatchPSO}` 追踪所有状态输入；逐个找 `PipelineStateHash<T>` 初始化位置，绘制期是否会新增状态。
3. 追踪 `GraphicsPipelineStateMgr::{FindReadyPSO,CreatePSO,AddPSO,ProcessCompiledShader,UpdateAllPSOObject}` 的 Key 读写、上传时机、热重载，并记录 `_hash` 变更是否发生在入 Map 后。
4. 逐字段审计 `D3DGraphicsPipelineState::UploadImpl()` 完成的 `D3D12_GRAPHICS_PIPELINE_STATE_DESC`（VS/PS/GS、InputLayout、Blend/Raster/Depth、TopologyType、SampleMask、RTV/DSV、SampleDesc、RootSig、Flags、NodeMask，以及 D3D12 其他默认字段）。记录已存在与尚未暴露的能力；当前默认值不可悄然改变。
5. 检查 Shader Artifact 的 `*_byte_code`、`_root_signature_hash`、`_bindings`；区分逻辑 `ShaderArtifactKey::Hash()` 与有效载荷 Hash。确定 hash 预计算/缓存时机和 Shader 重编译何处更新。
6. 实际运行可用 Debug/Release 构建与现有测试，记录一套包含 Deferred/Opaque、Wireframe、AlphaTest、Depth-only、Compute、Preview 的场景。记录启动用时、PSO miss/skip、创建次数；无法运行时明确 NOT RUN。

**输出**：`TestArtifacts/pso-cache/m1/audit.md`（或类似 gitignored 文件）含完整 Native Field → Key Field 映射、唯一 Key 生产入口、所有旧调用方、baseline commands；此阶段不得声称修复行为。

### T1.2 — Canonical 描述与 Key 类型

1. 建议新增 `Render/PsoKey.h` / `.cpp` 或放到现有邻近最小模块。定义 `PsoKey`（稳定 128-bit digest）和 `GraphicsPsoDesc`（语义字段，所有权独立于临时注册索引）；必要时分离 `GraphicsPsoDesc`（构建临时对象）和 `GraphicsPsoKeyDesc`（可规范化字段）。避免拷贝包含指针的 D3D12 原始 Desc。
2. 写 `SerializeCanonicalGraphicsPsoKeyDesc()`：按固定顺序、固定 u8/u16/u32/u64、指定小端格式输出；显式写 RT 数目和活动数组项；枚举映射必须稳定。顶层写 `kPsoKeySchemaVersion` / backend 以便后续格式升级。**不哈希 struct padding、shader object 指针、容器地址或生成顺序**。
3. Key 纳入实际 VS/PS/GS content digest、RootSig content digest、必要的 Shader bindings ABI digest、VertexLayout 每个 element（semantic/index/format/slot/offset/classification/step rate）、Blend 全字段、Rasterizer 全字段、DepthStencil 全字段、RTV[0..N)、DSV、SampleCount/Quality、SampleMask、TopologyType、NodeMask、Flags；未支持字段使用创建时固定默认值且测试明确。
4. 动态 StencilRef 和 `IASetPrimitiveTopology` 的 TriangleList/TriangleStrip 原生命令态不是独立 PSO 静态字段；可以按 Native TopologyType 规范化，前提是命令录制在切换实际 IA topology 时仍显式绑定。若保守按完整 ETopology 生成不同 Key，需在 Decision Log 解释额外 PSO 开销并确保正确性。
5. 使用确定性的 128-bit hash（现有框架若不能保证 seed/布局稳定则选择固定实现）；Debug 下 Key Hit 附加完整 canonical bytes 校验，Release 可按验证结果决定是否保留等价检查/碰撞诊断。若采用非加密 Hash，持久化输入不可信时还必须检查 schema/version/长度/CRC。

**输出**：可在纯 CPU 下测试的 `PsoKey` 代码；单一 Canonical Fields 表作为源码注释或测试数据，不写复制粘贴的第二套“猜字段”转换。

### T1.3 — Shader 内容身份与缓存失效

1. 在 Shader Variant 成功 Compile/Load Artifact 的统一收敛点计算 Stage bytecode digest、RootSignature serialized bytes digest 和绑定布局 ABI digest（或整个有效 Shader Runtime Payload digest）。对缺失 GS / 不含 PS 等合法情况写固定标记。
2. Digest 只能来自**当前生效的编译内容**；热重载完成时发布新的 immutable Variant Revision。不能仅把 shader GUID/ID/Pass/Variant 或当前 `ShaderArtifactKey::Hash()` 当字节码内容。
3. 若 Shader Reflection/binding 名称变化但 RootSig/Bytecode 没变，缓存对象中依附的 Bind Slot/Name 数据也须有正确失效或更新策略。首选让 wrapper 的 runtime metadata revision 与 key 同步；不得复用旧 `_p_bind_res_desc_infos` 指向已替换的 map。
4. 明确 Shader Artifact 读/写与 Hot Reload 并发锁的边界，Key 计算只读就绪的 immutable variant snapshot；发布失败不应污染 Ready 的旧版本。

### T1.4 — 将旧查找逐步迁移到稳定 Key

1. `CommandRecordingContext` 的状态变更需构造规范化 Descriptor/Key（只在 PSO dirty 时计算），替代旧的窄位域 `ConstructPSOHash`；可暂时保留旧 API 适配，绝不能用旧 4-bit RT / 46-bit Shader 字段作最终查找。
2. Manager Map 改成以 `PsoKey` 为索引（对象比较/哈希一致）；描述中的每个静态字段都能从当前 Shader/Render State 正确解析，不能再依靠 `ExtractPSOHash()` 恢复有限位宽状态。
3. Native `UploadImpl()` 只能校验/消费请求 Key，不能在原生创建后更新 Key；建立 `Key(request)` = `Key(actual native fields)` 不变量与 assert（Debug）。
4. 修正/避免 `PipelineStateHash<T>::Get()` 返回 Vector 引用被并发插入导致的引用失效：对于过渡调用可返回受所有权保护的快照或改为稳定存储；审查 `GenHash()` 的 u8 溢出路径和非法 `_hash` 默认值，最终不得以它们驱动持久 Key。
5. 保持旧 PSO 正常场景下的创建/Draw 行为不变；若存在必须与 M2 一起处理的 raw pointer/lifecycle 问题，记录 BLOCKED/跨阶段依赖，不能悄悄引入半成品异步路径。

### T1.5 — Key 单元与渲染回归

1. 新增 CPU-only Key smoke/test，构造均匀的两套相同语义不同注册顺序的状态；构造至少 20 种不同 RT states；同一状态重复序列化 Key 完全相同。
2. 对每个静态字段进行 `one-field mutation`：Shader bytes、RootSig、bindings ABI、layout、VS/PS/GS、RTV/DSV、Depth、Blend、Cull、TopologyType、SampleMask/Count 等影响 Native PSO 的字段必须改变 Key；动态 StencilRef 不得错误改变 Native Key（如计划采用保守分离例外需记录）。
3. 生成固定 Golden Key Bytes / Hash；重启测试或两个独立进程比对，确保容器创建顺序不影响结果。测试故意相同逻辑 Shader ID 不同 Bytecode。
4. 运行现有 Editor 场景和 Shader 热重载，确认 Graphics PSO 能按新 Key 生成，没有错配、资源预览空图、DX12 Debug Layer Error。
5. 运行原本所有本阶段涉及的测试与 Debug/Release 构建，填写准确命令、退出码、预后指标与日志。必要时用 Frame Debugger 对同类 Draw 状态逐字段对照。

## Validation — explicit case IDs

| Case | Input / Action | PASS criterion |
|---|---|---|
| KEY-01 | T1.1 审计 + baseline | HEAD/dirty/build commands、Native 字段与 Key 映射齐全；误差/未支持字段明确 |
| KEY-02 | 相同 Descriptor、不同状态插入次序/进程 | Canonical bytes 和 128-bit Key 完全一致 |
| KEY-03 | 20+ 种 RenderTargetState / 格式变化 | 全部不同的 Native 状态生成对应不同 Key；无截断/溢出 |
| KEY-04 | Shader Pass/Variant 相同但 DXIL/RootSignature/ABI 改变 | 新 Key 与旧 Key 不同；旧 metadata 不复用 |
| KEY-05 | 改变 native PSO 静态字段，遍历字段矩阵 | 对应 Key 变化；无遗漏的 native 创建参数 |
| KEY-06 | 动态 StencilRef/实际 IA topology 切换 | 原生 PSO 身份与 IA/OM 命令态区分正确，画面正确 |
| KEY-07 | Native Upload/Create 前后 | `PsoKey` 不可变，无 Map key/object hash 不一致 |
| KEY-08 | Hot Reload + Preview + Deferred + Wireframe | Draw 正确、无 shader 绑定错配、Debug Layer 无新增错误 |
| KEY-09 | Debug/Release 构建及测试 | exit 0；准确命令、log、commit 与环境记录于 progress |

## Acceptance Criteria

- [x] KEY-01..KEY-09 均通过并有实际可复现证据；没有执行的不得标 PASS。
- [x] Debug 静态字段覆盖断言/等价测试齐全；Key 不含 runtime index/pointer/padding。
- [x] Shader Hot Reload 前后新旧身份可区分；Hash Key 生命周期正确，不在 Upload 中突变。
- [x] M1 之前的基本功能未退化，M2 的状态机尚未被提前引入。
- [x] `progress.md` 记录 `M1 PASSED`、代码提交、必要 Known Follow-ups，才更新 Current Milestone 为 M2。

## Decision Log / Surprises & Discoveries

以 `progress.md` 为单一真实记录。T1.1/T1.4 若发现旧 `PipelineStateHash` 数组引用稳定性问题，需给出真实并发条件/测试证据，而非仅写“可能 UB”。

## Known Follow-ups / Outcomes / Resume Protocol

本阶段不包含并发去重、Driver Cache 和 Recipe。完成后在 `progress.md` 写出公共 `PsoKey` 契约、已有调用方、测试输出、剩余生命周期风险。恢复时仅读 README、progress、**本文件**及相关源码，严格从当前 T 继续。

## Final acceptance

PASSED 2026-10-25；implementation commit ec39307ebee5d8947ab23a57d295d38d5ccdacb5。
全部 KEY-01..09 的实际证据见 [m1-validation-report.md](m1-validation-report.md)。本次没有进入 M2。
