# M3 · UIScaler、Viewport 坐标、UI 输入路由与 Navigation

> Prerequisite：**M2 Gate = PASSED**。  
> Gate：游戏 UI 可在常见宽高比下正确显示、命中，鼠标/键盘/手柄菜单输入与 Gameplay Input 互不冲突。

## Purpose

补齐 HUD 从固定设计分辨率到不同实际 Viewport 的布局规则，并将现有鼠标/键盘 UI 事件衔接到底层 InputAction/Gamepad；暂停菜单能够占用输入、关闭后恢复游戏操控。

## Scope

- 统一 GameUIViewContext 的设计坐标、Viewport 物理像素与窗口坐标映射。
- 最小 UIScaler：设计尺寸、统一缩放、匹配宽高/可选扩展，处理 Letterbox 和改变 Dock 尺寸。
- HUD Input Pass-through、Screen/Menu 输入消费、全局/局部 Focus 的行为约定。
- UI Navigate/Submit/Cancel 行为及键盘/手柄导航；现有鼠标 HitTest/Event 冒泡保持可用。
- 自动化分辨率矩阵与输入路由回归。

## Non-goals

完整手机触摸和多指拖拽、软键盘、无障碍 API、世界空间 UI、分屏、全平台摇杆兼容层、复杂菜单焦点图编辑器。

## Architecture Constraints

1. 不把窗口尺寸、RenderTexture 尺寸和设计尺寸混为一谈；每个 GameUIViewContext 只有一组清晰定义的变换和逆变换。
2. 复用已有 `CanvasSlot` 的锚点和布局；缺必要功能时只补小规模伸缩/缩放策略，不引入 CSS 类布局引擎。
3. UI 与 Gameplay InputAction 不应各自重复消费事件：优先复用 `InputRouteState` / `InputChannel` 体系，确保处理优先级和 `Handled` 语义。
4. UI 只有激活的导航作用域才能夺取 Keyboard/Gamepad；不可让不可见 HUD 阻断游戏按键。
5. 点击/按键释放后的 capture/focus 生命周期要与 M2 实例卸载和 Modal Popup 兼容，避免 stuck key、悬挂 capture。
6. 不破坏 Editor Dock 自身的鼠标捕获、剪裁、拖拽、文本输入和快捷键；GameView 路由必须受内容区域限定。

## Baseline

- `CanvasSlot` 已支持 Anchor/Alignment/SizeToContent，但单点 Anchor 不等同完整 UIScaler。
- `UILayer` 已处理 HitTest、MouseCapture、KeyPressed、TextInput、Popup Modal 与 `InputRouteState`；`UIManager` 的焦点目前全局共享。
- 引擎已有 `Input/Devices/GamepadDevice`、`InputAction` 和 `InputChannel::kGamepad`，但 UIEvent 本身没有独立 Navigate/Submit/Cancel 的语义。
- Editor GameView 通过 RenderView Dock 的 `_source` Image 显示，Viewport 内容矩形可能不是主窗口左上角。

## Target Outcome

1920×1080 设计 HUD 在 1280×720、1600×900、1920×1080、3440×1440 和 800×600 下元素尺寸/边距规则符合预设，鼠标命中位置与视觉位置一致；打开 PauseMenu 后游戏角色不再响应移动，使用鼠标/键盘/手柄可操作菜单，关闭后恢复。

## Relevant Files

- `Engine/Inc/UI/UISlot.h`、`Engine/Src/UI/UISlot.cpp`、`Engine/Src/UI/Container.cpp`
- `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`
- `Engine/Inc/UI/UIElement.h`、`Engine/Src/UI/UIElement.cpp`
- `Engine/Inc/UI/UILayer.h`、`Engine/Src/UI/UILayer.cpp`
- `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp`
- `Engine/Inc/Framework/Common/Input.h`、`Engine/Src/Framework/Common/Input.cpp`
- `Engine/Inc/Input/`、`Engine/Src/Input/`、`Engine/Src/Framework/Script/ScriptInput.cpp`
- `Editor/Src/Widgets/RenderView.cpp`、M1 GameUIViewContext / M2 GameUIService
- `Test/UIAnimationSmoke.cpp`、`Test/UISliderHoverSmoke.cpp` 与新增输入/缩放测试

## Milestones

本文件是整体 ExecPlan 的 M3，内部按 M3.A 缩放合同 → M3.B Input 映射 → M3.C Navigation/Focus → M3.D 验收执行。

## Implementation Details

### M3.A · UIScaler + Layout

- 保留 WidgetAsset 的 `design_size`；给运行时 Viewport 新增可选 Scale Mode：`kConstantPixelSize`、`kScaleWithScreenSize`（优先实现）、必要时 `kExpand`，并明确定义 Width/Height Match 和 `reference_resolution`。
- 一个可行的初始等比缩放公式：`scale = min(view_width / design_width, view_height / design_height)`；如果选择其它策略，需要把左右/上下多余区域（Letterbox/Expand）的行为写清并测量。
- 让 HUD 的**布局坐标**保持设计单位；输出坐标由 Viewport transform 映射到物理像素；文字的 ContentScale 与 UI Scale 不应重复乘两次。
- 仅在可证明现有 CanvasSlot 不能表达时增加 Anchor Stretch/偏移规则；避免更改旧 Editor Layout 默认行为。
- Widget 目标 RT 变化只在尺寸实际变化时更新；禁止每帧无差别重建纹理。
- 输入逆变换必须与绘制使用的变换一致，包括 Dock 窗口偏移、内边距、Letterbox 和 DPI。

### M3.B · 输入路由及鼠标穿透

- GameView 实际内容区域之外的鼠标事件不可传入游戏 HUD；GameView 在其他 Dock 背后/失去交互焦点时不夺取 Editor 输入。
- HUD 默认设置为 `NonBlocking`（或按 Element 命中和 `WantsMouseEvents()` 判定）；若点击视觉装饰，应继续发送到 Gameplay；当 UI 明确处理点击/拖动时才消费。
- Screen/Menu 激活时设置输入所有权 / Gameplay ActionContext 优先级，至少屏蔽移动、攻击、射击等会造成角色动作的输入；关闭菜单恢复先前上下文，不直接清空所有 InputAction contexts。
- UI MouseCapture 的按下/移动/释放始终回到相同活体控件；当它被销毁或窗口失焦要可靠撤销。
- 编写自动化用例验证“HUD 上空白区域点击能射击、按钮点击不会射击、PauseMenu 开启时不能移动、关闭后可移动”。

### M3.C · 键盘和手柄 Navigation

- 定义最小导航行为：`Navigate(previous/next/up/down/left/right)`、`Submit`、`Cancel`；不要把所有游戏按键硬编码进 `UIElement::OnEvent`。
- 基础键盘：Tab/Shift+Tab 焦点循环、方向键在合理范围内移动、Enter/Space Submit、Esc Cancel。
- 已有 Gamepad 输入：D-pad/摇杆导航、确认/取消（按钮映射经 InputAction），长按重复节奏可先使用确定的简单策略；设备不可用时跳过手柄实机测试但明确记 `NOT RUN`，不得标为 PASS。
- 每个激活 Screen 有自己的 Focus Scope；Popup/Modal 顶层优先，关闭后恢复打开前焦点；禁用、隐藏、Collapsed 控件不得被选中。
- InputEvent 语义与 GUI 色彩独立：区分 `Hovered` 和 `Focused`；确保键盘/手柄焦点有可见反馈，不能靠模拟鼠标进入事件。

### M3.D · 测试矩阵

| 场景 | 必须验证 |
|---|---|
| 1280×720 / 1920×1080 | 设计缩放基准、边距、控件尺寸、点击位置 |
| 1600×900 / 3440×1440 | 宽高比变化，右上角暂停按钮、左上角血量与中心准星不漂移 |
| 800×600 | 最小窗口的裁切、缩小或溢出策略有明确结果 |
| DPI 1.0 / 1.5 / 2.0（可用时） | 字体与交互坐标一致、避免二次缩放 |
| Editor GameView Dock | 缩放、移动、遮挡、不激活时正确路由 |
| Player 窗口 | 窗口 resize、全屏/窗口切换（如支持）、UI 不拉伸错位 |
| Gameplay ↔ PauseMenu | 鼠标穿透、Action 归属、键盘/手柄导航及关闭恢复 |

## Acceptance Criteria（必须全部 PASS）

- [x] 所有可用分辨率矩阵中，HUD 的视觉位置与 HitTest 对应；宽高比变化后元素布局符合声明策略（`GameUIInputScalingSmoke` `1280x720`/`1600x900`/`1920x1080`/`3440x1440`/`800x600` + DPI `1.0`/`1.5`/`2.0` + 4 张渲染截图目检）。
- [x] GameView 只接收其内容区域内的 UI 输入，不干扰 Editor Dock；Player 同等逻辑正确（`GameUIInputScalingSmoke` Stage 2 + 实机 Editor `editor_window_play.png` 与 Player `1280x960` `player_hud_1280x960.png`）。
- [x] 非交互 HUD 空白区域不吞 Gameplay Mouse；可交互按钮消费事件且不同时触发射击（`GameUIInputScalingSmoke` Stage 2 `HudDecor` 穿透 vs `PauseButton` 消费）。
- [x] 打开菜单期间 Gameplay Input 正确屏蔽；关闭、失焦、实例销毁后原输入上下文恢复（`GameUIInputScalingSmoke` Stage 3：`kBlocking` 保留 `"Gameplay"` 上下文不清空、`Move`/`Fire` 归零、销毁/失焦撤销 `MouseCapture`、关闭恢复）。
- [x] 键盘 Navigation、Submit、Cancel、焦点显示和 Popup 焦点恢复均通过；手柄通过 `GamepadDevice` 模拟态 + `InputAction` 驱动等效路径通过（物理手柄设备未连接：`NOT RUN`）。
- [x] 既有 UI/Slider/Dock/Play Mode 回归无退化，实际分辨率截图和事件日志归档。

## Current Milestone

M3 — `PASS`（2026-11-16）；可进入 M4。

## Progress

- [x] M3.A UIScaler/Layout
- [x] M3.B 输入路由
- [x] M3.C Navigation/Focus
- [x] M3.D 分辨率与输入回归

## Decision Log

- D-301：`GameUIService` 默认采用 `EGameUIScaleMode::kExpand`（`scale = min(view_w/design_w, view_h/design_h)` 并按长边扩展 layout 尺寸），同时提供 `kConstantPixelSize`、`kScaleWithScreenSize`（对数宽高插值）、`kLetterbox`（居中留黑边 + scissor 裁切）。
- D-302：设计坐标到目标输出像素的缩放/偏移统一在 `UIRenderer::SubmitBlock` 正交投影矩阵与自定义 scissor 缩放阶段完成；`Widget::ContentScale()` 对 GameUI 直接返回 `_viewport_scale.x`（不乘窗口 DPI），保持栅格文字锐度并避免 DPI 二次缩放。
- D-303：Editor `GameView` 通过 `SetEditorGameViewHost` 向 `GameUIService` 汇报窗口、host widget、`_source->GetArrangeRect()`、激活状态与 Dock 焦点；`UILayer` 命中 `EditorHostWidget()` 时先委托 `GameUIService::HandleMouseEvent`，避免覆盖 Editor `_capture_target` 或与 Dock 抢焦点。
- D-304：阻塞菜单（`kScreen`/`kPopup` 默认 `kBlocking`，`ui.create_widget` 使用 `kScreen`）通过高优先级 `__GameUI_Blocking` `InputContext`（`BlocksLowerContexts=true`、`IsUIContext=true`）屏蔽下层 Gameplay 输入并归零 `InputAction`，保留既有上下文栈不清空。
- D-305：`UIElement` 焦点独立于 `Hovered`（`_is_focusable` / `CanReceiveFocus()` / `OnNavigate` / `OnSubmit` / `OnCancel`），仅在键盘/手柄交互期间由 `UIManager::IsFocusVisible()` 绘制 2px 焦点框；每个 `GameUIService::Instance` 保存焦点范围并在关闭或 `HidePopup` 时恢复前一焦点。

## Surprises & Discoveries

- `Widget::ContentScale()` 对 GameUI 应返回 `_viewport_scale.x` 而非 `1.0` 或窗口 DPI，使字形按目标像素密度栅格化而不受系统 DPI `1.0/1.5/2.0` 二次缩放影响。
- `WidgetAsset::CreateInstance()` 克隆资产时仅保留 `APROPERTY()` 字段（如 `_visibility`、`EVisibility::kCollapsed`），运行时状态位 `_state_flags`（如 `SetInteractiveEnabled(false)`）不序列化；禁用态测试与运行时脚本需作用于运行时实例。
- `UILayer::OnEvent` 的鼠标按键事件读取 `Input::GetMousePosAccurate(window)`（系统 `GetCursorPos`），且 `Application::UpdateInputAndEvents` 依赖每帧首 `InputRouteState::Get().BeginFrame()` 重置通道消费标记。
- 当前 Windows 桌面会话锁屏（`GetForegroundWindow()==0`、`GetCursorPos=(0,0)`），导致批处理脚本向真实 Editor/Player 窗口发送 OS `SetCursorPos`/`mouse_event` 被系统拦截；已用 `GameUIInputScalingSmoke` 完成完整全栈输入验证，实机 Editor Play Mode 与独立 Player `1280x960` 完成渲染与缩放视觉验收。

## Validation

详见 `progress.md` Validation 与 `F:\AiluEngine\TestArtifacts\GameUI\m3\`（含 `logs/`、`captures/`、`editor_run/`、`player_stage/`）。

- `GameUIInputScalingSmoke.exe`：Stage 1–4 全部 PASS（EXIT=0）；实机输出 `expand_{1280x720,3440x1440,800x600}`、`letterbox_3440x1440`、`pause_menu_focused_1280x720` PNG。
- 回归：`GameUIRuntimeSmoke`、`UIAnimationSmoke`、`UISliderHoverSmoke`、`ScriptSmoke`、`ScriptRegression`（13/13）、`PlayerBootstrapSmoke`、`BuildAssetGraphSmoke`、`CookPipelineSmoke` 全部 EXIT=0。
- Editor Play Mode：`editor_window_play.png`、`editor_game_hud.png`、`before_tab_click.png` 确认 `GameView` 内容区按 `kExpand` 缩放，无 Dock/SceneView 串色；Player `1280x960` 4:3：`player_hud_1280x960.png`、`player_hurt_1280x960.png` 确认 4.0x 等比缩放及 `HUDController.lua` 更新（OS 桌面鼠标注入在锁屏会话 `fg=0` 下跳过，物理手柄设备 `NOT RUN`）。

## Known Follow-ups

物理手柄硬件实机测试（本环境无连接手柄）；M4 接入 Widget Editor 预览尺寸/缩放预设、Scene HUD Authoring UI、动态菜单资产打包 `additionalAssets` 登记、service 级点击通道 generation 回收及完整 cooked `manifest_v1` E2E/性能对比。

## Outcomes

- 新增 `Engine/Inc/UI/GameUI.h` / `GameUI.cpp` 中的 `EGameUIScaleMode`、`EGameUIInputMode`、`GameUIScalerConfig`、`GameUIViewportTransform`、`ComputeViewportTransform`、Editor host 注册、Focus Scope 与 Keyboard/Gamepad Navigation；`Engine/Inc/Framework/Script/ScriptUI.h` 扩展 `set_blocking`/`is_blocking`/`focus`/`on_cancel`/`off_cancel`/`ui.set_scale_mode`/`ui.set_reference_resolution`。
- `UIRenderer::SubmitBlock`、`Widget` viewport 逆映射、`UILayer` 路由、`UIFramework` Popup 焦点恢复、`InputSystem` UI context 与 `BlocksLowerContexts` 中性复位、`GamepadDevice` XInput + 模拟态、Editor `GameView` 汇报接通。
- Gate M3 = `PASS`。

## Resume Protocol

M3 已完成（PASS）；进入 M4 前只阅读 `README.md`、`progress.md` 与 `m4-authoring-acceptance.md`。
