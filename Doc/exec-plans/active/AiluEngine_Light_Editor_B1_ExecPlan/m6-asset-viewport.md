# M6 · AssetBrowser、SceneView、GameView 与中央内容区

**Prerequisite:** M5=PASSED。**Exit Gate:** M6=PASSED 才能开始 M7。

## Purpose

完成 B-1 中央区域的高信息密度 UI：底部紧凑 AssetBrowser、上方 SceneView / GameView 与轻量视口工具条，使实际资源、相机和场景可操作且 UI 外观与 B-1 一致。

## Scope

- AssetBrowser 面板 Header、面包屑路径、搜索、资源/文件夹 Tile、选中/hover、图标尺寸、文件树、缩放滑杆等。
- SceneView / GameView 标题 Tab 与视口工具条（2D、透视、Snap、TAA/Debug 等**只展示已有能力**）；将重阴影控制条改为轻量浮层，统一主题。
- 视口 overlay（相机标记、操作标签、小型状态块）的配色/边距和 click-through 行为。
- 中央可用内容区宽度/高度调整后，视口 BackBuffer/RenderTexture 尺寸与拾取坐标正确；底部 Split 初始高约 244px，仍能自由 resize。

## Non-goals

- 不修改场景渲染算法/材质/曝光/反射，只改 SceneView 的 UI 控制层与布局外壳。
- 不替换实际资源图标为设计示意图，不伪造 AssetBrowser 中的资源列表。
- 不改变资产导入/删除/移动/项目根路径约束，除非 UI 事件适配必须调整。

## Architecture Constraints

- `AssetBrowser::_is_list_view` 和 `_icon_size` 当前存在耦合：`IsListView(icon_size) { return icon_size < 60; }`。B-1 的 Tile 需要 44px，而**直接把 `_icon_size` 改为 44 会自动进入 ListView**。必须显式设计视图模式，不允许因样式变化造成模式切换错误。
- 保留 `AssetBrowserContent`、`AssetBrowserOperations`、`AssetImportController` 的业务层；只改控件树/布局/样式。
- 保留 AssetTypeRegistry 的图标与缩略图、预览更新 revision 和 Texture Cache invalidation；不能把真正资产图示替换为固定文件夹/PNG。
- 视口 UI 的鼠标输入捕获必须与相机控制、GameView 输入、Transform Gizmo 和场景拾取隔离准确；overlay 只在控件实际区域获取事件。
- 所有颜色从 B-1 Theme / StyleId 获取，允许 Scene View 半透明 Overlay 但不要让主 Panel 默认为毛玻璃。

## Baseline

- `Editor/Src/Widgets/AssetBrowser.cpp`：`_icon_size=64.0f`（在 `AssetBrowser.h`），`IsListView(_icon_size)` 阈值 `60.0f`，`kIconCellMinWidth=88.0f`，`kListRowHeight=24.0f`。
- `AssetBrowser::RefreshContentLayout()` 用 `cell_width=max(kIconCellMinWidth, icon_size + padding * 2 + gap)`，图标与 label 根据 grid / list 各自排布。B-1 需要约 `68px` 网格项 + `44px` Tile，这两个参数必须在 Grid 模式下可达。
- `AssetBrowser::UpdateEntryVisual()` 存在蓝色/深色 hover/select 常量；B-1 选中是橙边 + 暖浅橙背景。
- `RenderView.cpp` 中存在 `kBackdropBlur` 视口 UI 控制相关代码；审查实际用途，改造时勿破坏其背景捕获和 RenderTexture。
- `reference/design-spec.md`：SceneView 中间主区域最大化；底部 AssetBrowser 默认高约 244px；Tile 44×44px、网格项 68px、面板 Tab 32px。

## Target Outcome

中央大 SceneView 表面简洁、工具按钮紧凑，画面不会因为 UI Chrome 变化而被错误裁切；AssetBrowser 在 Grid 模式下以 44px 视觉图块、约 68px 布局步进显示真实资源；资源选择、拖拽、搜索、缩放、列表模式及资源操作都正常。

## Relevant Files

- `Editor/Inc/Widgets/AssetBrowser.h`、`Editor/Src/Widgets/AssetBrowser.cpp`
- `Editor/Inc/Widgets/AssetBrowserContent.h`、`AssetBrowserOperations.h`、`AssetImportController.h`
- `Editor/Inc/Widgets/RenderView.h`、`Editor/Src/Widgets/RenderView.cpp`
- `Editor/Src/Dock/DockWindow.cpp`（只为诊断 M3 的 Tab 外壳，不在本阶段重构）
- `Editor/Inc/Assets/AssetTypeRegistry.h`、`Editor/Src/Assets/*`（定位图标/缩略图来源）
- `reference/design-spec.md`、`reference/b1_html/Alt.dc.html`

## Milestones

仅 M6 中央区域；M7 再统合全窗口验收。

## Implementation Tasks

### T1. 明确 Grid/List 模式独立性

- 找出 `_icon_size`、`_is_list_view` 所有读写、滑杆、保存/加载布局、资源缩略图更新路径。
- 允许 Tile Size=44 且 `_is_list_view=false`。建议：显式 Grid/List enum（或现有 bool 保留）+ 独立 IconScale，不再仅以 <60 阈值推导显示模式；兼容旧布局配置读取（旧用户的 icon_size=40 若过去代表 ListView，要有合理迁移）。
- 将默认 B-1 Grid 尺寸与间距设置为 44px tile / 68px cell，仍允许用户用滑杆调大；当窗口窄到不足两列时自动单列，但**不暗自切换列表**。
- 切换 ListView 后 24px 行高与 18px 列表图标仍可用，用户显式模式选择与布局保存生效。

### T2. AssetBrowser 样式与真实操作

- 标题、目录面包屑、搜索、工具按钮、资源图标框、文件夹背景、文件名两行/截断按 B-1 实现。
- 选中 Tile border = accent，软选中 halo = accent_soft，文件名强调; hover 明确但不过度卡片化。
- 图标真正来自 `AssetTypeRegistry::GetIcon()` / 资源预览纹理，不强制所有资源显示一枚通用图标。
- 维持鼠标范围选择、Ctrl/Shift 多选、右键、拖拽、移动/复制、删除确认、重命名和资源拖入场景。
- 避免每帧 `RefreshContent()` 重建所有 Asset Widget；仅变化时更新 Theme style / thumbnail revision。

### T3. SceneView/GameView UI 与交互

- 复用现有 RenderView 的显示/工具栏功能；按浅色 B-1 设计减轻背景：视口上方有紧凑按钮，非模态悬浮控件采用不透明或高对比度浅浮层。
- 当前有能力的 2D / XY / Persp / Snap / AntiAliasing / Motion Debug 等工具保持真实 Toggle 状态和响应；**没有的功能不创建假按钮**。
- SceneView / GameView Tab 切换后 Gizmo、相机轨道、快捷键、选择拾取、Scene Toolbar 仍可用。
- 窗口放大 Workspace、回 Dock、面板上下拖 Split 后 RenderView viewport 更新大小与渲染目标同步；无延迟一帧造成显著黑框/拾取漂移。

### T4. 窄窗、稀疏/超大资源集与缓存

- 1280×720 / 1600×900 / 1920×1080 测中央内容区、scroll 与 Tile 自动换行。
- 至少测试空资源目录、混合资源（texture、sprite、scene、material、script）、大量资源目录与缩略图延迟生成。
- 使用 Theme 切换和 hover/选中重复触发，观察 `AssetBrowser` Texture Cache 是否更新正确、有无旧底色残留。

## Acceptance Criteria

- [x] 默认 B-1 Grid 同时满足 44px 图块、68px 项宽、可读名称；视图模式不再由 `_icon_size<60` 推导。
- [x] 显式 List/Grid 切换、重启后视图偏好保持；旧布局缺字段时采用 Grid/44px 默认值。
- [x] 混合资产真实图标、搜索、选择和 Ctrl 多选有运行证据。`[D010/D015 deferred]` 原生拖放/移动复制、重命名、删除确认。
- [x] SceneView 工具条 2D/Persp 实际响应，B1/Dark 视觉匹配；GameView 空状态正确且完整显示。
- [x] 三个窗口尺寸下 RenderView/backbuffer 几何与输入尺寸同步、无画面黑边或坐标尺寸偏移；`[D010/D015 deferred]` 场景拾取、相机轨道与 Gizmo 原生输入。
- [x] 1280×720 下资源搜索、Grid/List/Size 和视口工具均可见且在窗口范围内。`[D010/D015 deferred]` 滚动与快捷键拦截专项交互。
- [x] B1/Dark 回切、Debug 构建与截图/功能证据完整；未验项目见 revised-scope limitations。

## Validation

- 实际截图：默认中央面板、Asset Grid 44px、Asset List、资源选中、SceneView Workspace、GameView、1280×720 溢出边界。
- 已执行原生搜索、选择、Ctrl 多选与缩放控件输入；资源拖放到 Inspector/SceneView、移动复制与幽灵拖拽检查按 D010/D015 暂缓，未伪报通过。
- M6 功能验证必须包含 `_icon_size=44 + Grid` 的明确结果，避免出现视觉修改导致模式变化的隐性回归。

## Decision Log

- D018：Grid/List 是独立持久化 bool，`_icon_size` 只控制 Grid 尺寸；默认 44px，旧 Layout 缺字段时 Grid/44px 回退。旧代码没有序列化图标尺寸，未观察到需把历史 40px 转换成 List 的已有数据。
- D019：AssetBrowser 选中态与 SceneView toolbar 从当前 UITheme tokens 取色；视口浮层改用浅色 Color brush，不使用默认面板 blur。

## Surprises & Discoveries

- 原版 `_icon_size<60` 表示列表；设计稿 44px Tile 会触发隐藏行为，需要显式解耦。

## Known Follow-ups

- 全窗口视觉偏差、性能指标、用户体验统一留 M7 清理；不把未经验证的低阶渲染优化混入 M6。

## Outcomes

- M6 Gate = PASSED（D010/D015 修订范围）；证据与延后项记录于 `progress.md` 的 M6 Validation。

## Resume Protocol

M6 Gate 已按 D010/D015 修订范围 PASSED；下一阶段读取 M7 执行文件。
