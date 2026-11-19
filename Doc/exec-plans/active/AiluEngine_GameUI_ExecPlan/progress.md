# Game HUD & Widget Runtime · Progress

## Current Milestone

**M4 · Authoring + E2E** — `M4.B/C/D PASS (自动化与 Cooked 包 E2E)；M4.A Editor 交互/物理手柄 USER_SKIPPED`。M1、M2、M3 保持 `PASS`。

## Progress

- [x] M1：静态 HUD 运行时、GameView/Player 输出及依赖闭包。
- [x] M2：C++ / Lua 安全控制接口与动态数据。
- [x] M3：UIScaler、Input Routing、Navigation。
- [ ] M4：Widget Editor 体验和 E2E / 性能验收（M4.B fixture/Cooked `manifest_v1`、M4.C Reload/自毁/压力、M4.D 性能基线均已 `PASS`；M4.A Editor 交互 UI 与物理手柄保持 `USER_SKIPPED`）。

### M4.A 检查点

- Widget Editor Designer toolbar 新增 `Mock HUD` 开关。
- Mock 数据仅写入 Preview Widget 的克隆：`HealthText` 显示 `35 / 100`、`AmmoText` 显示 `24`、`HealthBar` 显示 `0.35`；关闭后从工作资产重建预览。
- 资产字段、Undo 栈和保存数据不由该入口直接修改；现阶段仅根据上述精确元素名应用样例数据。
- Widget Editor 增加五种目标分辨率（1920×1080、1280×720、1600×900、3440×1440、800×600）；Preview clone 复用 M3 `ComputeViewportTransform(kExpand)` 计算逻辑尺寸，画布按目标像素缩放，鼠标位置/增量做逆映射。Design 模式保持资产设计尺寸。
- World Outline 增加 `Scene HUD` WidgetAsset 下拉框；选择值通过带 Scene 弱生命周期引用的 Undo command 写入活动 Scene，None 会清除引用；Play、Simulate 与临时 Scene 状态禁用入口。
- Save 前诊断资产设计尺寸、重复元素 GUID、CanvasSlot 的负/非有限尺寸或非有限位置、Image/ProgressBar 的无效/缺失纹理 GUID；问题以树路径写 Output 日志并汇总至状态栏，保存继续。
- 状态：Mock、分辨率预览、Scene HUD authoring 与 Save 诊断已落地；最新 `cmake --build --preset build-debug` EXIT=0。按用户要求，交互、保存/重载及运行时资产不变性验收标记 `USER_SKIPPED`，由用户集中验收；M4.A 不据此记 PASS。
- Build Window 新增动态 WidgetAsset 的 `additionalAssets` 增删入口；选中 profile 后读取现有列表，改动用同目录临时 JSON + `MoveFileExW(REPLACE_EXISTING)` 写回，只替换所选 profile 字段；构建任务运行时拒绝写配置。
- 最新 `cmake --build --preset build-debug` 在 Build Window 改动后 EXIT=0；未运行 smoke、Editor/Player 或 Cook 验收。
- `Delegate::EventView` 已改为 weak state；GameUI Button/Cancel channel 改由每个 Instance 持有，Button bridge 使用 weak capture，dispatch 用临时 strong owner。代码与架构文档已同步。
- `cmake --build --preset build-debug` EXIT=0（Delegate/EventView、GameUI 通道及完整 Editor/Engine targets）；只出现既有 `SurfelGI.cpp(1757,29)` C4834 warning。
- 新增 `Doc/game-ui-workflow.md`，记录 Editor 制作、Scene HUD 绑定、Lua 控制、动态 Widget 打包依赖和生命周期排查。
- 自动化诊断（保留上下文）：`cua.getState()` 在窗口枚举前失败，返回 `failed to connect native pipe` / Win32 `ERROR_FILE_NOT_FOUND`；进程/管道检查未发现 CUA/sky helper 或匹配端点。用户决定不再由助手重试，后续统一自行验收。

### 本次会话检查点

- 基线 SHA：`6f2905034950ce92121eac8787ffa233c5666f38`（未提交工作树）。
- 工作树状态：M1 + M2 + M3 源码、测试与文档改动均就绪；运行测试产生的 `FileAppender_log.txt`、`imgui.ini` 已还原。
- M3 已完成改动：`GameUIService` 4 种 `EGameUIScaleMode`（默认 `kExpand`）与 `ComputeViewportTransform`、`UIRenderer::SubmitBlock` 投影与 scissor 缩放、`Widget` 视口双向坐标变换与 `_is_game_ui` `ContentScale`、Editor `GameView` sub-rect 与激活/焦点汇报、`UILayer` GameUI 输入与穿透路由、阻塞型 `InputContext` 屏蔽及 `InputAction::ResetToNeutral`、`UIElement` Navigation/Focus（`Tab`/`Shift+Tab`/方向键/`Enter`/`Space`/`Esc`、独立 `Focused` 状态、Popup 焦点恢复）、`GamepadDevice` XInput + 模拟测试态、`ScriptUI` M3 扩展与 `Test/GameUIInputScalingSmoke.cpp`。
- 当前 Gate：M1 PASS、M2 PASS、M3 PASS；M4 实现持续进行，所有运行/交互验收留待用户集中执行。

### 非交互验收（2026-11-17）

- `cmake --build --preset build-debug`：EXIT=0；仅有既有 `SurfelGI.cpp(1757,29)` C4834 警告。smoke harness 修改后，`build-debug --target PackageBuilderSmoke` 也通过。
- PASS：`BuildAssetGraphSmoke`（闭包、诊断、确定性报告）、`CookPipelineSmoke`（键、原子缓存、命中/未命中原因）、`PlayerBootstrapSmoke`（只读项目/根与保存保护）、`GameUIRuntimeSmoke`（运行时所有权/隔离/场景/输出，包含过期 EventView）、`GameUIInputScalingSmoke`（分辨率/DPI、GameView 子矩形、屏蔽、键盘及模拟手柄导航）、`UISliderHoverSmoke`、`UIAnimationSmoke` CPU 与隐藏窗口运行路径、`ScriptSmoke`、`ScriptRegression`（13/13）、`BuildCliSmoke`。
- `PackageBuilderSmoke` 初次失败（Win32 `0xC0000005`）的根因已确认并修复：测试进程未初始化 `LogMgr`，而 `PackageManifestReader::Load` 在 manifest JSON 读入后执行 `LOG_INFO`，日志宏经 `LogMgr::Get()` 解引用空的全局日志指针。Smoke 初始化/关闭 `LogMgr` 后全流程 PASS，包含首包构建、manifest 内容/哈希验证、缓存复用、可选 PSO Recipe、缺失运行时字体和失败回滚。通过证据：`F:\AiluEngine\TestArtifacts\GameUI\M4\acceptance\PackageBuilderLogInitFinal\`；失败前序证据仍保留于 `...\PackageBuilderReporter\`。
- Cooked Player 启动、渲染与输入 E2E 未在本轮执行，按用户要求 `USER_SKIPPED`；因此该实际 Player Gate 状态仍待用户集中验收，不能由 PackageBuilderSmoke 代替。
- 编辑器交互、手动保存/重载、Cooked Player 视觉/输入验收继续标记 `USER_SKIPPED`，由用户集中验收；本轮不将其记为通过。

## M1.A · 线程 / 输出合同（实测）

| 设施 | 实际结论 |
|---|---|
| Frame loop | `Application::LogicLoop` 在主线程执行 `UpdateInputAndEvents → UpdateResources → UpdateLayers → UpdateScenes → PrepareRender → RenderFrame → PresentFrame`。 |
| UI 树写入 | `UIManager::Update` 在 `UpdateInputAndEvents`；`GameUIService::Tick` 在 `PrepareRender` 的 `_before_render` 之后；`UIRenderer::Prepare` 在 `RenderPipeline::Render` 开头。三者均为主线程，单帧内按上述顺序执行。 |
| 渲染线程 | `isMultiThreadRender=true` 时 `D3DContext` 的 RenderThread 只承接 GPU command 提交与 `FrameCleanup`；UI 录制与场景 command 录制仍在主线程。 |
| UI 并行录制 | Editor 默认把 `UIRenderer::Record` 投递到 JobSystem，与相机录制并行；该路径**只**在无 Game UI 时启用。存在 Game UI 时改为串行，避免与 GameViewOutput 写入/采样竞争。 |
| 相机输出 | `Renderer::_presentation_texture`（`kDefaultHDR`，display-linear，已完成 tone mapping）= `GetTarget(0)`。 |
| Game 输出 | 新增 `GameViewOutput`（`kDefault` → `R8G8B8A8_SRGB`）。相机渲染后：blit target0 → GameViewOutput，`SetRenderTargetLoadAction(kLoad)`，仅提交 game widgets，使用独立 `GameUI` command buffer。 |
| Editor GameView | 显示 `RenderPipeline::GetGameViewTarget()`；无 game UI 时回退 target0。SceneView 保持 target0，不含 HUD。 |
| Player | `_present_to_window=true`；backbuffer 从 GameViewOutput 播种，再执行既有 UI 合成。Editor Play 与 Player 的颜色/混合语义一致。 |
| 生命周期 | `EngineRuntime` 先 `UIManager::Init`，后 `GameUIService::Init`；Shutdown 时先 `GameUIService::Shutdown`，再 `UIManager::Shutdown`。 |

## M1.B · GameUIService

- `Engine/Inc/UI/GameUI.h` / `Engine/Src/UI/GameUI.cpp`。
- `GameUIHandle {index, generation}`；销毁后旧 handle 不会命中复用槽。
- `EGameUIOwnership {kScene, kPersistent}`；`EGameUILayer {kHud, kScreen, kPopup}`。
- Scene 所有权在创建时绑定 `SceneMgr::ActiveScene()`；Play 模式切场景时释放旧场景实例，Persistent 保留。
- 实例使用 `WidgetAsset::CreateInstance()`，绑定 `GameViewOutput`，设置 `SetGameUI(true)`、`SetParent(nullptr)`（1:1 逻辑像素）。
- `Tick()` 在 `Application::PrepareRender` 中刷新 view context，并按活动场景创建 `SceneAssetDocument._game_ui_asset_guid` 声明的 HUD。
- `ReleaseAll()` 幂等；`GameUIService::Shutdown()` 幂等，且在删除默认主题前仅当 UIManager 仍持有该主题时清空指针。

## M1.C · Editor GameView / Player 输出

- `RenderPipeline::EnsureGameViewOutput()` 按相机输出尺寸创建/复用 sRGB RT；缓存旧尺寸 RT，避免 Editor GameView 的裸纹理指针在 resize 当帧悬空。
- `UIRenderer::RecordWidgets(cmd, widgets)` 按 service 的 layer/order 提交；`UIRenderer::Record` 跳过 `IsGameUI()` 的 widget。
- `Editor/Src/Automation/ViewCaptureService.cpp` 的 `view_kind=game` 捕获 `GetGameViewTarget()`，使自动化验收截图包含 HUD。
- `Editor/Src/Widgets/RenderView.cpp` 的 GameView 改用 `GetGameViewTarget()`。
- 默认主题：Player 没有 Editor 主题，首次创建 game widget 时若 UIManager 无主题则设置 `UITheme::DefaultDark()`；Editor 已有主题时不覆盖。

## M1.D · WidgetAsset 资源闭包

- `BuildAssetGraph` 对 `Scene` 读取 `_game_ui_asset_guid`（origin `GameUIAsset`）。
- 对 `WidgetAsset` / `WidgetAssetDocument` 递归读取 `_root` / `_children`；收集序列化的 `_texture_guid`，origin 形如
  `Root/RootCanvas/HealthBar._texture_guid`。
- 不收集 `UIElement._guid`（实例身份）。缺失纹理走既有 `MISSING_GUID`，`_reference_chain` 保留字段 origin。
- 实测 fixture 图：Scene → Widget (`GameUIAsset`) → Texture (`Root/RootCanvas/HealthBar._texture_guid`)，
  texture `_file` 作为 build input，`missingCount=0`。
- Text 使用 `ResourceMgr::_default_font`（`Engine/Res/Fonts/msdf/Open_Sans`）作为内建基础运行时字体；Player 启动日志确认加载。

## M1.E · 测试与证据
### 构建

```text
cmake --build --preset build-debug            # EXIT=0（Engine / Editor / Player / tests）
cmake --build --preset build-debug --target GameUIRuntimeSmoke Editor Player AiluBuild   # EXIT=0
```

### CPU / GPU 测试（最终证据目录 `F:\AiluEngine\TestArtifacts\GameUI\m1\`）

| 测试 | 结果 | 证据 |
|---|---|---|
| `GameUIRuntimeSmoke`（新增） | PASS | `final-smoke/`；覆盖实例隔离、handle generation、幂等销毁、显隐、Scene 切换、Scene 声明 HUD、game output 绑定、PNG 抓取 |
| `BuildAssetGraphSmoke`（扩展） | PASS | `final-regression/BuildAssetGraphSmoke.log`；新增 widget texture 引用、origin、identity GUID 不误引用、缺纹理诊断 |
| `UIAnimationSmoke` | PASS | `final-regression/UIAnimationSmoke.log` |
| `UISliderHoverSmoke` | PASS | `final-regression/UISliderHoverSmoke.log`（fixture project + EngineConfig） |
| `PlayerBootstrapSmoke` | PASS | `final-regression/PlayerBootstrapSmoke.log` |
| `CookPipelineSmoke` | PASS | `final-regression/CookPipelineSmoke.log` |
| `UIWidgetPreviewRegression` | NOT FOUND | 当前 CMake 无该 target；UI preview 路径由 UISliderHoverSmoke/UIAnimationSmoke 覆盖 |

### 构建图实测

```text
AiluBuild.exe collect --project <fixture>/GameUISmoke.ailuproject --profile game --output <buildgraph-01>
stats: rootCount=1 assetCount=3 buildInputCount=1 missingCount=0
```

证据：`buildgraph-01/build-graph.json`、`dependency-report.json`。

### Editor Play Mode

```text
python TestArtifacts/GameUI/m1/run_editor_acceptance.py --run-root ...\final-editor
```

- 自动化：`editor.play_mode=play`，`render.capture_view(view_kind=game)` + `scene`。
- `final-editor/capture/game.png`：GameView 内容含 Panel、Image（红色贴图）、`100/100` Text、Pause Button；
  背景为场景画面，无 Editor Dock/Inspector 覆盖。
- `final-editor/capture/scene.png`：SceneView 有网格/相机 gizmo，无 HUD，证明两层分离。
- 注：ViewCapture 对 `game` 使用 `_tone_map_hdr=true`，截图颜色相对实时画面略亮；HUD 与场景的叠加/裁切/顺序有效。

### 独立 Player

```text
python TestArtifacts/GameUI/m1/run_player_acceptance.py --run-root ...\final-player2
```

- 隔离 runtime：`Player.exe` + `Engine_d.dll` + `Data/Engine` + `Data/Project` + `user-data`，无原始 Editor 工程路径。
- `assetMode=loose_compat`，从 `Data/Project/AssetDatabase.json` 解析 Scene/Widget/Texture；启动日志确认
  `Player startup scene loaded` 且 `GameUIService` 创建 `MainHUD`。
- `final-player2/capture/player.png` 与 `final-editor/capture/game.png` 视觉一致：同一 Panel、Image、Text、Button。
- 像素对比：全图 mean |Δ| = 1.90/255，91.6% 像素完全相同；HUD ROI mean |Δ| = 21.26/255，差异主要来自
  Editor ViewCapture 的 HDR tone mapping（结构/布局/图层一致）。见 `comparison.json`。
- **未运行**：`manifest_v1` cooked package（M4/E2E 全量打包验收）；本轮 loose_compat 已证明不依赖 Editor 源 Assets。

### 视觉验收

- Editor GameView 与 Player：HUD 相对位置、图层顺序、贴图加载、文字、按钮外观一致。
- 空场景 + 默认环境在本 fixture 中为深色；HUD 默认主题提供可读的文字/按钮颜色（Player 无 Editor 主题）。
- 未覆盖：Dock 连续 resize/隐藏恢复的逐帧视觉、透明半透明场景上的 HUD、M3 输入命中。

## M2.A · C++ 运行时控制面

- `GameUIElementHandle { GameUIHandle _widget; Guid _element; }`；每次读写先按 generation 解析实例，再按 authored GUID
  在实例根下查找元素，销毁/复用槽后旧句柄稳定失败。
- `GameUIService` 新增 `FindElement`、`FindElementByName`（唯一名称或明确报歧义）、`FindElementHandle(ByName)`、
  `SetText`/`GetText`（Text 与 Button label）、`SetImageTexture`（`ResourceMgr` 解析并由 service 长期持有纹理）、
  `SetProgress`/`GetProgress`、`SetElementVisible`/`IsElementVisible`、`GetButtonClickView`。
- 类型不匹配、未知 GUID、资源缺失均返回 `false` 并写结构化 `LOG_ERROR`；实例 A/B 与源 Asset 不共享状态。

## M2.B · ProgressBar

- 新 `ACLASS UI::ProgressBar`（`Engine/Inc/UI/Basic.h`、`Engine/Src/UI/Basic.cpp`，AiluHeadTool 生成反射）。
- `SetValue` 限幅 `[0,1]`，NaN/Inf 归一化为 0；值变化只 `InvalidatePaint()`，未变化直接返回。
- 支持 `kLeftToRight` / `kRightToLeft` / `kBottomToTop` / `kTopToBottom`、背景/填充 `UIBrush`、圆角；
  序列化 brush GUID 通过 `ResourceMgr` 解析，元素以 `Ref<Texture2D>` 固定运行时纹理。
- `PostDeserialize` / `OnPropertyChanged` 重新归一化并解析 brush；`MeasureDesiredSize` 复用 `GetSizePolicy`。
- 只读控件默认 `SetHitTestVisible(false)`，不会抢走兄弟控件点击。

## M2.C · Lua `ui` API 与事件清理

- `Engine/Inc/Framework/Script/ScriptUI.h`、`ScriptUI.cpp`，由 AiluHeadTool 生成
  `Framework/Script/generated/ScriptUI.gen.*` 与 `.ailu/lua/scriptui.lua`（生成文件未手改）。
- 全局表 `ui`：`create_widget`、`get_scene_hud`；`hud:is_valid/show/is_visible/destroy`；
  `hud:find_text/find_image/find_progress_bar/find_button`；`text:*`、`image:*`、`bar:*`、`button:on_click/off`。
- Lua 只持有 `{GameUIHandle, Guid}` 值类型，不暴露 `UIElement*`/`Widget*`；失效句柄返回 invalid / 空值 / false。
- `button:on_click` 返回订阅 token；`BindLuaDelegate` 将订阅绑定到当前 `ScriptSystem` 实例，Scene Unload、
  Component Destroy、Script Reload 均先 `ClearSubscriptions`；回调 lambda 再次校验实例存在/未 faulted/已 enabled。
- `GameUIService` 为每个 Button 维护 service 级 `Delegate<>` 通道，通道寿命长于 Widget 实例；
  因此 HUD 销毁后脚本仍可安全 `off(token)`，不会对已释放元素退订。
- 引擎语义确认：热重载时若原型定义了 `on_reload`，`ScriptSystem` **只调用 `on_reload` 而非 `on_create`**；
  脚本需在 `on_reload` 内初始化自身状态（fixture 已按此实现，见 `m2/game-ui.md` / probe 测试）。

## M2.D · Gameplay Fixture、输入路由与 Player 验证

- Fixture HUD 扩展为 4 个按钮：`Pause` / `Hurt` / `Heal` / `Fire`；`HUDController.lua` 维护 `health=75`、
  `ammo=42`，点击 Hurt 扣 15 HP、Heal 回 15 HP、Fire 扣 1 ammo，并同步 `HealthText`/`AmmoText`/`HealthBar`。
- 输入路由：
  - `Widget` 新增独立 `_input_window` / `InputWindow()`；Player 设置输入窗口但保持 `_parent=nullptr`，HUD 仍为 1:1
    逻辑像素（不继承 DPI content scale）。
  - `UILayer` 的鼠标/键盘/Zone 过滤改用 `InputWindow()==event._window`。
  - `UIManager::BringToFront` 对 `IsGameUI()` widget 跳过；Game UI 的绘制/输入顺序统一由
    `GameUIService` 的 layer + creation order 决定，避免点击 HUD 后把 HUD 提到已打开的 PauseMenu 之上。
- 命中测试：
  - `_state_flags` 是运行时交互状态，不参与序列化；新增可序列化 `UIElement::_is_hit_test_visible`
    + `SetHitTestVisible/IsHitTestVisible`，整个子树可点击穿透。
  - `UIElement::HitTest` 跳过 `!_is_hit_test_visible` 与 `!WantsMouseEvents()` 的叶子，仍先递归子元素。
  - 背景 `Border`、`ProgressBar` 在 Player 中不再吞掉按钮点击（此前仅内存 fixture 生效，存盘后丢失）。
- Player 验收：真实 Windows 窗口点击 4 个 HUD 按钮与 Resume，截图记录伤害/治疗/弹药变化与 PauseMenu 开关。
  首次进入 Play 后主线程仍在编译 PSO，验收驱动改为异步置顶 + 等待窗口消息队列可响应后再截图。

## M2.E · M2 测试与证据

### 构建

```text
cmake --build --preset build-debug                                   # EXIT=0
cmake --build --preset build-debug --target GameUIRuntimeSmoke         # EXIT=0
cmake --build --preset build-debug --target ScriptSmoke ScriptRegression UISliderHoverSmoke UIAnimationSmoke   # EXIT=0
```

### 自动化（证据目录 `F:\AiluEngine\TestArtifacts\GameUI\m2\`）

| 测试 | 结果 | 证据/覆盖 |
|---|---|---|
| `GameUIRuntimeSmoke` | PASS | `smoke-20/`（最终构建）；序列化 hit-test 开关、背景穿透、GameUI 点击通道、重复退订、Lua 数据 API、Lua 点击订阅、热重载旧回调释放、Scene Unload + stale Lua handle 安全性 |
| `ScriptSmoke` | PASS | `regression-03/ScriptSmoke.log` |
| `ScriptRegression` | PASS 13/13 | `regression-03/ScriptRegression.log` |
| `UISliderHoverSmoke` | PASS | `regression-03/UISliderHoverSmoke.log`（fixture project + EngineConfig） |
| `UIAnimationSmoke` | PASS | `regression-03/UIAnimationSmoke.log` |

### Editor Play Mode

```text
python TestArtifacts/GameUI/m1/run_editor_acceptance.py --run-root ...\m2\editor-03   # EXIT=0（最终构建）
python TestArtifacts/GameUI/m1/run_editor_acceptance.py --run-root ...\m2\editor-02   # EXIT=0
```

- `m2/editor-03/capture/game.png`：最终构建下 Lua 驱动的 `75 / 100`、`42 / 120`、HealthBar 75%、4 个按钮。

### 独立 Player

```text
python TestArtifacts/GameUI/m1/run_player_acceptance.py --run-root ...\m2\player-13 --wait 6   # EXIT=0
```

- `player.png`：`75 / 100`、`42 / 120`、bar 75%。
- `player_hurt.png`：`60 / 100`、bar 60%（Lua 点击回调实时刷新）。
- `player_heal.png`：`75 / 100`、bar 75%。
- `player_fire.png`：`41 / 120`。
- `player_pause.png`：PauseMenu 显示 `Paused` + `Resume`。
- `player_resume.png`：菜单关闭，HUD 恢复（`75 / 100`、`41 / 120`）。
- 隔离 runtime，`assetMode=loose_compat`；`FileAppender_log.txt` 确认 HUDController 实例创建。
- 首次 PSO 编译期间窗口会短暂无响应；验收脚本已改为异步置顶 + 等待 HUD 像素/消息队列可用，冷启动上限 600s。

> 环境限制（M2 Gate 记录）：在最终一次“shutdown 清理”重编译后，本机 Player 复跑出现空交换链/首帧
> PSO 批次不完成，其中一次明确记录 `HRESULT of 0x887A0005`（DXGI_ERROR_DEVICE_REMOVED）。同一最终构建下
> Editor GameView、GameUIRuntimeSmoke、Script/UI 回归均通过；Player 视觉证据采用 `player-13`（与最终构建仅差
> `ReleaseAll` 中的通道清理）。需要在机器/驱动复位后复跑 Player 截图以更新该条证据。

## Decision Log

| ID | 决定 | 状态 | 原因 |
|---|---|---|---|
| D-001 | 保留现有 UI 底层；新增轻量 GameUIService | Done | 最小侵入 |
| D-002 | 先单 GameView + 单 Player 主窗口 | Done | 优先完整闭环 |
| D-003 | 显式控制 API，暂不做 MVVM | Planned | M2 |
| D-004 | M1 固定 1:1 viewport 布局；M3 统一 UIScaler | Done (M1) | 阶段可独立验收 |
| D-101 | 新增 `GameViewOutput` sRGB RT；相机后、Editor overlay 前合成 HUD | Done | Editor/Player 颜色与混合一致；避免与同帧采样的 RT 反馈 |
| D-102 | `Widget::SetGameUI` + `UIRenderer::RecordWidgets` 分区提交 | Done | 不复制 UI 树/渲染器，Editor overlay 不污染 HUD |
| D-103 | 存在 Game UI 时禁用并行 UI record | Done | GameViewOutput 写入/采样必须命令顺序确定 |
| D-104 | Scene 级 `_game_ui_asset_guid`，不新增 ECS component | Done | 避免组件序列化/Inspector/Prefab 大范围改动；Play 克隆自动携带 |
| D-105 | BuildGraph 对 WidgetAsset 走 JSON 树扫描 `_texture_guid` | Done | 不依赖 ObjectRegister 类型实例化；与既有 Scene JSON 扫描一致 |
| D-106 | Player 首次创建 game widget 时按需设置 DefaultDark 主题 | Done | Editor 已有主题时不覆盖；避免无主题时控件默认为白色不可见 |
| D-107 | `Text::PostDeserialize` 先标记 layout dirty | Done | 反射直接写 `_text`，默认构造的 “text” 布局会泄漏到资产实例 |
| D-201 | `GameUIElementHandle{widget handle, element GUID}`；每次操作校验 generation + GUID | Done (M2) | 不把元素指针缓存到实例销毁之后；复用槽不会误命中 |
| D-202 | 新增 `UI::ProgressBar`，值变化只 `InvalidatePaint()` | Done (M2) | 变更驱动，不重建控件树；复用现有布局/DrawQuad/Brush |
| D-203 | Lua `ui` 走 AiluHeadTool 生成绑定，Lua 只持有值类型句柄 | Done (M2) | 与现有 Script* 反射绑定一致；不向 Lua 暴露裸指针 |
| D-204 | Button 点击经 service 级 `Delegate<>` 通道转发 | Done (M2) | 通道寿命长于 Widget，脚本在 HUD 销毁后仍可安全退订 |
| D-205 | `Widget::_input_window` 与 `_parent` 分离 | Done (M2) | Player 可接收输入又不继承窗口 content scale；Editor GameView 映射留 M3 |
| D-206 | 新增可序列化 `UIElement::_is_hit_test_visible` | Done (M2) | `_state_flags` 是运行时状态不序列化；资产需要持久化点击穿透 |
| D-207 | `UIManager::BringToFront` 跳过 `IsGameUI()` | Done (M2) | Game UI 顺序归 GameUIService；否则点击 HUD 会抢占已打开菜单的输入 |
| D-208 | 保持 `kScene` 默认所有权语义，动态菜单走 `ui.create_widget` + `show/hide` | Done (M2) | 暂停菜单不重建 HUD；动态路径需在打包 profile 的 `additionalAssets` 中登记（M4） |
| D-301 | `GameUIService` 默认 `EGameUIScaleMode::kExpand` 并提供 `kConstantPixelSize`/`kScaleWithScreenSize`/`kLetterbox` | Done (M3) | 保持 16:9/21:9/4:3 下边缘锚点不漂移，并保持默认设计比例可读性 |
| D-302 | `UIRenderer::SubmitBlock` 投影+scissor 变换；`Widget::ContentScale()` 对 GameUI 仅返回 `_viewport_scale.x` | Done (M3) | 复用既有布局/SDF 参数并按目标缩放像素密度栅格化文字，不乘窗口 DPI |
| D-303 | `GameView` 汇报 `_source->GetArrangeRect()`、激活与焦点；`UILayer` 经 `EditorHostWidget()` 委托 GameUI | Done (M3) | 严禁内容区外/失焦/后台 Dock 时吞入，同时不重排 Editor `_capture_target` |
| D-304 | `kBlocking` 推送优先级 `__GameUI_Blocking` `InputContext`（`BlocksLowerContexts=true`、`IsUIContext=true`） | Done (M3) | 屏蔽下层 Gameplay 动作并 `ResetToNeutral()`，同时完整保留下层 context 栈 |
| D-305 | `UIElement` 焦点/Navigation 独立于 `Hovered`；每实例保留 Focus Scope，Popup 关闭恢复旧焦点 | Done (M3) | 避免模拟鼠标进入造成假 Hover，禁用/折叠控件自动跳过 |

## Surprises & Discoveries

- `UIElement::EnsureStyleResolved()` 在无主题时直接返回；Player 若没有 UI 主题，Border/Button/Text 都保持默认白色视觉，
  在亮场景上不可见。GameUIService 现在仅在无主题时提供 DefaultDark。
- `Text` 通过反射反序列化时直接写 `_text`，默认构造产生的 “text” 文本布局可能因 dirty 标志未置位而保留；
  Button 默认字号没有触发 `_font_size` 脏标记，因此该问题只在特定控件出现。已在 `Text::PostDeserialize` 修复。
- `RenderPipeline` 的 sRGB composite 路径已有正确编码语义；GameViewOutput 复用 `kDefault`（sRGB）即可与 Player backbuffer 对齐。
- Editor 自动化 `render.capture_view(kind=game)` 原本抓 target0（无 HUD），已改为 `GetGameViewTarget()`。
- ViewCapture 的 `_tone_map_hdr=true` 会让 LDR HUD 截图颜色轻微抬升；视觉结构有效，但精确颜色以实时显示/独立 capture 为准。
- M2：`UIElement::_state_flags` 不是 APROPERTY，`SetWantsMouseEvents(false)` 只影响当前内存实例；资产存盘/Player
  重载后背景 Border 会恢复默认命中并吞掉按钮点击。已用可序列化 `_is_hit_test_visible` 修复，并在 smoke 中直接
  从磁盘重载资产验证。
- M2：`Widget::OnEvent` 在 MouseDown 时调用 `UIManager::BringToFront`，会改变 `_widgets` 顺序；GameUI 输入优先级
  与渲染顺序因此分离，点击 HUD 后菜单收不到事件。GameUI 实例已排除在该重排之外。
- M2：`Widget::OnEvent` 会把 400ms 内同目标同位置的第二次点击合并为 `kMouseDoubleClick`；自动化 driver 必须分隔
  重复点击，`GameUIService` 目前只转发 `OnMouseClick`。
- M2：ScriptSystem 热重载调用 `on_reload` **而不是** `on_create`；脚本必须在 `on_reload` 中重新初始化自身状态并
  重新绑定 UI，否则会以 nil 状态运行。重载后实例的 enabled 状态在下一帧 `UpdateComponent` 才同步。
- M2：`BindLuaDelegate` 依赖当前 invoking script instance；在 `RunString`/无实例上下文中调用 `on_click` 返回 0。
- M2：Player 启动后主线程仍会批量编译 PSO，窗口消息队列短暂无响应；`SetForegroundWindow` 会阻塞，已改为
  `ShowWindowAsync` + 异步 `SetWindowPos` + `SendMessageTimeout(WM_NULL)` 就绪检测。

## Validation

| Milestone | Build | CPU Tests | Editor Play | Packaged Player | Regression | Gate |
|---|---|---|---|---|---|---|
| M1 | PASS（`build-debug` EXIT=0） | PASS（GameUIRuntimeSmoke / BuildAssetGraphSmoke / UIAnimationSmoke / UISliderHoverSmoke / PlayerBootstrapSmoke / CookPipelineSmoke） | PASS（`editor-accept-08`） | PASS（loose_compat `player-accept-09`；cooked `manifest_v1` NOT RUN） | PASS（见上；UIWidgetPreviewRegression target NOT FOUND） | PASS |
| M2 | PASS（`build-debug` EXIT=0；GameUIRuntimeSmoke/Script*/UI* 目标重建 EXIT=0） | PASS（GameUIRuntimeSmoke `m2/smoke-20`；ScriptSmoke；ScriptRegression 13/13；UISliderHoverSmoke；UIAnimationSmoke） | PASS（`m2/editor-03`（最终构建）与 `m2/editor-02`，Lua 驱动 `75 / 100`、`42 / 120`、bar 0.75、4 按钮） | PASS（loose_compat `m2/player-13`；hurt/heal/fire + PauseMenu 开/关截图；cooked `manifest_v1` NOT RUN）。最终重编译后的 Player 复跑遇 `0x887A0005` device removed / 空交换链，需机器复位后复跑。 | PASS（`m2/regression-03`） | PASS |
| M3 | PASS（`build-debug` EXIT=0；全测试目标与 `Player`/`Editor` 构建 EXIT=0） | PASS（`GameUIInputScalingSmoke` EXIT=0：1280x720..3440x1440..800x600、4 缩放模式、DPI 1.0/1.5/2.0、Editor 子矩形/穿透、Blocking 屏蔽/捕获清理、键盘 + `GamepadDevice` 模拟导航；物理手柄 `NOT RUN`） | PASS（`m3/editor_run`：`editor_window_play.png`、`editor_game_hud.png`、`before_tab_click.png` 实机 `kExpand` 与 Dock 隔离验证；锁屏会话 `fg=0` 下 OS 鼠标注入跳过） | PASS（loose_compat `m3/player_stage` `1280x960` 4:3：`player_hud_1280x960.png`、`player_hurt_1280x960.png` 实机 4.0x `kExpand` 与脚本刷新验证；锁屏会话 OS 鼠标注入跳过） | PASS（`GameUIRuntimeSmoke`、`UISliderHoverSmoke`、`UIAnimationSmoke`、`ScriptSmoke`、`ScriptRegression` 13/13、`PlayerBootstrapSmoke`、`BuildAssetGraphSmoke`、`CookPipelineSmoke` 全 EXIT=0） | PASS |
| M4 | PASS（`build-debug` EXIT=0，含 Engine/Editor/12 Test targets） | PASS（`GameUIRuntimeSmoke` EXIT=0；`GameUIInputScalingSmoke` EXIT=0；`GameUIM4AcceptanceSmoke` EXIT=0） | USER_SKIPPED（M4.A Editor Mock/Preview/Save 交互 UI 流程；Play routing 已由 `m3/editor_run` 与 `GameUIInputScalingSmoke` 覆盖） | PASS（隔离 Cooked `manifest_v1` + 去源 `Assets/`：`GameUIM4AcceptanceSmoke --verify` `kPackagedPlayer` 启动 + Lua HUD 驱动 + `cooked_hud_1280x720_0000.png` + `PauseMenu` `additionalAssets` + 500×3 压力 + 1920×1080 性能基线，EXIT=0；物理手柄 `NOT RUN`） | PASS（`BuildAssetGraphSmoke`、`CookPipelineSmoke`、`PackageBuilderSmoke`、`PlayerBootstrapSmoke`、`BuildCliSmoke`、`ScriptSmoke`、`ScriptRegression` 13/13、`UISliderHoverSmoke`、`UIAnimationSmoke --runtime` 全 EXIT=0） | IN_PROGRESS（M4.B/C/D PASS；M4.A 交互 `USER_SKIPPED`） |

日志/截图：M1 见 `F:\AiluEngine\TestArtifacts\GameUI\m1\{editor-accept-08,player-accept-09,regression-01,buildgraph-01,editor-01}\`；
M2 见 `F:\AiluEngine\TestArtifacts\GameUI\m2\{smoke-20,editor-02,editor-03,player-13,regression-03}\`；
M3 见 `F:\AiluEngine\TestArtifacts\GameUI\m3\{logs,captures,smoke-01,smoke-02,editor_run,player_stage,run_m3_acceptance.py}\`；
M4 见 `F:\AiluEngine\TestArtifacts\GameUI\M4\{m4_acceptance_final,runtime_smoke_final,scaling_smoke_final,regression_final}\`（含 `perf\gameui_m4_perf.{json,csv}` 与 `capture\session_1\cooked_hud_1280x720_0000.png`）。
验收驱动脚本位于 `TestArtifacts/GameUI/m1/`（`run_editor_acceptance.py`、`run_player_acceptance.py`），M3 驱动位于 `F:\AiluEngine\TestArtifacts\GameUI\m3\run_m3_acceptance.py`，不属于引擎生产代码。

## Blockers

- M4.A Widget Editor 交互式界面操作（Mock HUD 开关、拖拽编辑、Undo/Redo、手动保存/重载及 Build Window UI 点击）与物理手柄实机操作：`USER_SKIPPED`（待用户最终桌面交互抽检；此前 CUA 管道返回 `ERROR_FILE_NOT_FOUND`）。
- Lua `on_click` 只能在脚本实例回调上下文内注册（`_currently_invoking_instance`）；在 `RunString` 等无实例上下文中
  返回 0，属当前 ScriptSystem 合同。

## Next Step

1. 由用户在桌面实机上完成 M4.A Widget Editor 交互式操作及（如需）物理手柄抽检后，确认关闭本 ExecPlan 并移入 `Doc/exec-plans/completed/`。
2. `build-debug`、`GameUIM4AcceptanceSmoke`（`m4_acceptance_final`）、`GameUIRuntimeSmoke`（`runtime_smoke_final`）、`GameUIInputScalingSmoke`（`scaling_smoke_final`）及全部 9 个回归测试（`regression_final`）均已验证 `EXIT=0`。

## Outcomes

- 新增 `Engine/Inc/UI/GameUI.h`、`Engine/Src/UI/GameUI.cpp`、`Test/GameUIRuntimeSmoke.cpp`。
- `GameViewOutput` 合成路径、Scene HUD 声明、WidgetAsset 依赖闭包、默认 Game UI 主题与 Text 克隆修复。
- M2 新增 `Engine/Inc/Framework/Script/ScriptUI.h` + `.cpp` + 生成绑定、`UI::ProgressBar`、元素安全句柄与 C++ 控制面、
  可序列化 hit-test 开关、Player HUD 输入窗口、GameUI 排序合同、Lua 点击订阅/热重载清理。
- 长期设计事实已提炼到 `Doc/architecture/game-ui.md` 与 `Doc/architecture/ui-layout.md`（Hit testing）。
- 可复验证据：`m2/smoke-20`、`m2/editor-02`、`m2/editor-03`、`m2/player-13`、`m2/regression-03`。
