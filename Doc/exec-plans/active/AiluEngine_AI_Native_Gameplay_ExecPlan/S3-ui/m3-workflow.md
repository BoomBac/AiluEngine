# M3 Game UI 工作流（owner 验证通过，Integration 复审待定）

## Authoring

先用 `ui.describe` 取得真实11种控件/default/slot schema；Slider 的值使用实际 control_range，CheckBox 使用 checked。
`ui.inspect_style` 对一个已注册 WidgetAsset 的 element_guid 返回持久化 override。可复用 preset 是普通 WidgetAsset 中的控件样式。
`ui.apply_style` 提供 source_asset_guid、source_revision、source_element_guid，以及目标资产选择器、expected_revision、element_guid。
只复制本地 override 尚未设置的位；Button 的各状态位按现有 resolver 处理。优先级为 local override > copied preset > 当前主题默认。
完整本地 override 无变化时返回 changed:false、committed:false，不推进 revision。不会更改 Editor 全局主题。

`ui.copy_template` 使用相同源/目标 revision，额外提供 parent_guid、index、完整目标 parent slot。返回 guid_map 与 source provenance。
复制后源、目标独立，所有子元素获得新 GUID，已有资源 GUID 保留。复制不是 linked prefab，不会随源后续修改自动变化。
源与目标必须不同且无未保存编辑；源/目标发布冲突均拒绝。提交复用 ui.patch 的单次事务，changed 结果仍是 saved:false；用返回的当前 revision 显式 asset.save 后，再发下一笔 authored 事务。Undo 走原有命令栈。
复制式内容烘焙在目标 WidgetAsset 中，无额外运行时 StyleAsset 依赖。运行时独立 row/menu 模板需真实依赖或显式 BuildProfile roots。

## Runtime / Lua

```lua
local hud = ui.get_scene_hud()
local rows = hud:create_list("InventoryItems", Widget("project://Widgets/InventoryRow.alasset"))
assert(rows:is_valid() and rows:set_keys({"sword", "potion"}))
local sword = rows:find_item("sword")
sword:find_text("Name"):set_text("Sword")
sword:find_button("Use"):on_click(function() print("use sword") end)
local slider = hud:find_slider("Volume")
slider:set_value(0.75)
hud:find_check_box("Hints"):set_checked(true)
local feedback = hud:find_element("Feedback")
local animation = feedback:fade_to(0.25, 0.2, "out_cubic")
```

列表只接管空 VerticalBox/HorizontalBox。最多128 keys，每key 1..256 UTF-8字节，模板最多128节点/128层，整个Widget最多16384节点/128层。
重复key、错误模板、超容量在变更前拒绝。相同key保留实际对象、GUID、焦点和click channel；移除后重加同key获得新root身份。
按项目数据变动调用 set_keys/setters，不逐帧重建整树。源模板已注册时记录 edit/published revision，reload冲突需销毁旧list并重新创建。
item查找只在本row内，GUID查找使用源模板GUID映射；重名拒绝。列表/row不共享源的可变UIElement，运行时值不写回资产。

Text/Image/Progress/Button/Slider/CheckBox有typed getter/setter和GUID查找；Enabled读取本控件属性，有效继承/visibility/clip用真实snapshot判断。
Slider数据setter按原生有限非空range clamp，CheckBox数据setter不模拟用户输入，两者不发输入通知。真实输入仍走路由/hit-test/focus。

## Ownership / Lifetime / Threading

GameUIService拥有Widget和其中list；UIManager拥有实际动画。完整Widget generation、list generation、key/root GUID阻止stale handle别名。
组件回调中创建的list和tween也归ScriptInstance；borrowed Scene HUD本身不归组件销毁。reload/销毁先失效callback epoch/退订，后清list/tween，再清owned widgets。
回调复制分发仍逐listener核源alive与exact ScriptInstance epoch，不能把Scene/entity key当新实例授权。全部UI操作只在原owner main thread。
异步工作只传值，不保留UIElement裸指针。变更期间同步owner销毁须由list本身完成延后清理，不丢清理请求。

## Presentation / Failure / Validation

fade_to/translate_to/scale_to复用UIAnimationSystem的presentation，duration 0..60秒；ease为linear/in_quad/out_cubic/in_out_cubic。
动画用真实UI时钟，game pause/time_scale不停止；fade不改变hit-test或visibility，不承诺group opacity。相同target/property启动新动画替换旧动画。
读取实际opacity_multiplier/translation_offset/scale_multiplier，cancel/complete调用真实系统；state只有playing/inactive/invalid_target，不保存虚构完成历史。
reset_presentation只复位选择的presentation属性，不修改布局或 authored source。

新native/局部NoLua、真实MCP authoring+layout/binding修复、动画图像/数值与实际Cook/官方Player已完成owner验证；receipt索引见progress.md。
旧M1/M2无影响证据按精确scope复用。此文档描述当前实现契约，不代表M3 PASS，也不替代Integration approved_glue最终复审。

## 动态几何与真实输入证据

translation/scale presentation会更新Widget的几何观测token，即使measure/layout缓存无需重建。ui.interact仍要求精确当前layout_revision。
读snapshot到调用之间发生动画时，layout_revision_conflict且applied/consumed/clicked全false是零副作用拒绝，不能把它放宽为成功。
需要持续动画期间操作时可沿真实宿主键盘导航/Submit，以公开snapshot核焦点、同run_instance和新增sequence的UI click/业务事件验证。
本任务driver不改变生产token检查，也不把真实按键说成semantic pointer receipt。两个独立单击也须尊重Widget原有400ms双击窗口。

## 验证边界

public08复用03已通过且源码hash匹配的authoring，fresh进程重开资产并完成全部runtime；动画截图保留原始PNG/hash与独立ROI差值。
实际Player使用01成功Cook包的精确inventory复制，03fresh运行/模块复查/抓帧/naturalexit0；3个任务Assets目录运行时不可用并按hash恢复。
MacType与Sogou桌面注入仅使用现有PlayerRun.desktop_modules按实际path+SHA记录；未知模块和suite组件替代仍拒绝，不更改系统服务。
NoLua仅证明实际ScriptUI.cpp/generated TU/consumer在宏0且无Lua PCH下编译，不是wholeEngine NoLua；本次Cook/Player只属S3 M3域验收，不是S4。
