# M7 · 视觉一致性、交互回归、性能与交付

**Prerequisite:** M6=PASSED。**Exit Gate:** 最终验收；所有 M1–M7 均 PASSED 才宣称完成。

## Purpose

证明新版 AiluEngine Editor 不仅“打开时看着浅色”，而是**真实功能完整、布局符合 B-1、Theme / Dock 稳定、动态状态正确、性能无明显回退**。统一修复视觉残差并归档交付证据。

## Scope

- 对照 B-1 HTML 最终 CSS 的几何、色板、分隔线、控件密度、排版；验证实际项目场景数据。
- Dark/B1 主题切换、Widget cache、Dock 布局持久化、Workspace 行为的系统回归。
- 1920×1080 / 1600×900 / 1280×720 与可用 DPI 缩放检查；自动化主窗截图和人工测试记录。
- 对常用操作的 UI CPU/GPU 更新开销、FPS、OnDemand 重绘行为做对比；对回退进行局部修复。
- 默认启用新 B1 Light preset，并保证可回退 Dark/原 Light；更新简要用户说明与 Known Follow-ups。

## Non-goals

- 不重新设计 B-1 以外的资产编辑器/调试窗口，不开展新的 Rendering/GUI 底层研究任务。
- 不以创建完美测试基础设施替代交付；测试应基于现有项目/自动化服务，人工步骤可用清单补足。
- 不用静态假截图替代真实 Editor 截图，不以未经验证的性能数字宣称成功。

## Architecture Constraints

- 真正的 UI 呈现由 AiluEngine C++ 控件及 Dock 负责，绝不引入 HTML runtime。
- 视觉修补回到对应现有 Token、Styles、Layout Helper；不在最后一轮到处加裸 `Color()` 和魔法数字。
- 正确行为与内容区域优先；如果字体或单个图标资源受限制，记录偏差并明确对用户的可见影响。
- 不得禁用 OnDemand/texture cache 来掩盖失效错误或提高截图一致性。

## Baseline

- M1–M6 已各自独立 PASSED，有截图/日志/Commit；若任何缺失，先回对应 M，M7 禁止代替通过。
- 源码 `Editor/Src/Automation/AutomationCaptureService.cpp` 已注册 `render.capture_window`，要求有可渲染主窗口，参数 `output_directory` 为绝对 UTF-8 目录；服务可能需要按 `render.capture_status` / 本工程完成事件确认完成。
- 静态 `reference/b1_html/Alt.dc.html` 不能作为 Runtime 证据；检查 `reference/design-spec.md` 的尺寸覆盖、颜色空间规则。

## Target Outcome

完成 B-1 浅色编辑器实际 Windows 构建、主要交互与多分辨率验收；交付前后截图、已验证的差异列表、应用/回退方法、基准性能对比与明确未解决事项。

### 用户修订：控件级视觉复刻（2026-10-29）

用户提供的第一张图为视觉目标，第二张真实 Editor 图为失败基线。**配色接近、布局接近、主题 Token 正确和已有 M1–M6 通过均不能替代视觉复刻验收。** 以第一张图与 HTML 最终生效样式逐区核对；尺寸比较统一窗口大小与 DPI，场景内容和真实业务数据不计入静态差异。

以下差异必须修复后再交付，不能以“沿用旧控件”或“字体/图标后续优化”概括豁免：

| 区域 | 必须对齐的控件细节 | 当前截图中的可见差异 |
| --- | --- | --- |
| Toolbar | 品牌徽标、菜单图标、分隔、Play 图标与圆角、Pause/Stop 描边、右侧项目入口及文本基线 | 品牌/动作只有文字，按钮与信息组的层次不足 |
| Workspace / Dock header | 激活顶条/底条、标签内边距、拖动柄、关闭/展开线形图标、Reset Layout 入口 | `WS` / `x` 文字占位、标题排版和操作密度不同 |
| 工具轨 | 统一线宽的图标、32px 命中区、hover/active 圆角底、分组分隔 | `Out/Add/Ast/Log/Set` 文字不能作为最终图标 |
| WorldOutline | 搜索图标与底线、列头、行号/层级图标、可见/锁定操作、24px 行高、整行柔和选中 | 不能仅验收真实 TreeView 数据和选中 API |
| PlaceActor | 分类小标题、双列紧凑图标入口、组间留白 | 左分类/右文字长列表与参考稿明显不同 |
| Inspector | 对象头、胶囊启停开关、折叠箭头、组件菜单、节间分隔、轴色与底线输入、主按钮 | 方形勾选框、旧式属性行/滑条及组件头不能算复刻完成 |
| SceneView overlay | 有内边距和圆角底板的紧凑浮条、按钮分组/选中态、相机图标、底部状态小牌 | 一排方形按钮和裸露画面边界不符合参考 |
| AssetBrowser | 顶栏/路径/搜索层次、44px 圆角描边图标卡片、文件夹线形图标、68px 网格项、名称选中徽标 | 大块黄色文件夹、无底框缩略图和整格选中方式存在明显差异 |
| Output | 紧凑时间/级别/消息列、级别色、行距、标题区操作 | 不能只依据日志内容存在判定通过 |

新增控件外观应复用原事件、绑定与生命周期；不能用不可操作的绘制覆盖层模拟控件。仅允许真实内容差异；未接入业务的操作不得假装已实现。Dark/原 Light 必须保持可回退。

每区保存真实 Editor 的修改前/后截图及相同尺度参考裁切，记录控件尺寸、圆角、边线、图标/文字对齐和 normal/hover/pressed/focus/disabled/selected 的适用状态。整窗截图、颜色取样和 RPC 几何通过只是辅助证据，必须逐区打开图片审查；未检查的状态标记 Not tested。

## Relevant Files

- `reference/design-spec.md`、`reference/b1_html/Alt.dc.html`、`reference/current_editor_2048x1113.png`
- `progress.md` 与每个 M1–M6 Outcomes/Validation
- `Editor/Src/Automation/AutomationCaptureService.cpp`
- `Editor/Src/Widgets/EditorLayer.cpp`、`Editor/Src/Dock/DockManager.cpp`、`Editor/Src/Dock/DockWindow.cpp`、主题 JSON 与业务面板实现
- 任意项目现有测试/Automation Runner 入口（先发现再使用，不自行发明命令）

## Milestones

M7 为最终整体验收，不启动 M8 或无限期“视觉优化”任务；不通过则修复指向的前阶段缺陷。

## Implementation Tasks

### T1. 固定真实运行条件与抓图

- 使用相同项目、同一 Scene、同一相机视角、同样 UI 缩放条件，分别抓 baseline（若有）与 B-1 light；其他动态信息（FPS、实际 scene 内容）记录但不进行静态比较。
- 使用自动化 `render.capture_window` 抓图；确保最终 png 完成并可打开；若该命令被运行模式拒绝，改用操作系统实际主窗截图，并如实记录。
- 至少保存 `b1-1920x1080-default.png`、`b1-1920x1080-selected.png`、`b1-workspace.png`、`b1-1280x720.png`、`b1-dark-rollback.png`（实际文件名可调整，必须对应真实截图）。

### T2. 几何/色板逐区对比

- 主工具栏 40 / Workspace 34 / 常规 Tab 32 / StatusBar 24；工具轨 44、左侧约 268、右侧约 320；底部 Asset 默认高度约 244；随窗口比例合理变化。
- 对比 UI 平面色板：`#E9E7E1`、`#F7F6F2`、`#E4E1D9`、`#D63D14`、`#D3CFC4` 与文字；**必须隔离真实 Scene 图像、缩略图、动态值**。
- 处理文字截断/图标对齐/状态按钮视觉误差；不强制原版写死示意内容值和字体包未提供时的字形一致性。
- 修复阴影过重、焦点无反馈、插入线太粗、控件边缘明显深灰等主要视觉偏差；二级弹窗允许 `kBackdropBlur`。

### T3. 功能与可靠性回归

- 编辑器生命周期：启动打开项目、加载 Scene、保存、Play / Pause / Stop、退出/重启。
- Dock 生命周期：拆分、Tab 切换、Resize、浮动、同/跨 Workspace 拖放、最大化/还原、关闭/重新打开、保存/重启恢复、Reset Layout 和恢复备份。
- 编辑操作：WorldOutline 搜索/选中/多选/重排、Inspector 属性修改/Undo/Redo/组件启停、PlaceActor 创建、Output 日志过滤、AssetBrowser 搜索/选中/拖放/文件操作。
- Theme 生命周期：B1 → Dark → 原 Light → B1、活跃热重载、非活跃文件变动、损坏 JSON 恢复、悬浮窗、Popup blur。
- UI 缩放/窗口：至少 1920×1080、1600×900、1280×720；可用时 Windows 125%/150% DPI，特别检查 Widget 文字与命中区错位。

### T4. 性能与缓存证据

- 固定相同的 Scene、渲染选项、窗口大小和硬件，分别在旧版 Dark 或功能等价基线、B1 Light 两个主题下测编辑器空闲及交互时 CPU/GPU 概况（例如平均帧耗时、UI 更新频次、UI 绘制批次等，按现有 profiler/日志可获得性选择）。
- 重点：没有 hover/input 时 OnDemand 的 EditorToolbar / DockTab / Inspector 不应每帧重绘；Theme 改变后确实更新，恢复静止后再次停止无谓更新。
- 首次进入 Workspace/重建布局的单帧额外开销可单独记录，但不应出现持续性明显退化；若无法获得可靠基线则记录原因，不编造百分比。
- 对 >10% 的持续性 UI CPU/帧耗时退化（在同环境、重复测量）进行诊断和修复或明确阻塞，别通过关掉辅助面板压低开销。

### T5. 终态与交付文档

- 完成最后一次 B-1 主题选择并设置为**最终默认**，同时提供明确的 Dark / 原 Light 回退菜单与落盘方式。
- 列举与 HTML 的**有意差异**（真实场景、真实资产、Inspector 因组件变化等），不要误认为未实现。
- 报告不可避免的**非有意差异**（如字体资源缺失、现有功能未覆盖）与后续优先级。
- 在 `progress.md` 记录最终截图目录、编译/回归命令、测试结论、性能对比、所有 M Gate=PASSED。

## Acceptance Criteria

- [ ] 上述九个区域逐区视觉核对通过；不存在文字占位图标、方形开关等已指出的主要控件残差，且有真实截图证据。
- [ ] B1 Light 是最终默认预设，持久化正常且可明确回滚 Dark/原 Light。
- [ ] 1920×1080 主界面具有 B-1 的布局、最终生效的紧凑尺寸、主要 UI 色板与信息密度。
- [ ] 1600×900、1280×720 无主要遮挡、输入丢失、Split 命中错位，DPI 可用时无严重偏移。
- [ ] 核心真实编辑器交互完整通过，Workspace 展开/还原及 Reset Layout 重启持久化通过。
- [ ] `OnDemand` / texture cache 行为正确，无持续严重回归；性能测试有可复核环境和证据。
- [ ] 最少 5 组真实运行截图已存档，未把静态 HTML 当作最终结果。
- [ ] 未解决差异有文档、理由与后续范围；如涉及硬性目标缺陷，则 Gate 不得 PASSED。
- [ ] `progress.md` 包含编译、运行、验证、最终 outcomes，所有 M1–M7 标记 PASSED。

## Validation

- 推荐矩阵：**分辨率 × 主题 × 状态**：1920×1080、1600×900、1280×720；B1/Dark；无选中/复杂对象单选/Workspace/Play 模式。无法覆盖的组合应明确标为 Not tested。
- 截图对比按区域审阅：Toolbar、Workspace、left rail、WorldOutline、SceneView overlay、AssetBrowser、Inspector、StatusBar。
- 复测前阶段发现过的所有 Bugs，尤其：主题 Map 格式、非活跃热重载、Dock 标题偏移、Grid 44px 切 ListView、Inspector 硬编码背景。

## Decision Log

- 实际执行后记录字体选择、视觉偏差取舍、默认主题迁移与性能基准构造方法。

## Surprises & Discoveries

- 若真实 GameView 控制和静态参考不同，以真实功能及“同视觉语义”为准，禁止 fake UI。

## Known Follow-ups

- B-1 之外的高级设置窗口、全部资产编辑器、完全字体一致性、辅助功能增强可作为未来任务，M7 不扩张。

## Outcomes

- 已进入控件级视觉复刻：原稿 SVG 图集、原生按钮/Inspector 开关/资源卡片等实现与实际截图证据见 `progress.md`。M7 仍为 IN PROGRESS，未宣称最终视觉/性能验收通过。

## Resume Protocol

确认 M1–M6 全 PASSED；从 T1 截图和 T2 逐区对比继续，修复再跑 T3/T4；只有最终 Gate 全通过才结束。
