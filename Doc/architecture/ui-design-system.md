# Editor UI 设计语言与控件规范（B1 Light / B1 Dark）

## 1. 定位与约束级别

这是项目当前采纳的 Editor UI 设计契约。**后续新增、修改或生成 Editor UI 代码，必须遵循本文**，
同时遵循 [UI 布局与生命周期](ui-layout.md)、[Editor/runtime 边界](editor-runtime-boundary.md) 和仓库 AGENTS.md。
适用于 Editor 主界面、业务面板、属性编辑器、菜单、浮层与新工具窗口；不规定场景本身的渲染美术风格或游戏内 UI。
Engine 通用 UI 提供能力，不能反向依赖 Editor 的主题、图标或具体面板。

本文中“必须”是代码生成/评审约束，“默认”可在明确业务需要下局部调整并说明原因。
本文记录的是已采纳的设计规则，**不表示现有所有控件或两套主题都已完整实现、通过验收**；已知差距见第 11 节。
源码描述当前能力，本文规定后续 UI 的一致性目标；发现不一致时先定位差距，不能静默把旧实现当作新规范。
任务特有例外写入对应 ExecPlan；稳定的设计规则变更应同步本文和对应主题，不能只留在聊天中。

来源是两份 HTML 的最终生效 CSS 与 inline style：
[B1 Light](../exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/reference/b1_html/Alt.dc.html)、
[B1 Dark](../exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/reference/b1_dark_html/Alt-dark.dc.html)。
原稿中的示意对象、资产、FPS 和品牌拼写不属于产品数据规范。正式品牌为 AiluEngine。
HTML 用于参考，不进入产品运行时；引用位置变动时更新链接，本文不随执行计划归档而失效。

## 2. 共同设计语言

- 紧凑、扁平、工具导向。层级由表面明度、细分隔、字重和间距表达；不把每个属性做成独立大卡片。
- Light 使用暖灰表面和橙色强调；Dark 使用冷黑灰表面和青色强调。两者共享几何、内容、交互和业务能力。
- 强调色用于主操作、选中/激活、焦点、拖放提示，不给普通按钮、整个面板或每个字段随意铺满强调色。
- 文本可读、图标清晰、输入命中正确是共同要求。不能以“配色相近”替代圆角、线宽、密度、基线和状态一致。
- 默认表面不透明、无装饰性大阴影/渐变；仅浮条、菜单等需要与场景分层时使用规定的轻阴影或现有 Popup 模糊能力。
- 内容来自真实业务；未接入的操作保持明确的不可用状态，不绘制假数据、假开关或无业务回调的遮盖层。

## 3. 语义色板

以下 Hex 是 **sRGB 设计值**。表中名称是设计语义，不是声称已存在同名 C++ 字段。
序列化主题颜色使用 sRGB，运行时 Color 使用线性空间；沿用现有加载/序列化转换，不能把 Hex/255 直接当运行时线性颜色。
透明度单独处理，不重复做 gamma 转换。相同语义通过主题/命名样式复用，不在业务窗口内散落硬编码颜色。

| 设计语义 | B1 Light | B1 Dark | 用途 |
| --- | --- | --- | --- |
| background | #E9E7E1 | #0B0C0F | 外层/根背景 |
| surface | #F7F6F2 | #17181C | 面板、当前 Workspace tab |
| toolbar | #F7F6F2 | #121317 | 顶部工具栏 |
| rail / row-hover | #EFEDE7 | #1E2027 | 工具轨、列表弱 hover |
| workspace | #E4E1D9 | #0D0E11 | Workspace 条背景 |
| control-hover | #E4E1D9 | #272A32 | 普通按钮/图标按钮 hover |
| workspace-tab-hover | #ECE9E2 | #1B1D23 | 非激活 Workspace tab hover |
| border | #D3CFC4 | #30343D | 结构分隔、常规边线 |
| border-soft | #D9D6CD | #2A2D35 | 内容 section、资源卡片弱边线 |
| input-line / switch-off | #C9C5BA | #3C404A | 输入底线、关闭开关 |
| text-primary | #1C1B18 | #ECEBE6 | 主文字、激活标题 |
| text-body | #3A362F | #C9CCD4 | 属性/列表/日志正文 |
| text-action | #4A463E | #B4B8C2 | 普通按钮/工具操作 |
| text-secondary | #6B675E | #8E94A2 | 标签、次级说明 |
| icon-muted | #7D786D | #7A8090 | 非激活线形图标 |
| workspace-text | #5B574E | #9AA0AD | 非激活 Workspace 标题 |
| grip | #A39E92 | #6B7080 | 拖动柄 |
| accent | #D63D14 | #22D3EE | 主操作、选中边线、焦点 |
| accent-hover | #C2370F | #67E8F9 | 主按钮 hover |
| on-accent | #FFFFFF | #04161C | 强调色实底上的文字/图标 |
| accent-soft | #F6E2D9 | #0E3640 | 行选中、资源选中外环、拖入预览 |
| selected-icon | #C2370F | #5FE3F7 | 选中行/轨道图标 |
| outlined-surface | #FFFFFF | #22252C | 次级描边按钮 |
| outlined-hover | #F0EEE8 | #2A2E37 | 次级描边按钮 hover |
| outlined-border | #D3CFC4 | #373B45 | 次级描边按钮边线 |
| tile | #FFFFFF | #1F2127 | 资源卡片 |
| folder-foreground | #A8680A | #E2B64A | 文件夹图标 |
| folder-background | #FBF1DC | #241D0E | 文件夹卡片底色 |
| folder-border | #ECD6A6 | #4A3A14 | 文件夹卡片边线 |
| status-background | #1C1B18 | #0A0B0D | 底部状态栏 |
| status-text | #D8D5CC | #A9ADB8 | 状态栏正文 |

不能用一条全局“禁用透明度”代替所有控件的 disabled 样式。禁用前景/背景/边线由对应主题样式明确表达；
不要把 placeholder、次级标签和 disabled 合成一种语义。错误/警告/成功及 X/Y/Z 轴是业务语义色，不能跟随 accent 变色，
优先沿用既有语义样式；新增种类时成对定义 Light/Dark 并检查对比度。

## 4. 尺寸、排版与图标

### 4.1 尺寸坐标与布局密度

以下为 100% 缩放下的参考逻辑尺寸；不是任意 DPI 下应硬编码的物理像素。控件布局、绘制和输入必须使用一致坐标。
沿用现有 DPI/窗口变换，不叠加第二次缩放。细线在最终像素网格上保持清晰，不以绘制偏移掩盖布局偏差。

| 元素 | 规范 |
| --- | --- |
| 主 Toolbar / StatusBar | 高 40 / 24 |
| Workspace 条 / Workspace tab | 高 34 / 28；tab 顶角 8，激活顶条 2 |
| 常规面板标题 / panel tab | 高 32；激活底条 2 |
| SplitView 分隔条 | 命中/布局厚度 6；可见线居中绘制为 70%（4.2），Light/Dark 共用几何 |
| 工具轨 | 宽 44；图形按钮 30×30、圆角 7；图形外的命中区域由宿主布局明确分配 |
| 左列 / 右 Inspector / 底部资源区 | 默认约 268 / 320 / 高 244；使用可调 Dock，不锁死用户 Split |
| Toolbar 按钮 | 高 26，水平 padding 8，图文 gap 5，圆角 6 |
| 图标按钮 | 常规 22×22、圆角 5；Workspace tab 内关闭图形可为 18×18，宿主关闭命中区仍须核实 |
| 普通行 / 紧凑行 | 高 26 / 24；水平 padding 12，图文 gap 8 |
| 输入框 / 属性 label | 输入高 24；普通表单 label 默认宽 52；组件 Inspector 属性行统一宽 120，值列填满余宽 |
| 属性 section | padding 上 8、左右 12、下 10；内部 gap 6，1px 底部分隔 |
| 小节标题 | 高 20；图文 gap 6 |
| 开关 | 轨道 26×15，thumb 11×11，内缩 2；胶囊圆角 |
| 资源网格项 / tile | 项宽 68，图文 gap 4；tile 44×44、圆角 8、边线 1 |
| 资源名称徽标 | 最大宽 66，左右 padding 4、圆角 4；长名称省略 |
| SceneView 浮条 | padding 3、组内 gap 1、圆角 9、边线 1 |
| 状态小牌 | 字号 10.5，padding 上下 3/左右 7，圆角 7、边线 1 |
| 日志行 | 高 18，列间 gap 8；级别列宽 34 |

优先复用 2/4/6/8/12/16 的间距与以上专用尺寸，不强制用单一 8px 网格拉大紧凑控件。
绘制尺寸、布局尺寸与命中尺寸分别核对，不能把 15px 图标当作整个按钮的点击范围。
窄窗口优先收缩弹性空白、限制标签宽度、使用真实滚动/折叠或既有菜单路径；不得挤占相邻文字或缩放整张 UI 截图。
字体或长内容可能超出固定槽，必须通过测量、受控省略或布局调整处理，不能依赖父容器偶然裁切。
多行说明使用普通 `Text::SetAutoWrap(true)`，配合确定宽度与纵向 Auto/滚动容器；需要额外宽度上限时使用 `SetWrapWidth`。
不要按固定字符数拼接软换行；标题/紧凑摘要的单行省略和正文原有段落换行按各自语义保留。

### 4.2 排版

| 用途 | 字体角色 | 参考字号/字重 |
| --- | --- | --- |
| 按钮、面板标题、常规输入 | Body：IBM Plex Sans | 12；正文常规 400，激活标题 600 |
| 品牌 | Emphasis：IBM Plex Sans SemiBold | 14 / 600 |
| 次级标签、紧凑行 | Body | 11.5 |
| 数值、路径诊断、FPS、日志 | Monospace：IBM Plex Mono | 数值/FPS/状态栏 11.5，日志 10.5 |
| 小节/分类标题 | Monospace | 10；参考字重 500、字距 .09em，大写显示 |
| 资源名称 | Body | 10.5 |

角色 API 为 `EUIFontRole::kBody / kEmphasis / kMonospace`，不通过切换内容字符串伪造字重。
项目目前提供 Regular/SemiBold/Mono Regular；参考稿的 Medium 不表示已有该字体资产。缺少真实 face/字距能力时明确记录差异，
不得把 Regular 当已实现 Medium，或擅自给整个 UI 加粗。
测量、布局、换行、光标、命中和绘制必须用同一 face/字号。图文组合按实际字形视觉边界垂直居中，
不能只把字体行盒中心对齐图标后就认为基线正确。数字/轴标签不能与输入底线重叠。
字体使用本地随包资源，保留来源和许可证；不依赖运行时 Google Fonts。中文、混合文本及缺字需要实际检查，不假设存在完整 CJK fallback。

### 4.3 图标

线形为主：参考 SVG viewBox 24×24，默认 stroke-width 1.6、圆角端点/转角；Play 等原稿实心形状保留实心。
常用显示尺寸为 12/14/15/16，资产 tile 图标 20。尺寸按语义选，不能把所有图标统一拉伸到 24。
复用 `EEditorIcon`、`EditorIconButton`、`DrawEditorIcon` 及 B1Controls 图集；资源入口为 `editor://Icons/B1Controls.alasset`。
图标颜色取当前控件 visual 的 content color，资源类型图标可使用语义色，禁止把 Light 的深色像素烘焙进通用图标。
更新 SVG 图集使用 `Tools/BuildEditorIconAtlas.py`，核对枚举/UV/留白/采样，不能手改生成映射或使用 ASCII 文本替代最终图标。
视觉图标、可访问名称/说明、稳定自动化名称各有职责；隐藏文字不能变成重复绘制或重复命中对象。

## 5. 控件契约

### 5.1 按钮和状态

普通按钮透明底；hover 使用 control-hover、前景保持 text-action。主按钮使用 accent/on-accent，hover 改为 accent-hover。
次级按钮使用 outlined-surface/outlined-border，hover 改为 outlined-hover。图标按钮 hover 为 control-hover/text-primary。
参考 HTML 没有单独指定按钮 active 底色，因此普通按住状态沿用相应 hover 外观；不能统一加 accent-soft 粉/青底。
其他控件的 pressed 可由其语义样式定义，不能据此全局覆盖 UITheme 的 pressed token。

| 状态 | 必须遵守 |
| --- | --- |
| normal | 无无关选中或焦点提示；按实际角色使用透明、描边或强调实底 |
| hover | 背景/图标色由样式变化，尺寸、文字位置、边线占位不跳动 |
| pressed | 保留按住反馈和真实 capture；移出/松开后正确清理，不残留 hover 或误执行操作 |
| focus | 必须有可见提示；参考按钮外圈为 accent 2px，与边缘间隔 1px，不改变布局或覆盖字形 |
| disabled | 不执行动作，前景/边线可辨；无 hover/pressed 变化不算缺少状态，不为截图启用未实现业务 |
| selected / checked | 与 hover/focus 分开；由实际选中或值驱动，不能按一次后永远保持装饰性选中 |
| mixed | 多选不同值显示明确混合态，不显示伪造统一值，不写回未编辑的字段 |

Engine 当前视觉优先级为 Disabled > Pressed > Hovered > Focused > Normal。需要组合焦点外圈时沿用正确的控件绘制扩展，
不能改成全局 focused 优先而丢失 pressed。HTML 的 `:focus-visible`、真实 Button focused 与键盘导航能力分开实现/验证。
不把鼠标点击后的焦点图声明为已支持 Tab 顺序、键盘激活或无障碍导航。

### 5.2 输入、下拉、滑条与开关

- 输入框透明底，通常仅 1px 底线，无大圆角外框；聚焦底线 accent，并提供参考的额外 1px 强调。
  placeholder、实际内容、只读、disabled、混合值分开处理。placeholder 不属于值，不进入序列化/剪贴板。
- 属性行 label 与值列统一，数值使用 Mono，向量使用独立 X/Y/Z 语义色和各轴输入；编辑一轴不覆盖其他轴。
  长 GUID/路径允许独立行或省略/复制入口；完整值通过已有详情/复制路径获取，不与按钮互相覆盖。
- 组件 Inspector 的普通属性标签统一为 120 个逻辑单位；按实际字体测量省略长标签，悬停显示完整标签。
  内容区共用右边界：开关以自身宽度靠右，输入文字和只读值右对齐；下拉框、滑条和向量组填满内容列。
  滑条数值框宽 56，滑轨占剩余空间。向量内部轴标签和对象头 Tag/Layer 紧凑行保留专用尺寸。
- Dropdown 沿用原生菜单与绑定，使用线形 chevron，避免 `v` 文字占位。错误、空值、mixed 与真实选择值可区分。
- Slider 使用细轨道，参考 `.rng` 高 4、圆角 2；宽度由可用空间决定，HTML 110 是示意值。
  保留键值范围、拖动、数值编辑与撤销语义，不为统一外观替换业务类型。
- 布尔属性/组件启停可用既有 `CheckBox::SetSwitchAppearance`；on 为 accent、off 为 switch-off，白色 thumb。
  真实 checked/mixed/disabled、焦点和回调不能被纯绘制开关替代；适合复选语义的控件仍可保留 CheckBox。

### 5.3 列表、树、分类入口

普通行高 26，Outline 紧凑行高 24；透明平面行，hover 使用 row-hover，选中使用 accent-soft/text-primary，选中图标为 selected-icon。
选中同时使用文本/图标/底色语义，不能只靠不易分辨的细颜色差；层级展开图标与层级缩进保持一致。
行号是显示序号，不充当实体 ID 或更改序列化；筛选、折叠和多选必须仍指向真实对象。
PlaceActor 分类为紧凑 Mono 小标题，入口为双列 24 高图文按钮、gap 7、左右 padding 8、圆角 5。
业务不支持 VIS/LOCK 等行操作时不得画可交互假按钮；也不得将实体全局 enabled 偷换为 editor-only visibility。

### 5.4 面板、属性节、菜单和弹窗

面板使用 surface，1px 弱分隔，不给活动面板加全窗强调框；焦点/激活主要由标题/Tab 的 2px 标记表达。
Inspector 组件头有真实 disclosure、标题、启停与菜单；折叠/移除/多选编辑必须接入已有 ownership、版本与 undo 路径。
小节大写是显示规则，不能改业务字段/组件名的序列化内容。
菜单/Popup 使用现有 UIManager/Menu 生命周期、焦点、输入捕获与关闭逻辑；只有一个真实命中模型。
对未有专门 HTML 示例的新对话框，组合本文的 section、输入、按钮和语义 token，不另创一套配色/密度。
破坏性操作需按已有产品行为表达，不能在普通菜单里把任意新操作涂成 accent 来代替正确交互设计。

### 5.5 AssetBrowser 与场景浮层

资源 tile 为 44×44/8px 圆角/1px border-soft；文件夹使用 folder 三个语义色，不能回退为大块饱和黄色文件夹。
真实缩略图保留内容，选中为 accent 边线 + 3px accent-soft 外环，名称徽标 accent/on-accent；
不能把整个网格项涂成巨大选中色块。悬停轻阴影参考 0 2px 8px、黑色 alpha .12，不影响布局或替代选中外环。
路径、搜索、网格/列表、滚动及拖放沿用同一模型；重排到 header 时不能复制出第二套控件状态。

SceneView 浮条（左侧工具栏、Cloud Region、右侧 Camera 及其面板）共享视口玻璃效果：实际视口纹理模糊 + theme surface 独立 tint 层（亮色主题 alpha .60、暗色主题 alpha .88），边线 border；获取当前主题 accent（B1 Dark 青、B1 Light 橙）及可读的 on-accent、文字和交互颜色，不固定蓝色。亮色玻璃增加背景透出，并局部加强次级文字对比，避免低亮度背景影响阅读；不改变全局工具栏主题。默认模式 3：大面板采用磨砂材质，局部亮度极端时只增加必要 tint，以约1px柔和边缘高光、约3px内阴影及7px外阴影表达轮廓；小工具栏使用同一圆角 SDF 路径，默认最大5px像素级法向偏移，内侧约9px（受短边40%限制）将原视口纹理混入共享模糊，局部边缘 tint 降低以呈现较清晰的光学轮廓；平滑混合相邻边法线消除内部等距线硬折痕。中心 UV、tint 不变，文字/控件不折射。`_viewport_lens_offset_px` 可热切换1.5（旧柔和模式）至8px，推荐5px。EditorStyle 的 `_viewport_glass_mode` 支持 0=传统平玻璃、1=大面板、2=小工具栏、3=两者（默认），仅影响 SceneView 浮层。主题热切换须刷新存量浮层和控件；背景源或高级材质不可用时回退到不透明主题 surface。状态小牌保留 Light surface alpha .94 / Dark .90。
浮条轻阴影参考 0 2px 10px、黑色 alpha .20；不得扩展为所有面板阴影。
控件必须位于画面内部，画面 inset、渲染输出尺寸、拾取坐标、overlay 位置同步；不能只挪显示图像而保留旧输入区域。

## 6. 主界面组合

Toolbar 左侧品牌徽标 26×26/圆角 6、后 gap 9，品牌文字 14 SemiBold；品牌之后 gap 10，再接 1×18 分隔。
Menu 图标 15，Play 图标 13、左右 padding 18；播放组内 gap 6。中央播放组按窗口居中，
左右组使用实际测量结果留空，不用固定 FPS 槽位假设覆盖长项目名或窗口按钮。
FPS 使用 Mono；项目入口为圆点/名称/chevron 的真实按钮。窗口控制图形位于 22×22 控件内，不能成为整段拖窗区。
Toolbar 空白区域的拖动命中由真实 arrange rect 派生，业务按钮不能被拖窗区域遮盖。

Workspace 与常规面板 Tab 分层：Workspace 激活顶条、panel Tab 激活底条；不互换，也不通过叠加两条重边线强调。
Workspace/tab 关闭、还原、拆分和 Reset 使用 Dock 的既有节点与备份流程；不销毁重建业务面板来模拟位置变化。
工具轨与左右/底部面板服从 Dock 现有 ownership；默认宽高是布局初值，不是强制重设用户布局。
StatusBar 用深色底和 Mono，显示实际状态/性能数据，错误和 Play 状态仍取业务事实。

## 7. 主题与样式的实现位置

| 责任 | 正确位置 |
| --- | --- |
| 外壳几何、Dock/Toolbar/状态栏色、字体资源路径 | `Editor/Inc/Common/EditorStyle.h` 与 `EditorStyle_B1Light/B1Dark.json` |
| 基础颜色/间距/字体参数、命名控件状态 | `Engine/Inc/UI/Style/UITheme.h`、`UIStyles.h` 与 `UITheme_B1Light/B1Dark.json` |
| 主题成对加载、字体校验/提交、revision 失效 | `Editor/Src/Widgets/EditorTheme.cpp` |
| Editor 图标和轻量控件外观 | `Editor/Inc/Common/EditorIconButton.h`、B1Controls 图集与对应原生控件 |
| 排列、输入、绑定与业务动作 | 既有面板/控件/属性编辑器；通用 UI 不调用 Editor |

新增可复用外观优先扩展现有命名样式；局部必须覆盖时在共同 helper/局部控件内集中表达，避免每个窗口裸 Color()/魔法值。
设计语义表不是要求新增一整套 token engine；现有字段足够时直接复用，不引入全局单例、HTML/CSS runtime 或跨层依赖。
实现新命名样式必须核对两份 B1 主题，及旧 Dark/Light/旧文件缺字段时的 fallback，不能仅在 Light 中写新 ID。
已有命名样式包括 `Primary`、`WindowControl`、`Editor.IconButton`、`Editor.ToolbarButton`、`Editor.AddComponent` 等；
`Editor.ToolbarBrand`、`Editor.ToolbarButtonOutlined`、`Editor.ToolbarProject`、`Editor.ToolbarPlay`、`Editor.PropertyDropdown`
目前不能假设所有主题都具有。先查 `Find*Style` 与实际 JSON，再按任务范围补齐或走明确兼容回退。
主题 map 结构、反射字段、资源 URI、序列化兼容遵循当前加载器，不臆造字符串 token 或不存在的 setter。

## 8. 生命周期、输入与缓存

UIElement 子项、Widget root、Dock 节点沿用现有 owner；回调访问场景/选择时校验 lifetime 与 revision。
UI/Scene mutation 在既有主线程路径执行；不在 worker 中操作 Editor 控件，不为外观建立隐式全局状态。
属性变化仍经既有编辑命令/通知/undo，序列化只记录真实数据，hover/focus/展示行号不能写进资产。
隐藏 tab、弹出窗口与动态创建控件同样参与主题更新；主题/font 成对校验后再提交，失败保留上一套有效配置。
布局变化触发 Layout/Transform 失效，纯状态色变化触发 Paint；使用已有 setter，不能直接改字段后依靠每帧重建补救。
保留 OnDemand / texture cache，静止时不因装饰绘制持续更新；主题往返后不能残留旧字形/底色。
新增动画仅在有任务需求和正确失效/时间驱动时实现，参考稿不存在的动效不是默认交付范围。

## 9. 生成/修改 UI 代码的固定步骤

1. 读本文及 `ui-layout.md`；确定控件角色、实际数据/owner、事件、undo/serialization 路径。
2. 列出使用的字体角色、尺寸、Light/Dark 语义样式、适用状态；先查现有 helper/API/主题 JSON。
3. 复用原生控件、布局与业务，新增最薄的必要样式或 helper；同时处理窄窗、长文本、空值、混合值和 disabled。
4. 对共享控件变化检查 Light、Dark 和自定义主题 fallback；对新样式检查两个 B1 文件，不能依赖主题名称猜完整性。
5. 按变更运行最小静态/业务检查，需要编译时只用 `cmake --build --preset build-debug`。
6. 视觉/输入变更按 [主题视觉校验指南](../editor-theme-visual-validation.md) 采集真实证据并逐区审查，记录未覆盖项。

禁止把“构建通过”“主题切换成功”“RPC 控件存在”“生成了 PNG”当成“视觉已符合本规范”。
至少检查受影响控件的 normal/hover/pressed/focus/disabled/selected/mixed 适用项；不适用标 N/A，未测标 Not tested。
对齐以同 DPI、相同尺度的真实截图为依据，场景内容和动态值不做静态像素匹配。

## 10. 新控件/面板提交时应说明

- 用途、控件角色与真实业务入口；状态/数据/lifetime/undo 归属。
- 复用的 helper 和样式 ID，新增样式在两套 B1 及旧主题中的行为。
- 尺寸、文字/图标对齐、长文本与窄窗处理；只有特殊值才解释偏离本文的原因。
- 构建/业务回归/视觉与原生输入分别验证了什么；给出实际截图/产物位置和未验证边界。

文档本身的修改只需相关链接、字段/API、设计值和 diff 检查，不为纯文档变更强制构建或启动 Editor。

## 11. 当前实现边界（编写时源码核对）

- 内置 Light/Dark 已采用 B1 设计，共享 40/34/32/24 的主要高度和紧凑排版；配置和调用方直接使用 Light/Dark，不保留旧 B1 名称兼容。
- B1 Light 与 B1 Dark 当前都提供 Toolbar/Dropdown/ObjectMetadata 命名样式及 Emphasis/Mono 字体路径；
  但不能从主题名称推断自定义主题也具备这些 ID，新增样式仍需显式回退。回退不等于视觉验收通过。
- Toolbar opt-in 外圈目前以 `Editor.ToolbarProject` 样式存在为启用条件；现有实现的鼠标 focused 证据
  不表示已完成两主题的键盘 `:focus-visible`、Tab 导航或无障碍能力。生成新控件时不要把这个条件推广为通用主题能力判定。
- 当前打包字体不保证 HTML Medium/.09em 字距和 CJK 字体覆盖全部精确实现；按实际资源/API 核实。
- WorldOutline 的 editor-only VIS/LOCK 不能用实体 enabled 或全局选择开关替代；本规范未赋予缺失业务能力。
- B1 既有验收仍有暂缓项；本次设计语言落档不关闭它们，不重新宣布 M7 或 B1 Dark 全部通过。

这些条目是能力边界，不是永久允许偏离设计的豁免。任务触及相关控件时，应在授权范围内修复或明确记录差距，
不能为了“遵循规范”顺带展开与用户当前目标无关的改造。
