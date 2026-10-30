# Editor 主题与参考 HTML 的视觉校验指南

适用：让另一个模型检查真实 AiluEngine Editor 与指定 HTML 是否一致，或在授权后逐区修复。
本指南不表示任何主题已经通过验收；一次报告只对其实际主题、区域、状态和运行条件负责。

## 1. 现有资料与入口

- [Editor UI 设计语言与控件规范](architecture/ui-design-system.md)：后续新增/修改 UI 的长期设计契约，先区分其规范值与当前实现差距。

- [B1 M7 验收要求](exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/m7-validation-polish.md)：已有控件级视觉要求、区域矩阵及证据层级。
- [B1 进度及历史问题](exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/progress.md)：可复用验证方法，不继承其他主题的 PASS。
- [B1 Light 规格](exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/reference/design-spec.md)：只对应 Light，不是通用色板。
- [B1 Light HTML](exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/reference/b1_html/Alt.dc.html)。
- [B1 Dark HTML](exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/reference/b1_dark_html/Alt-dark.dc.html)。
- [UI 架构](architecture/ui-layout.md) 与 [Editor 边界](architecture/editor-runtime-boundary.md)：修改前结合源码核实。
- [真实抓帧技能](../.agents/skills/ailu-render-frame-validation/SKILL.md)：采集真实 Editor 证据；产物目录以仓库 AGENTS.md 的 F 盘规则为准。

当前主题选择入口是 `Editor/Src/Widgets/EditorTheme.cpp`，自动化入口是
`Editor/Src/Automation/AutomationService.cpp` 的 `editor.theme`。目前内置预设为 `Dark`、`Light`，采用 B1 设计；配置和调用方直接使用这两个名称，不支持旧 B1 名称别名。
`Dark` 使用 `EditorStyle.json` + `UITheme_Dark.json`，`Light` 使用 `EditorStyle_Light.json` + `UITheme_Light.json`。
配置中的内置路径直接使用这些文件；迁移前的旧 Dark 截图不能作为新 Dark 的视觉证据。上述内容是编写本指南时的源码事实，执行时应再次核对。

## 2. 先填写本次任务卡

```text
目标主题：例如 B1 Dark
参考 HTML：仓库相对路径或绝对路径
目标主题文件：EditorStyle + UITheme 两个实际文件
校验区域：全主界面 / 仅 Toolbar / 明确的其他区域
工作模式：只校验 / 允许修改并复验
Editor.exe：实际使用的完整路径
项目文件、场景：实际路径；已有用户会话是否可操作
窗口客户端尺寸：1920×1080、1600×900、1280×720（或明确限定）
DPI / UI 缩放 / 浏览器缩放：实际值
需要覆盖的状态与交互：明确列表
允许差异：真实场景、资产名称、动态 FPS 等；不能笼统豁免字体或控件形状
产物目录：F:/AiluEngine/TestArtifacts/<主题>Visual_<时间>_<序号>/
```

缺少项目/场景时，优先从已授权的本地配置和 automation session 查找；不能擅自操作不明会话。
先固定范围。仅要求 Toolbar 时，不扩展成整个 M7、性能或全局输入系统改造。
只校验时不修改产品代码、主题文件或默认预设；运行中切换主题、窗口尺寸等可逆操作也必须恢复。

## 3. 从 HTML 提取真正的参考规格

1. 保留 HTML 及相对 assets/vendor/support 文件，记录原文件 SHA256。通过本地 HTTP 服务在浏览器打开，不能只读源码猜效果。
2. 等待脚本、图片与字体加载完成；核对 computed font family、实际字体加载情况、浏览器缩放和 devicePixelRatio。
   网络字体不可用时明确标记字体条件不一致，不把替代字体渲染当作目标稿。
3. 使用最终生效 CSS：考虑选择器权重、后定义覆盖、行内样式、继承、CSS 变量和状态伪类。
   不要只提取第一段 `.tx`、`.ws` 或默认主题色；必要时读浏览器 computed style 和元素矩形。
4. 保存同尺度参考截图，并提取区域尺寸、padding/gap、行高、字体/字重/字号、颜色、边线、圆角、图标大小/线宽、状态规则。
5. 保存为本次产物的 `reference-spec.md`；新主题不能直接复制 Light 的橙色、圆角或 hover 值。

可以复用 HTML 的 SVG，统一导出图集，但必须保留图标形状、viewBox、留白、线宽、颜色语义和许可证信息。
不要把 HTML runtime 接入 Editor；产品仍由现有 C++ UI / Dock / 资源系统实现。

## 4. 固定真实 Editor 运行条件

- 保留 dirty checkout；记录相关源码、主题文件、Editor.exe 和实际 Engine DLL 的哈希。
- 使用当前实现的二进制。需要构建时，只允许 `cmake --build --preset build-debug`；记录退出码，文档校验本身不要求构建。
- 启动独立测试实例，复用现有脚本的备份/恢复模式；记录 PID、可执行文件、项目、场景、窗口客户端尺寸及 DPI。
- 备份可能变化的项目配置、EditorConfig、Dock 布局、UI 配置、场景及其他被驱动触及的文件。
  失败、断言、退出异常也执行 finally 恢复；对原本不存在的文件核对“仍不存在”，不能将 hash_unavailable 当成恢复成功。
- 使用 `editor.theme` 切换目标，并读回实际 `preset`、`style_path`、`ui_path` 等返回信息；UITheme 与 EditorStyle 必须成对核实。
- 待字体/布局/缓存稳定后再截图，必要时隔一段时间抓两张确认稳定；保留 OnDemand / texture cache 的实际配置，不靠禁用缓存掩盖残影。

RPC 参数示例（这是方法与参数示意，不是可直接粘贴的 shell 命令）：

```json
{"method":"editor.theme","arguments":{"preset":"B1 Dark"}}
```

自定义文件可使用 `preset`、`style_path`、`ui_path` 参数；调用方式、权限和响应结构以当前注册代码及现有客户端为准。
不要虚构 CLI 参数、RPC 或状态字段。只读校验不写默认预设，也不为截图保存测试场景。

## 5. 截图与逐区比较

使用 `render.capture_window`，等待 `render.capture_status` 明确完成，验证 PNG 可以打开。
`editor.chrome` 几何和状态读回只作辅助，不能代替实际看图。
若目标包含 ImGui / 独立原生窗口 / 系统合成内容，先确认引擎抓帧是否覆盖；缺失时补实际桌面呈现截图。
主窗口抓帧不能自动证明所有浮窗和弹层都已验证。

先检查整窗是否有布局问题，再打开每区同尺度裁切。保留原图；对照图可按整数倍放大，不能任意拉伸长宽以消除差异。
RGBA 抓帧制作裁切/缩放时先检查 alpha；必要时转 RGB，避免非不透明 alpha 被重采样成黑块。
记录坐标空间和裁切矩形；客户端尺寸、HTML viewport 与输出图片像素尺寸不是天然相同，需显式换算。

| 区域 | 必须检查的细节 |
| --- | --- |
| Toolbar | 品牌、分隔、按钮尺寸/圆角、图标与文字基线、播放组、项目入口、FPS 间距、窗口按钮 |
| Workspace / Dock | 激活条、tab 高度、内边距、拖动柄、关闭/展开图标、Reset Layout 和拖入提示 |
| 工具轨 | 图标形状/线宽、命中区、hover/active 背景、分组间距 |
| WorldOutline | 搜索、列头、行号、层级图标、行高、选中、可见/锁定的真实业务状态 |
| PlaceActor | 小标题、双列图标入口、行高、组间留白、搜索结果 |
| Inspector | 对象头、开关、组件折叠/菜单、节分隔、轴色、输入底线、主按钮与禁用态 |
| SceneView overlay | 画面内边距/圆角、浮条底板、按钮组、相机图标、状态小牌 |
| AssetBrowser | 路径/搜索、网格和列表、文件夹图标、卡片边框/圆角、选中标签与真实缩略图 |
| Output / StatusBar | 时间/级别/消息列、级别色、行距、截断、操作入口、底栏字体 |

按任务范围选用此表；范围外标为 Out of scope。真实数据不同可以屏蔽比较，但不能屏蔽其控件背景、对齐、边框和溢出。
不能用全窗像素差、平均颜色、SSIM 单个数值判定视觉通过。颜色取样应选 UI 平面，明确 sRGB/线性关系，排除场景、文字抗锯齿和动态区域。
如果有数值容差，先写入任务卡；不能看到失败后放宽阈值。字体抗锯齿差异与真实字重/基线/间距差异分开记录。

## 6. 状态与原生交互验证

每个适用控件检查 normal / hover / pressed / focus / disabled / selected；实际不适用标 N/A。
使用原生输入进入状态，抓图时保持状态：不要为了抓 pressed 图先松开鼠标，或把窗口移到屏外导致 hover 丢失。
hover 需要未被遮挡的命中窗口；必要时临时前置但不激活，记录方式并恢复。鼠标移动后等待输入帧再按下，避免旧 hover 路由。

- 按住、移出、松开取消点击，核对 pressed/hover 清除，不触发 Save、关闭窗口等业务。
- **Button focused、键盘 Tab 导航和 HTML `:focus-visible` 不是同一项证据。**
  鼠标取消点击后的 focused 截图只证明该控件焦点外观；要声称键盘焦点对齐，必须通过真实键盘操作进入并检查焦点顺序、跳过禁用控件、外圈和激活。
  若当前 Editor 没有对应能力，记录差异/Not tested，不伪造设置状态截图为原生键盘验收。
- 禁用控件可能不会进入 hovered/pressed；验证其外观与业务均不变，不能为测试而启用缺失功能。
- 项目菜单：原生点击入口 → 点击 Project Settings → 确认真实内容 → 关闭 → 再开关其他菜单验证输入恢复；检查窄窗。
- Play/Stop 等操作验证真实行为并恢复编辑态；普通静态稿有、Editor 没有的业务不能画成假功能。
- 主题往返：目标 → 对照主题 → 目标，检查即时与稳定帧，特别关注字体、图标、禁用标签和缓存残影。

所有区域/状态用 PASS / FAIL / Not tested / N/A / Out of scope 明确标注；没有交互证据，不声称原生交互通过。

## 7. 现有测试脚本如何复用

| 文件 | 可复用部分 | 当前限制 |
| --- | --- | --- |
| `Test/RunEditorPanelAcceptance.ps1` + `EditorPanelAcceptance.py` | 独立实例、备份恢复、面板几何、原生输入、截图、Toolbar 专项 | 硬编码 B1 Light / Dark 往返；没有通用目标主题参数 |
| 上述包装器的 `-ToolbarStatesOnly` | Toolbar 状态、Play/Stop、项目菜单 | 同样从 B1 Light 开始，不能当成 B1 Dark 的验收命令 |
| `Test/RunEditorAssetViewportAcceptance.ps1` + `EditorAssetViewportAcceptance.py` | Asset / SceneView 与持久化证据 | 主题流程也硬编码 B1 Light / Dark |
| `Test/EditorChromeAcceptance.py` | Chrome 几何、抓帧、主题恢复的参考 | 有旧控件树假设，执行前核对；历史失败不自动成为当前 PASS |

使用另一套主题前，先检查全部 `editor.theme` 调用及样式/几何/控件名断言。
可在 F 盘本次产物目录编写专项 driver；若授权维护仓库测试，再给现有 driver 显式增加目标/往返主题参数。
同时调整恢复目标、截图标签、报告中读回的主题信息和每次 capture 的唯一目录，不能只替换第一处 B1 Light 字符串。
适配前先记录测试变更。不要仅为通过测试删除不成立的断言；应说明是旧测试假设错误还是产品缺陷。
没有适配就不要声称这些脚本验证了另一套主题。本文不提供尚不存在的 `-Theme` / `--target-preset` 命令。

## 8. 报告和完成条件

本次产物建议包含：任务卡/运行环境与哈希、HTML 规格、参考截图、Editor 原图、同尺度区域对照、RPC/输入记录、
差异表、构建/运行退出码、恢复核对、最终报告。失败轮次保留，不覆盖；每个状态/播放模式使用独立标签。

```text
区域/控件 | 分辨率/DPI | 状态 | HTML 期望及选择器 | Editor 实际 | 差异及影响 | 证据路径 | 结论
Toolbar/Play | 1280×720/100% | hover | 从目标 HTML 提取 | 实际取值/图像 | 具体差异 | ... | FAIL
```

最终报告先列具体差异，再列已通过项与未测项；附复现步骤和建议修改位置。区分：源码核对、Debug 构建、自动化断言、
capture transport、图像审查、原生交互。构建通过或图片生成成功都不是视觉 PASS。
校验范围内全部必需项有证据且无未解决差异，才可判该范围通过。只通过 Toolbar，不写“整个主题通过”。
不承接 B1 其他暂缓任务，不改变已有 milestone 的状态；需要长期修复时新建对应 ExecPlan，不篡改旧 B1 记录。

## 9. 可直接复制的提示词

### A. 只检查，不修改产品

```text
请按照 Doc/editor-theme-visual-validation.md，对真实 AiluEngine Editor 做控件级视觉校验。
目标主题：Dark（B1 设计）。
参考 HTML：Doc/exec-plans/active/AiluEngine_Light_Editor_B1_ExecPlan/reference/b1_dark_html/Alt-dark.dc.html。
校验范围：<全主界面九个区域，或仅 Toolbar>。
项目文件：<填写 .ailuproject 绝对路径>；场景：<填写>。
Editor.exe：<填写实际 Debug 二进制路径>。
尺寸：1920×1080、1280×720；实际 DPI/UI 缩放必须记录。
工作模式：只校验，不修改产品代码、主题或默认配置。允许为本次校验在独立 F 盘产物目录写测试辅助文件。

先读取仓库 AGENTS.md、指南和相关架构，再核实源码/实际主题入口。
渲染 HTML 并提取最终生效样式，不能直接套用 B1 Light 色板。
现有 acceptance driver 硬编码 B1 Light，先核对并适配本次专项流程，禁止把旧脚本 PASS 当作目标主题 PASS。
使用真实 Editor 截图和原生输入，逐区打开同尺度裁切，覆盖适用的 normal/hover/pressed/focus/disabled/selected。
键盘 focus-visible 与鼠标 focused 分开报告；未验证写 Not tested。
把源码检查、构建、自动断言、抓帧完成、图像审查、原生交互分开记录。
输出具体差异表、复现步骤、参考/实际对照图、建议修改位置、未测项和恢复核对。
所有产物放 F:/AiluEngine/TestArtifacts/<本次唯一目录>/，保留失败证据；结束恢复项目、场景、主题、布局、窗口和鼠标状态。
不要扩大到 B1 其他暂缓项；先完成本次校验报告，不自动修复。
```

另一套主题时替换目标主题、HTML、主题文件和允许差异，不只修改显示名称。

### B. 允许逐区修复并复验

在 A 提示词中替换“工作模式”和最后一句为：

```text
工作模式：允许修改真实 Editor、目标主题及必要测试，按目标 HTML 修复范围内的视觉差异。
先保存真实基线并列出差异，再逐区实现 → Debug 构建 → 原生状态/功能回归 → 打开前后对照图 → 更新本次进度。
不替换 UI 后端，不引入 HTML runtime，不伪造业务或静态覆盖层，不改无关主题/布局，不覆盖已有 dirty changes。
共享控件变更必须验证 B1 Light 与原 Dark 回退；只允许 cmake --build --preset build-debug。
完成明确限定的范围后停止，其余差异记录为后续，不自行扩大任务。
```
