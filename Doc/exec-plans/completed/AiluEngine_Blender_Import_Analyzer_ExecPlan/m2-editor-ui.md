# M2 — 原生 BlenderLinkWindow 三视图

> 前置：M1 PASSED，Automation schema 和查询能力已确认。打开 `ui-reference.html` 查看布局、切换模式、筛选与各状态示意。HTML 数据为虚构 fixture，仅作界面参考，不代表 The Shed。

## Purpose / Scope / Non-goals

升级现有 dock window：保留同步控制、Scene tree，新增 Overview/Materials，支持从原因/机会排名跳转筛选、查看通道/引用/identity、跳转 Scene。UI 以诊断效率为目标，保持现有 Editor 风格、窄 dock 可用。不创建新窗口、WebView、独立服务或通用图表系统；不修改材质策略和同步控制语义。

## Baseline / Relevant Files

`Editor/Src/Widgets/BlenderLinkWindow.cpp` 中 `AnalysisTree`、`BlenderLinkWindow::Impl`、`PollStatus`、`LoadPage`、`ClearAnalysis`、`ShowSelection`、`RefreshModeControls`、`Submit`；header PIMPL 与 Dock Persistence ID `Ailu.BlenderLinkWindow` 保留。当前 default dock 520×620、每 0.5s 状态轮询、每帧一页、树 200000 行上限。复用 `Editor/Src/Widgets/MemoryInsightsWindow.cpp` 中按钮/tab/table 布局，`Engine/Inc/UI/Element/UITableElement.h` 和 `UI/Table/TableDataSource.h`、TreeView、现有样式/theme。实际 native search input、table selection API 以本地实现为准；若无通用控件，采用简单现有输入/按钮或 dropdown，而不是本任务写新框架。

## Architecture Constraints

Editor 只消费 Automation 值，保持可选 plugin 边界；不直接请求 Blender。读查询 ReadOnly，Analyze/Sync 原权限与状态 gating 不变。不要改变 `Submit(false)` 触发语义；分析可与选择模式无关，显示真实 mode coverage。每个视图共享同一 analysis_revision/registry owner，切换 tab 不触发 Analyze；mode 变更只更新查询/显示，不改变当前 incremental mode。所有 UI 状态在 Editor owner thread；数据源被销毁前解除绑定。隐藏窗口不高频轮询，不在每帧重建整棵 UI。

## Implementation

### 1. 布局与视觉规范

使用原生 UITheme colors、已有 `Editor.PropertyDropdown` / `Editor.ToolbarButtonOutlined` / `Editor.SecondaryTree` 等样式（实际名称核对）；参考 HTML 的信息层级，不硬编码网页 RGB 作为引擎主题。推荐默认 520×620 纵向布局，宽 dock 可左右分栏；在窄 dock 中列表上、详情下，允许滚动，避免强制横向滚动读取主要指标。字体沿用当前编辑器密度，按钮 26px 左右，8px 左右间距；少量颜色区分 route：Direct、Bake、Approximation、Mixed、Unknown；同时保留文本标签，不依赖色觉。图表只用已有 layout/简单条形 + 数字，不引入渲染框架。

顶部固定区域：连接状态、Full Transfer/Quick Preview（下一次 Sync 模式）、Analyze/Sync 按钮、当前/上一次成功 Sync mode、source scene、Analysis #revision、coverage、status/message；保留旧 hint。三个 tab：Overview / Materials / Scene。Overview 默认 tab；无 detailed capability 时直接显示旧 Scene 树并说明升级 add-on/plugin 可用新版，不展示伪造统计。

### 2. Overview

- 4 个高频数字：Meshes/实际 source materials/unique planned bake identities/Textures（取真实统计口径）。区分 unique material vs binding；支持 mode-specific summary。若 mode unavailable 显示 N/A，不能从 Full 结果推导 Preview 为 0。
- Material Routing：direct/bake/mixed/approximation/unknown/not_exported 等数量与明确分母；如展示比例，使用互斥 source-material aggregate 类别，未知单独显示。显示分析耗时，identity amplification（分母为 0 时 N/A）。
- Bake Reasons：按受影响 unique bake identity 数量排序；每行 code label、数量、可选 unique materials；标注多原因重叠。点击行进入 Materials，应用 reason + mode 筛选，非当前 mode 的 Full 理由对照应标明并显式切换查询模式，不暗中修改 Sync mode。
- Optimization Opportunities：M3 完成后启用；仅显示已证明反事实估计的消除数量/范围，候选未验证时显示 Candidate 或 N/A。M2 可先使用空态，不虚构数据。
- 实际 Bake Time Ranking：M3 有可关联历史同步时显示，明确 run_id/mode/匹配覆盖；默认不阻塞。无数据显示 No matching sync metrics。

### 3. Materials

列表区复用 UITableElement 或现有可虚拟化列表：搜索（name/library）、route 筛选、reason 筛选、排序（identity count 默认降序、name、refs；可选实际耗时 M3），分页与 total_count。保留筛选 chip / clear filter；搜索做适当 debounce 或提交时查询；只请求可见页，禁止为每个 row 立即请求详情。分页使用 M1 的稳定顺序，切换 filter/sort/mode reset page。列表列：Material、Route、Refs、Bake IDs；宽 dock 可展示库路径、首个原因，窄 dock 保留核心列。

选中材质后请求 inspect，详情区：

1. Name / Library / Export Mode / Active Shader / Full vs Preview route（未知显式）。
2. Channel Table：Base Color、Roughness、Metallic、Normal、Emission、Alpha 等实际检查通道；状态 Constant/Direct/Bake Trigger/Approximation/Not Checked；source image、首个原因。
3. Reason Details：code、node type/name、operation、socket/group path、evidence、role（decisive / additional / allowed approximation）；可复制文本，避免通过 reason description 再推断。
4. Bake Identity / Object references：显示 material count、refs、identity count、resolution、identity amplification reasons；按页加载引用，可选择一个 identity 过滤对象。跳转 Scene 使用 `row_id`/关联 ID；若对象不存在于树（例如 prototype），说明 not represented，不凭名称猜测。

详情明确“某通道是烘焙触发因素”而非已支持 partial bake。未覆盖通道 not_checked。不同物体 route mixed 时显示 binding 例子/实际范围。所有筛选和详情受 revision 校验；切换 snapshot 清除 stale selection，不能保留旧 ID 查询。

### 4. Scene

保留现有 `AnalysisTree` 和分页验证、树 row cap、Mesh→Material→Texture 展开、Selection Details。可扩展可选 `material_id` 用于从 tree 跳到 Materials、从 Materials 引用跳到树；缺该字段时仅保留旧行为。Scene tree 尽可能 lazy load（进入 tab 或原有时机）并保留每帧有限 page budget；Overview 不依赖树加载完成。若已有完整树，tab 切换时不重新请求。跳转在对应 page loaded 后展开祖先、选中并滚动（复用现有 TreeView API；不支持定位时以查找名称/提示作为明确降级）。

### 5. UI 状态与异常

建议 `Impl` 分成最小的 header/state、Overview、Material list/detail、Scene model；不建立新通用 MVVM。所有查询 response 校验当前 `_registry_revision`、`analysis_revision`、mode、request params；异步结果如果存在需 query generation token。更新时只重绘变更的 view；theme revision 使用现有刷新机制，隐藏/关闭窗口解除 data source 并清理 transient selection。使用 `ClearAnalysis` 同时清理新增 model。

| 状态 | 展示 / 行为 |
|---|---|
| Plugin unavailable / disconnected | 保留状态及提示；Analyze/Sync disabled，清除旧快照或明确只读历史（若已有历史机制） |
| Legacy capability | 保留原 Scene tree；Overview/Materials unavailable；原模式支持规则不变 |
| Connected, no analysis | 空态提示点击 Analyze；Sync 能否执行仍按现有控制契约 |
| Analyzing / syncing | 禁用原有 busy 控件；显示实际进度/阶段（无百分比数据不编造） |
| Loading detail/page | 局部 loading；不把旧 selection/detail 显示成新 revision |
| Ready | Tabs 可用、revision、真实 coverage、查询/跳转 |
| Failed / stale / limit | 显式错误/覆盖提示，提供再次 Analyze 或清筛选（按真实状态）；不伪造空结果 |
| Filter has no match | 清晰空态及 Reset Filters，非错误 |

### 6. 交互参考与实现边界

HTML 可以切换 Full/Preview、Overview/Materials/Scene、点击原因/机会、搜索/route/reason 筛选、查看 material detail、关联对象跳转、切换主题/窄 dock/状态。仅演示，不读取实际 Blender 文件。生产功能不得保留 demo 数据、HTML 主题色、测试开关或假进度。M3 数据接入时保持同一查询模型；不要为占位卡片提前新增统计系统。

## Validation / Acceptance Criteria

- 使用真实 Editor 启动（必要集成 build），通过现有 Automation/validation skill 触发小场景 Analyze。检查三视图数据与 M1 查询一致，所有实际字段来自同一 revision；截图宽 dock 与 520×620 窄 dock（深浅主题至少各一次）。
- 点击 reason → Materials filter、搜索/清除、排序/下一页、选中材质→channel/reason、reference→Scene（可定位时）、树→material；无匹配/unknown 状态清晰。
- 反复 Full/Preview 切换不会触发重分析或改变当前增量模式；已明确不支持的 mode/capability 正确禁用相关数据显示；Analyze/Sync 原有权限与行为回归。
- 验证 plugin 缺失、断开/重连、registry reload、stale page、failed state、旧协议、隐藏/恢复、dock resize、关闭窗口；无悬空 data source 或旧 snapshot 混合。
- 大场景/模拟有界大量记录：Overview 不需要抓全部树，Materials 只取当前页/selected detail，TreeView 维持原 cap；不每帧重建大量 widget。实际测量 query/page 次数和 UI 可用性，不强求虚构性能百分比。
- Gate：真实 Editor 的新视图可用、旧功能不退化；保存 screenshots/logs/实际 commands。若 GPU/Windows 无法运行，标 BLOCKED，不以 HTML 代替 native 验收。

## Known Follow-ups / Outcomes / Resume Protocol

M3 补机会、实测时间和报告。更新 progress 中 UI 决策、实际 style/API、验证截图路径与已知限制；当前 gate PASSED 后再进入 M3。
