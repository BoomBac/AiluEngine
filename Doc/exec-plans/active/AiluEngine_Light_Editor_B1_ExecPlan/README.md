# AiluEngine B-1 浅色编辑器改造 · ExecPlan

> Status: **M6 PASSED (D010/D015 USER-REVISED SCOPE; TOOLBAR DRAG FOLLOW-UP VERIFIED; ASSET DRAG/RENAME/DELETE DEFERRED)**  
> Owner: Codex / implementation agent  
> Target: Windows AiluEngine Editor（自研 UI + Dock）  
> Design source: `reference/b1_html/Alt.dc.html`（**只作为视觉与交互参考，不作为运行时代码**）  
> Source baseline: 对照 2026-10-29 用户提供的 `AiluEngine_Source(20261029-023057).zip` 和 GitHub `BoomBac/AiluEngine` `master` 目录检查；执行前应以工作树最新内容再次核实。  
> **Gate: 每个 Milestone 必须独立验收并在 `progress.md` 记录证据，未通过不得进入下一阶段。**

## Purpose

在**不替换现有 UI 后端、不破坏 Dock 与编辑器业务功能**的前提下，将运行中的 AiluEngine 编辑器主窗口改造成与 B-1 HTML 参考稿一致的**浅暖灰色、扁平、紧凑、信息密度高**的新版界面。保证最终结果是可编译、可运行、可截图、可交互的真实编辑器，而非静态原型。

## Scope

1. 主题加载、切换、热重载、序列化兼容与 OnDemand UI 缓存失效。
2. B-1 浅色主题的 EditorStyle、UITheme、命名样式与基础控件。
3. 编辑器 Chrome：40px 顶部 Toolbar、34px Workspace、32px 常规面板 Tab、24px 底部 StatusBar；需考虑 DPI 缩放。
4. B-1 默认布局：44px 左工具轨道、约 268px 左面板、中央 SceneView + 底部 AssetBrowser、约 320px 右侧 Inspector。
5. 原生 Workspace 标签交互：将窗口提升为顶层 Workspace Tab、切换、还原、关闭规则、拖放、布局恢复。
6. WorldOutline、PlaceActor、Output、ObjectDetail / Inspector、AssetBrowser、SceneView / GameView 的主要表面与控件样式。
7. 自动化截图、人工功能回归、长时间操作后 UI 更新与性能检查。

## Non-goals

- 不把 HTML/React 集成进编辑器运行时；不依赖外部浏览器。
- 不重写 `UI::Widget` / `UIRenderer` / `DockManager` 整体架构，不用 Dear ImGui 代替编辑器业务面板。
- 不重构场景数据、资源导入、ECS、渲染管线、材质和资源预览功能。
- 不追求和静态 HTML 的 SceneView **场景内容像素一致**：场景画面是实拍数据；比较重点是其外层 UI。
- 默认面板不用毛玻璃；现有 `kBackdropBlur` 仅用于 Popup / 菜单 / 浮层且作为单独验收项。
- 不在此任务引入新插件系统、大规模 CSS 解析器、通用布局 DSL 或新的全局事件总线。
- 不重新设计深色主题；但保证原有 Dark 可以恢复且不退化。

## Architecture Constraints

- **复用现有设施**：`EditorStyle` 管理编辑器外壳，`UITheme` 管理基础控件，两者通过一层最薄的主题预设协调；保留 `DockManager` 的 Split/Tab/Leaf 树、浮动、多窗口与序列化。
- **保留业务实体**：移动/放大窗口只变更 Dock 树中的归属，不销毁 `DockWindow` / SceneView / Inspector / AssetBrowser 实例和其中的状态。
- **仅一套 Workspace 真相**：在现有主根 `DockNode` + `kKeepTabBar` 上演进，不另画一组不参与命中/布局的“伪 Workspace Tab”。
- **样式语义化**：避免 `ObjectDetail.cpp` 这种私有深色常量继续蔓延；结构样式和控件状态以 Token / style id 表达；不把设计颜色值复制到几十个业务窗口。
- **配置兼容**：旧 `EditorStyle.json` / 深浅 `UITheme` / `dock_layout.json` 缺失字段时有安全默认值；升级不会破坏用户布局；Reset Layout 需备份旧布局。
- **原生 DPI**：参考图名义上 1920×1080、默认 100% UI 缩放；实现需对不同窗口大小与 DPI 做合理降级，不强行锁屏宽高。
- **OnDemand/Texture Cache**：主题或布局改变必须触发合适的 Layout/Paint 失效；避免为补偿错误而改成所有 Widget 每帧重绘。
- **代码风格**：局部变量 `lower_snake_case`；类/结构体成员 `_lower_snake_case`；静态变量 `s_` 前缀；常量 `kCamelCase`（兼容现有工程用法）；类/函数 `CamelCase`；优先在 160 列内排版。
- **改动策略**：优先修改已有文件，新增最多必要的薄协调类/小型助手；不要为每个面板建立抽象继承树。
- **资源/版权**：设计稿字体 `IBM Plex Sans/Mono` 需校验实际字体打包与许可证后使用；无资源可用时先用现有字体并明确记录视觉偏差。不要将外部字体、Web 资源隐式作为运行时依赖。

## Baseline

### 已确认的代码入口（执行时再核实）

| 子系统 | 当前入口与现状 |
| --- | --- |
| 主题启动加载 | `Editor/Src/EditorApp.cpp`：启动默认加载 `EditorStyle.json` 与 `UITheme_Dark.json` |
| 文件监听 | 同文件 `ConfigureResourceReloading()`：按文件名 `EditorStyle` / `UITheme_` 热加载，存在非激活主题干扰风险 |
| 主题编辑 | `Editor/Src/Widgets/StyleThemeEditor.cpp`：`LoadThemeFromFile`、`ApplyThemeChange`、`InvalidateAllWidgetStyles`；`EditorPreferencesWindow.cpp` 亦提供配置入口 |
| 主题数据 | `Editor/Inc/Common/EditorStyle.h`、`Engine/Inc/UI/Style/UITheme.h`；GitHub `Editor/Res/UI/{EditorStyle,UITheme_Dark,UITheme_Light}.json` |
| Dock 核心 | `Editor/Src/Dock/{DockManager,DockWindow}.cpp` / `Editor/Inc/Dock/{DockManager,DockWindow}.h`；主 Workspace 已有 `EnsureMainWorkspaceTabs()` 和 `kKeepTabBar` |
| 固定高度 | `DockWindow::kTitleBarHeight = 20.0f` 被常规标题、DockTab、DockNodeTabItem、计算偏移复用，不可只做全局替换 |
| 主工具栏/状态栏 | `Editor/Src/Widgets/EditorLayer.cpp`：`EditorToolbar`、`EditorStatusBar`、`SetMainDockArea` |
| 左/右/下业务面板 | `Editor/Src/Widgets/{WorldOutline,PlaceActor,OutputWindow,ObjectDetail,AssetBrowser,RenderView}.cpp`（先以仓库文件名为准） |
| 默认布局持久化 | `Editor/Src/Dock/DockManager.cpp` 构造时读 `dock_layout.json`，析构中写回；布局重置不可仅删除文件不处理在内存中的树 |
| 视觉捕获 | `Editor/Src/Automation/AutomationCaptureService.cpp` 中已有 `render.capture_window` 主窗口 PNG 命令（要求可见主窗口、绝对输出路径） |
| Popup 毛玻璃 | `EUIBrushType::kBackdropBlur` 已在 `UIRenderer`、`UIFramework`、`Container` 处理，`UITheme_*.json` 内已有命名 `Popup` 样式 |

### 已知问题 / 待验证假设

- `UITheme_Dark.json` 的某些 HashMap 命名样式以 `[ {"key":...,"value":...} ]` 序列化；`UITheme_Light.json` 对应字段有 `{ "Popup": ... }` 对象表示。**必须实测反序列化，不能先断言必然损坏**。
- `EditorApp.cpp` 热重载 UITheme 时目前仅做 `PostDeserialize`，和 `StyleThemeEditor.cpp` 手动切换时调用全局 `InvalidateStyle(kLayoutAndPaint)` 的路径不完全一致；需验证有效性后统一。
- 现有 `ObjectDetail.cpp` 存在 `kComponentBlockBg`、`kComponentBlockBorder` 深色常量，`AssetBrowser.cpp` 和 `PlaceActor.cpp` 也含硬编码控件色，浅色切换无法仅靠 JSON 完成。
- B-1 HTML 导出的是静态示意；其树/资产/Inspector 内容有模拟值，不应替代实际业务数据与动作。

## Target Outcome

在 1920×1080、100% UI 缩放时：

1. 结构接近 B-1：最上方 Toolbar 40px、顶层 Workspace 34px、下方动态 Dock 区、底部 StatusBar 24px；左轨 44px、左栏目标 268px、右 Inspector 目标 320px、中央内容自适应；AssetBrowser 目标初始高度约 244px。
2. 颜色、密度、按钮/输入框/标签/选中样式符合 `reference/design-spec.md`，不是简单把深色反色。
3. 关闭/展开/拖动/选择/播放/保存/资源操作均保留真实功能；SceneView 在 Workspace 中仍可操作，退出后回到预期位置。
4. 默认使用 B-1 浅色预设（**可选择切换/回退 Dark**）；配置和布局持久化；窗口大小变更或 DPI 改变不遮挡/裁切主要操作入口。
5. 有完整截图、功能测试和性能证据；自动化截图仅可用时实际执行，不可宣称未运行的测试通过。

### 参考色板（sRGB，提交前以 HTML 为准）

| 语义 | sRGB | 用途 |
| --- | --- | --- |
| background | `#E9E7E1` | Workspace 外层/工作区基底 |
| surface | `#F7F6F2` | Toolbar、面板本体/激活 Tab |
| surface_muted | `#EFEDE7` | 工具轨道、悬浮/浅灰背景 |
| workspace_bar | `#E4E1D9` | Workspace 标签栏 |
| accent | `#D63D14` | Play、激活态条、选中操作 |
| accent_hover | `#C2370F` | 强调色 hover |
| accent_soft | `#F6E2D9` | 高亮/轻量选中 |
| text_primary | `#1C1B18` | 标题、正文 |
| text_secondary | `#6B675E` | 次级说明 |
| border | `#D3CFC4` | 控件与主要分隔线 |
| border_soft | `#D9D6CD` | 内部轻量分隔 |
| status_bg | `#1C1B18` | 底部状态栏（保留深色） |

> **颜色空间**：`EditorStyle.h` 已注明运行时线性空间、JSON 使用 sRGB；不要把网页十六进制值当作线性浮点常量。实现时使用工程现有的 sRGB 转换入口，明确确认 `UITheme` 序列化颜色的解释路径，避免重复 gamma 转换。

## Relevant Files

- **必读设计**：`reference/design-spec.md`、`reference/b1_html/Alt.dc.html`（注意 CSS 同类选择器后续覆盖）、`reference/current_editor_2048x1113.png`。
- **必须核对 GitHub 实际资源**：`Editor/Res/UI/EditorStyle.json`、`Editor/Res/UI/UITheme_Dark.json`、`Editor/Res/UI/UITheme_Light.json`。用户提供的源码 zip **不包含 `Editor/Res/UI`**，不能只依据源码包。
- **主题与基础 UI**：`Editor/Inc/Common/EditorStyle.h`、`Editor/Src/EditorApp.cpp`、`Editor/Src/Widgets/StyleThemeEditor.cpp`、`Editor/Src/Widgets/EditorPreferencesWindow.cpp`、`Engine/Inc/UI/Style/UITheme.h`、`Engine/Src/UI/Style/UITheme.cpp`。
- **Dock / Chrome**：`Editor/Src/Dock/DockWindow.cpp`、`Editor/Src/Dock/DockManager.cpp`、`Editor/Inc/Dock/*.h`、`Editor/Src/Widgets/EditorLayer.cpp`。
- **主要面板**：`Editor/Src/Widgets/WorldOutline.cpp`、`PlaceActor.cpp`、`ObjectDetail.cpp`、`AssetBrowser.cpp`、`RenderView.cpp`，以及 Inspector/ComponentEditor 相关代码。
- **图形与自动化**：`Engine/Src/UI/UIRenderer.cpp`、`Engine/Src/UI/UIFramework.cpp`、`Editor/Src/Automation/AutomationCaptureService.cpp`。
- **源码位置可能随分支变化**；执行模型须以 `rg` / 文件树验证再修改，避免照抄路径盲改。

## Milestones

| 顺序 | 文件 | 里程碑价值 / 独立验收结果 |
| --- | --- | --- |
| M1 | `m1-theme-infrastructure.md` | 双主题预设的完整、可回滚切换；JSON 兼容与热重载不串主题；缓存失效正确 |
| M2 | `m2-b1-tokens-controls.md` | B-1 可读的语义色板和紧凑通用控件；深色模式不退化 |
| M3 | `m3-editor-chrome.md` | 真实 Editor Toolbar、Dock 标题/Tab、Workspace 顶栏、StatusBar 外观进入 B-1 风格 |
| M4 | `m4-workspace-layout.md` | 默认 Dock 空间结构 + 可展开/还原 Workspace + 安全 Reset Layout |
| M5 | `m5-outline-inspector.md` | 左侧工具轨道、WorldOutline/PlaceActor/Output、右侧 Inspector 真实业务视觉/操作对齐 |
| M6 | `m6-asset-viewport.md` | AssetBrowser + SceneView/GameView 完成 B-1 视觉和功能，缩放/窄窗不破版 |
| M7 | `m7-validation-polish.md` | 证据驱动的视觉审查、功能回归、性能检查、完成交付 |

## Current Milestone

**M7 — 控件级视觉复刻 — IN PROGRESS（M6 prerequisite PASSED）**。上一阶段 M6 完成 AssetBrowser 独立 Grid/List 与默认 44px/68px 尺寸、真实搜索/多选/缩放、视口 2D/透视切换、GameView 和三尺寸后台抓帧，Grid/List 设置跨重启保持。沿用 D010/D015 暂缓的资源原生拖放/移动复制、重命名、删除确认、滚动快捷键和场景拾取/Gizmo 仍未验收且不计入 M6 通过；详见 progress.md。

## Progress

详见 `progress.md`；M1–M6 按用户修订范围 `PASSED`（未验收的原生交互暂缓，不计入 Gate），M7 为 `IN PROGRESS`（控件级视觉复刻）。每一阶段至少记录：Commit/文件、实际命令、截图/日志路径、验收结果、未解决问题。

## Decision Log

- D001：以 **B-1 HTML 最终生效的 Compact 样式** 而不是早期同名 CSS 声明作为尺寸目标，详见 `reference/design-spec.md`。
- D002：保留并升级现有 Dock / Workspace，不创建伪标签栏。
- D003：保留两套风格系统的数据边界，使用最薄的主题预设协调层实现同步切换；先调查，再新增代码。
- D004：不覆盖旧 Light/Dark；新建 B1 Light 预设，并设置为最终默认，便于对比/回退。
- D005：布局与功能正确优先；无法匹配 UI 色差时记录原因，但不得牺牲交互或缓存正确性。

## Surprises & Discoveries

- B-1 HTML `.tab` 高度先定义 `38px`、之后又覆盖为 `32px`；`.ws` 先定义 `38px`、之后覆盖为 `34px`；Tile 最终为 `44px`，不是初始 `60px`。
- 真正主布局为四层：40px Toolbar / 34px Workspace / 自适应 Dock 内容 / 24px StatusBar；左 44px rail 不应被当作 SceneView 的一部分。
- GitHub `Editor/Res/UI` 已存在主题配置及 `Popup` `kBackdropBlur` 命名样式；省去实现新 blur 后端。
- 主窗截图自动化已有 `render.capture_window`；需真实 Windows Editor 图形环境，纯 CPU batch 模式无法替代最终截图。

## Validation

### 全局 Gate（每一 M 的最低门槛）

1. 代码编译通过（使用仓库现有构建配置，并在 `progress.md` 写清命令/平台/配置）。
2. 打开已有项目与场景，无 crash，无 UI 事件阻塞；正常 Play/Pause/Stop、保存、对象选取。
3. 可实际运行时抓取主窗口 PNG：优先使用 `render.capture_window`（`output_directory` 为绝对路径），否则人工截图并说明原因。
4. 检查 Dock 拖放和输入区域点击、键盘/滚轮响应，避免悬浮层拦截事件。
5. 当前 M 的 Acceptance Criteria 全部满足，记录证据且 `progress.md` 标记 `PASSED`，才能开始下一 M。

### 视觉审查矩阵

- 1920×1080（设计参考名义尺寸）、1600×900、1280×720；优先 Windows 100% / 125% / 150% 缩放（可用时）。
- 正常场景 / 无选择 / 单选（Transform + Mesh/Collider/Script 等组件）/ Play Mode / GameView / 独立 Workspace / 浮动窗。
- 尺寸必须以像素测量；视觉颜色只对比 UI 平面区域，**遮蔽真实 SceneView 图像、资产缩略图和动态文本值**。
- 不设置硬性的整幅截图像素差阈值；各阶段使用可复核的区域、布局、状态检查。

## Known Follow-ups

- 可在 B-1 交付后考虑更多密度预设、键盘导航、颜色无障碍和 UI 动效；本 ExecPlan 不扩大范围。
- 字体授权/实际字体资产若阻塞，只记录偏差和可替换策略，不联网下载不受控文件。
- Popup Blur 现有能力和实际采样正确性如果发现渲染错误，作为 M7 相关缺陷处理；不要演变成新的渲染管线项目。

## Outcomes

M1–M6 已按用户修订范围完成，M5/M6 延后的原生交互与边界案例保留待验；M7 正在按用户截图修正控件细节，尚未通过视觉 Gate。最终完成时在 `progress.md` 写明：最终截图路径、用户可见差异、测试清单/通过情况、性能变化与未解决事项。所有 M1–M7 必须 `PASSED` 才能宣称“已达到 B-1 浅色编辑器目标”。

## Resume Protocol

1. 读取本文和 `progress.md` 的 `Current Milestone`、`Blockers`、`Next Step`。
2. 只读取**当前** `mX-*.md`，再按其 `Relevant Files` 打开源码/设计；不用扫全仓库或加载全部 Milestone 文本。
3. 检查工作树/最近 commit/已存在修改；不覆盖用户在本任务外改动的文件。
4. 如当前阶段未通过，优先修复并复测，不跳 M。
5. 每次提交后刷新 `progress.md` 中进度、决定、异常与 Validation 证据。
6. 完成当前 M 的全部验收并提交记录，更新 Current Milestone 到下一 M；完成 M7 后更新 Outcomes。
