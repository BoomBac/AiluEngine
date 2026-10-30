# M3 · 编辑器外壳、工具栏、Tab 与状态栏

**Prerequisite:** M2=PASSED。**Exit Gate:** M3=PASSED 才能开始 M4。

## Purpose

把真正的编辑器基础框架改造为 B-1 的扁平视觉：40px 顶部 Toolbar、34px 主 Workspace Tab、32px 常规面板 Tab、24px 底部 StatusBar。**不重排或新增 Workspace 行为**，仅调整现有 Widget 的真实 UI 和布局计算。

## Scope

- 顶栏品牌/菜单/文件操作在左、播放控制在中、项目与性能信息在右；按钮、图标、间距按参考稿调整。
- 区分 `DockWindow` 标题、普通 `DockTab`、Workspace 根 `DockTab` 三种高度和样式。
- Workspace 视觉：暖灰基底、激活浅色 Tab + 顶部 2px 橙线、非激活与悬停状态、实际 Tab 关闭按钮风格。
- 普通面板：32px 扁平标题、底边线激活状态，淡色分隔；尽可能弱化粗重箱型边框。
- StatusBar 24px 深底浅字、实际 Ready/Scene/Selection/FPS 数据，保持 Play/Prefab 模式表达。
- DPI 与编辑器主 Dock 区宽高的几何一致性，防止 SceneView RT 与 Dock 输入区域错位。

## Non-goals

- 不在本阶段实现「Open in Workspace / Restore / Drop」行为（M4）；可有禁用/隐藏入口，不能做无响应的假按钮。
- 不改变左侧面板/Inspector 的内部结构，不重写 SceneView 实际内容。
- 不将 `DockWindow::kTitleBarHeight` 简单替换为 32/34 常数。

## Architecture Constraints

- 现有 `DockWindow.cpp` 通过 TitleWidget 和 ContentWidget 分离绘制，并在多处使用 `kTitleBarHeight - kTitleContentOverlap` 计算内容偏移；必须把所有相关坐标、命中与 Layout 一致迁移。
- `DockNodeTabItem` 内容偏移也依赖标题栏高度；同一 DockNode 内不能采用不一致计算口径。
- Workspace 根节点由 `DockManager::EnsureMainWorkspaceTabs()` 建立，`EDockWindowFlag::kKeepTabBar` 表示根 Tab 宿主；样式区分可用**根类型/标志/宿主语义**，不能只比较 Tab 标题为 `Workspace` 字符串。
- 保持 `OnDemand`、纹理缓存与 UI invalidation 的性能设计；几何参数改变时完整 LayoutAndPaint。

## Baseline

- `Editor/Inc/Dock/DockWindow.h` `inline static const f32 kTitleBarHeight = 20.0f;`。
- `DockWindow.cpp` `DockWindow` ctor、`Update()`、`DockTab` ctor、`AddTabItem()`、`Update()` 多处读取该常量。
- `DockManager.cpp` `DockNodeTabItem`、`DockNode::UpdateLayout`、Workspace 包装依赖标题或内容 Offset。
- `EditorLayer.cpp` 顶栏 `EditorToolbar` 与 `EditorStatusBar` 已用 `UI::Widget` 且 OnDemand；`SetMainDockArea({0, toolbar_height}, {window_width, window_height - toolbar_height - status_bar_height})`。
- HTML 目标：40 / 34 / 32 / 24px，首行左右对齐、播放居中；界面背景为淡暖灰，StatusBar 依旧黑底。

## Target Outcome

即使当前业务面板还是旧布局，整个编辑器的顶部、Dock 标题、Workspace Tab、底部状态条也已呈现 B-1 视觉，且点击/拖拽/切换操作区域与显示区域一致。

## Relevant Files

- `Editor/Inc/Common/EditorStyle.h`（M2 已有 B-1 Token，必要时扩尺寸字段）
- `Editor/Inc/Dock/DockWindow.h`、`Editor/Src/Dock/DockWindow.cpp`
- `Editor/Inc/Dock/DockManager.h`、`Editor/Src/Dock/DockManager.cpp`
- `Editor/Src/Widgets/EditorLayer.cpp` / `.h`
- `Editor/Src/Widgets/RenderView.cpp`（若视口使用固定标题偏移）
- `reference/design-spec.md`、`reference/b1_html/Alt.dc.html`

## Milestones

M3 仅外壳视觉与高度；M4 再实现 Workspace 功能和默认面板布局。

## Implementation Tasks

### T1. 拆分语义几何常量

- 梳理所有 `kTitleBarHeight`、`kTitleContentOverlap`、Dock Tab root、高度 + padding / 画布偏移、吸附提示区域、Tab hitbox。
- 将尺寸来源拆成例如 `window_title_height`、`panel_tab_height`、`workspace_tab_height`，主 Toolbar 和 StatusBar 沿用 `g_editor_style` 既有字段。
- 为内容偏移集中封装一个被 Window/Tab/Node 共用的查询方法（可按类型/上下文决定是否扣标题），不能在三处手写新数字。
- 先修正几何，再接颜色；编译并点击验证标题拖动与内容区域不相互覆盖。

### T2. 真 Toolbar 改造

- 更新 `EditorLayer.cpp` Toolbar 布局，构成三个逻辑区：左 Logo/标题 + 菜单/Open/Save，中 Play/Pause/Stop，右 项目名 + 真实性能指标。
- Play/Pause/Stop 仍调用原来的真实业务回调；严禁为了版式覆盖旧函数或引入硬编码状态。按钮在非运行中状态合理 disabled/active。
- 中间播放控件按**整个窗口中心**对齐，不能因两侧宽度不同偏移；狭窄窗口采取降级：隐藏次要标签或折叠，保证 Play 和保存可操作。
- 不要求 M3 新建所有参考 SVG 图标；允许现有图标，但尺寸/基线/颜色与样式一致。

### T3. 真 DockWindow/Tab 改造

- 修改 Dock 背景、顶部标题、焦点/hover、Tab 激活橙线；减少无意义厚边框和间隙，不使用重阴影来划分每个面板。
- Workspace 根 Tab 用高度 34、相应外观；普通面板 Tab 用高度 32；关闭按钮按 22px 区域处理，保留原关闭行为（M4 再调整 Workspace 退出语义）。
- 测试 `SceneView`、`GameView`、浮动窗口、单标签宿主、多标签宿主、不同 Split 均能按预期隐藏/显示标题并正确计算内容。
- 确认 RT/RenderView 只受可用内容区域变化影响，不发生裁切、输入拾取坐标变化。

### T4. StatusBar 与动态状态

- 高 24px、暗底浅字；状态、Scene、Selection 等数据读取现有来源，不能固定写 `Ready`、`pref_test`、`62.7 FPS`。
- Play / prefab 模式状态必须可辨认，不能因 B-1 视觉完全丢掉之前的状态语义。
- 从 1920×1080 缩到 1280×720，底部状态可省略非关键次要数字，但不遮挡左侧 Ready/错误状态。

## Acceptance Criteria

- [x] 1920×1080 下 Toolbar 40px，Workspace 34px，普通 Tab/面板标题 32px，StatusBar 24px，布局前后无重叠/透明缝隙。
- [x] B-1 外壳主色板、Tab 激活橙线、统一低对比细分隔正确；焦点/悬停可分辨。
- [ ] 【沿用用户暂缓】原生 Play/Stop/Save、窗口标题关闭、Tab 点击、窗口拖拽；真实回调保留。既有 Open/Pause 占位按钮显示 disabled，未声称业务已实现。
- [x] DPI 96 下三尺寸 resize 的实际 Dock/viewport 几何及源图边界一致；125%/150% 和原生拾取未测，不宣称通过。
- [x] 深色预设回切后所有外壳控件有合理样式（不需在 Dark 使用 B-1 几何完全相同）。
- [x] 纹理缓存开启/关闭时都有正确刷新。
- [x] 编译、最终屏幕外后台截图、数值分析及交互暂缓清单记录在 progress。

## Validation

- 在相同分辨率抓主题 B1 的主窗口 PNG；标记各层 Y 边界与各宽度，证实高度；截图左/中央/右三组。
- 手动：拖拽窗、切 Tab、resize、移动浮动窗、窗口 Ctrl/Alt 快捷操作（以工程现有行为为准）。
- 与旧 Dark 回切对比按钮和文字对比度；观察 EditorLayer `EditorToolbar` / `EditorStatusBar` OnDemand 是否缓存旧色块。
- 发现 GPU 画面偏移/点击错误则 M3 FAILED，不要留到 M7。

## Decision Log

- 执行后记录最终语义高度 API、Workspace 识别方式和响应式规则。

## Surprises & Discoveries

- 现有 `DockNodeTabItem` content offset 与 DockTab 高度存在交叉耦合，需要特别注意。

## Known Follow-ups

- M4 实现顶层 Workspace 的真实操作入口与默认 Split 结构；M5/M6 替换面板内部深色硬编码。

## Outcomes

- M3 PASSED（沿用 D010/D015 的非交互范围）；最终证据、原生交互暂缓、高 DPI 未测范围详见 progress.md 的 M3 Validation。
- 完成 40/34/32/24px、host title height / ContentOffset、真实 Toolbar 三组、实色激活线、状态栏对比、视口源图一致性。
- 最终两进程均屏幕外后台捕获；两种缓存模式各 7 图，Debug 编译与主题回归通过。本轮未开始 M4。

## Resume Protocol

确认 M2 Gate，仅读当前文件和相关源码；完成 M3 测试通过后转 M4。
