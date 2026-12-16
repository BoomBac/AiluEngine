# Blender Import Analyzer — 执行计划

> 状态：M0–M3 PASS · 实施完成，下一轮建议等待用户审核；实际证据和失败历史以 progress.md 为准。
> 执行入口：README.md + progress.md + 当前里程碑文件。界面参考：`ui-reference.html`（离线可交互，模拟数据）。

## Purpose

扩展现有 Blender Link Analyze 工作流，使用户与 Agent 能回答：哪些材质触发烘焙、为什么触发、实际涉及多少独立 Bake Identity、某项等价转换能消除多少烘焙，以及同步时哪个材质最耗时。目标是为下一轮材质转换优化提供可靠依据，而不是在本次任务中改变导出策略。

## Scope

- 复用实际材质路由判断，获得带 Node/Socket/Group 上下文的结构化原因与通道诊断。
- 复用实际场景/实例枚举及 Bake Identity 规则，构建不可变、可分页查询的 Analysis Snapshot。
- 扩展现有 Blender Link 控制协议和 Automation Registry；提供统计、材质列表、单材质/引用明细及报告导出，兼容旧插件/旧 Add-on。
- 升级现有 BlenderLinkWindow，包含 Overview、Materials、Scene 三视图。保留 Analyze / Sync、Full Transfer / Quick Preview 和现有树。
- 基于可证明的转换条件统计优化机会；在已有性能数据可关联时显示实际 bake 时间，并输出 The Shed 分析报告。

## Non-goals

不实现新的材质转换算法、按通道烘焙、UV2/材质 Shader 扩展，不修改当前 Full/Preview 策略、默认质量、烘焙分辨率、缓存失效、自动同步语义或资产持久化行为。不新增独立 Analyzer 窗口/专用 IPC/通用 Shader Graph 编译器；不实现 Texture/Geometry/Memory 的完整新分析器，不添加通用图表框架。分析不会执行 Bake、图片处理、GPU 创建或场景同步。不得通过近似统计冒充实际耗时或实际烘焙次数。

## Architecture Constraints

1. Blender 主线程拥有 RNA、depsgraph 和所有 Blender 数据；诊断缓存只在一次分析快照生命周期内有效。不改原始 blend、节点、GUID/custom props、模式、选择或活动场景；临时 evaluated mesh 必须 finally 清理。分析不需要读取整张图片像素。
2. 判定只有一个权威来源：生产导出路由。分析使用同一规则/遍历 helper；普通导出保留短路和低额外开销。诊断补充分析不改变路由。禁止把推测的改进规则当成当前事实。
3. Blender 端是语义和统计的权威生产者；插件负责验证、保存、传输当前快照；Editor 只做展示和查询。不得在 C++ Editor 重新解析 Blender 节点图或重复计算 Bake Identity。
4. 保留当前协议及能力协商、Automation ownership 和 permission。插件通过 Automation 值供数据，Editor 不直接 include/链接可选插件。读取已完成快照用 ReadOnly；触发外部 Analyze 仍用 ExternalEffect，Sync 的既有权限保持不变。
5. 一份快照绑定 source/session、analysis_revision、schema_version 和已确认的模式语义。分页、筛选、详情、统计都来自同一快照；未完成/失效/断开/重载不可冒充最新。选择 Sync 下拉框不改变活跃 incremental mode；分析不得触发 mode 切换。
6. 有界内存和传输：复用现有 256 分页及 200000 tree row cap；详细数据不得塞入树行或无界 status。为记录数、字符串、嵌套深度、响应字节、累计快照字节设置上限（M1）。不静默截断；覆盖范围和未知数量明确表示。
7. 遵循仓库 AGENTS.md、架构文档、C++ 命名规范和 160 列；Python 维持现有代码约定。UI 使用原生 UITheme/Style、TreeView、UITableElement、Dropdown、Button、Text、ScrollView。HTML 仅参考，不将 WebView 引入 Editor。

## Baseline

审阅用户上传 `AiluEngine_Source(20261213-040257).zip` 中的 Engine/Editor（2026-12-13）；压缩包未包含 Plugins、Tools、Test、Doc。此前 GitHub 可读的 Python 路由是 `_can_export_direct()` → `requires_bake()` → `requires_bake_for_object()`，并使用 `_bake_identity()`、`EvaluatedMeshInfo()` 等；仓库可读版本和压缩包的控制协议并不同步。**实施前必须先核对本地最新版 Add-on、Plugin、测试和 active plans，找到现有 Analyze producer、消息格式、preview 路由以及 capability；已有功能直接扩展，禁止按旧 GitHub 文件覆盖新实现。** 在 progress 记录实际文件路径、commit、差异和约束。

从压缩包确认：

- `Editor/Src/Widgets/BlenderLinkWindow.cpp`：`kPageSize=256`、`kMaxRows=200000`；`AnalysisRow` 目前只有 id/parent/kind/name/details/bake_status/reason/path，`AnalysisTree` 仅接受 mesh/material/texture 行，校验 parent 类型。
- `BlenderLinkWindow::Impl` 使用 `Dropdown`（Full Transfer / Quick Preview）、Analyze、Sync；`Submit(bool)` 仅对 Sync 传 `mode=full/preview`。UI 描述选择只影响下一次显式 Sync，不改变当前增量同步模式。
- `PollStatus()` 每 0.5 s（可见时）通过 `blender_link.status` 读取 connection/control_supported/sync_modes_supported/state/revision/analysis_revision/row_count 等；Analyze/Sync busy 时禁用，插件卸载、registry revision 变化、失败、断连、分析中清理旧数据。
- `LoadPage()` 每帧最多加载一页，通过 `blender_link.analysis` 请求 `offset/limit/analysis_revision`；验证返回 revision、行数、唯一 ID、next_offset、has_more 和树 parent；完整后原子切换 data source。`ClearAnalysis()` 会解除 data source，清理 selection/expansion。
- `Editor/Src/Widgets/MemoryInsightsWindow.cpp` 已有原生 toolbar、tab 风格按钮、`UITableElement`；`Engine/Inc/UI/Element/UITableElement.h`、`UI/Table/TableDataSource.h` 可复用。默认 DockWindow 尺寸为 520×620，需兼容窄 dock。
- 当前 `_reason` 字符串不够支持结构化聚合，Mesh 树重复引用不等于唯一源材质或 Bake Identity，现有 UI 不提供 mode-aware 分析详情。
- 之前的 Performance ExecPlan 已覆盖耗时采集/benchmark。不得再建重复 Profiler；本任务只添加可关联字段和查询展示（M3），若现有计时能力不足应标 unavailable 或明确依赖任务。

## Target Outcome

同一场景一次 Analyze 获得双模式（或明确限定支持模式）的结构化快照。用户从 Overview 选择最常见原因或潜在收益项，Materials 自动筛选并可查看通道/节点/实例/identity 明细，再跳转原有 Scene 树。Agent 不需要抓取全部树行即可获得 Summary、筛选列表及精确解释。报告明确当前 Full Transfer 需要的 bake identity 与实际执行/缓存命中不同；Preview 不假设零烘焙，按本地规则验证。无插件/旧版本时原窗口继续可用。The Shed 数据来自实际分析，无虚构数值。

## Relevant Files

- Blender：`Tools/Blender/ailu_live_link/{addon,material_sync,material_bake,object_sync,mesh_sync,identity,dirty_tracker,connection,protocol}.py`；本地已存在 Analyze 模块和 manual control handler（先定位，不猜文件名）。
- Plugin：`Plugins/BlenderLiveLink/{Inc,Src}/` 中现有 Analyze command、snapshot、Automation 注册、protocol/control 处理；具体路径由 M0 核实。
- Editor：`Editor/{Inc,Src}/Widgets/BlenderLinkWindow.*`、`Editor/Src/Widgets/MemoryInsightsWindow.cpp`、`Editor/Inc/Automation/AutomationService.h`、现有 Automation Registry 定义；`Engine/Inc/UI/{TreeView.h,Element/UITableElement.h,Table/TableDataSource.h,Style/UITheme.h}`。
- Tests / docs：本地 `Tools/Blender/tests`、`Test/BlenderLinkValidation/`、`.agents/skills/ailu-blender-link-validation/SKILL.md`、现有 Performance ExecPlan、架构索引/插件/Automation 文档；按实际 repo 路径核对。

## Milestones / Milestone Overview

| ID | 文件 | 交付与 Gate |
|---|---|---|
| M0 | `m0-reason-analysis.md` | 共享判定、结构化原因、只读诊断与 fixture；真实生产判定等价 |
| M1 | `m1-snapshot-automation.md` | 去重聚合、双模式语义、分页/API/报告；实例与 identity 计数一致、旧版本兼容 |
| M2 | `m2-editor-ui.md` | 原窗口三视图、交互/状态/筛选/跳转；原生 UI 验收 |
| M3 | `m3-opportunities-validation.md` | 优化机会反事实统计、已有耗时关联、The Shed 报告与推荐；不修改材质策略 |

## Current Milestone

M3 PASS。当前无执行中的milestone；等待用户审核后另立转换任务。

## 全局规则 / Validation

- 每阶段先确认本地实际实现和 active tasks，禁止重复造轮子；分阶段验收，FAIL/BLOCKED/INCONCLUSIVE 不进入下一阶段。
- 优先轻量 fixture、Python native background 测试与协议/mock 测试；Python-only 阶段不强制编译 C++。M1/M2 各在集成 gate 进行必要构建，避免每次局部修改全编；复用实际 preset 与二进制。M3 仅需一次最终相关集成验证，复用前期真实分析；不为分析强制运行 30–60 分钟 Full Sync。
- 真实场景使用只读/隔离副本与实际外部纹理/linked libraries，记录 source/依赖哈希、Blender/Plugin/Add-on/Editor 版本及覆盖范围。缺失条件明确 BLOCKED；不能用 fixture 冒充 The Shed。
- 验证现有导出行为不变，比较 route、材质包、UV、绑定等相关 fixture。对于分析函数，测试在禁止 bake/atlas/PNG/send/write GUID 的 guard 下运行；无临时泄漏。所有误判或不支持类型须记录。
- UI 功能以真实 Editor 为准，HTML 仅用于设计和交互参考。使用当前原生主题，不强制固定色值；窄 dock、插件缺失、旧协议、大型快照、主题切换、断开重连均需验收。
- 每个阶段记录修改前问题、方案、设计取舍、正确性/工作量验证和测量结果（无可比耗时不强求），遵循已有优化记录规范。若不存在规范，追加到 progress，不新增重复日志系统。

## Progress / Decision Log / Surprises & Discoveries

统一追加到 `progress.md`，不覆盖失败证据。当前设计决策：原窗口扩展；结构化分析优先于 UI；双模式按真实能力解释；预计可消除 bake 使用全局反事实，不将节点出现次数视为收益；实际计时仅在可靠匹配时显示。

## Known Follow-ups

等 M3 数据确认后，另立任务：常量折叠、Identity Mix/UV 识别、Texture × Factor、UV Transform、Normal Strength、2D 纹理预处理、按通道烘焙与 UV 契约、持久化 bake cache；Texture/Mesh/Scene 其他分析维度、可选单材质 Bake 入口。本次不实现这些转换或操作。

## Outcomes

已交付共享诊断、bounded snapshot与四项ReadOnly查询、原生Overview/Materials/Scene、只读机会planner及严格timing适配。
The Shed最终报告位于 `F:/AiluEngine/TestArtifacts/BlenderImportAnalyzer_20261213/m3/the-shed-final-r2/`；原生查询/截图/30项验收位于
`m3/shed-native-r3/`，两次独立实际Analyze统计稳定，源及418个实际依赖不变。Full1257 required identities；单位Mapping保守消除下界174，
其余862/233/208/12均是候选覆盖、不代表已消除或秒数。性能工程笔记见 `Doc/performance/2026/2026-12-13-blender-import-analysis.md`。
未实现后续转换、未改变Full/Preview策略、未执行The Shed bake/Sync。推荐清单等待用户审核，代码未提交。

## Resume Protocol

本任务已完成：恢复时先读README/progress并核对最终receipt，不重跑已通过矩阵或重新启动大场景Sync。只等待用户审核建议；批准后的转换实现另立任务。
若用户要求复核某项证据，再读对应mX文件、实际源码和指定artifact。历史恢复规则仍适用：检查HEAD/diff与ownership，保留失败、不把计划接口当当前事实。
