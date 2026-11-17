# M4 · Widget Editor 游戏化预览、E2E、打包验证与性能基线

> Prerequisite：**M3 Gate = PASSED**。  
> Gate：开发者可通过 Widget Editor 做出、修改、保存一套完整游戏 HUD，并在独立 Player 中复现，自动化有可靠证据。

## Purpose

对 M1–M3 的运行时能力做制作流程收尾和工程化验收，确保 Game UI 不只是能写 C++ 跑起来，而是可在引擎内作为正式资产制作、调试、验证、交付。

## Scope

- Widget Editor 中的屏幕尺寸预设、布局检查和可控模拟数据预览。
- GameView 的 Play Mode HUD 调试能力、资产缺失/失效诊断。
- 稳定可复验的完整 HUD 游戏 fixture：生命值、弹药、技能状态、PauseMenu。
- Editor Play 和独立 Player 自动化、场景/脚本重载稳定性、UI 性能数据。
- 简明用户工作流和验收记录。

## Non-goals

不重构 Dock 界面、不开发完整 UI Visual Scripting、不实现 Localization/世界空间 UI/主题资产编辑器；不在没有回归数据前大幅优化 DrawCall 或新增层级 RT Cache。

## Architecture Constraints

1. 在已有 `WidgetEditor`、`AssetEditor`、`RenderView` 机制上扩展，不引入第二套 UI Designer。
2. 设计器 Preview 的模拟值不得写回 WidgetAsset 成为默认运行时值；Asset 的真实保存只包含作者显式编辑的配置。
3. Play/Preview 状态变化必须清理 Preview Widget、Popup、UI 回调和 RenderTexture；与当前 Undo/Redo、Reload 流程不冲突。
4. 自动化使用固定 fixture、固定输入序列、日志/截图/状态断言；测试不修改期望值“适配”错误结果。
5. 性能指标提供机器、配置、分辨率、录制方式和基线，避免把 Debug 的绝对数据推广为 Release 结论。

## Baseline

- `WidgetEditor` 已有 Canvas 拖拽、Palette、Hierarchy、属性编辑、Preview、Save、Undo/Redo。
- `UIRenderer::UIRenderStats` 已提供 Update/Cache/DrawCall/顶点/上传/构建时间等统计；`EWidgetUpdateMode` 已支持按需更新。
- `Test/UIWidgetPreviewRegression.py`、`Test/UIAnimationSmoke.cpp`、`Test/UISliderHoverSmoke.cpp` 已有局部回归。
- `Doc/architecture/e2e-game-acceptance.md` 中的游戏 fixture 主要验收 Sprite HUD，不能证明实际 Widget HUD Pipeline。

## Target Outcome

仅凭 Editor 制作、保存 `MainHUD.alasset` 和 `PauseMenu.alasset`，无需改 C++ 布局代码即可运行一个可交互 HUD 场景；重开工程、GameView 修改大小、打包运行均可复现，保留完整日志/图片/性能基线。

## Relevant Files

- `Editor/Src/Editors/Widget/WidgetEditor.cpp`、`Editor/Inc/Editors/Widget/WidgetEditor.h`
- `Editor/Src/Widgets/RenderView.cpp`
- `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`
- `Engine/Inc/Assets/WidgetAsset.h`、`Engine/Src/Assets/AssetHandlers.cpp`
- `Engine/Src/Framework/Common/ResourceMgr.cpp`
- `Test/UIWidgetPreviewRegression.py`、`Test/UIAnimationSmoke.cpp`、`Test/UISliderHoverSmoke.cpp`
- `Test/BuildAssetGraphSmoke.cpp`、`Test/CookPipelineSmoke.cpp`、`Test/PlayerBootstrapSmoke.cpp`
- `Doc/architecture/e2e-game-acceptance.md`

## Milestones

本文件是整体 ExecPlan 的 M4；内部按 M4.A 制作工具补齐、M4.B 完整 fixture、M4.C 稳定性、M4.D 性能与文档执行。

## Implementation Details

### M4.A · Widget Editor 最小增强

- 预设 Viewport：1920×1080、1280×720、1600×900、3440×1440、800×600；可快速切换 DPI/Scale（如 UI 系统有 DPI 参数），必须复用 M3 的 UIScaler 真实算法。
- 提供准确的运行时画面预览：设计器仍使用原有 Preview RT，不强制真实游戏 Scene，但可让相同 Widget 在切换尺寸后复验位置与 HitTest。
- 提供 Mock Data（例如 health=35/100、ammo=24、skill_ready=false）的预览入口，可由简易调试 Controller 驱动；无需第一阶段构建通用可视化 Binding Editor。
- 引入缺少纹理/非法 WidgetAsset 引用/重复元素 GUID/无效布局尺寸的明确诊断，并在 Save/Build 时提供可定位元素路径。
- Save/Reopen/Undo/Redo/Design↔Preview 切换后，资源、位置、颜色、进度显示保持正确，且不额外注册孤儿 Widget。

### M4.B · 游戏 HUD 端到端 fixture

固定一套小型可玩 Game Scene（优先复用已有 Mario/Space Shooter 场景，避免新建大量 Gameplay 系统）：

- `MainHUD.alasset`：Health Text + ProgressBar、Ammo Text、技能图标、Pause 按钮。
- `PauseMenu.alasset`：Resume、Exit 按钮，真正屏蔽 Gameplay Input，支持键盘/手柄导航。
- C++/Lua Controller：角色受伤时血量变化；射击时弹药数变化；通过 UI 按钮或输入动作打开/关闭菜单。
- 完整路径：Asset Authoring → Save → Close/Reopen → Editor Play Mode → Scene Reload → Build/Cook/Package → Player Launch。
- 至少一次独立 Player 从打包目录运行，确保不回退加载项目源码或编辑器图像；资产遗漏应使 fixture 明确 FAIL。

### M4.C · 稳定性与异常路径

- 对 Widget 创建/销毁、PauseMenu 打开/关闭、场景重复进入退出运行至少可重复的压力循环（如各 500/1000 次，按现有测试框架运行），检查剩余 Widget/订阅数、内存/RT 持有不会单调增长。
- 角色或 HUD 销毁、Lua 重载、缺贴图/字体、窗口缩放、GameView 切换可触发诊断而不崩溃。
- 检查 Script/Asset/Widget Reload 后旧句柄失效、新句柄可用；回调内销毁 Widget、Popup 关闭顺序不丢输入焦点。
- 保留 `UIAnimationSmoke`、`UISliderHoverSmoke`、`UIWidgetPreviewRegression` 和已有 Player / BuildGraph / Dock 回归。

### M4.D · UI 性能测量与工作流文档

- 在固定机器和项目上采集至少两类场景：静态 HUD（按需更新）和动态 HUD（每帧部分数值变化）。
- 记录 UI CPU Prepare/Record/布局、GPU Submit/绘制、Draw Calls、UI Nodes、上传 bytes、Cache Hit/Miss、Frame Time 与 Resident RT Bytes。
- 与 M1/M2/M3 的可复现基线对比，不预先定义没有依据的绝对时间阈值；若明显回归，结合采样证据找真正瓶颈，不先默认每 Widget 新增一张持久 RT。
- 提供简短的 Game HUD 使用说明：如何创建 WidgetAsset、挂到 Scene/GameUIService、查找元素、更新数据、挂事件、处理 Scene unload、打包及排查缺依赖。

## Acceptance Criteria（必须全部 PASS）

- [ ] 作者在 Widget Editor 内完成 HUD/菜单设计、保存、重新加载，Preview 在多分辨率下正确，不需重新手工编写控件布局代码。
- [ ] Mock Data 不污染资产运行时默认数据；Design/Preview/Undo/Redo/Reload 过程无资源或事件残留。
- [ ] 真实 Gameplay 能驱动 HUD 文本与进度条；输入切换菜单后角色行动行为正确；鼠标键盘以及可用手柄路线验收。
- [ ] GameView / Standalone Player 视觉对照和打包资产闭包 PASS；从隔离打包目录启动仍完整显示。
- [ ] 压力/Reload/缺资源场景完成，持续监测无明显泄漏或累积注册；所有失败有明确复现与日志。
- [ ] 性能数据可复现，有环境说明、基线、采样结果及是否需要优化的结论；没有“估计”值冒充实测值。
- [ ] 最终用户工作流/全部 Gate 记录更新；本 ExecPlan 全部 Milestone = PASSED。

## Current Milestone

M4；M3 prerequisite 已满足。M4.A 实现已落地、验收 `USER_SKIPPED`；当前推进 M4.B fixture。按用户要求，本次助手运行中的交互验收及无法执行的验收统一记为 `USER_SKIPPED`，由用户之后集中完成；不得记为 PASS。

## Progress

- [ ] M4.A Editor Preview（实现已落地；验收 `USER_SKIPPED`，由用户集中完成）
- [ ] M4.B 真实游戏 fixture（进行中：Build Window 已提供动态 WidgetAsset `additionalAssets` 登记；Cook/Player 验收按用户要求稍后集中执行）
- [ ] M4.C 稳定性（Delegate/EventView 已改为实例拥有与弱引用失效语义；压力/Reload 验收由用户之后集中执行）
- [ ] M4.D 性能与使用说明

## Decision Log

优先扩展现有 Widget Editor，并按真实游戏场景决定 UI 能力必要程度；不因为“正式可用”就强行实现全部大引擎功能。

## Surprises & Discoveries

现有 UIRenderer 提供详细性能计数，能避免重复搭建完整 Profiler。已有 E2E 游戏样例可以复用玩法，但其 Sprite HUD 必须替换/新增 Retained Widget HUD 验收。

## Validation

固定构建 preset 和独立 Player 包 + 可重放输入 + 截图/日志 + 性能结果；输出到 `TestArtifacts/GameUI/M4/` 或等价位置，并记录最终 SHA 和环境。

M4.A 当前实现：Mock HUD 只修改 `WidgetAsset::CreateInstance()` 创建的 Preview Widget；约定元素名为 `HealthText`（Text）、
`AmmoText`（Text）和 `HealthBar`（ProgressBar）。多分辨率预览使用 `GameUIService::ComputeViewportTransform` 的默认 `kExpand` 变换。
交互、保存/重载与运行时资产不变性验收按用户要求标记 `USER_SKIPPED`，由用户之后集中完成，不代表 PASS。

非交互验收记录（2026-11-17）：完整 `cmake --build --preset build-debug` EXIT=0，只有既有 `SurfelGI.cpp(1757,29)` C4834 warning。`BuildAssetGraphSmoke`、`CookPipelineSmoke`、`PlayerBootstrapSmoke`、`GameUIRuntimeSmoke`、`GameUIInputScalingSmoke`、`UISliderHoverSmoke`、`UIAnimationSmoke` CPU/隐藏窗口路径、`ScriptSmoke`、`ScriptRegression`（13/13）和 `BuildCliSmoke` 均 PASS。

`PackageBuilderSmoke` 的初次 `0xC0000005` 根因已定位：smoke 进程没有初始化 `LogMgr`，manifest reader 在 JSON 读入后调用 `LOG_INFO`，日志宏通过 `LogMgr::Get()` 解引用空的全局指针。给 smoke 补上 `LogMgr::Init/Shutdown` 后全流程 PASS，包括 manifest verify、缓存命中、可选 Recipe、缺失字体诊断及失败回滚。保留通过证据：`F:\AiluEngine\TestArtifacts\GameUI\M4\acceptance\PackageBuilderLogInitFinal\`；首次失败证据：`...\PackageBuilderReporter\`。

Editor 交互、手动保存/重载及 Cooked Player 启动/渲染/输入验收按用户要求 `USER_SKIPPED`，留待用户统一验收。PackageBuilderSmoke PASS 只证明 CPU package staging 与 manifest verify，不代表 Cooked Player 实际启动通过。

## Known Follow-ups

UI Animation Asset、Localization、World Space、完整 Theme Editor、移动端 Safe Area、更多高级 Widget；所有后续问题先以实际游戏应用需求排序。

## Outcomes

已完成的实现部分：Widget Editor Mock HUD、多分辨率 Preview 与 Save 诊断；World Outline Scene HUD 选择和 Undo；Build Window `additionalAssets` 管理；实例拥有的 GameUI Delegate/EventView 生命周期；[Game HUD 工作流说明](../../../game-ui-workflow.md)。

待补：完整演示资产/Controller、Cooked Player 包、性能报告和用户集中验收结果。未完成 Gate 继续保持未通过。

## Resume Protocol

仅在 M3 = PASSED 后开始；执行前读 README、progress、本文件；每次将工作证据、未通过用例和下一条行动写入 `progress.md`，直至完整项目验收。
