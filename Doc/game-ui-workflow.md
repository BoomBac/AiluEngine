# Game HUD 工作流

本文说明如何制作 Scene HUD、驱动动态数据，以及把 Lua 动态加载的菜单加入构建闭包。

## 制作并绑定 Scene HUD

1. 在 Asset Browser 创建并打开 WidgetAsset。
2. 在 Widget Editor 布置 `Text`、`ProgressBar`、`Image` 和 `Button` 等控件。将需要由游戏脚本查找的元素命名为稳定名称，例如 `HealthText`、`HealthBar`、`AmmoText` 和 `PauseButton`。
3. 使用 Designer 的 Target 菜单预览 1920×1080、1280×720、1600×900、3440×1440 或 800×600。`Mock HUD` 仅改 Preview 克隆；关闭后会从工作资产重建。
4. 保存 WidgetAsset。重复元素 GUID、异常设计尺寸/CanvasSlot 和无效或缺失纹理会写入 Output，并在状态栏显示首条诊断及数量；诊断不会阻止保存。
5. 在 World Outline 的 `Scene HUD` 下拉框选择这个 WidgetAsset。该设置属于活动 Scene，支持 Undo；Play、Simulate 和临时 Scene 中该字段不可编辑。
6. 保存 Scene 或使用 Save All。进入 Play 后，`GameUIService` 自动实例化 Scene HUD；离开 Scene 时释放该实例。

Scene HUD 是静态 Scene 引用，`BuildAssetGraph` 会沿 Scene → WidgetAsset 收集纹理依赖。

## 用 Lua 驱动 HUD

```lua
local hud = ui.get_scene_hud()
local health = hud:find_text("HealthText")
local health_bar = hud:find_progress_bar("HealthBar")

if health:is_valid() then
    health:set_text("90 / 100")
end
if health_bar:is_valid() then
    health_bar:set_value(0.9)
end
```

控件句柄由元素 GUID 定位；查找失败或所属 Widget 已销毁时，`is_valid()` 为 false。Lua 不持有 `Widget*` 或 `UIElement*`。

暂停菜单等动态 Widget 可以按资源路径创建：

```lua
local pause_menu = ui.create_widget("project://UI/PauseMenu.alasset")
pause_menu:set_blocking(true)
pause_menu:show(false)

local resume = pause_menu:find_button("Resume")
local click_token = resume:on_click(function()
    pause_menu:show(false)
end)
```

在脚本卸载或不再需要回调时使用 `resume:off(click_token)`。ScriptSystem 在脚本组件销毁、Scene unload 和脚本热重载时会清理其订阅。定义 `on_reload` 的脚本应在其中重建状态并重新绑定元素。

## 把动态菜单加入构建闭包

`BuildAssetGraph` 无法从 Lua 动态字符串推断 `ui.create_widget()` 的资源路径。打开 Build Profiles，在 `Runtime Widgets` 中选择 `PauseMenu` 并点 `Add`。列表针对当前选中的 profile 增删 `additionalAssets`；变更会写入项目 `Config/BuildProfiles.json`，保留同文件的其他字段。Build Window 拒绝在构建运行时写该配置。

Scene HUD 由 Scene 依赖自动收集；Lua 动态 Widget 必须单独登记。Cook 报告中的 `MISSING_GUID` 表示闭包入口需要修复；`INVALID_URI` 表示 profile 资源标识格式非法。

## 生命周期和排查

- 默认 `ui.create_widget()` 创建 Scene 所有的实例。Scene 切换时实例释放，Lua 的旧句柄失效。
- Scene HUD 也由 `GameUIService` 按 Scene 生命周期创建/释放。若资产未能载入，查看 Output 中 `GameUIService` 的 asset GUID 诊断。
- `hud:set_blocking(true)` 会屏蔽低优先级 Gameplay Input，并建立该实例的键盘/手柄导航焦点范围。
- 保存 WidgetAsset 时检查 Output 中的树路径；构建时检查 Build Window 状态和构建依赖报告。
- `Delegate::EventView` 在通道被销毁后安全失效。Lua 的 `off(token)` 可在菜单销毁后调用，不会访问旧实例或槽位复用后的新通道。
