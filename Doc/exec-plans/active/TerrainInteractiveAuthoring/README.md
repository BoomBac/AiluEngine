# Terrain Interactive Authoring — 地形交互编辑体验重构

> Baseline：`AiluEngine_Source(2).zip`，2026-12-10 上传版本。此文档供实现 Agent 执行，不代表代码已修改或运行验收。
> 任务规模：跨 Editor 输入/UI、Terrain Authoring、资产事务/Recipe、Renderer Preview，拆为 5 个可独立验收的 Milestone。每次只加载本文件、`progress.md` 与当前 Milestone。

## Purpose

让 AiluEngine 的人工地形编辑具备现代 Terrain/Landscape 工具的基本手感：选中地形即可进入编辑；落笔即时反馈；长按持续、快速移动不断笔；工具快速切换；所见画刷覆盖范围与实际修改一致；笔触结束无明显停顿；Undo/Redo 可预期。保留 AI Native 的区域操作、规则、保护 Mask、Recipe、确定性重放、资产发布和诊断能力。参考 Unity Terrain / UE Landscape 的工作流，而非复刻全部功能。

## Scope

- SceneView 输入与锁定目标，CPU heightfield hit、连续采样、鼠标捕获、生命周期。
- 人工 Brush profile / Stroke record、Sculpt/Smooth/Flatten/Paint 的可重复语义，兼容现有 Region/Operation。
- 每帧成本与内存预算、持久工作数据、预览合并与资源生命周期、Undo/Recipe 限额。
- 地形编辑模式、Sculpt/Paint/Generate/Settings 面板、地表 Overlay、工具快捷操作、现有材质层配置。
- HTML 面板参考：`editor-panel.html`（独立运行；演示画刷交互、工具状态与面板，不是实际引擎渲染）。

## Non-goals

不新增 GPU 画刷、侵蚀模拟、Landscape 多编辑层、超大世界流式地形、Alpha 图像导入、跨平台触控/压感、植被绘制、通用插件式工具框架。不修改核心 RHI、RenderGraph、跨帧调度机制，不改变现有四层 RGBA8 权重约束。不为本任务做全局资源系统重构，不扩展 Agent 的全部 API。已有 Stamp / Noise / Spline / Mask 区域能力保留，复杂视口放置列为后续；HTML 中不提供未承诺的生产功能。

## Architecture Constraints

1. **同一地形真值**：`TerrainAsset` 发布不可变 snapshot；owner-thread 私有 Working Data；Renderer/Physics 只消费已有发布/预览协议。人工与 Agent 共用算法内核与资产事务，绝不维护独立 TerrainData 或绕过 AssetSystem 修改 live snapshot。
2. **输入、采样、算法、事务、显示分离**：SceneView 提供输入/相机/hit；TerrainEditMode（优先复用并瘦身 `TerrainAssetEditor`，只有必要时抽小对象）持有状态；小型 `TerrainStrokeSampler` 负责有序采样；TerrainAuthoring 实施修改；TerrainEditSession 负责合法性、Dirty、Undo、发布；TerrainRenderer 仅接收不可变 patch。不要每个工具一个虚基类，不引入新的调度线程。
3. **保护边界**：资产 GUID、场景/实体 identity、snapshot/edit revision、generation、preview sequence、pin、共享资产提示、只读/Play/保护 Mask、translation-only transform 限制均保持。预览不得发布资产或重建碰撞。操作中外部 revision 变化必须拒绝陈旧提交。
4. **旧算法与资产兼容**：`TerrainRegionCoverage` 的外部 falloff 和 `TerrainOperation` V1 语义不动。新 Brush record 具有独立算法版本；旧 Recipe v1/v2、sidecar、payload 正常加载/重放；新记录显式版本化。不得悄悄把 brush 展平为语义不同的 legacy op，不能导出时给出明确错误。避免破坏 Agent 已有 11 种操作。
5. **交互失败策略**：计算预算用于限流；硬安全边界预检；合法前缀可显式提交而不整笔抹掉；revision/保护/真正事务失败则回滚。不得静默丢采样、清全局 Undo、静默丢 Recipe、假报 render/physics ready。
6. **生命周期**：沿用 RenderGraph/现有 preview mailbox；每帧最多一次合并更新（release flush 同一帧），正确终止 generation；GPU 资源不能在仍被上一帧使用时就地写入；不使用 GPU 同步 readback 验证笔触。
7. **代码规范**：C++ 类型/函数 PascalCase，局部变量 snake_case，成员 `_snake_case`，静态 `s_`，常量 `kCamelCase`；160 列。使用原有 UI widgets、AssetEditorRegistry、EditorCommandManager、Automation 测试设施；删除被替换的字段与路径，不保留双份实现。

## Baseline

源码静态核验（路径相对 `AiluEngine/`，行号仅基于上传快照，实际工作树以符号为准）。

| ID | 现状 / 证据 | 后果 |
|---|---|---|
| B01 | `RenderView.cpp:633–875`：`TerrainBrushHit` CPU raycast 后 `RequestTerrainBrushSample` 仍 `GetPickID`；单 Pending，合并 move 后 `BreakStrokePath`，mouse up 等回读；120 帧 timeout | 延迟、断笔、点击不稳定 |
| B02 | `TerrainAssetEditor.cpp:923–1023`：半径 × 0.25 spacing，静止 early return，Dab 独立 Operation、4096 上限 | 长按无效；速度/采样密度影响手感 |
| B03 | `TerrainAuthoring.cpp:627–664`：Region core 内恒为 1，falloff 外延；`RenderView.cpp:861–865` 绘制水平 radius 圆 | 平顶、显示范围不一致、斜坡穿插 |
| B04 | `TerrainAssetEditor.cpp:193–431`：Operation 下拉；工具变化 `SetBrushEnabled(false)`；Region 参数与 brush 混用；材质和历史均在主面板 | 认知成本与反复进入模式 |
| B05 | `TerrainEditSession.cpp:769–839,920–1104,1197–1321`：Begin 复制 working，遍历历史 ID，commit hash + baked copy，成功后清 working；batch near-limit candidate copy | 笔触固定成本、历史越长越慢 |
| B06 | `TerrainAuthoring.cpp:746–766`：source bytes > working budget / 4 拒绝；`TerrainEditSession.cpp:943–1051`：4096 dab、32 MiB 记录估计、64 MiB undo；`TerrainAssetEditor.cpp:446–485` 吞掉 batch 错误并 Cancel | 普通笔触可预算失败且缺少原因 |
| B07 | `TerrainRenderer.cpp:364–439,449–697`：mailbox 序列/terminal、首次 preview 拷贝基础纹理和 CPU heights/LOD；Promote 已存在 | 应复用而非另造协议；首笔成本需测量 |
| B08 | `TerrainAssetEditor.cpp:311–328,1023–1079`：纹理更换和添加 Layer 调用 ResetBase；`TerrainContentHash` (676+) 包含 Layer 配置 | 非破坏性材质设置需有序 metadata 记录，不可直接改 base |
| B09 | `TerrainAssetEditor.cpp:29,712–713,801`：8 个名称直接索引 11 种 Operation | Agent 新操作的历史 UI 越界 |
| B10 | `TerrainAuthoring.cpp:2060–2245`：sidecar ATRCPV2、records JSON 32 MiB/16384 records/100 万 ops，按 4096 bytes/op 估计；Automation service 部分读 `_operations`、导出 V1 | 仅取消 UI cap 不足，须统一版本/计量和消费者 |

本包不含完整构建工程与运行时资产；上述是代码证据，不是 Tracy/PIX 测量结论。所有性能阈值为建议验收目标，M1 先锁定测试机、测试场景与基线。

## Target Outcome

在 1025²（权重 1024²）及 2049²（权重 2048²）的场景中，常用 4–64m 直径画刷能持续编辑。固定位置长按、快速拖动、跨出视口、取消和切换工具有明确行为。Sculpt、Smooth、Flatten、Paint 一笔一 Undo；超大笔触显式安全截断；已有 Agent 流程继续可用；编辑后保存/重载/重放不改变 baked hash。正常负载下输入 CPU 当帧生效，预览目标 1–2 渲染帧内可见；常规画刷 CPU p95 < 2ms/frame（在 M1 固定场景上测；不得通过跳过输入达标）。

## Relevant Files

| 模块 | 文件 |
|---|---|
| SceneView | `Editor/Inc/Widgets/RenderView.h`, `Editor/Src/Widgets/RenderView.cpp`, `Editor/Src/Render/PickPass.cpp`（只保留普通 Picking） |
| 工具与入口 | `Editor/Inc/Editors/TerrainAssetEditor.h`, `Editor/Src/Editors/TerrainAssetEditor.cpp`, `Editor/Src/Inspector/ComponentEditors/TerrainComponentEditor.cpp`, `Editor/Src/Widgets/EditorLayer.cpp` |
| 会话/Undo | `Editor/Inc/Terrain/TerrainEditSession.h`, `Editor/Src/Terrain/TerrainEditSession.cpp`, `Editor/Inc/Automation/AutomationCommand.h` 及对应实现 |
| 算法/数据 | `Engine/Inc/Terrain/TerrainAuthoring.h`, `Engine/Src/Terrain/TerrainAuthoring.cpp`, `Engine/Inc/Terrain/TerrainAsset.h`, `Engine/Src/Terrain/TerrainAsset.cpp`, `Engine/Inc/Terrain/TerrainQuery.h` 及实现 |
| 存档 | `Engine/Src/Assets/TerrainAssetHandler.cpp`, `Engine/Inc/Assets/TerrainAssetDocument.h`；若 schema 变更使用既有生成流程 |
| 渲染 | `Engine/Inc/Render/Terrain/TerrainRenderer.h`, `Engine/Src/Render/Terrain/TerrainRenderer.cpp`, `Engine/Res/Shaders/hlsl/terrain_native.hlsl`；现有 Gizmo / editor overlay pass |
| Agent/测试 | `Editor/Src/Automation/AutomationTerrainService.cpp`, `AutomationTerrainAnalysis.cpp`, `AutomationTerrainCreation.cpp`, `Editor/Inc/Automation/EditorTestHarness.h`, `Editor/Inc/Automation/EditorPickingAcceptance.h` |

## Milestones

| Milestone | 内容 | Gate |
|---|---|---|
| M1 [输入路径](m1-input-and-target.md) | 锁定目标、移除 brush GPU picking、可靠输入与基线测量 | 旧算法下无异步断笔/错误提交，普通选择不回归 |
| M2 [Brush 语义与 Recipe](m2-brush-and-replay.md) | 时间/空间采样、profile、紧凑可重放记录、四个工具 | 帧率一致、重放/存档/保护通过 |
| M3 [会话、预算、Preview](m3-session-budget-preview.md) | 工作内存复用、节流、原子 Undo、preview mailbox 与可观测性 | 连续 100 笔、预算恢复、无阻塞 readback、性能报告 |
| M4 [编辑模式与面板](m4-edit-mode-panel-overlay.md) | 信息架构、快捷键、贴地 Overlay、模式生命周期 | 完成人工工作流实测，与 HTML 参考行为一致 |
| M5 [材质配置与收尾](m5-layer-config-and-regression.md) | LayerConfig 事务、添加层策略、完整回归 | 编辑/历史/保存重载/Agent 通过，记录已知限制 |

阶段顺序固定；M1 保留旧画刷算法用于隔离输入问题；M2 之后新增画刷语义；M3 才调整资源复用，M4 不重复底层架构，M5 处理 metadata。任何 Milestone 未通过，不进入下一阶段。每阶段允许一次主要构建 + 必要修复重测，避免每个小改动全量编译。

## Current Milestone

M5 — User-authorized continuation in progress; M1–M4 acceptance gates remain open and are recorded in `progress.md`. Starting M5 does not reclassify predecessor gates as passed.

## Progress

初始源码静态分析、方案、验收计划与 HTML 原型完成；M5 正在实现 LayerConfig 事务及回归，后续状态按 `progress.md` 记录。

## Decision Log

- D01：选择 CPU 命中锁定地形，编辑模式允许穿过普通 Mesh（UI 明示；若已有便宜 CPU 遮挡查询可接入，禁止为此增加 GPU 等待）。
- D02：Brush 记录与 Region operation 分离，旧算法和资产可读；新增混合 Recipe schema 而非偷偷修改老 op。
- D03：不把不可变资产发布改为原地写；保留每笔一次发布与 Undo。优化只移除不必要的工作副本/预览重建，必要时承认一次 baked copy/hash。
- D04：有限首版工具，所有高级参数收敛到 Generate/Settings；Layer 增删不假装为普通纹理配置变更。
- D05：默认参数/快捷键/预算目标为本设计决策，实测修正记录在 progress；不代表用户已经确认所有数值。

## Surprises & Discoveries

Recipe 预算与 sidecar 格式是独立于 Undo 的持久化限制；Layer metadata 参与内容哈希；RGBA8 小强度混合可能因逐 Dab 量化停滞；Preview promotion 已可复用，不能重复造轮子。跨帧 renderer 读取安全和共享资产编辑仍必须维持。

## Validation

每阶段记录构建命令、版本/commit、场景、CPU/GPU/分辨率、FPS cap、Tracy/PIX trace（若可用）、测试结果与失败原因。每项 PASS/FAIL/NOT RUN；无环境时明确 BLOCKED，不用编译成功代替运行验收。最终统一回归旧 Recipe v1/v2、新 schema、Agent、Undo、渲染与物理派生、Play/切换场景、读写权限、共享资产。详细标准见各阶段。

## Known Follow-ups

Alpha/Stamp 在视口中的旋转缩放放置、Noise brush、Spline 可视化、侵蚀、完整 Layer reorder/remove migration、大规模地形 tile/page working storage、增量 hash（若实测必要）、CPU 场景遮挡精确验证。不要提前实现。若旧 V1 平坦导出不能表达混合记录，保持明确诊断，后续按实际 Agent 需求扩展交互 API。

## Outcomes

待 M5 结束填写：手感前后对比、p50/p95/p99、内存及 Recipe 增长、剩余限制、实际变更与回归风险。当前无运行数据。

## Resume Protocol

1. 打开 README 与 progress，找到当前 Milestone；只再打开对应 mX 文件和涉及源码。先确认工作树、最近 commit、未提交变更，不覆盖其他 Agent 工作。
2. 核对前序 Gate 的证据，缺证据就补验收；如果基线漂移，更新 progress 的发现，不擅自扩大范围。
3. 按当前设计实现，按最小测试集验收，记录关键 diff/命令/日志和已知问题；未通过标记 BLOCKED/FAIL，停在当前阶段。
4. Gate 全 PASS 后更新 Current Milestone、Next Step、Decision Log，提交当前阶段可独立审查的 commit（如工作流允许），再读下一阶段文件。不要把 HTML 原型当产品代码搬入引擎。
