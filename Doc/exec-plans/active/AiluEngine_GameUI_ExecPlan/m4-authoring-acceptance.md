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

- [ ] 作者在 Widget Editor 内完成 HUD/菜单设计、保存、重新加载，Preview 在多分辨率下正确，不需重新手工编写控件布局代码。（实现已落地；交互与手动 UI 流程待用户验收，标记 `USER_SKIPPED`）
- [ ] Mock Data 不污染资产运行时默认数据；Design/Preview/Undo/Redo/Reload 过程无资源或事件残留。（已覆盖自动化校验，交互 UI 流程待用户验收）
- [x] 真实 Gameplay 能驱动 HUD 文本与进度条；输入切换菜单后角色行动行为正确；鼠标键盘与模拟手柄 (`GamepadDevice`) 路线自动化验收 PASS（物理外接手柄仍 `NOT RUN`）。
- [x] GameView / Cooked `manifest_v1` 运行时包闭环 PASS：从移除源 `Assets/` 的隔离 Cooked 包加载，Lua 驱动渲染 PNG + `PauseMenu` `additionalAssets` 闭包实测通过。
- [x] 压力/Reload/缺资源场景完成：500 次 create/destroy、blocking open/close、scene enter/exit 零泄漏；`WidgetAsset`/`Texture2D` reload 与回调自毁安全、`Image` 缺失纹理错误日志均实测通过。
- [x] 性能数据可复现：1920×1080 Debug + `kHiddenCompat` 下 Static `kOnDemand` vs Dynamic 每帧对比 CSV/JSON 实测完成，见下节（含“UI pass 极轻、无需每 Widget 常驻 RT”结论）。
- [ ] 最终用户工作流/全部 Gate 记录更新；M4.B/C/D 自动化 Gate 已 PASS，交互 UI 验收待用户最终确认后切换总 Gate。

## Current Milestone

M4；M3 prerequisite 已满足。**M4.B / M4.C / M4.D 代码与非交互自动化验收全部 PASS**；M4.A Editor 交互/视觉 UI 操作及物理手柄实机测试保持 `USER_SKIPPED`，待用户最终确认。

## Progress

- [ ] M4.A Editor Preview（实现已落地；交互 UI 验收 `USER_SKIPPED`，由用户集中完成）
- [x] M4.B 真实游戏 fixture（`MainHUD` / `PauseMenu` / `HUDController.lua` / `BuildProfiles.json` `additionalAssets` + cooked `manifest_v1` 隔离包去源资产运行 PASS）
- [x] M4.C 稳定性（`GameUIDiagnostics`、`WidgetAsset`/`Texture2D` 热重载句柄失效与场景 HUD 重建、`Widget::OnEvent` / `GameUIService` 重入/自毁安全、缺失纹理/字体容错日志、500×3 压力循环零泄漏 PASS）
- [x] M4.D 性能与使用说明（1920×1080 `kOnDemand` vs 每帧采样 CSV/JSON、`Doc/game-ui-workflow.md`、`Doc/architecture/game-ui.md` 更新 PASS）

## Decision Log

优先扩展现有 Widget Editor，并按真实游戏场景决定 UI 能力必要程度；不因为“正式可用”就强行实现全部大引擎功能。

## Surprises & Discoveries

现有 UIRenderer 提供详细性能计数，能避免重复搭建完整 Profiler。已有 E2E 游戏样例可以复用玩法，但其 Sprite HUD 必须替换/新增 Retained Widget HUD 验收。

## Validation

基线 SHA：`ea971ab0b9573a07919e3f49f546c2336af0a1c5`（含 M4 源码、测试与文档改动，2026-11-19）。

1. **构建验证**：`cmake --build --preset build-debug`（Engine、Editor 与全部 12 个 Test 可执行文件）`EXIT=0`。
2. **M4 完整 E2E / Cooked 包 / 压力 / 性能验收**：`GameUIM4AcceptanceSmoke.exe`（输出目录 `F:\AiluEngine\TestArtifacts\GameUI\M4\m4_acceptance_final`）：
   - `--package` 生成 `MainHUD.alasset`（`HealthText`/`HealthBar`/`AmmoText`/`SkillIcon` 与 `Pause`/`Hurt`/`Heal`/`Fire` 按钮）、`PauseMenu.alasset`（`Resume`/`Exit`、`set_blocking(true)`、`on_cancel`）、`HUDController.lua` 与 `Config/BuildProfiles.json`（`"packageFormat":"loose"` + `additionalAssets`），经 `BuildAssetGraph` + `PackageBuilder` 构建 `manifest_v1` 包；对比验证未登记 `PauseMenu` 时闭包将其排除、登记后包含 `PauseMenu.alasset`、已 cook 的 `HUDBox.alasset.artifact`（无源 `HUDBox.png`）及 `HUDController.lua`。
   - `--verify` 在删除源码 `Assets/` 后仅从只读 `PackageOut` 启动 `Application`（`PackageType::kPackagedPlayer`）：Lua `HUDController.lua` 响应点击更新 HUD 至 `60 / 100`、`41 / 120`、血条 `0.60`，PNG 捕获 `capture\session_1\cooked_hud_1280x720_0000.png`（视觉核验通过：红色 `SkillIcon`、进度条、文本与聚焦态 `Fire` 按钮清晰可读）；验证嵌套 Popup 焦点保存/恢复、`ESC` 取消，缺失纹理 `Image` 记录 `LOG_ERROR` 无崩溃，以及 1920×1080 ↔ 1280×720 ↔ 800×600 ↔ 3440×1440 分辨率矩阵；完成 500× 创建/销毁、500× blocking 开关、500× 场景进出压力循环，结束后 `GameUIDiagnostics` 活跃计数与 `ScriptSystem::ActiveSubscriptionCount()`、`UIManager::PopupCount()` 全归零，退出码 `0`。
   - **性能基线**（Debug、`kHiddenCompat`、`1920x1080`、60 帧预热 + 180 帧采样，`perf\gameui_m4_perf.json` & `.csv`）：
     - Static (`kOnDemand`)：`mean_frame_ms = 13.2662`，`p95_frame_ms = 16.5607`，`mean_paint_build_ms = 0.0000`，`mean_gpu_upload_ms = 0.0003`，`mean_submit_ms = 0.1079`，`mean_draw_calls = 11.0`，`mean_uploaded_bytes = 0.0`，`mean_update_skipped = 1.0000`，`resident_rt_bytes = 0`。
     - Dynamic（每帧更新 HUD 数值）：`mean_frame_ms = 13.9166`，`p95_frame_ms = 16.3409`，`mean_paint_build_ms = 0.0694`，`mean_gpu_upload_ms = 0.0033`，`mean_submit_ms = 0.1122`，`mean_draw_calls = 11.0`，`mean_uploaded_bytes = 15166.0`，`mean_update_executed = 1.0000`，`resident_rt_bytes = 0`。
     - **性能结论**：静态 HUD 每帧跳过布局与顶点重建（`0.0000 ms` build / `0 B` 上传），动态每帧刷新 11 个 draw call 仅占 `0.0694 ms` build + `0.0033 ms` upload，常驻 UI RenderTarget 为 `0 B`；UI 子系统本身不是瓶颈，**无需引入每 Widget 常驻 RT 或额外批处理优化**。
3. **Runtime / Scaling / 完整回归（全部 `EXIT=0`）**：
   - `GameUIRuntimeSmoke.exe`（`runtime_smoke_final`）：PASS（含 `GameUIDiagnostics`、回调自毁安全、`WidgetAsset` 热重载与 Scene HUD 自动重建）。
   - `GameUIInputScalingSmoke.exe`（`scaling_smoke_final`）：PASS（4 缩放模式、DPI 1.0/1.5/2.0、Editor GameView 子矩形/穿透、Blocking 屏蔽、键盘与模拟手柄导航）。
   - `BuildAssetGraphSmoke`、`CookPipelineSmoke`、`PackageBuilderSmoke`、`PlayerBootstrapSmoke`、`BuildCliSmoke`、`ScriptSmoke`、`ScriptRegression`（13/13）、`UISliderHoverSmoke`、`UIAnimationSmoke --runtime`（`regression_final`）：全部 `EXIT=0`。
4. **遗留待用户手动/交互确认项（`USER_SKIPPED`）**：
   - Widget Editor 交互操作（Mock HUD 开关切换、Undo/Redo、手动保存与重载资产对比）、Build Window 界面内交互编辑 `additionalAssets`、以及物理连接手柄硬件测试保持 `USER_SKIPPED`（此前 CUA 管道返回 `failed to connect native pipe`），留待用户桌面实机最终抽检。

历史前序记录（2026-11-17）：

M4.A 当前实现：Mock HUD 只修改 `WidgetAsset::CreateInstance()` 创建的 Preview Widget；约定元素名为 `HealthText`（Text）、
`AmmoText`（Text）和 `HealthBar`（ProgressBar）。多分辨率预览使用 `GameUIService::ComputeViewportTransform` 的默认 `kExpand` 变换。
交互、保存/重载与运行时资产不变性验收按用户要求标记 `USER_SKIPPED`，由用户之后集中完成，不代表 PASS。

非交互验收记录（2026-11-17）：完整 `cmake --build --preset build-debug` EXIT=0，只有既有 `SurfelGI.cpp(1757,29)` C4834 warning。`BuildAssetGraphSmoke`、`CookPipelineSmoke`、`PlayerBootstrapSmoke`、`GameUIRuntimeSmoke`、`GameUIInputScalingSmoke`、`UISliderHoverSmoke`、`UIAnimationSmoke` CPU/隐藏窗口路径、`ScriptSmoke`、`ScriptRegression`（13/13）和 `BuildCliSmoke` 均 PASS。

`PackageBuilderSmoke` 的初次 `0xC0000005` 根因已定位：smoke 进程没有初始化 `LogMgr`，manifest reader 在 JSON 读入后调用 `LOG_INFO`，日志宏通过 `LogMgr::Get()` 解引用空的全局指针。给 smoke 补上 `LogMgr::Init/Shutdown` 后全流程 PASS，包括 manifest verify、缓存命中、可选 Recipe、缺失字体诊断及失败回滚。保留通过证据：`F:\AiluEngine\TestArtifacts\GameUI\M4\acceptance\PackageBuilderLogInitFinal\`；首次失败证据：`...\PackageBuilderReporter\`。

Editor 交互、手动保存/重载及 Cooked Player 启动/渲染/输入验收按用户要求 `USER_SKIPPED`，留待用户统一验收。PackageBuilderSmoke PASS 只证明 CPU package staging 与 manifest verify，不代表 Cooked Player 实际启动通过。

## Known Follow-ups

UI Animation Asset、Localization、World Space、完整 Theme Editor、移动端 Safe Area、更多高级 Widget；所有后续问题先以实际游戏应用需求排序。

## Outcomes

已完成实现与自动化验证：Widget Editor Mock HUD、多分辨率 Preview 与 Save 诊断；World Outline Scene HUD 选择和 Undo；Build Window `additionalAssets` 管理；实例拥有的 GameUI Delegate/EventView 生命周期；`GameUIDiagnostics`；`WidgetAsset`/`Texture2D` 热重载句柄失效与场景 HUD 重建；`Widget::OnEvent` 与 `GameUIService` 重入/自毁安全；`Image`/`TextRenderer` 缺失资源容错日志；[Game HUD 工作流说明](../../../game-ui-workflow.md) 与 [Game UI Runtime 架构](../../../architecture/game-ui.md)；以及 `Test/GameUIM4AcceptanceSmoke.cpp` 完整 Cooked `manifest_v1` + 500×3 压力 + 1920×1080 性能基线。

待确认：M4.A Editor 交互操作与物理外接手柄由用户最终抽检确认后，即可将本 ExecPlan 移入 `Doc/exec-plans/completed/`。

## Resume Protocol

仅在 M3 = PASSED 后开始；执行前读 README、progress、本文件；每次将工作证据、未通过用例和下一条行动写入 `progress.md`，直至完整项目验收。
