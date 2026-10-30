# M4 · Workspace 行为与默认 Dock 空间结构

**Prerequisite:** M3=PASSED。**Exit Gate:** M4=PASSED 才能开始 M5。

## Purpose

将 B-1 的顶层 Workspace 栏落实为**真实 Dock 行为**：普通窗口可提升为 Workspace Tab 全屏编辑、可恢复到原位置；能拖入；默认布局接近 B-1 的左/中/右结构；重启、Reset Layout 不丢状态。

## Scope

- 确认/扩展 `DockManager::EnsureMainWorkspaceTabs()` 和 `DockNodeTabItem`，让主 Workspace Tab 与普通 DockTab 保持同一交互模型。
- 从 Window/Panel Header 提供 **Open in Workspace** / **Restore from Workspace** 功能；重入、重复调用、安全退出。
- 实现顶层 Tab 切换、关闭行为、拖拽目标提示和恢复语义；不破坏 floating Dock。
- 新的默认布局及安全 Reset Layout；用户原有 `dock_layout.json` 若有效，首次启动不强制替换。
- 新增 44px 左侧 Editor 工具轨道的**外壳占位/真实入口**；左侧具体 WorldOutline / PlaceActor / Output 业务样式 M5 完成。

## Non-goals

- 不新增完全独立的 Workspace 布局引擎或第二套 tab 模型。
- 不覆盖已有用户布局，不用硬编码固定位置把当前 Dock 按钮画死。
- 不在本 M 修复 Inspector / AssetBrowser 具体内容视觉。

## Architecture Constraints

- 保持 `DockManager` 的 Split / Tab / Leaf 及 `_window_placements`、节点持久化；只新增必要的 Workspace 恢复元数据或临时原位记录。
- 恢复**必须回到有意义的位置**：原节点仍有效时回原父节点及原次序；原位置被用户改变/关闭时回到约定的 fallback Dock 区，而不是丢失 Window。
- 准确区分三个动作：`CloseWindow`（业务窗口正常关闭）、`CloseWorkspaceTab`（如果是临时最大化则恢复）、`ResetLayout`（有确认并备份）。
- 复用既有 UI 事件与 Dock 拖放命中系统；在窗口跨 Workspace 移动时保持原 Widget 对象和 GPU 渲染/资源状态，避免两份相同 SceneView 实例。
- Workspace Tab 仅识别顶层 MainRoot/`kKeepTabBar`；不可凭 `GetTitle()=="Workspace"` 决定规则。
- 44px rail 不应占用普通业务 DockWindow 实体空间；可由 EditorLayer 的原生 Widget 绘制，并调整主 Dock 区起点/宽度；需跟随缩放并正确处理鼠标命中。如果已有类似 rail 设施则复用。

## Baseline

- `Editor/Src/Dock/DockManager.cpp` `EnsureMainWorkspaceTabs()`：找到 `kFullSize` main_root，包装为 `kTab | kKeepTabBar`，内部加入 `DockNodeTabItem`。
- `DockManager::DockManager()` 读取 `Editor/dock_layout.json` 的 `_node_data_array` 与 `_window_placements`；析构时写入，故 Reset Layout 需要安全清理内存并维护退出写回语义。
- `DockTab::RemoveActiveItem()` 和 `DockWindow::RequestClose()` 当前已有移除/关闭路径；新 Workspace 退出不能简单复用 RequestClose。
- B-1 内容区宽度模型：44px rail + 268px left + flexible center + 320px right，中央底部资源区默认高约 244px；这些是**默认比例参考**，不是不可调整约束。

## Target Outcome

用户在当前编辑器可以：WorldOutline/Inspector/SceneView/AssetBrowser 点击“展开到 Workspace”→ 新顶层 Tab → 交互 → 关闭 Tab 或点击还原 → 返回原 Dock 区；拖拽窗口进入 Workspace 目标成功；恢复后保存/重启依然可工作；Reset Layout 回到 B-1 结构。

## Relevant Files

- `Editor/Inc/Dock/{DockManager,DockWindow}.h`
- `Editor/Src/Dock/{DockManager,DockWindow}.cpp`
- `Editor/Src/Widgets/EditorLayer.cpp` / `.h`（主 DockArea、工具轨道）
- `Editor/Src/Widgets/RenderView.cpp`（窗口移位后输入与 RT）
- `Editor/Res/UI/*B1*.json`（M2/M3 新建的主题字段）
- `reference/design-spec.md`

## Milestones

当前 M4 完成 Workspace 操作与布局拓扑；左/右业务 UI 后续 M5/M6。

## Implementation Tasks

### T1. 定义 Workspace 操作与状态约束

- 先梳理当前 DockNode 生命周期、索引/Ref、tab title、`_window_placements`、`RemoveActiveItem()`、`ActivateDock()`、节点回收与 `_roots` / `_float_nodes` 的 ownership。
- 基于现有类添加薄 API（**建议语义**，实际接口按现有约定）：`OpenInWorkspace(DockWindow*)`、`RestoreFromWorkspace(DockWindow*)`、`IsWorkspaceWindow(...)`、`ResetDefaultLayout()`。
- 恢复记录不能持有生命周期已失效的裸父节点指针；优先用可校验 persistence id、节点 id 与安全引用/恢复策略。
- 多次 Open / Restore 为幂等；窗口关闭时清理暂存状态。工作区主动拖到新 Dock 位置应更新恢复目标或明确保持新的归属，不能意外跳回旧布局。

### T2. 正确挂载 Workspace Tab

- 从 DockWindow 标题右侧按钮或菜单触发 Open/Restore；Tab 切换使用 DockTab 现有 ActiveItem / ActiveIndex。
- `CloseWorkspaceTab` 的规则：临时展开窗口默认执行 Restore；用户确实要关闭时应有明确传统关闭路径；普通工作区内容 Tab 不应被误删整个根 Dock 树。
- 优先复用当前 DockManager `DrawPreviewDockArea`/`EndFloatWindow` 等投放链路，为 Workspace bar 增加正确命中与 drop ghost；不要另写一套无法支持浮窗的 drag controller。
- 窗口悬浮/拖动/拖回大屏 Workspace 前后保持鼠标捕获、焦点与输入顺序。

### T3. B-1 默认布局建造与安全重置

- 引入最小的**代码构造默认 Dock tree**或版本化布局模板，保留旧用户文件；无文件时才采用新默认，另提供 Reset Layout 手工触发。不要直接提交一份仅适合开发者窗口大小的不可兼容 `dock_layout.json` 作为唯一方案。
- B-1 初始结构应包括左侧多个面板（WorldOutline/PlaceActor/Output）、中央 SceneView/GameView + AssetBrowser、右 ObjectDetail；默认比例按可用宽高计算，支持可拖动 Split。
- Reset Layout 应备份原布局（例如带时间/版本的文件），在**当前运行期**安全销毁/重建或明确走受控重启流程；防止析构时把旧布局再次写回覆盖重置结果。
- Workspace 顶层有效且可恢复：reset 后 Workspace Tab 仅保留必要默认项，不叠加重复 Tab。

### T4. 44px 工具轨道

- 在主内容区单独为 Editor UI rail 提供 44px（高与 Toolbar/StatusBar 协调）；轨道内真实入口可以是 Outline / PlaceActor / AssetBrowser / Settings 的切换或激活，调用 `DockManager::ActivateDock()`，并提供活跃态。
- 轨道不吞 SceneView / Splitter 的键鼠，窗口缩小时保留至少最关键几个入口。Rail 颜色/图标等复用 M2 Token。
- 不允许工具轨道永久占满左 Dock 268px；它是与左面板相邻的窄栏。

### T5. 交互与恢复矩阵

- 打开 SceneView 为 Workspace → 在 SceneView 内选择对象/操纵相机 → 退出恢复；验证拾取准确。
- 打开 ObjectDetail 为 Workspace → 修改属性/Undo/Redo → 退出恢复；验证数据不丢。
- 打开 AssetBrowser 为 Workspace → 选中、重命名、资源拖放 → 退出恢复；验证同一窗口状态。
- 测试 Tab 多开、Tab 顺序、切换、重复关闭、浮动窗跨窗口拖拽；保存退出、重启恢复。
- `Reset Layout` 测试：先改动布局、手工 reset、退出重启，结果仍是 B-1 结构；可恢复备份旧布局。

## Acceptance Criteria

- [x] 正常主 Workspace 存在；实时 Editor RPC 确认根 Dock tab 管理激活/绘制，不是额外 overlay。
- [x] SceneView、ObjectDetail、AssetBrowser 可通过 Workspace API Open/Restore；重复 Open/Restore 无重复窗口或状态丢失，Editor 正常退出。
- [x] 源码检查确认 transient Workspace Tab 的关闭请求走 Restore，普通 Workspace 项不可按 transient 关闭。
- [ ] 【沿用 D010/D015 用户暂缓】原生 Workspace / 普通 Dock / floating 的鼠标拖放、drop hint、Tab 点击及关闭按钮动作；未用 API 冒充原生输入验收。
- [x] B-1 默认左/中/右布局、资源区初始高度及 44px rail 实测符合目标；splitter 拖动输入沿用用户暂缓项。
- [x] 旧布局首启保留；Reset Layout 生成备份，重启后 B-1 模板和 Workspace 拓扑保持。
- [x] 1920×1080 / 1600×900 / 1280×720 的实时几何检查无 rail/left/right 越界或重叠。
- [x] Debug 编译、功能 API 回归、三阶段后台抓帧、PNG 几何/像素分析和运行期文件恢复证据已记录；原生交互暂缓项明确保留。

## Validation

- 使用多轮真实主窗操作验证，尤其测试拖拽过程鼠标捕获和 DockNode cleanup。
- 备份/恢复 `dock_layout.json` 前后 diff；不应产生重复 root 或丢失窗口类型的序列化数据。
- 截图：默认布局、SceneView Workspace、ObjectDetail Workspace、拖拽 hint、Restore 后布局。
- 已有自动化命令能抓图则调用 `render.capture_window`；其他操作无法自动化时逐条手动回归。

## Decision Log

- 记录 Restore 的生命周期/持久化方案、默认布局版本和 Reset Layout 用户确认方式。

## Surprises & Discoveries

- DockManager 只在析构时写布局，需要明确 Reset Layout 运行期和退出写回的一致性。

## Known Follow-ups

- M5 完善轨道与左侧面板图标/内容、右 Inspector；M6 处理中央资产/视图具体视觉。

## Outcomes

- M4 按 D010/D015 用户修订范围通过；原生拖放、Tab 输入、splitter 与关闭按钮交互继续留作非阻塞暂缓项。

## Resume Protocol

M4 已按用户修订的非交互范围通过；继续时读取 M5 执行文件。原生 Dock 鼠标交互暂缓项不视为已通过。
