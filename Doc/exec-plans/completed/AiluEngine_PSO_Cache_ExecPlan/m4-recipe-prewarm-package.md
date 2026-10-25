# M4 — PSO Recipe Artifact, Auto Prewarm & Package

> 前置条件：`progress.md` 中 **M1/M2/M3=PASSED**，测试证据完整。本阶段不修改 Native Key/Single-flight/Driver Library 核心协议，主要利用前三阶段成果。

## Purpose

不穷举所有可能 PSO，而是记录 Editor/Player/自动化场景**实际使用**的 Graphics/Compute Pipeline 组合，以跨机器可移植的 Recipe 形式缓存。下次启动从 Recipe 找到 Shader Artifact 与完整静态 PSO 描述，按预算预热；Package Builder 仅携带 Recipe/Shader Artifact，不携带本机 Native Driver Library。

## Scope / Non-goals

- Recipe schema/version、采集与去重、磁盘安全持久化、依赖验证与失效、编辑器/运行时预热策略、Package Manifest 与 Player 集成、统计展示。
- 不重新存储 DXIL/Reflection/Root Signature Blob（现有 `.ashader` 中已有）；不生成全部可能组合、不保证采集覆盖所有关卡；不影响未采集 PSO 的运行时正常创建。
- 不引入数据库、服务器、分布式构建/Hash 服务；仅支持轻量文件 + Manifest record。

## Architecture Constraints / Baseline

- M1 的 Canonical PsoKey 描述 Native 身份；M3 Driver Cache 属于设备本地，本阶段 Recipe 必须是逻辑可移植的再构建数据：**Shader Asset logical identity + Pass/Kernel + Variant + Artifact content revision + Render States**。
- 不能将进程中的 `Shader*`、Guid-only 无法解析的临时 ID、`PipelineStateHash<T>` 索引、DX12 指针、磁盘绝对路径或设备驱动 Blob 序列化为 Recipe。
- 现有 `ShaderArtifactCache` 在严格 Package 模式会通过 `PackageManifest` 映射 Shader/Variant Artifact，Cook 阶段可能不拥有 DX12 设备；PSO Recipe 的验证/打包必须在 **CPU-only** 完成，实际 `ID3D12PipelineState` 创建只在 Player 上执行。
- 采集是建议性覆盖，不是 runtime 许可表；缺 Recipe 或新增运行时组合不能导致崩溃/跳过功能（Shader Artifact Strict Package 所固有的 Shader 缺失策略维持既有行为）。
- **避免启动阻塞**：关键内置 Pass 可高优先同步准备，其余异步/分帧预算调度；预热失败回退到 M2 正常请求，不能阻止启动。序列化需 version/size/checksum、临时文件与原子替换。

## Target Outcome

- 跑一次样例场景得到 Recipe Manifest；再次启动即使清除了 Driver Cache，仍能在计划内请求/创建高概率使用的 PSO。
- 修改 Shader/Render State 后，Recipe 引用可以正确解析到新内容或者判定 stale/skip，旧 native Key 不误命中。
- Package Player 可读取随包的 Recipe 和已 Cook Shader Artifact 完成预热；在另一台机器上只根据本机驱动生成新的 Library。
- 采集、Ready/Pending/Missing、Native Cache 命中和 PSO Draw Skip 统计精确定义，可用于定位启动/首帧 PSO 开销。

## Relevant Files

建议新增 `Engine/Inc/Render/PsoRecipeArtifact.h`, `Engine/Src/Render/PsoRecipeArtifact.cpp`, `Engine/Inc/Render/PsoRecipeCache.h`, `Engine/Src/Render/PsoRecipeCache.cpp`（文件名按 repo 风格调整）；与 `Engine/Inc/Render/GraphicsPipelineStateObject.h`, `Engine/Src/Render/GraphicsPipelineStateObject.cpp`, `Engine/Inc/Render/ShaderArtifact.h`, `Engine/Inc/Render/ShaderArtifactCache.h`, `Engine/Src/Render/ShaderArtifactCache.cpp`, `Engine/Inc/BuildPipeline/PackageManifest.h`, `Engine/Src/BuildPipeline/{ShaderCook.cpp,PackageManifest.cpp,BuildPipeline.cpp}`, `Player/Src/PlayerApp.cpp`, `Engine/Src/Framework/Common/ResourceMgr.cpp`, `Editor/Src/Widgets/EditorLayer.cpp`, `Test/PackageBuilderSmoke.cpp` 和现有 PSO/Shader 测试关联。

## Milestones / Current Milestone / Progress

本文件属于 M4，初始子任务 `T4.1`。状态在 `progress.md`；此前里程碑必须全部通过。

## Implementation Blueprint

### T4.1 — Recipe 数据结构与规范序列化（纯 CPU）

1. 列出 M1 `GraphicsPsoDesc` 内完整 PSO 静态字段，区分 portable native-agnostic enum 与 DX12-specific canonical values。Recipe 不能直接把 `D3D12_GRAPHICS_PIPELINE_STATE_DESC` 的内存 dump 进文件。
2. 定义最小 `PsoRecipeArtifact`：`schema_version`, `pipeline_type (Graphics/Compute)`, `shader logical uri/domain`, `pass/kernel stable name and index`, `variant keywords/variant stable identity`, `referenced ShaderArtifact fingerprint/content revision`, `canonical graphics/compute state`, `source PsoKey (diagnostic)`, `usage_count`, `last_seen build/version (optional)`。持久化仅必需项 + 简单调用热度，不收集敏感路径。
3. 注意 **Pass Index / VariantHash 在 Shader metadata 改动后可能不稳定**：优先保留 Shader Logical URI、Pass/Kernel 名称、有效关键词序列等可重解析逻辑标识；原始 index/hash 只作辅助快速匹配。若当前系统只有 hash，先验证其构造/冲突、关键词 canonicalization，并写入明确的失效/解析失败规则。
4. 建议文件结构 `Header(magic, version, backend/schema, count, byte_len, checksum) + records`，采用显式长度、上限和字段顺序；解析要限制 record count、字符串长度、byte count，对损坏文件只 Skip/Quarantine 并继续运行。
5. 与 `ShaderArtifactCache` 的现有 `.ashader` 使用关系为 **引用**，不复制 DXIL、Reflection、RootSignature。跨驱动机器携带的主要是 Recipe 和 Shader Artifact；Shader Artifact 的 shader model/backend 编译产物仍需与目标环境兼容。
6. 文件落点建议：Editor Project Library `Library/PSO/recipes.bin` 或项目缓存目录（确认项目的 Library 目录本身是否忽略版本控制）；Build 输出统一保存在 Package 的 Data/PSO 下。区分 user-developed cached data 与可选择提交的项目预热清单。
7. 写纯 CPU roundtrip/损坏文件/字段突变测试；固定 Golden sample；对不同运行插入顺序和去重顺序输出 deterministic serialization。

### T4.2 — Runtime 按实际使用采集、去重和原子写入

1. 将采集钩子置于 M2 的 `GetOrRequest` 或首次 Ready publish，**只对确认输入完整且 PSO 成功可重建的请求**采集；不要在每次 Draw 都做文件 I/O。每 `PsoKey` 采集一次并保留 source Recipe 的调用次数/频次（可轻量批量增加）。
2. Manager 中完成 capture → `PsoRecipeCache` 在后台/关闭时 merge records → 原子写盘。线程安全：采集与文件写入分离，锁不包磁盘 IO；Shutdown Drain 后再 Flush。中断留下的 `.tmp` 不能破坏上一版。
3. 去重规则 `source identity + full canonical native state + artifact content identity`；旧 revision 可保留做历史统计，但默认只预热当前生效 revision；对于同一逻辑 Shader，新版应替换或标记旧记录 stale。
4. 只记录实际发生的组合。**禁止**遍历全部 Shader keyword × Blend × RT formats 生成 Recipe。高频/启动关键的内置 RenderGraph Pass 可附 source tag 或使用 Priority policy，但不是新一套 PSO 名称系统。
5. 暂时保留 `GraphicsPipelineStateMgr::BuildPSOCache()` 的关键内置预热作为保底，待预热覆盖验证后再逐项移除硬编码；不可一次删除导致关键首次 Draw 卡顿或空白。

### T4.3 — 启动加载、依赖解析与预算预热

1. 在 Shader Artifact/Asset Registry 可用后、首批关键 Draw 前加载 Recipe，**不要**在缺 Shader/Device 的阶段直接创建 native PSO；给出清楚启动顺序：Asset/Shader ready → Resolve Recipe refs → Queue Prewarm → M2 Create Job → M3 Native Library→Ready。
2. Validate：Recipe schema+checksum、logical path/domain、Shader Pass/Kernel/Variant 存在、Shader Artifact 内容/ABI/RootSig 正确；若 Shader 改动，重新解析并建立当前 M1 PsoKey；不能拿旧持久 key 强行 Load 当前 Driver Library。解析失败记录 `stale` 原因并跳过单条。
3. 支持 `Prewarm(RecipeSet, budget)` 和 `EnsureReady`；按关键级别（BuiltIn Critical > Recently Used > Other）+ 最近使用频度排序；预算至少可配置“并行创建数”和“每帧提交/调度量”，避免启动一次性排队成千上万个 PSO。任务完成时由 M2 publish，不额外构造第二套 task queue。
4. 关键首次帧 Pass 必须具备显式 Ready gate 或可验证同步 fallback；普通场景逐帧请求时应按需补建。对于 PSO 不 ready 导致 draw skipped，保持可重绘/重试机制。
5. 提供编辑器配置开关：`CaptureRecipe`, `PrewarmRecipe`, `MaxConcurrentPrewarm`（具体配置路径按 `EngineConfig` 现有风格）；默认轻量，Editor 关闭采集亦应正常渲染。
6. 在无 DX12 Device 的 CPU-only/headless 包导出场景，只验证 Recipe、引用与 Shader Artifact，不执行 Driver create。

### T4.4 — BuildPipeline / Package Manifest 集成

1. 在 `PackageManifest.h` 中增加可选 PSO Recipe 记录或版本化附加 section（遵守现有 manifest schema/version；不得复用/改变 `PackageShaderVariant` 的既有身份含义）。无需让 PSO 成为 `AssetArtifactKey` + Guid 资产。
2. `ShaderCook.cpp` / `BuildPipeline` 使用已收集 Recipe 的 Shader/Variant 依赖，将必要的 Cooked Shader Artifact 和 Recipe 校验后复制到 Stage；**不要求离线创建 D3D12 device**，不打包 `pipeline_library.bin`。
3. 如果 Recipe 引用了未被 Shader Cook 收录的变体：Package Validator 应给出精确 `shader/pass/variant` 报错（对标记 `required/critical` 的记录应阻止发布，对纯建议项可跳过并记录）；原则上只需保证 package 内实际需要的 Shader Artifact 完整，不要求 PSO Recipe 覆盖全部动态组合。
4. `PlayerApp.cpp` 启动时验证 Manifest 的 Recipe 记录与文件 checksum 后交给 Runtime Prewarm，严格 Package 模式下仍从随包 `.ashader` 读取。Recipe 缺失/不适用不应导致 Player 启动失败（除非 manifest 将其明确标为 required）。
5. 跨机器测试：同一 Package 在不同 GPU/Driver 上原生 Cache 初始 miss、Shader Artifact/Recipe 可用、正常创建本机 Driver Library。一次性 Preview 场景若在 Editor 外不适用，可用带关键 PSO 的一次性离屏渲染替代。
6. 更新 `PackageBuilderSmoke`：Manifest schema roundtrip、文件校验、丢失 required Artifact、无 Recipe、仅可选 Recipe、Recipe 损坏，确保包构建可复现。

### T4.5 — 统计、逐步替换硬编码预热和最终回归

1. 明确统计定义：`RuntimeReadyHit`, `RuntimePendingHit`, `RuntimeNewRequest`, `RuntimeFailed`, `NativeLibraryHit`, `NativeCreate`, `RecipeSeen`, `RecipeLoaded`, `RecipeStale`, `PrewarmQueued`, `PrewarmReady`, `PrewarmFailed`, `DrawSkippedDueToPso`；**Lookup、Native Load 和 Draw Skipped 不能使用同一个命中率**。
2. 在现有 `CommandRenderingStatesData`、日志、Frame Debugger 中加入最小必要字段；Editor UI 可只加一段 PSO Cache Stats 文本，不做大型窗口。
3. 用含 Opaque、Transparent、AlphaTest、Wireframe、Deferred、后处理、Compute 的可复现场景采集一次 Recipe，重新启动分别做 `cold library + warm recipe`、`warm library + warm recipe`、`no recipe` 三组测试，记录启动时间、首帧等待、miss/skip、Native create 数量及正常画面。
4. 核对内置硬编码 `BuildPSOCache()` 中哪些可由 Recipe/关键 Prewarm 替代；逐个删除，保留启动不可缺少的最小内置 fallback，不能因为没有覆盖样例场景而盲目移除。
5. Shader Hot Reload 后再次启动，旧 Recipe 能被识别为过期或重新解析成新 Recipe；高频编辑操作不会无界增长 Artifact；如需 GC 仅实现低风险的同 logical identity 旧 revision 合并，不引入复杂 LRU。
6. Debug/Release 和 PackageBuilder Smoke，DX12 Debug Layer、Graphics/Compute、Preview/Resize/关闭回归；完成时比较 M1 baseline 与 M4 最终的稳定性能，列出尚未改善的工作负载。

## Validation — explicit case IDs

| Case | Input / Action | PASS criterion |
|---|---|---|
| REC-01 | Recipe CPU roundtrip / Golden Key | 同一数据得到相同 bytes；无需 DX12 Device |
| REC-02 | 破损、截断、巨大长度、schema mismatch | 解析安全，拒绝不可信记录，正常继续启动 |
| REC-03 | 运行样例场景采集 | 只采集真实需求，去重准确，无每 Draw 文件写入 |
| REC-04 | 再次启动预热相同组合 | Shader deps 验证成功，Ready 可查询，缺项仍走正常 On-demand |
| REC-05 | Shader/Pass/Variant/RootSig 改变 | 旧 Recipe 不会被误认为旧 Native PSO 可复用，stale/re-resolve 正确 |
| REC-06 | 1000+ Recipe + 并发预算限制 | 不一次性阻塞启动；内存/CPU/任务队列受配置约束 |
| REC-07 | Package Builder / Strict Shader mode | 无 DX12 可 Cook+Validate；required deps 完整；Recipe 不包含 native blob |
| REC-08 | 另一台 GPU/Driver 运行同包 | 首次正常 native create，本地复用驱动 Cache；功能一致 |
| REC-09 | 一次性预览 / 无 Recipe / 旧版包兼容 | 关键结果不永久缺失；可选 Recipe 不破坏无 Recipe Player |
| REC-10 | 完整构建、Frame Debugger、性能对比 | Debug/Release 测试 exit 0；指标语义和证据完整，未产生新 DX12 errors |

## Acceptance Criteria

- [ ] REC-01..REC-10 有可复现证据、必要平台测试与严格的 SKIP/BLOCKED 说明。
- [ ] Artifact/Recipe/Driver Blob 三种数据职责清楚，后两者不会被错误打包成跨机器驱动资产。
- [ ] Recipe 缺失时 Renderer 与 Compute Dispatch 不受影响；预热和实时按需创建共享同一 M2 管理器路径。
- [ ] Package 内的 Shader Artifact、Recipe 和 Manifest 引用校验一致；CPU-only Cook 不创建 native GPU PSO。
- [ ] 启动、重载、Preview、Draw Skip 和 Native Cache Hit 的统计可信，移除硬编码预热前有覆盖实测。
- [ ] 写最终 Outcome、性能对比、commit、Follow-ups 到 `progress.md`，所有阶段均 PASSED 才能归档本计划。

## Decision Log / Surprises & Discoveries

将实际 Package Manifest 版本、Recipe Logical ID 映射策略和内置预热保留清单记录进 `progress.md`；遇到动态 Shader 变体无法从逻辑 identity 重建时按已有 Shader Artifact 规则失败/跳过，不得捏造 variant 编译成果。

## Known Follow-ups / Outcomes / Resume Protocol

未纳入远程 DDC、多平台 Pipeline Cache 或 RT PSO；可单独立项。结束后在 `progress.md` 写具体输出（首次采集记录数、cold/warm 帧/时间和 skipped draw 变化、跨 GPU 运行情况）；只有真实运行数据才称为 Outcome。恢复遵循 README → progress → **本文件** → 本阶段源码。
