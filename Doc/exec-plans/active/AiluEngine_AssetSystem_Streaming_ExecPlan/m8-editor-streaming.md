# M8 Editor-host streaming

## Purpose / Scope / Non-goals

2026-12-09 用户授权 Editor 编辑态打开 streaming-enabled Scene 时按原子根分批实例化，接入现有通用进度面板，并在大卸载距离下保活已载入根。
范围：显式 Editor host opt-in、SceneMgr owner scheduler、完整 document + 已实例化编辑覆盖层、合并保存、Scene Settings/Automation 共用合并文档、Play 进出恢复、进度与实际 request/integration 同步。
非目标：自动空间分区、未加载对象 ghost/hierarchy、删除或跨未加载根层级编辑、第二个 scheduler/cache、worker ECS 访问、前台视觉测试。

## Architecture Constraints

- SceneMgr 继续拥有唯一 SceneStreamingSystem 与每个 Editor Scene coordinator；AssetSystem 是唯一依赖加载 authority。
- 持久完整 SceneAssetDocument 留在 SceneMgr 与 Editor streamed Scene 的拥有快照；Active Edit Scene 只含已 demanded 的完整原子子树。
- partial Play/runtime capture guard 不放宽。Edit stream capture 从完整快照为底，overlay 已加载实体及明确 tombstone；未加载原始 rows 继续保存。
- loaded optional root由 Edit Scene 自己的 RequestLoad owner token 保活，配合至少 1,000,000 的编辑模式卸载半径。token 在 coordinator 重建时重新登记，退出/Edit Scene 切换时 owner 随旧 coordinator销毁。
- 编辑态同 atomic root 子树结构变化被拒绝，避免跨未加载根操作；已加载实体属性编辑保留于overlay并可撤销。Undo/Save不因 SceneStreamingWindow 面板生命周期改变。
- Editor host 开关显式设置，Engine/CPU SceneMgr 默认仍 eager。仅文档 `_streaming_enabled=true` 且已 opt-in 才在 OpenScene 创建 partial Edit Scene。
- EditorApp每帧更新真实 Camera host source并观察 coordinator group snapshot。source override只影响scheduler override，不冻结host source。EditorProgressService任务反映实际desired/queued/loading/ready/Loaded，不能以计时器/假百分比表示。
- Disable streaming从partial Edit异步将全体 groups 设为必须驻留、owner tick drain完成后才清除partial标志与coordinator。

## Baseline / Target Outcome / Relevant Files

- Baseline: master `589402058fb40282d97507db31533059b11668f9`；Editor scene streaming当前仅 Play/Player使用 runtime `_runtime_scene`，SceneAssetDocument capture拒绝partial runtime。
- Engine: `Engine/Inc/Scene/Scene.h`, `SceneStreamingSystem.h`, `EntitySerializer.h`; `Engine/Src/Scene/Scene.cpp`, `SceneStreamingSystem.cpp`, `EntitySerializer.cpp`。
- Editor: `Editor/Src/Common/SceneStreamingAuthoring.cpp`, `Editor/Src/Automation/AutomationSceneStreamingService.cpp`, `Editor/Src/Widgets/SceneSettingsWindow.cpp`, `SceneStreamingWindow.cpp`; EditorApp progress/source owner由父任务接入。
- Tests: `Test/EditorSceneStreamingSmoke.cpp` 与 `Test/CMakeLists.txt`，EditorProgressSmoke link/engine DLL setup。
- Docs: `Doc/architecture/scene-ecs.md`, `runtime-lifecycle.md`。

目标：Editor打开启用streaming的长场景后立即拥有可编辑的partial Edit Scene，只有真实需求根加载；完整捕获与Save/reopen含未加载成员；流送根字段编辑、Undo、Save、Play/Exit和coordinator rebuild都不丢失已加载编辑；Editor进度面板只表示真实scheduler工作。

## Milestones / Current Milestone / Progress

本文件是 M8 增量工作包。实现、静态审查、Debug产品/测试构建及必要后台CPU验收已完成；完整M8 UI/GPU/交付验收仍开放。

1. SceneMgr Editor-host lifecycle + explicit host API + incremental root scheduling + Editor keepalive token。
2. Full document / loaded entity overlay / tombstone Save and runtime Play source capture。
3. Shared authoring validation, root tables, group CRUD, Automation, native streaming diagnostics accept editor streaming scenes and reconfigure coordinator preserving live roots.
4. EditorApp host camera and real scheduler progress adapter; EditorProgressSmoke links Engine; isolated CPU owner regression.

## Decision Log

- D-EDSTREAM-01: 大卸载半径由 Editor scheduler 临时放大到 `1,000,000`，不写回作者配置；已加载 Distance/Manual group由 Editor owner request token继续保活。
- D-EDSTREAM-02: 同一 SceneMgr/SceneStreamingSystem用于 Edit 与 Play，增加 Scene edit-mode identity，不创建 editor-only资源缓存。
- D-EDSTREAM-03: 同原子子树结构修改拒绝；未加载根/后代仍可通过 Scene Settings 全文档 root rows 修改流送策略/集中组。
- D-EDSTREAM-04: coordinator重建采用独立generation epoch；旧panel/Automation source owner不得凭重置的局部source revision清除新coordinator override。
- D-EDSTREAM-05: Editor关闭streaming采用 owner tick 全量加载过渡；除非后续明确添加带真实load progress的 Load All UI，不同步eager加载或丢弃未加载rows。
- D-EDSTREAM-06: 完整文档快照是未加载rows的authoritative data；活动Scene已加载数据构成overlay；编辑删除tombstone整棵被删子树，只有Entity mutation成功commit才能清理同GUID tombstone。

## Surprises & Discoveries / Validation

源码证据：`SceneMgr::OpenScene`原来对Editor总是 `InstantiateDocument`；仅Play/Player调用 `CreateStreamingRuntime`。Edit Scene Save调用EntitySerializer全场景capture；Scene Settings和Automation也依赖该capture。故仅复用Play runtime会丢不可见成员和拒绝authoring。流送集成使用专用entity mutation标志：结构/render invalidation继续更新，但不增加authoring edit revision、不标记资源脏状态。完整overlay按当前已加载原子root覆盖快照，已加载root内已不存在的ECS rows（例如Prefab刷新旧子级）从capture中移除；只有未加载root保留原rows。
最终验证在`F:/AiluEngine/TestArtifacts/EditorSceneStreaming_20261209_01/`，background-02为最终身份。三次构建调用：首轮EditorApp遗漏SceneStreamingSystem完整类型头（C2027及连带错误），补齐后build-debug-02全目标通过；最后所有权审查修正Edit不执行InstantiateRuntimeMaterials，build-debug-03定点增量完成全目标exit0。全部使用build-debug，临时命令`-- /p:LinkIncremental=false`沿用已知F盘空间限制的处理，无持久构建配置修改。

| 必要检查 | 最终结果 | 实际覆盖 |
|---|---|---|
| EditorSceneStreamingSmoke | PASS, 36 checks | 显式host、partial开场、Manual原子加载、保活、Editor实际半径至少100万且不改文档、runtime预算不缩小半径、加载不标脏/不改asset edit revision、真实编辑仍dirty、完整capture/save保留未加载rows、无配置组的已加载子树内部删child不复活、coordinator adopt/epoch/旧token、临时场景与Play往返、partial Simulate/drain中Play拒绝、关闭后全量drain且真实dirty保留 |
| SceneStreamingSmoke | PASS, 352 checks | 既有M7/M8核心、非Editor距离滞回、partial runtime capture拒绝、2048实体及20轮CPU整合/删除回归 |
| SceneStreamingAutomationSmoke | PASS, 74 checks | 既有authoring批量/全状态Undo与session/source隔离回归；新partial UI/输入不在此CPU用例范围 |
| BuildAssetGraphSmoke | PASS | 完整文档闭包/诊断/确定性报告 |
| EditorProgressSmoke | PASS | 既有状态、并发、终态、retention/shutdown/handle lifetime；不冒称真实面板绘制或原生输入验收 |
| Identity/diff | PASS | 测试期间source/binary drift0，四处Engine DLL一致；最终diff与原有无关dirty保留另见final-validation.json |

根侧静态修复另外保证：overlay覆盖所有已加载top-level原子根，而非只覆盖命名组；streaming integration保留render dirty但不MarkDirty；临时场景暂停/恢复scheduler；disable drain未完成不能走eager Play clone；partial Simulate明确要求先加载完整Scene。现有EditorProgressSmoke的默认构建行为保留，仅补齐Engine链接/DLL部署。
EditorApp进度只读真实desired/queued/loading/ready/Loaded，100ms取值；每帧更新真实host source，按Scene identity+coordinator epoch释放旧进度。该adapter已编译，UI画面/输入未测；partial authoring的原生交互/Undo仍需后续前台验收，不能由既有eager authoring Undo用例冒称覆盖。

## Known Follow-ups / Outcomes / Resume Protocol

本轮实现与必要后台验证完成，无commit/push，M8继续active。未启动前台Editor/Player、未做截图/原生输入/真实GPU/性能或strict package+actual Player完整矩阵，不以CPU通过宣称完整M8 PASS。部分编辑模式不提供ghost hierarchy；既有成员的结构操作受到限制，Simulate要求关闭streaming并等待全量加载。
恢复仅阅读主M8 README/progress、本文、对应architecture与实际源码/最终F证据；检查完整doc+overlay、SceneMgr owner、Scene Settings、Automation、progress与coordinator epoch。未获得测试身份哈希时不得复用旧结果。

---

## Continuation: Editor Streaming UI Optimization Work Packages (2026-12-09)

将流送过程中的 Editor UI 重建卡顿治理拆分为两个独立工作包，继续在 `master` 推进并保留既有 dirty 修改，不改变 100 万卸载半径、保活、原子根生命周期与 `SceneStreamingLongRun.almap`。

### Work Package 1 — 消除无关重建与重复查询（IMPLEMENTED / CPU+Debug 验证通过）

可验收结果与实施范围：
1. **Inspector (`ObjectDetail`, `ReflectedPropertyPanel`, `CompositeBuilder`, 15 个 `ComponentEditors`)**：
   - `ObjectDetail` 改用 Scene 身份/生命周期（`_selected_scene_id`, `_selected_scene_lifetime`）、选中实体集、组件类型签名及 `NeedsRebuild` 触发重建；无关实体流送引发的全局 `_structure_revision` 不再触发稳定选中实体的 UI 全量重建，同时保留 `_is_current` / `_rebuild_guard` 与 `EditRevision` `Refresh()`。
   - `ComponentEditorContext::IsCurrent()` / `ResolveComponent<T>()` 与 `CompositeBuilder::Params::_resolve_instance` 改为按实体句柄与有效性动态重查组件地址，清除了 15 个 ComponentEditor 和 Reflected 属性回调对裸组件指针及 `UI::Button*` 的悬垂捕获。
2. **Scene Streaming 窗口 (`SceneStreamingWindow`)**：
   - 按 group root `Guid` 复用行，仅在组集合/顺序变化时增删行，状态/需求数/按钮显隐与文本仅在变化时增量更新；隐藏态跳过快照与 `GetAssetDiagnostics(false)` 全库查询，可见时按驻留变化或 2s 节流查询。
3. **Scene Settings 与批量 bounds (`Scene`, `SceneStreamingSystem`, `EntitySerializer`, `SceneStreamingAuthoring`, `SceneSettingsWindow`)**：
   - `Scene` 新增 `_streaming_structure_revision` 与 `NonStreamingStructureRevision()`，隔离纯流送驻留变更与用户结构编辑；`SceneSettingsWindow` 改用 `NonStreamingStructureRevision()` 并订阅 `AssetSystem::AddAssetReloadedListener`，移除由 `Selection::Revision()` 和重复 `Commit()` 导致的冗余 `DescribeRoots` 全场景捕获/重烘焙；隐藏时跳过轮询。
   - `SceneStreamingSystem::BakeGroupBounds` 新增批量 `BakeBoundsOptions`（统一一次建立文档索引与子级表，`BuildSceneDocument`、`SceneStreamingAuthoring::BuildCandidateDocument`/`DescribeRoots`/`BuildBounds` 共享）。实测 60 组基准中批量耗时 `1.2588 ms` vs 逐组循环 `36.9417 ms`。
4. **WorldOutline 节流与可见性暂停 (`WorldOutline`)**：
   - 合并连续 streaming batch（约 `150ms` 节流，`kStreamingRefreshThrottleSeconds = 0.15f`），在流送 settle (`IsSettled()`)、选中同步、搜索或非流送用户编辑时立即追平；面板隐藏时跳过昂贵更新。

### Work Package 2 — `TreeView` 行虚拟化与结构增量更新（IMPLEMENTED / CPU+Debug 验证通过）

可验收结果与实施范围：
1. **`UI::TreeView` 视口行虚拟化与池化 (`TreeView.h/.cpp`, `Icon.h/.cpp`)**：
   - 保留完整 `_visible_items`、64-bit `TreeItemId`、`O(1)` `_visible_item_index` 与全选模型，仅在 `_top_spacer` / `_bottom_spacer` 之间实例化滚动视口及 4 行 overscan 内的 `TreeViewRow`，折叠离屏行入 `_row_pool` 复用并避开正在 inline-edit 的行；支持 `RealizeRowForItem` 与立即模式 `ScrollItemIntoView(item, true)`。
2. **移除硬编码遍历上限与结构增量 (`Scene.h/.cpp`, `WorldOutline.cpp`)**：
   - 移除 `WorldOutline` `GetRootItems`/`GetChildren`/`RebuildSearchMatches`/`BuildUI` 的 `1000u`/`10000u` 截断上限，保留基于访问集合及 `EntityNum() + 1` 的防循环保护。
   - `Scene` 新增 `SceneStructureDelta` 与 `QueryStructureDelta(from_rev, out_delta)`，在 `BeginEntityMutation`/`EndEntityMutation`/`TouchStructure` 边界记录增删及 reparent 实体；`WorldOutline` 通过 `TreeView::ApplyIncrementalUpdate` 更新受影响分支或仅在纯编辑时调用 `RefreshVisibleRowPresentations()`。
3. **本轮后台验证证据 (`F:/AiluEngine/TestArtifacts/EditorStreamingUiOpt_20261209_01/`)**：
   - `cmake --build --preset build-debug`：`Engine`、`Editor`、`Player`、`AiluBuild` 与全部 8 个相关测试可执行文件编译链接通过（中途清理已达 4096 MB 上限的失效 `Engine_d.ilk` 后完成）。
   - `EditorStreamingUiSmoke`（`PASS checks=2205`）：`TreeView` 在 50 与 1002 实体（含层级与第 1001/1002 实体）下实化行数均为 `17`（`created1002=0`，`reusedBottom=35`，`lastSyncMs=0.4635 ms`），合并增量批次后无漏行/重复行，`ScrollItemIntoView` / `RealizeRowForItem` / `ExpandParents` / 多选 / 搜索与 `BakeGroupBounds` 批量对比均通过；Inspector 600 实体扩容重分配后动态重查与删实体/删组件/切场景失效均通过。
   - `EditorSceneStreamingSmoke`（`PASS checks=36`）、`SceneStreamingSmoke`（`PASS checks=352`）、`SceneStreamingAutomationSmoke`（`PASS checks=74`）、`BuildAssetGraphSmoke`（`PASS`）、`EditorProgressSmoke`（`PASS`）、`InspectorMultiEditSmoke`（`PASS`，25 组件 / 198 项检查）、`UISliderHoverSmoke` 见同目录日志。
   - **未覆盖边界**：未启动前台 Editor/Player，未执行真实视口帧率采样、GPU 捕获、热操作原生鼠标拖拽/点击回归及完整 M8 验收矩阵；因此不宣布完整 M8 已验收，亦不以 CPU 指标宣称实际 Editor 帧率已验证。
