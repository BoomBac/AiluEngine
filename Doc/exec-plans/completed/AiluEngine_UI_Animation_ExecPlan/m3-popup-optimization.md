# M3 — Popup Lifecycle, OnDemand & Performance

> 前置：**M1、M2 已全部验收通过**　|　这是本 ExecPlan 最后一个 Milestone。

## Purpose

将 Tween/Opacity 在真实交互中落地到可选 Popup 进退场，并系统性验证 Widget 更新、绘制缓存与生命周期安全。所有动画结束后必须回到静态 UI 的正常成本。

## Scope

- `ShowPopupAt` / `HidePopup` 的**可选** enter/exit Transition（优先非模态 Popup）。
- Popup Opening/Open/Closing/Closed 生命周期、关闭幂等与 callback once 规则。
- Popup Group / Focus / Capture / Hover / Modal 等回归（默认路径兼容）。
- 对 `kOnDemand` / Frame Paint Cache / Texture Cache 的专门验证与最小必要修复。
- 性能基准与最终完整交付总结。

## Non-goals

- 不添加通用窗口管理动画框架，不强制所有 Popup 有入退场动画。
- 不实现复杂 Sequence/Parallel DSL；进退场可以简单启动两个独立属性 Tween 并用一个组合完成计数器收尾。
- 不改 Dock/Layout 的实时拖拽交互，不新增 GPU group composition，不能因为动画而强制全 Widget `kEveryFrame`。
- Modal Popup / PopupGroup 特殊路径如果风险较高，继续保持旧即时关闭语义，并明确是否进入首版支持范围；不能为了表面统一破坏 Modal 阻塞行为。

## Architecture Constraints

- 默认 `ShowPopupAt/HidePopup` 行为与旧版一致；进入动画仅在明确配置时生效。
- Popup Enter/Exit 只修改 UI root/container 的 Presentation（Y Offset + Opacity）；不改变 `_position`、布局尺寸或全局拖拽状态。
- Popup 是否仍参与事件、Modal 阻塞、排序、遮罩的时机必须明确。Closing 期间不能继续响应点击，但如需要显示退出帧，其绘制与 backdrop 不能突然消失。
- 关闭请求必须幂等（重复 Hide 不重复入队、回调、释放）；延迟销毁对象由 UIManager/PopupEntry 持有，不能仅由 Animation 回调捕获悬挂 Widget 裸指针。
- 强制关闭路径（应用退出、父窗口销毁、manager shutdown）必须能立即完成清理、取消动画，不等待未来帧；绝不异步后台补做。
- 动画空闲时不允许引入持续 Paint Invalidations / Update；优化只能基于真实 profiler 数据，避免过度设计新的 Cache 系统。

## Baseline

- `UIManager::ShowPopupAt()` 创建 `Widget` 和 `Canvas`，可给非模态内容包 `Border`；调整屏幕内位置，注册并置顶。
- `UIManager::HidePopup()` 当前立即 `pop_back`、隐藏、`UnRegisterWidget()`、加入 `_pending_popup_destroy`、执行 `_on_close`。
- `HidePopupGroup(group_id)` 从 Popup 栈中查找符合 Group 的条目并关闭；存在分组/嵌套菜单语义。
- `Widget::Destory()` 清理 `_root`；UIElement 析构会调用 `UIManager::OnElementDestroying()`。
- `UIRenderer::Prepare()` 判断 `NeedsUpdate()`，并根据 `IsPaintCacheDirty()` 走 Paint Build；`Widget::InvalidatePaint()` 标记 Texture Cache Dirty 与 Frame Cache Invalid。
- `UIRenderStats` 已记录 `_ui_widget_update_executed_count`、`_ui_widget_update_skipped_count`、`_ui_layout_count`、cache hit/miss、Paint Build 耗时等指标。

## Target Outcome

- 普通菜单 Popup opt-in：Enter 透明度 0→1 + Y 6px→0，用时 0.15–0.18s；Exit 透明度 1→0 + Y 0→4px，用时 0.10–0.14s。参数由配置提供；值是**推荐示例**而非硬编码规范。
- 原有调用未启用动画时继续即时关闭；ESC/点击外部/代码调用/Popup Group 关闭顺序不变。
- Closing 中能看到退出动画，但交互状态马上解除或屏蔽，OnClose 在真正释放的最终化时恰好触发一次（默认无动画依旧调用即刻）。
- 动画完成后 `ActiveCount()` 回落到 0，`kOnDemand` Widget 的 Update 和缓存 Build 回归静止状态。

## Relevant Files

- `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp`（`PopupEntry`、`ShowPopupAt`、`HidePopup`、`HidePopupGroup`、`OnElementDestroying`）。
- `Engine/Inc/UI/Widget.h`、`Engine/Src/UI/Widget.cpp`（`SetUpdateMode`、`NeedsUpdate`、`InvalidatePaint`、`Destory`）。
- `Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`（`Prepare`、Frame Paint/Texture 缓存、Perf Stats）。
- `Engine/Inc/UI/Container.h`、`Engine/Src/UI/Container.cpp`（Popup Frame/Canvas/ScrollView）。
- 编辑器现有上下文菜单、下拉菜单、通知等实际 Popup 调用点（执行时用 `rg "ShowPopupAt|HidePopup|HidePopupGroup"` 搜索，不凭猜测增改）。
- M1/M2 的 UI Animation 实现与测试场景。

## Milestones

本文件只包含 M3，按 M3-0 → M3-1 → M3-2 → M3-3 → M3-4 执行。

### M3-0：Popup 关闭链路审计

1. 搜索全部 `ShowPopupAt/HidePopup/HidePopupGroup` 调用点和 `GetPopupWidget`、`GetModalPopupWidget`、`_popup_stack`、`_pending_popup_destroy` 使用点。
2. 建立关闭矩阵：外部点击、ESC、Button 点击、子菜单打开/关闭、Group 关闭、Modal 返回、应用退出；明确哪些路径允许动画，哪些必须瞬时清理。
3. 确认 Popup 的 root（可含 Canvas + Border）和真正需要动画的视觉内容；Tween 不应改 Widget 绝对位置计算，避免超出屏幕约束/HitTest 偏移。
4. 明确 `OnClose` 回调的兼容性：默认即时关闭不变；仅 opt-in Exit 时延迟到最终关闭。记录到 `progress.md`，提醒调用方不能依赖“调用 Hide 的当下已经释放”这一假设。

**阶段检查**：写出 5+ 条关闭路径与对应状态转移；特列一个无需动画的强制销毁路径。

### M3-1：可选 Enter/Exit 与状态机

1. 为 `PopupEntry` 增加轻量状态 `Opening/Open/Closing` 或等价状态字段、动画配置及一次性 close callback gate；不引入另一个通用 Popup 框架。
2. 将“开始关闭请求”与“真正清理 Widget / 执行 on_close”拆开：可选 Exit 时设置 Closing、阻止重复处理、启动 Alpha + Offset，完成时走一个 `FinalizePopupClose`；无动画直接 Finalize。
3. Enter 初始化时必须在首次可见绘制之前写入 starting Presentation（opacity 0/offset 6px），不能先闪现一帧完整 Popup。
4. Closing 时停止 Popup 输入，但保留绘制；如果已被内部事件捕获，立刻释放 Capture/Focus/Hover；遮罩排序不能突然跳变。对于 Modal 首版建议仍用旧即时关闭，待覆盖测试后再选做 animated Modal。
5. 用 Popup Entry 的稳定 ID / generation 校验动画完成回调，或者 Manager 延迟队列记录 ID。回调里不得裸捕获失效的 `Widget*`。
6. 关闭中再次 Show/Hide 或重复回调必须被安全处理；强制 shutdown 跳过退出动画，取消 Handle、立即 Finalize。

**阶段检查**：显示 50% 时关闭 -> 由当前 Present 值自然进入 Exit；连续调用 Hide 三次只触发一次 `on_close`，释放一次 Widget，无 UAF。

### M3-2：分组/模态/交互回归

1. `HidePopupGroup` 避免在遍历中复用已改变的 `_popup_stack` 迭代器；对多个 Closing Popup 的顺序和最终释放做确定性处理。
2. 确认 Popup Group 子菜单关闭与父菜单保留逻辑，与 `IsPointInsidePopupGroup`、`EnsurePopupWidgetsOnTop` 不冲突。
3. 关闭后 Capture/Focus/Hover / `_prev_hover_path` 正确清理，Closing 的视觉位置不会成为新的 HitTest 区域。
4. Modal 的遮罩和阻断语义优先于动画；如果只实现非模态动效，必须确认 Modal 仍然瞬时工作，保持 API 行为完全兼容。
5. Window 关闭/切换、连续打开大量 Popup、父节点销毁、Manager Shutdown 时不留 `PopupEntry`、Handle 或 `_pending_popup_destroy` 的孤儿对象。

**阶段检查**：普通菜单→子菜单→分组关闭、Modal 打开/退出、跨窗口 Popup、快速重复 ESC/点击外部均通过。

### M3-3：OnDemand / Cache / Perf 诊断

1. 基于 `UIRenderStats` 加入（如缺少）动画 Tick 数、活跃数、每帧样本次数、被动画唤醒 Widget 数；不要引入高频 Log。
2. 记录静止基线：1000 个静态 Button（无 hover），`kOnDemand` 模式，统计稳定区间 `_ui_widget_update_executed_count` / `_ui_layout_count` / Cache hit/miss / Paint Build。
3. 测 100 个同时 Tween：Transform、Color/Opacity 分开统计，确认 `InvalidateTransform` 的递归开销；必要时做最小局部优化，不能默认全体动画低成本。
4. 测 10 次 Popup Enter/Exit：观察 Popup Stack/ActiveCount/Render Cache 是否恢复；动态过程 Paint Cache miss 是预期，结束后必须恢复命中。
5. 对比“不开启动画的原始 UI 与添加动画模块后”的 idle 开销，至少记录配置、元素规模、样本帧数、平均值、P95。无法运行时标明未测并视为未通过。
6. 严禁每帧调用 `SetUpdateMode(kEveryFrame)` 作为绕过方案；若 Paint-only Animation 无法正确刷新，应修复 Paint Dirty 到 Renderer 的路径。
7. 对 `EWidgetTextureCacheMode::kGeometry/kOpaqueTexture/kTexture` 各验证至少一个有代表性的场景；禁用/限制不兼容缓存模式时必须明确说明并提供回退，不可默默显示过期帧。

**建议基准记录**：

| Case | 关键指标 | 预期 |
| --- | --- | --- |
| Idle 1000 Buttons | ActiveCount / UIAnimation Tick / Layout / Paint Build | 无活跃实例，不因动画持续 Dirty；布局/缓存行为与原版相当 |
| 100 Transform Tweens | Tick CPU / Layout / Transform Dirty | 无动画引起的布局重新计算；合理的子树 Transform 开销 |
| 100 Color/Opacity Tweens | Paint Invalidations / Widget Updates / Paint Build | 不触发布局，无漏绘，无持续重绘 |
| 10 Popup Open/Close | Callback Count / PendingDestroy / ActiveCount | 每次最终化一次；关闭后无残留 |
| Multi Frame Cache | Cache hit/miss / Repaint | 播放中能刷新，结束后恢复命中 |

若表现明显退化，先定位具体失效源，再改变实现；不设没有硬件/版本依据的绝对 ms 数字。

### M3-4：验收、示例与交付

1. 一份最小演示包含：Button Theme Transition、Element Move/Scale、Opacity Fade、Popup Enter/Exit。
2. 核对 Debug 和 Release（或项目已有等价配置）能编译；检查静态主题、旧 Widget 保存与载入、编辑器菜单操作。
3. 记录全部新增/修改文件、公开 API、性能结果、已知行为限制与回滚策略。
4. 将文档 `progress.md` 的 Validation 全部勾选为 PASS，记录实际证据和真实提交；完成后才将状态设为 `Complete`。

## Current Milestone

M3-4（实施、Debug/Release 构建及自动化收尾，待用户视觉/原生输入验收）。模块前原始 UI 基线与双主题 Editor 程序化功能检查已取得；本轮实际证据与限制见 `progress.md` / `m3-validation.md`；未全部通过，不标记 Complete。

## Progress

只将真实进度写进 `progress.md`；本 Milestone 结束后在那里写 Final Outcomes。

## Decision Log

需要新增并记录：哪些 Popup 类型可动画；Calling Hide 与 OnClose 的精确相对时机；Closing 是否仍在堆栈中以及如何处理 Group；强制关闭是否同步最终化；Widget Cache 不兼容模式的降级策略。

## Surprises & Discoveries

- 现有 `HidePopup()` 是同步出栈 / 注销 / callback，一旦改为动画关闭会牵连多个同步假设，因此必须 opt-in。
- Widget 自己按需更新，绘制缓存失效则由 Renderer 判断；不得用 `NeedsUpdate()` 的返回值替代 `IsPaintCacheDirty()` 的逻辑。
- 现有 Popup 可能含 Modal BackdropBlur，动画 Alpha 不能承诺是“整组组合透明”。

## Validation

**必须全部 PASS 才能结束此 ExecPlan**：

- [x] 原版 Popup 不启用动画时同步关闭、回调同步、顺序及 Modal query 的程序化兼容回归通过；实际遮罩视觉仍由用户确认。
- [ ] Opt-in Popup 出入场平滑，首次渲染无闪白/闪现，退出时不继续接收输入。
- [x] 重复关闭、关闭过程中再关闭、代码/ESC/外部点击/Popup Group 关闭恰好一次完成并执行回调（Debug/runtime）。
- [x] Popup 内容/Root、host、Manager 销毁/退出后无残留 Entry/Handle（Debug/runtime；坐标 API 不关联外部 anchor owner）。
- [x] `kOnDemand` 在动画结束后能跳过 Widget Update；Paint 缓存恢复命中（实际三缓存及 Popup Geometry 回退）。
- [x] 静态 1000 Button、100 Transform/Color/Opacity、三缓存、10 Popup 及模块前原始 UI 基准已记录；无持续布局/更新/绘制失效，不将 wall 波动解读为固定收益。
- [ ] 混合输入/命中测试/裁切/动态 Style/Theme 热更/Popup Modal 无回归。
- [x] Debug + Release 已编译，CPU/runtime 与真实双主题 Editor 程序化演示通过；人工视觉/原生输入门槛仍保留在上面的未勾项。

## Known Follow-ups

在最终 Outcomes 中仅记录有用户价值且**明确不在当前范围**的项目：LayoutTransition、动画序列编辑、Group Opacity、Spring、对剩余控件批量接入 Theme Transition。

## Outcomes

M3 代码、Debug/Release 构建、CPU/runtime、双主题 Editor 程序化演示及模块引入前原始基线已取得，完整源码/API/回滚与证据见 `m3-validation.md`。用户 M3 实际视觉/原生输入确认尚未取得，不把数值/构建通过当作总体验收，不归档、不创建完成提交。

## Resume Protocol

只读取 README + progress + 本文件；先做 Popup 审计，再做状态机；任何同步语义/Modal 回归都必须先修复，禁止为赶进度跳过；验收完毕后关闭任务包而非自动追加第四阶段。
