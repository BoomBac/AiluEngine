# M5 · 左侧浏览/输出 + 右侧 Inspector

**Prerequisite:** M4=PASSED。**Exit Gate:** M5=PASSED 才能开始 M6。

## Purpose

在 B-1 默认 Dock 布局中完成左侧 WorldOutline / PlaceActor / Output 和右侧 ObjectDetail 的**真实功能面板**与紧凑扁平视觉，重点保证高信息密度、可读性和可编辑性，而非模仿示意数据。

## Scope

- 左轨图标与活跃反馈（在 M4 轨道基础上完善，不创建额外导航状态系统）。
- WorldOutline 标题/场景摘要/搜索/Tree 行/显隐与锁定状态表现。
- PlaceActor 分类、搜索、条目样式；与现有 Spawn 行为一致。
- Output 日志列表（INFO/WARN/ERROR）、过滤与选中状态；保留高密度并允许滚动。
- ObjectDetail 头部（名称/Tag/Layer/Prefab 操作）和组件块（Transform、Renderer、Collider、Script 等）视觉。
- 将硬编码深色 `Color` / Margin 迁移到 M2 提供的 Token / named StyleId；优化基础 PropertyRow 的宽度/三轴编辑，而不改编辑器的数据写入逻辑。

## Non-goals

- 不新增游戏对象/组件业务语义，不更改 ECS、Prefab、Undo 框架；示例图中出现但当前引擎尚未支持的字段不得伪造。
- 不为 Inspector 创建一个第二套属性编辑架构；不强制所有自定义组件面板都立刻 1:1 模仿设计稿。
- 不把左列写成不可拆分的多面板静态 HTML；停靠关系由 M4 的 Dock tree 提供。

## Architecture Constraints

- 保留 `WorldOutline` 的 `ITreeViewDataSource`、多选、过滤、拖动重排/父子层级等现有功能。
- `ObjectDetail` 中组件 enable/remove 必须继续通过原 `ComponentEditorRegistry` 的回调与 `SceneMgr` 标脏，Undo/Redo 可用。
- 统一复用 M2 的 `Editor.PropertyInput`、`Editor.SectionHeader`、`Editor.IconButton`、`Editor.TreeRow` 等 StyleId，不重复写私有色块常量。
- 多选 / 无选中 / 不存在属性的 fallback 要明确；不要让组件移除操作落到错误对象。
- 行高/紧凑布局支持在 268px 左栏与 320px Inspector 中显示，长文本合理截断，tooltip 可读。

## Baseline

- `Editor/Src/Widgets/ObjectDetail.cpp` 有 `kComponentBlockBg`、`kComponentBlockBorder` 和近黑色 header brush override；目前使用圆角卡片嵌套 `UI::CollapsibleView`。
- `ObjectDetail::CreateComponentBlock` 会动态增加 enabled Checkbox / remove Button，并在后续创建 Context 时调用组件系统。
- `WorldOutline.cpp` 中 `SceneTreeDataSource` 包括过滤、层级展开与多种状态，直接翻写 Tree 逻辑风险高。
- `PlaceActor.cpp` 存在直接硬编码灰蓝 `Color`，需迁移主题。
- HTML 最终设计：左 268px，普通行 26px、次级 24px；Section header 20px；Inspector `.sec` padding 8/12/10；输入 24px；字段标题宽 52px，XYZ 三列紧凑。

## Target Outcome

在实际选中一个有多个组件的对象时，Inspector 呈现 B-1 浅色、薄分隔的 Property 面板，组件标题折叠/开关/移除、数字字段、下拉和拖拽资源可正常工作；左侧 WorldOutline/PlaceActor/Output 以同一视觉语言运行，真实对象/日志可操作。

## Relevant Files

- `Editor/Src/Widgets/WorldOutline.cpp`、`Editor/Inc/Widgets/WorldOutline.h`
- `Editor/Src/Widgets/PlaceActor.cpp`、`Editor/Inc/Widgets/PlaceActor.h`
- `Editor/Src/Widgets/OutputWindow.cpp`、`Editor/Inc/Widgets/OutputWindow.h`
- `Editor/Src/Widgets/ObjectDetail.cpp`、`Editor/Inc/Widgets/ObjectDetail.h`
- `Editor/Inc/Inspector/ComponentEditorHelpers.h`、`ComponentEditorRegistry.h`、`ComponentEditors/*.h`、`Editor/Src/Inspector`（按实际文件树）
- `Editor/Inc/Common/EditorUIHelpers.h`、`Engine/Inc/UI/Style/UITheme.h`
- `reference/design-spec.md`、`reference/b1_html/Alt.dc.html` 中 Inspector 结构

## Milestones

本阶段业务面板只覆盖左列和 Inspector，AssetBrowser / SceneView 在 M6。

## Implementation Tasks

### T1. 左轨/WorldOutline

- 左轨与 M4 的真实 ActivateDock 行为对齐；为常用入口补 tooltip、hover/active/disabled，确保 rail 不遮挡左 Dock resize 边。
- WorldOutline 顶栏以 B-1 一致的标签样式呈现，内容区紧凑；场景名称、实体数从真实 Scene/数据源获取。
- 搜索框 24px，查找与重置逻辑沿用原代码；实体 Tree 行 26px，图标、缩进、展开箭头与层级保持正确。
- 选中/hover 改为 `accent_soft` / `hover_row`；多选、高亮范围/焦点不同状态可识别。
- B-1 有 VIS/LOCK 表达；先核对是否已经有真实显隐/锁定功能。已有则展示；不存在则不画可点击虚假功能，记录 `Known Follow-ups`。

### T2. PlaceActor 与 Output

- PlaceActor 原生类别和条目映射为紧凑列表，分类 header 保持分组语义；搜索无结果显示真实 empty state。
- PlaceActor 的拖放/点击 Spawn 继续有效，不丢入参和 PlaceActorRegistry 的注册类型。
- Output 保留时间、级别、来源、日志正文、过滤、清空等已有功能；显示风格跟 B-1 小字号 Mono/弱分隔，保证 Warn/Error 可辨识。
- 省略过大边框和固定空白区，但不能通过每帧重新重建控件来降低布局难度。

### T3. Inspector 框架与 PropertyRow

- 改造 `ObjectDetail::CreateComponentBlock`：优先去除深色卡片底，Section header 用扁平 20px 标题/细分隔，块间以轻量隔线替代嵌套边框。
- 顶部显示名称/启用/Tag/Layer/Prefab 入口：已有业务语义使用已有 API，未支持功能不要放入可点击空按钮。
- 统一标签宽度 52px 左右；三轴 X/Y/Z 在 320px Inspector 可编辑；颜色提示可按 X 红/Y 绿/Z 蓝保留，但色彩不应压过橙色 Accent。
- InputBlock 数字编辑包括负数、小数、拖动修改、失焦提交/取消；测试 Undo/Redo，不能为视觉样式破坏事务。
- 组件 disabled / remove / collapse 真实可操作；上下文菜单（如存在）使用 Popup 风格而不是不透明硬深色。
- `ReflectedPropertyPanel` / 组件专用编辑器按实际可见区域逐步替换 StyleId，不直接重写数据绑定与组件 Editor 接口。

### T4. 响应与真实案例

- 无选中、单选 Transform、单选复杂组件、多个对象、prefab instance、缺失资源、长组件名分别拍图并操作。
- 最窄支持 320px Inspector（实际可缩小时按组件列压缩/换行），避免文本输入覆盖 reset 按钮。
- 记录示意稿中没有对应功能的数据字段，写明“暂不显示”，不可为了截图填示例属性。

## Acceptance Criteria

- [x] 左列/Inspector 主表面改用 B-1 命名样式；移除深色组件卡片和硬编码蓝灰字色。
- [x] WorldOutline 搜索、单选/多选与真实 SceneView Selection 联动由后台 Editor 验证；树重排按 D010/D015 暂缓。
- [x] PlaceActor 搜索与真实类别/条目显示、Output 级别过滤及文本搜索通过运行验证；原生 PlaceActor 拖放创建、Output 清空/滚动交互暂缓。
- [x] ObjectDetail 查看真实属性、组件 enable/remove/collapse 和 Transform Undo/Redo（RPC 数据路径）通过验证；Prefab 操作场景及原生 InputBlock 输入暂缓。
- [x] 模板 320px Inspector 的 XYZ 三轴和 Light 组件字段可见；未覆盖手动缩窄、长字段全量与系统 DPI 变化。
- [ ] 【D010/D015 暂缓/未测】Prefab、缺失资源、禁用组件持久态及所有边界组合；现有无选中、多选和临时组件禁用/移除未见假数据或崩溃。
- [x] Dark→B-1 回退更新已打开面板，无暖灰残留；Debug 构建、后台抓帧、正常退出证据记录完成。

## Validation

- 手动真实场景：创建实体 → WorldOutline 搜索并选中 → SceneView高亮 → Inspector 修改 Position → Undo → Redo → Remove Component / Toggle → Output 验证日志。
- 切换 Dark/Light，重复选中/无选中；对照设计稿检查色板、间距和控件信息密度。
- 用 `render.capture_window` 在场景单选复杂对象后抓左列 + Inspector；检查多个组件没有 overflow。

## Decision Log

- D018：检查当前 WorldOutline 与 Scene 数据/API 后未发现实际 VIS/LOCK 能力；不增加伪造的显示/锁定控件。Tag/Layer 保留已有真实 Inspector 字段。

## Surprises & Discoveries

- `ObjectDetail` 使用动态组件编辑器注册，样式迁移要覆盖自定义组件，而不仅是 Transform。

## Known Follow-ups

- AssetBrowser / RenderView 在 M6；其内部仍可能有硬编码样式，不能因此阻塞已完成的 M5 独立 Gate（如左/右范围已达标）。
- 原生树拖放重排、PlaceActor Spawn、InputBlock 鼠标/键盘提交、Prefab/缺失资源案例和 Output 清空/滚动完整交互仍未验收；依照 D010/D015 记录为不阻塞事项。
- Tooltip 专项未验证；1280×720 综合抓帧发现 AssetBrowser 内部 tab / 搜索控件有挤压，交由 M6 处理。

## Outcomes

M5 左侧浏览/输出与右侧 Inspector 已按 D010/D015 修订范围完成。后台 Editor 功能脚本和代表帧证据见 `progress.md` 与 `F:/AiluEngine/TestArtifacts/LightEditorM5_20261029_01/acceptance_run_10/`。上列 native input 和边界案例仍待补验，不计作通过。

## Resume Protocol

读 README、progress 与本文件；核对 M5 Gate。M5 已按 D010/D015 修订范围通过；继续时转读 M6 执行文件。保留此处未验收的原生交互及边界案例记录。
