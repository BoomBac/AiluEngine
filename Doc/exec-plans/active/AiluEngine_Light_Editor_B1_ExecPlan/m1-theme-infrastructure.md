# M1 · 主题基础设施与正确性

**Prerequisite:** none. **Exit Gate:** `progress.md` M1=PASSED 才能开始 M2。

> **2026-10-29 用户修订**：“继续完成你可以进行的，交互项暂时忽略，不阻塞任务”。本轮 M1 按非交互范围验收；原生按钮、键盘/滚轮、Dock 拖放/浮动、隐藏窗口重新显示及保存业务交互暂缓，不标记为交互通过。构建、主题专项自动化与实际主窗截图要求保持。M1 本轮 PASSED，完整证据及暂缓清单见 progress.md。

## Purpose

让编辑器在真实运行时能**成套加载、切换、热重载 EditorStyle 与 UITheme**，并可靠刷新所有 OnDemand/纹理缓存窗口。该阶段不追求 B-1 视觉，只修复主题设施，使后续视觉修改可以稳定迭代。

## Scope

- 查明启动加载、Preferences / StyleThemeEditor 手动加载、目录监听的三条主题应用路径。
- 对 Deep Dark / Existing Light 主题做**实际**序列化读写与命名样式完整性验证。
- 设计最薄的 `EditorThemePreset` 或等价配置概念：一个 preset 对应 `EditorStyle` 路径与 `UITheme` 路径，管理当前激活路径，切换时原子应用两个数据对象；路径不合法需回退且不破坏现有对象。
- 实现统一的 `ApplyEditorTheme`（名称以现有代码风格为准）：处理反序列化、PostDeserialize / Revision、UIManager SetTheme、全局 `InvalidateStyle(kLayoutAndPaint)` 与 Dock/Toolbar 特殊控件刷新。
- 修正热重载仅响应**当前激活**主题文件、避免无关 JSON 覆盖主题。
- 主题持久化与旧配置兼容，保证旧项目无需手工改 JSON。

## Non-goals

- 不改主布局、Dock 高度、按钮尺寸、业务面板配色；不实现 B-1 预设内容。
- 不重构反射/JsonArchive；如果问题仅存在于某些旧 JSON 格式，优先转换资源或做局部兼容而非重写整个序列化器。

## Architecture Constraints

- 保留 `EditorStyle` / `UITheme` 既有数据定义、公共访问方式与现有 style id 约定。
- 公共 Apply 路径必须被 `EditorApp` 启动、文件监听、`StyleThemeEditor`、`EditorPreferencesWindow` 一致调用；不要另外创建隐藏单例持有重复主题数据。
- 引擎线性颜色 / JSON sRGB 的转换沿用现有机制，所有颜色读取/写回需经过检查。
- 更新 UI 正确性优先但不得强制全部窗口改为逐帧重绘。

## Baseline

- `Editor/Src/EditorApp.cpp` 约启动阶段初始化 `g_editor_style=DefaultDark()`、加载 `EditorStyle.json`、`g_editor_ui_theme=UITheme::DefaultDark()`、加载 `UITheme_Dark.json`。
- 该文件 `ConfigureResourceReloading` 的 `.json` handler 用 `filename.find("UITheme_")` 判断，理论上修改非激活主题也可能覆盖当前主题。
- `Editor/Src/Widgets/StyleThemeEditor.cpp` `InvalidateAllWidgetStyles()` 先 `SetTheme(&g_editor_ui_theme)`，再遍历 `_widgets` 调用 `Root()->InvalidateStyle(kLayoutAndPaint)`；文件监听路径没有显式调用该函数。
- `Engine/Src/UI/Style/UITheme.cpp` 的 `PostDeserialize()` 会 `BumpRevision()`、按情况填充 Primary/WindowControl；验证命名样式 Map 格式前不要过度假设。
- GitHub `Editor/Res/UI/UITheme_Dark.json` 中命名样式 Map 有数组表示，Light 中是对象表示；测试具体 HashMap 反序列化行为。

## Target Outcome

Dark、Light 两套现存配置可完整读入、互相切换、保存并重新读入，当前活跃路径已知；修改非活跃主题文件不改变当前 UI；修改活跃主题后单次正确更新所有 Dock/常规控件/OnDemand 缓存；出错回滚。

## Relevant Files

- `Editor/Src/EditorApp.cpp` / `Editor/Inc/EditorApp.h`
- `Editor/Src/Widgets/StyleThemeEditor.cpp` / `Editor/Inc/Widgets/StyleThemeEditor.h`
- `Editor/Src/Widgets/EditorPreferencesWindow.cpp`
- `Editor/Inc/Common/EditorStyle.h`
- `Engine/Inc/UI/Style/UITheme.h` / `Engine/Src/UI/Style/UITheme.cpp`
- `Engine/Inc/Objects/Serialize.h`、`JsonArchive.h`（只为诊断 JSON 格式）
- GitHub `Editor/Res/UI/{EditorStyle,UITheme_Dark,UITheme_Light}.json`
- `Engine/Src/UI/UIFramework.cpp`（UIManager / Widget invalidation）

## Milestones

当前仅 M1。不要先做 M2 的新配色；M1 必须能在原有色板上独立通过。

## Implementation Tasks

### T1. 建立测试前基线

- 记录当前分支、编译配置、主要主题文件是否在仓库/打包可访问。
- 建立最小调试手段：查询 `FindButtonStyle("Primary")`、`FindButtonStyle("Popup")`、`FindInputStyle("Popup")`、`FindBorderStyle("Popup")`、`FindListViewStyle("DropdownPopup")` 非空，以及关键颜色/圆角/`kBackdropBlur` 类型值。
- 分别通过 **启动读取**、**显式 Load**、**Save → Reload** 测试 Dark 和 Light（可用临时文件，禁止覆盖资源原文件）。若 Map 格式损坏，记录失败字段和值。

### T2. 整合主题加载与当前文件跟踪

- 保留已存在全局 `g_editor_style`、`g_editor_ui_theme`，最薄实现 `preset_id + 两个资源路径`，避免 UITheme 自行决定 EditorStyle。
- 应用新主题之前加载到临时对象；验证基本字段与资源状态成功后再赋值；失败时保留旧主题并输出简洁错误。
- `EditorStyle.json` 只代表当前旧风格；**不要为了切新 B-1 而覆盖它**。M2 再新增新的预设文件。
- 控制配置的保存位置/字段必须清楚；如果项目已有 EditorConfig 偏好容器，优先复用，缺省兼容旧默认 Dark。

### T3. 同一处触发主题失效

- 合并 `StyleThemeEditor`、Preferences、启动与文件监听的应用流程。
- 明确两种失效：颜色变化 Paint，字号/间距/尺寸变化 LayoutAndPaint。为安全起见，完整切换先按 LayoutAndPaint；优化可延后。
- 确认 `DockWindow.cpp` 使用 `g_editor_style` 的动态颜色在 Update 中确实刷新；Toolbar/StatusBar 也要更新其视觉和必要尺寸。
- 文件监听先规范化路径并比对 active path，避免文件名部分匹配（例如备份的 `UITheme_Light_copy.json` 意外被加载）。

### T4. 回归与数据兼容

- Dark → Light → Dark 重复 10 次，无残留深色 Widget、浮动窗口和异常日志。
- 编辑活跃主题 JSON 的按钮颜色、控件尺寸，各自保存一次，只更新当前 Theme；编辑非活跃文件无变化。
- 故意提供损坏/不存在 JSON，保证不会清空可用主题；恢复后可正确加载。
- 确认已有 Dark 主题与旧 `dock_layout.json` 正常启动和关闭。

## Acceptance Criteria

- [x] Dark/Light 与各自命名样式完整加载，序列化保存再读取的数据一致（记录关键字段样本）。
- [x] 激活 Theme 与 EditorStyle 成对切换，且对用户而言有可识别的当前预设状态。
- [x] 活跃路径热重载发生、非活跃路径热重载不串主题。
- [x] 本轮可见主窗 OnDemand/启用 Texture Cache 路径的主题更新与恢复已获得实际 PNG 证据。
- [ ] 【用户暂缓、不阻塞】隐藏/浮动表面重新显示及完整输入状态下的视觉验收。
- [x] 损坏主题输入不破坏正在使用的完整主题；有日志且可恢复。
- [x] 旧配置默认 Dark、旧 Dark/Light 资源的启动加载和正常关闭通过；业务交互回归按用户要求暂缓。
- [x] 编译与 Editor 运行回归证据已记录到 `progress.md`。

## Validation

- 编译后启动编辑器并操作 StyleThemeEditor/Preferences；调试环境允许时用 `render.capture_window` 抓 Dark/Light、改一项颜色、恢复后四张图。
- 检查 `kBackdropBlur` 命名 Popup 未丢失；调试输出注意只打印关键字段，不制造海量日志。
- 测试矩阵：显式 Load / 偏好恢复 / 活跃热重载 / 非活跃热重载 / 错误 JSON / 多次切换 / 退出重启。
- 如果无法在当前环境启动图形 Editor：M1 标记 `BLOCKED`，写明静态验证已做什么、待 Windows GUI 复测什么。

## Decision Log

- 现有引擎已支持 object/array 两种命名样式 Map。Editor 局部合并默认字段，不修改引擎序列化器；其他决定见 progress.md D006–D010。

## Surprises & Discoveries

- 已修复完整子树样式失效、Revision 单调性及 Toolbar 显式背景更新；现有 Pause 未接线和业务文字低对比独立记录，未在 M1 扩大业务改造。

## Known Follow-ups

- B-1 新预设的色板与尺寸归 M2；Editor Chrome 的标题高/工具栏归 M3。

## Outcomes

- PASSED（用户修订范围）：Debug 构建、10 次主题往返、命名样式、保存再读、活跃/非活跃热重载、9 个显式错误拒绝、重启恢复、四张实际主窗 PNG 和当前证据复核完成。交互验收暂缓。详情见 progress.md 与 F:/AiluEngine/TestArtifacts/LightEditorM1_20261029_01/。

## Resume Protocol

读 `README.md`、`progress.md` 和此文件；检查 T1–T4 最后成功位置；只在 M1 Gate=PASSED 后打开 `m2-b1-tokens-controls.md`。
