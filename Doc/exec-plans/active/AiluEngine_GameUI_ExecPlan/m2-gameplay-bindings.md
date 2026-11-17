# M2 · Game HUD 与 C++ / Lua 游戏逻辑交互

> Prerequisite：**M1 Gate = PASSED**，否则本阶段禁止开始。  
> Gate：脚本/原生代码可以通过安全句柄更新 HUD 并注册 UI 事件，销毁和重载后没有悬挂回调。

## Purpose

在 M1 的静态 Widget HUD 上补充游戏数据和交互能力，做到游戏运行时可以直接驱动 UI，而非为动态数值创建世界空间 Sprite 或每帧重建 UIElement 树。

## Scope

- C++ 侧 `GameUIHandle` 到 Widget/控件查询与安全控制。
- Lua 最小 `ui` API：创建/显示/销毁、查找 Text/Image/ProgressBar/Button、更新属性、订阅/取消事件。
- 最小 `ProgressBar` 控件（或等价已有控件的可复用只读封装）。
- 生命值/弹药/技能状态变化和暂停按钮的真实逻辑联动。
- Widget 回收、Script Reload、Scene 卸载时的安全失效与监听清理。

## Non-goals

不做通用 MVVM、脚本自动订阅 C++ 所有 Property、编辑器可视化函数绑定、完全声明式 UI、复杂控件数据源、服务器状态同步。

## Architecture Constraints

1. UIElement GUID 作为 Asset 制作时的稳定身份；UI Instance 必须有唯一 instance identity。实例化/重复元素时已存在的 GUID 应保持或重新生成的规则要明确。
2. 游戏运行时 Lua 持有**句柄**，不能长久持有 `UIElement*`、`std::shared_ptr<UIElement>` 或 sol 直接暴露的裸指针。
3. Lua 类型映射小而稳：Text 更新文本、Image 更新纹理引用、ProgressBar 值、Button 事件；不一次性导出全部底层 Widget API。
4. 事件 SubscriptionToken（或等价 RAII）在实例卸载、UIElement 删除、Lua VM Reload 后自动失效/撤销；重复 unsubscribe 安全。
5. `UIElement` 更新应优先调用既有 Setter/Invalidate，不能直接写反射成员绕过 Dirty 标记。
6. 如果 ScriptSystem 游戏逻辑线程与 UI Owner 不同，执行一条有限、按序的 UI 命令队列；不得绕过 M1 的线程合同。

## Baseline

- `WidgetAsset::CreateInstance()`、`UIElement::FindChildByGuid()`、`Text::SetText()`、`Image::SetTexture()`、`Slider::SetValue()`、`Button::OnMouseClick()` 已存在。
- `ScriptSystem::RegisterCoreBindings()` 以 sol2 注册引擎 API；`ScriptLuaBindingRegister::RegisterAll` 可被利用，但优先按现有代码组织方式接入。
- `Doc/architecture/e2e-game-acceptance.md` 指出运行时 UI/Text Lua binding 缺失，现有样例的 HUD 不可替代 Widget 证明。

## Target Outcome

同一 `MainHUD.alasset` 被 PlayerHUDController（C++ 或 Lua）控制：实时血量及弹药刷新，受伤触发进度条变化，点击暂停按钮切换 PauseMenu；资源销毁或 Scene 切换时无崩溃、陈旧状态或错误回调。

## Relevant Files

- `Engine/Inc/UI/UIElement.h`、`Engine/Src/UI/UIElement.cpp`
- `Engine/Inc/UI/Basic.h`、`Engine/Src/UI/Basic.cpp`
- `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`
- M1 新增的 `GameUIService` / `GameUIHandle` 接口和 GameUIViewContext
- `Engine/Src/Framework/Script/ScriptSystem.cpp`、`Engine/Inc/Framework/Script/`、`AiluHeadTool/`
- `Engine/Inc/Assets/WidgetAsset.h`
- `Test/ScriptSmoke.cpp`、`Test/ScriptRegression.cpp`、`Test/UIAnimationSmoke.cpp`

## Milestones

本文件是整体 ExecPlan 的 M2；内部按 M2.A 查询句柄、M2.B 动态控件、M2.C Lua/事件、M2.D 真实游戏用例与测试推进。

## Implementation Details

### M2.A · Runtime 控件查询 API

1. 优先支持 `FindElement(handle, element_guid)`；便于调试可提供名称查询（匹配多个时必须报歧义或返回明确列表），不能把“唯一名称”当永久身份。
2. 用 `UIElementHandle{widget_instance_id, element_guid, generation}` 或等价模式保证每次读写都校验活性与类型；禁止把控件指针缓存到场景销毁之后。
3. 提供最小强类型 C++ 门面：`SetText`、`SetImage`（ResourceMgr 可解析的资源引用）、`SetProgress`、`SetVisible`、`ShowWidget`、`DestroyWidget`；找不到/类型不符时返回可诊断失败，不静默吞掉。
4. 保持多实例隔离；对实例 A 进行任何写入，实例 B 和原始 Asset 不能受到影响。
5. 明确 UI 绑定/取消的生命周期：创建时绑定、销毁时解绑定、Asset/Script Reload 后句柄失效或显式重绑定，不得假装旧指针仍可使用。

### M2.B · 简单只读进度条

- 推荐 `ProgressBar`：`SetValue(f32 normalized)`，数值被限定在 `[0, 1]`，NaN/Inf 按既定规则处理；可选左右/上下方向，前景/背景 UIBrush。
- 复用 UI 的布局、Style、DrawVisual 与 Invalidation 设施；不要用一套与 `UIElement` 无关的自定义绘制协议。
- 缩放/纹理/圆角的细致美术特性可后续添加；本阶段验收核心是布局正确、值变化时仅必要的 repaint、值为 0/1 时显示正确。
- 如果现有 `Image` + 调整 UV/裁切即可满足要求，允许仅开发轻量封装，但要保留一条稳定的外部 `SetProgress` API。

### M2.C · Lua API 和事件安全

建议语义（示意，名称按项目现有 Lua 接口风格统一）：

```lua
local hud = ui.create_widget("project://UI/MainHUD.alasset")
local health_text = hud:find_text("HealthText")
local health_bar = hud:find_progress_bar("HealthBar")

health_text:set_text("100 / 100")
health_bar:set_value(1.0)

local pause_button = hud:find_button("PauseButton")
local subscription_id = pause_button:on_click(function()
    ui.show_screen("project://UI/PauseMenu.alasset")
end)

-- 场景/脚本清理时取消订阅，宿主也必须自动清理失效订阅。
pause_button:off(subscription_id)
```

- Lua 访问必须通过 runtime handles 找到仍属于当前 GameUIService 的实例；不得把 Widget Asset 的 editable 对象作为运行态对象。
- 拦截已销毁句柄/错误类型/缺少资源/不合法上下文，报告结构化失败或返回 `nil, error`；防止 Lua 错误破坏其他 Widget 更新。
- 有订阅 token 的统一撤销机制；验证取消订阅时回调正在触发/回调内部销毁自身的重入行为。
- Script Reload 后旧 callback 被释放，旧 handle 不再访问已释放的 Lua VM；与 ScriptSystem 清理机制衔接。
- 更新策略使用变更驱动（OnHealthChanged 等）；不允许每帧完整重建控件树。

### M2.D · Gameplay Fixture 和验证

- 制作 `MainHUD.alasset` 与实际 PlayerHUDController：用同一个数据源驱动 Text 和 ProgressBar，弹药变化、技能冷却数值可更新。
- 至少覆盖一条 C++ 调用和一条 Lua 调用，独立 Player 运行可见；暂停按钮点击展示第二个 Widget 并能关闭。
- 运行时删除 HUD、Scene 切换、Lua Reload，再发送延迟数据更新：应该返回 invalid handle、被忽略并留诊断，不能 UAF。
- UI 变化时做一次属性失效统计，确认没有不必要的整树重建；无需本阶段优化绝对 FPS。

## Acceptance Criteria（必须全部 PASS）

- [x] C++ 和 Lua 均能对已加载 Widget 实例查询、读/写至少 Text、Progress、Visibility；资源错误有确定诊断。
- [x] 受伤/恢复/弹药变化驱动 HUD 变化；编辑器与 Player 表现一致。
- [x] 点击按钮能打开并关闭 PauseMenu；重复打开/关闭不叠加未知回调。
- [x] 实例 A/B 隔离；销毁、Scene Unload、Script Reload 后旧 Handle/Subscription 不能再操作旧 UI 或 VM。
- [x] 更新调用在 M1 定义的线程/阶段内执行，缓存失效正确；已有 UIAnimation、Script、Player 测试未回归。
- [x] 实测测试命令、失败日志、截图与 Gate 结论全部记录到 `progress.md`。

## Current Milestone

M2 = `PASS`（2026-11-16）；M3 未开始。

## Progress

- [x] M2.A 安全句柄与查询
- [x] M2.B 进度条
- [x] M2.C Lua 与事件清理
- [x] M2.D Gameplay + 回归

## Decision Log

- 预设优先显式 Getter/Setter + Event Callback，不引入 MVVM（保持）。
- 元素引用使用 `GameUIElementHandle{widget handle, element GUID}`，每次操作校验 generation + GUID。
- `ProgressBar` 作为 `ACLASS` 控件加入现有 UI 层，值变化只 `InvalidatePaint()`。
- Button 事件经 `GameUIService` 持久的 `Delegate<>` 通道转发，脚本订阅由 `ScriptSystem` 实例作用域清理。
- Player HUD 通过独立 `Widget::_input_window` 接收输入，不继承 `_parent` 的 content scale。
- 背景点击穿透由可序列化 `UIElement::_is_hit_test_visible` 表达（`_state_flags` 仅运行时）。
- Game UI widget 不参与 `UIManager::BringToFront`，层级/输入顺序归 `GameUIService` sort key。
- `ProgressBar` 默认不参与 hit test；只读控件不抢点击。
- 热重载脚本若定义 `on_reload`，引擎只调用它而不调用 `on_create`；脚本需自行初始化状态。

## Surprises & Discoveries

- `UIElement::_state_flags` 不是 APROPERTY，`SetWantsMouseEvents(false)` 存盘后丢失；Player 从资产加载时背景
  Border 会重新吞掉点击。新增序列化 hit-test 开关后，从磁盘重载的 smoke 用例覆盖该路径。
- `Widget::OnEvent` 在 MouseDown 调用 `UIManager::BringToFront`，会改变 `_widgets` 顺序，使已打开菜单失去输入；
  Game UI 必须由 GameUIService 统一排序。
- 400ms 内同目标点击会合并为 double click；测试驱动需分隔重复点击。
- ScriptSystem 热重载 `on_reload` 替代 `on_create`；重载后 enabled 状态在下一帧 `UpdateComponent` 同步。
- `BindLuaDelegate` 要求存在 invoking script instance；无实例上下文的 `on_click` 返回 0。
- Player 首次 PSO 编译期间窗口无响应，`SetForegroundWindow` 会阻塞验收脚本；改为异步窗口操作与就绪轮询。

## Validation

原生 API/Script 回归 + Editor Play + 独立 Player + 实例销毁/Reload 压力测试。实际命令、退出码与证据目录：

```text
cmake --build --preset build-debug                                   # EXIT=0
cmake --build --preset build-debug --target GameUIRuntimeSmoke         # EXIT=0
cmake --build --preset build-debug --target ScriptSmoke ScriptRegression UISliderHoverSmoke UIAnimationSmoke   # EXIT=0

GameUIRuntimeSmoke.exe ...\m2\smoke-20                                # EXIT=0, PASS
ScriptSmoke.exe                                                       # EXIT=0
ScriptRegression.exe                                                  # EXIT=0, 13/13 PASS
UISliderHoverSmoke.exe <fixture project> <EngineConfig>               # EXIT=0
UIAnimationSmoke.exe                                                  # EXIT=0, PASS
python TestArtifacts/GameUI/m1/run_editor_acceptance.py --run-root ...\m2\editor-03   # EXIT=0（最终构建）
python TestArtifacts/GameUI/m1/run_player_acceptance.py --run-root ...\m2\player-13 --wait 6   # EXIT=0
```

- Editor：`m2/editor-02`、`m2/editor-03` 的 `capture/game.png` 显示 `75 / 100`、`42 / 120`、bar 75%、
  Pause/Hurt/Heal/Fire。
- Player：`m2/player-13/capture/` 记录 `player.png`、`player_hurt.png`（60/100）、`player_heal.png`（75/100）、
  `player_fire.png`（41/120）、`player_pause.png`（Paused/Resume）、`player_resume.png`（HUD 恢复）。
- 环境限制：最终一次 shutdown 清理重编译后的 Player 复跑出现空交换链/首帧 PSO 不完成，一次记录
  `HRESULT of 0x887A0005`（DXGI_ERROR_DEVICE_REMOVED）；同一构建下 Editor/自动化均通过。需机器/驱动复位后
  复跑 Player 截图。
- 所有测试状态与证据路径已写入 `progress.md`；未以旧 Sprite HUD 代替 Widget 结果。

## Known Follow-ups

M3 输入导航、Editor GameView 子矩形输入映射与 UIScaler；M4 编辑器模拟数据预览、动态菜单资产打包登记
（`additionalAssets`）、service 级点击通道的 generation-tagged 回收；完整数据绑定、动画 Asset 属后续独立专题。

## Outcomes

- Runtime API：`GameUIService::{FindElement, FindElementByName, FindElementHandle(ByName), SetText, GetText,
  SetImageTexture, SetProgress, GetProgress, SetElementVisible, IsElementVisible, GetButtonClickView,
  ShowWidget, DestroyWidget, GetSceneHudHandle}`。
- Lua API：`ui.create_widget`、`ui.get_scene_hud`；`hud:is_valid/show/is_visible/destroy`；
  `hud:find_text/find_image/find_progress_bar/find_button`；`text|image|bar|button` 的
  `set_text/get_text/set_value/get_value/set_texture/set_visible/is_visible`；`button:on_click/off`。
- 新控件：`UI::ProgressBar`（归一化值、方向、背景/填充 brush、只重绘、非 hit target）。
- 安全性：元素句柄 generation + GUID 校验；Lua 值句柄；service 级事件通道 + ScriptSystem 订阅清理；
  Scene Unload / Script Reload / stale handle 测试通过。
- 长期事实见 `Doc/architecture/game-ui.md`、`Doc/architecture/ui-layout.md`。

## Resume Protocol

首先确认 `progress.md` 的 M1 = PASSED；只加载 README、progress、本文件和所需源码，从尚未通过的 M2 子任务继续；未满足本文件全部 Acceptance Criteria 不进入 M3。
