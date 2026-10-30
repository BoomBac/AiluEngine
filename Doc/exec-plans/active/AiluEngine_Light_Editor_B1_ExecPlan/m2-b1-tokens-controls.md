# M2 · B-1 浅色 Token 与通用控件

**Prerequisite:** M1=PASSED。**Exit Gate:** M2=PASSED 才能开始 M3。

> **执行结果：PASSED（用户修订范围）**。沿用用户“交互项暂时忽略，不阻塞任务”的指示，原生鼠标/键盘验收保留暂缓；构建、程序化真实控件状态、实际 PNG 和色值验证均已执行。证据见 progress.md 的 M2 Validation，本次未进入 M3。

## Purpose

在不改变 Dock 主框架的前提下，为 B-1 建立可用的**浅色预设**，让基础控件的颜色、排版密度、视觉状态接近 `reference/design-spec.md`。这是可单独验收的设计系统落地阶段。

## Scope

- 新增一个完整的 `B1 Light` Preset（命名可按仓库约定），对应独立 EditorStyle + UITheme JSON；不覆盖原有 Dark/Light。
- 补充最少量的语义 Token 和 StyleId：默认文本/弱文字、Surface、Hover、Selected、Accent、Border；必要的 Editor Chrome 色由 EditorStyle 承担。
- 统一 Button、InputBlock、TreeView、ListView、ScrollView、CollapsibleView、Table 的基础视觉状态。
- 实现紧凑行高、输入框、IconButton、SectionHeader 等设计规范；能直接被业务面板复用。
- 验证 Popup 命名样式继续使用现有 `kBackdropBlur`，主界面无无意透明/模糊。
- 排查字体资源；在没有字体时给出可运行的后备字体与记录的偏差。

## Non-goals

- 不修改 Workspace 结构、Toolbar / DockWindow 尺寸、Inspector 具体字段、AssetBrowser 业务数据。
- 不强制使所有 Button 用统一 `min_size=80px`；紧凑型控件必须有合理的局部 StyleId / 尺寸覆盖。

## Architecture Constraints

- 直接复用 `UITheme` 的 `FindButtonStyle`、`SetButtonStyle`、`SetStyleId` 与已有 `UIControlVisual` 等形式。
- **不要新建 CSS 系统**。已有单一 Base UITheme + named styles 已足够。
- JSON Color 的 sRGB 与运行时线性空间要正确转换；禁止直接把 `#D63D14` 切成 `(0.839,0.239,0.078)` 后当作线性空间颜色交给 Render。
- 字体若涉及引擎资源、MSDF 编译及 CJK fallback，先用可用资源完成布局，尽量不扩张字体 subsystem。
- 样式 ID 建议小集合 `Editor.IconButton`、`Editor.ToolbarButton`、`Editor.PropertyInput`、`Editor.SectionHeader`、`Editor.AssetTile` 等；新增前查看现有命名风格。

## Baseline

- `UITheme_Dark.json` 的默认 Button 约 10px 字号、22px Tree 行、20px Table 行；`UITheme_Light.json` 默认 Button 约 14px 字号，偏冷蓝色 Accent `[#0.10,#0.42,#0.76]`。
- B-1 最终生效 CSS 约束：`.tx=26px/12px`、`.ib=22px`、`.row=26px`、`.row.s=24px`、`.in=24px`、`.sh=20px`、`.sec` padding 8/12/10。
- `UITheme_Light.json` 自带 Popup `kBackdropBlur` 命名样式，`UITheme.cpp::PostDeserialize` 会处理 Primary 和 WindowControl 派生样式。

## Target Outcome

在 Editor 内可选择新 B-1 Light Preset，独立的控件样例/编辑器现有面板中呈现 B-1 色板与紧凑视觉；所有控件的 hover/pressed/focused/disabled/selected 有可辨认反馈；旧 Dark 可恢复且功能不变。

## Relevant Files

- `reference/design-spec.md`、`reference/b1_html/Alt.dc.html`（必要时仅查看 CSS）
- `Editor/Res/UI/EditorStyle.json`、`UITheme_Light.json`、`UITheme_Dark.json`（不覆盖）
- `Editor/Inc/Common/EditorStyle.h`、`Engine/Inc/UI/Style/UITheme.h` / `UIStyleBasic.h`
- `Engine/Src/UI/Style/UITheme.cpp`、`Engine/Src/UI/Basic.cpp`、`Engine/Src/UI/Container.cpp`（执行前核对实际文件）
- `Editor/Src/Widgets/StyleThemeEditor.cpp`（预设选择）

## Milestones

当前 M2 只提供 Token/控件；M3 外壳、M5/M6 业务窗口独立处理。

## Implementation Tasks

### T1. 建立新 B1 资源文件

- 基于当前资源格式**按序列化器实际接受的格式**复制生成独立文件，例如 `EditorStyle_B1Light.json` + `UITheme_B1Light.json`（若 M1 的预设文件格式另有规定，以 M1 为准）。
- 用 `reference/design-spec.md` 的 sRGB 颜色建立 Token / 新样式值；保留原始 Dark/Light 可回退。
- 重要：`EditorApp.cpp` 若存在 `filename.find("EditorStyle")` 逻辑，M1 应已换成当前活动路径匹配；B1 命名不会导致资源监听误加载。
- 按 M1 的 Preset 入口使 B1 可被明确选择；**阶段 M2 可选，最终默认切换放 M7**，便于对比。

### T2. 语义层与默认控件

- 审查 UITheme 的 `UIColorTokens` 是否足以表达 B-1 的 `text_primary`、`text_muted`、`surface`、`border`、`accent`。缺失的语义优先通过 named styles 或最小字段扩展，不要为每种变体加一个全局字段。
- Button: 普通透明/淡边框；Primary 橙色；Toolbar、IconButton hover 弱底色；disabled 对比可读。
- Input: 24px 紧凑高度，浅透明背景+底部边线、focus 橙色；确保键盘光标、选区对比清楚；如果基础 Input 不支持**单侧 border**，可用专用 named style / 外部 Border 小封装，不重写输入控件。
- TreeView: 正常 26px，次级 24px，通过 ViewStyle/行扩展可配置；hover / select 改为浅暖灰/浅橙。
- CollapsibleView: 20px 小节标题、细弱分隔线；不可把折叠点击区裁掉。
- ScrollView 和 Popup: 保留滚动、缩放、焦点与 Blur；Popup 背景应以可读性为底线。

### T3. 小型统一样式与尺寸助手

- 如需要，为常见控件创建**最少量**的 Editor UI Helper（可以放已有 `EditorUIHelpers.h`）。不要创建新 UI 容器基类。
- 控件状态必须由真实 Widget 的 hover/focus/selected 更新驱动，不能为了截图画假选中背景。
- 统一 12px 文本与 10–11px mono 小节标题基准，考虑 fallback、不同 DPI 与 CJK 字符截断。
- 禁止在这个阶段复制颜色到 WorldOutline/Inspector 等具体业务窗口。

### T4. 检查样式恢复与测试样例

- 使用现有 StyleThemeEditor / Preferences 对照旧 Dark/Light/B1，确保 UI 标题、List、Input、Button、Scroll 在主题切换后没有视觉残留。
- 浏览标准 Popup 的 blur/style id，确保 `kBackdropBlur` 对应控件未失效。
- 录制至少 Button normal/hover/focus/disabled、输入焦点、树行 selected、Popup 状态。

## Acceptance Criteria

- [x] B1 预设单独存放，可加载、切换和持久化；原 Dark/Light 资源不被覆盖。
- [x] 调试/实际界面上能看到 B1 Accent `#D63D14`、Surface `#F7F6F2`、Border `#D3CFC4`、Selected `#F6E2D9` 的正确 sRGB 视觉。
- [x] Button / Input / TreeView / Collapsible / Popup 状态完整，无暗色硬编码导致的不可读控件（业务面板尚未迁移的旧色块可记录为 M5/M6 待办）。
- [x] Compact 默认/命名样式尺寸与 B-1 基准一致；程序化焦点/选区和真实控件渲染已验证。
- [ ] 【用户暂缓、不阻塞】输入焦点/选择的原生键盘鼠标实际操作。
- [x] 主题切回 Dark 后，按钮、输入、滚动及 Popup 样式正确恢复。
- [x] 记录字体实际选型与非一致项（不能跳过说明）。
- [x] 编译通过、截图证据和 M2 Gate 已写 `progress.md`。

## Validation

- 实际 Editor 运行截图；若没有独立控件示例页，可复用 Preferences / StyleThemeEditor 中的现成控件，不为了验收增加永久调试大面板。
- 100% UI 缩放至少一组；可用时 125%，重点观察行高和文本纵向居中。
- 测试 Theme B1→Dark→B1，且变更 JSON 样式自动刷新；无遗留字体缓存/文字裁剪。

## Decision Log

- 新预设为 `B1 Light`，独立 `EditorStyle_B1Light.json` / `UITheme_B1Light.json`；不改默认。复用现有 Token，新增 6 个 Editor.* 命名样式；Open Sans MSDF 后备、mono/CJK 偏差见 progress.md。

## Surprises & Discoveries

- `UITheme_Light.json` 与 Dark 命名 Map JSON 差异应在 M1 得到结果；M2 直接采用已验证格式。

## Known Follow-ups

- M3 外壳会消费 EditorStyle 的颜色和高度；M5/M6 业务窗口统一消费 M2 的 StyleId。

## Outcomes

- 已完成并通过当前范围。最终证据目录：`F:/AiluEngine/TestArtifacts/LightEditorM2_20261029_01/final_binary_acceptance/`；包含 B1、Dark、恢复、保存再读及热重载 5 张主窗 PNG。JSON 资源位于 `Editor/Res/UI/*_B1Light.json`。

## Resume Protocol

先读 README、progress、本文；确认 M1 Gate，未通过则停。M2 通过才读 M3。
