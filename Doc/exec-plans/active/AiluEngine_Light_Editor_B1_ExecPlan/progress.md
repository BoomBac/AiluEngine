# AiluEngine B-1 Light Editor · Progress / Handoff

## Current Milestone

**M7 — 控件级视觉复刻 — IN PROGRESS / NOT PASSED；M1–M6 按 D010/D015 修订范围通过。**
用户要求实际视觉与 `reference/b1_html/Alt.dc.html` 基本一致，不能用编译、颜色或布局几何通过替代逐区实际视觉验收。

### 下次会话直接续接（2026-10-30）

- 先读本节、README.md 与 m7-validation-polish.md；本文件后半部逐轮记录为详细证据。早期 M1–M6 的历史
  Next Step/清理记录不得覆盖本节现状，不要重新开始 M6，也不要仅据旧 milestone PASSED 宣称最终视觉完成。
- 最新实现：Plex Regular/SemiBold/Mono 字体角色与事务加载；B1 AssetBrowser 标题操作区/底栏；Inspector 节缩进、
  边框 coverage、对象名下并排 Tag/Layer、线条下拉箭头、独立 GUID 行；Toolbar 品牌/分隔/紧凑按钮/居中播放组/
  项目入口/FPS/窗口图标。均在当前 dirty 工作树，未提交；保留其他修改。
- 最新最终证据：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Toolbar_01/`。
  build-debug-06.log 编译通过；probe-04 干净 B1 1920/1280 geometry PASS、roundtrip-02 主题往返 PASS、
  panels-06 完整面板 PASS。已查看 probe 两张 PNG、panels-06 no_selection_1920/all_panels_1280/dark/restored/
  presented_b1_inspector 及关键 ROI 裁切。source-manifest.json 固定源码、测试脚本与 Editor.exe SHA256；
  panels-06 restoration 11 项均 restored，未留运行中的测试 Editor。
- 不隐藏失败：B1→Dark→B1 后 0.25s 过渡帧的全窗缩略图曾在肉眼审查中显得标签发白，随后用原尺寸 6× ROI 裁切和
  roundtrip-02 的 0.3s/2s 图确认 Toolbar、Inspector 实际内容存在且颜色正常；面板测试已把主题切换等待改为 1s。
  仍不能把该过渡瞬间当成“所有状态已验收”。项目入口菜单尚未做原生点击回归。此前 assets 启动访问冲突
  -1073741819 仍无根因证据；Git pack 读取问题本次未阻塞相关文件 diff check。
- 下一步优先级：Toolbar 剩余 hover/pressed/focus 与项目菜单原生点击，随后继续 Outline VIS/LOCK 正确业务契约、
  其他区域残差、DPI、性能与启动崩溃调查。Scene::SetEntityEnabled 不是 Editor visibility，未找到实体锁定接口；
  不可把现有启停开关换眼睛图标冒充完成。
- 验证环境：EditorDirectory=`F:/AiluEngine/artifacts/out/editor/bin/x64/debug`；
  ProjectFile=`C:/Users/BoomBac/OneDrive/AiluTestProj/empty.ailuproject`。只用 `cmake --build --preset build-debug`。
  原生面板回归 Test/RunEditorPanelAcceptance.ps1；完整资产/重启 Test/RunEditorAssetViewportAcceptance.ps1，传以上两项
  和新鲜 OutputDirectory。产物统一 `F:/AiluEngine/TestArtifacts/`；启动前保护布局/config/scene，结束检查恢复哈希。
- 自动化注意：MouseMove 后需留一帧再 MouseDown，使 ImGui/native hover 路由更新；主题重建后重新查询坐标。
  capture_window 在 ImGui 合成前，需实际 presented 桌面捕获核验遮挡，不能只看 native capture。
  `Test/EditorChromeAcceptance.py` 仍按旧 SceneView 直接 Image 子项检查，当前会在 StopIteration 失败，使用前需先更新其结构断言。


## Progress

| Milestone | 状态 | Commit / 主要证据 | Gate |
| --- | --- | --- | --- |
| M1 Theme infrastructure | PASSED | master / 645f9f663285941bbd73d81430226e409e1ac7fd 基线；工作树修改；证据见下 | PASS（修订范围；交互暂缓） |
| M2 B-1 tokens & controls | PASSED | F:/AiluEngine/TestArtifacts/LightEditorM2_20261029_01/final_binary_acceptance/result.json | PASS（原生交互暂缓） |
| M3 Editor chrome | PASSED | verified_background_texture/result.json; verified_background_geometry/result.json | PASS（修订范围；原生交互暂缓） |
| M4 Workspace & layout | PASSED | F:/AiluEngine/TestArtifacts/LightEditorM4_20261029_01/acceptance_resume_01/visual-analysis.json | PASS（修订范围；原生交互暂缓） |
| M5 Outline & inspector | PASSED | F:/AiluEngine/TestArtifacts/LightEditorM5_20261029_01/acceptance_run_10/run/result.json | PASS（D010/D015 修订范围；交互延后项见下） |
| M6 Asset & viewport | PASSED | F:/AiluEngine/TestArtifacts/LightEditorM6_20261029_15/initial/run/result.json; restart/run/result.json | PASS（D010/D015 修订范围；资产原生交互延后） |
| M7 Final acceptance | IN PROGRESS | 用户截图指出控件差异；见 M7 控件级复刻清单 | NOT PASSED |

## M1 Implementation / Files

- `Editor/Src/Widgets/EditorTheme.cpp`：最薄协调层，复用已有两个全局主题对象；成对临时加载、缺省字段合并、形状/基本尺寸检查、错误保持旧对象与路径；规范化完整路径匹配热重载。
- `Editor/Inc/EditorApp.h` / `Editor/Src/EditorApp.cpp`：EditorConfig 持久化 preset + 两个路径；缺失字段保留默认 Dark；启动/目录监听接入统一 Apply；自定义主题加入原有 FileWatchService，原生目录避免重复登记。
- `StyleThemeEditor.{h,cpp}` / `EditorPreferencesWindow.cpp`：显式加载、预设按钮、实时字段修改共用刷新路径；展示活跃预设/路径，其他入口切换后同步路径，Save 返回实际 archive 保存结果。
- `Editor/Res/UI/EditorStyle_Light.json`：仅将已有 `DefaultLight()` 外壳色板保存为可编辑/保存的独立文件；不包含 B-1 tokens，不覆盖旧 Dark/Light。
- `Engine/Inc/UI/Style/UITheme.h`：`BumpRevision(previous_revision)` 保留无参语义，成对替换时保证 Revision 单调增加。
- 所有已登记 Widget 的完整子树触发 LayoutAndPaint，包括隐藏内容；保持 OnDemand/纹理缓存模式。`EditorLayer.cpp` 修复 Toolbar 背景被基础 Border 样式覆盖的问题，使用已有显式 override。
- `AutomationService.cpp`：`editor.theme` 提供预设/自定义 pair 应用、命名样式诊断和临时双对象快照；沿用 ExternalEffect 权限门控。
- `Test/EditorThemeAcceptance.py`：真实窗口 Editor 自动化回归脚本；仅向指定的新证据目录写入测试 JSON/PNG，finally 恢复起始主题。
- `Editor/Inc/generated/EditorApp.gen.*` 由正常 AiluHeadTool/build 更新，未手改。
- 长期事实同步至 `Doc/architecture/editor-runtime-boundary.md`。

## Decision Log

- 初始 D001–D005 保留，见 README。
- D006：沿用 EditorConfig 保存活跃路径，不创建额外 singleton 或重复主题对象。Dark 使用旧 `EditorStyle.json`；Light 使用现有 DefaultLight 外壳导出的独立资源。
- D007：引擎现有 String-key HashMap 已支持对象/数组两种表示。Editor 局部统一表示并合并缺省字段，不修改引擎序列化器。
- D008：保留原有“重新获得焦点时扫描文件”的文件监听时机；后台热重载测试通过原生 WM_SETFOCUS → WindowFocusEvent → FileWatchService → dispatcher 路径触发，不用显式 Apply 冒充热重载。
- D009：保持 JSON sRGB / 运行时线性颜色机制。现有浮点写回精度造成单次往返约 0.0001 的末位差；全字段比较容差 0.00011，不在 M1 扩大为通用序列化精度改造。
- D010（2026-10-29，用户明确修订）：用户要求“继续完成你可以进行的，交互项暂时忽略，不阻塞任务”。M1 原生 Play/Pause/Stop、Dock 拖放/浮动、Preferences/StyleThemeEditor 原生输入、隐藏/浮动表面重新显示及保存业务操作暂缓，保留未验收记录，但不再阻塞 M1。本轮只关闭 M1，不自动开始 M2。

- D011（M2）：B1 Light 为可选预设，使用 `EditorStyle_B1Light.json` + `UITheme_B1Light.json`；原 Dark/Light 和缺省启动不变，最终默认切换仍留 M7。
- D012（M2）：复用现有 UIColorTokens 和 named styles，不加全局 Token 字段或 CSS 系统。新增命名样式见 M2 实现记录。
- D013（M2）：主窗口 UI PNG 不应再做 Reinhard；新增 `_tone_map_hdr` 序列选项，默认 true 保留场景抓帧行为，仅 `render.capture_window` 设 false，manifest 明示。旧 M1 PNG 亮度不能直接作为精确 sRGB 基线。
- D014（M2）：沿用已打包 Open Sans MSDF（SIL OFL 1.1）。IBM Plex 未打包；Victor Mono 仅 TTF、未接入运行时图集。本次不扩展字体系统，记录等宽/CJK 偏差。
- D015（M2）：沿用用户“交互项暂时忽略，不阻塞任务”的指示。真实控件的程序化状态/选择 API 用于状态渲染检查，不冒充原生鼠标键盘验收。

## Surprises & Discoveries

- 实际 `SerializeSpecializations.h` 已兼容 Light 的 object map；未确认任何原始主题 Map 格式损坏。
- `UIElement::InvalidateStyle` 不递归；仅刷新 Root 并不足以在版本号相同时刷新后代。现在递归失效并保持 Revision 单调增加。
- Toolbar 原先直接写 `_bg_color` 再 ResolveStyle，会被基础样式覆盖；已在原位置修复。
- 现有 Pause 回调仅输出 `Pause is not wired yet`；Open Scene 按钮也为占位行为。M1 没有重做这些业务功能。
- Light 下 WorldOutline/资源树等文字存在既有低对比/硬编码颜色；截图真实反映该限制，业务配色仍属于 M2/M5，不宣称 B-1 视觉完成。

## M1 Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM1_20261029_01/`，没有提交测试截图/日志到计划目录。

Environment: Windows 10 build 19045，NVIDIA GeForce GTX 1050，系统 DPI 96 (100%)；本次主窗口截图 **1352×817**。没有声称验证 1920×1080 或其他 DPI。

### Source / build

- 首次 `git status --short` 仅有未跟踪的本计划目录；执行前没有其他 dirty 文件。
- 所有构建均使用 `cmake --build --preset build-debug`；最终 `build-debug-final-verified.log`：编译/链接成功。
- M1 反射字段由 AiluHeadTool 生成；不涉及场景/资产 schema 变更，不修改第三方代码。
- `git diff --check` 已执行；运行期 JSON/log 的 CRLF 提示与源码空白错误分开记录。

### Real Editor automated regression

- 独立启动 Debug Editor，项目 `F:/AiluEngine/AiluTestProj/empty.ailuproject`，场景 `Assets/scene/empty.almap`（7 entities）。旧配置不含 Theme 字段时启动 Dark 成功。
- 切换 Light 后正常关闭并独立重启，`final_acceptance/result.json` 证实恢复 Light；最终独立进程 PID 205580 验证完整成对文件路径。
- 最终命令：`python Test/EditorThemeAcceptance.py --project F:/AiluEngine/AiluTestProj --output F:/AiluEngine/TestArtifacts/LightEditorM1_20261029_01/texture_acceptance --expected-preset Light`。
- 最终进程级环境 `AILU_EDITOR_UI_TEXTURE_CACHE=2`；没有改持久化缓存设置。`texture_acceptance/result.json` = **PASS**。Geometry/default 路径另有 `final_acceptance/result.json` = PASS（Revision 补强前，不能替代最终二进制的 Revision 验证）。
- 10 次 Dark→Light 往返；最终脚本断言每次 Revision 严格增加（启动 6，完成主要测试 74）。
- Dark/Light 显式加载与 Save→Reload 全字段比较通过（上述精度容差）。Primary / Popup Button / Popup Input / Popup Border / DropdownPopup 均存在。
- Popup 样本：Dark tint sRGB `[0.1298,0.1397,0.1597,0.72]`，Light `[0.9399,0.9499,0.9599,0.72]`；两者 Brush 均 `kBackdropBlur`，radius 均 `[6,6,6,6]`；字体分别 12 / 14。
- 活跃文件热重载：按钮 min width 80→117、按钮颜色改变；EditorStyle toolbar height 34→42，并改变 shell 背景；恢复成功。修改已经登记但非活跃的文件不串主题。
- 坏语法、字段类型、数组根、空对象、无已知字段、零字号、错误命名样式、损坏 shell、不存在文件共 **9 个显式拒绝用例**，逐一断言完整诊断状态（含路径与 Revision）不变；额外验证活跃文件损坏后的热重载保持与恢复。
- `texture_acceptance/rpc.json` 保存实际请求/结果；损坏输入的预期错误单独可追溯。
- 运行存在原有 TextureMaxSize 元数据读取错误/PSO debug warnings；没有将“无异常日志”标为通过。
- 三个测试 Editor 均发送 WM_CLOSE 正常结束；最终 WaitForExit=True。没有强杀或保存测试场景改动。

### Capture transport / image review

最终四张主窗 PNG，已完成传输并实际打开检查：

- `texture_acceptance/startup_light/session_1/window_0000.png`
- `texture_acceptance/light/session_2/window_0000.png`
- `texture_acceptance/active_hot_reload/session_3/window_0000.png`
- `texture_acceptance/restored_dark/session_4/window_0000.png`

`visual-analysis.json` 保存尺寸、平面 ROI 与命名样式样本。Inspector 平面 ROI `(1100,400)-(1250,500)` 在 Light 为 RGB `(182,182,184)`、Dark 为 `(34,34,42)`；热重载后按钮和 42px Toolbar 发生可见变化，恢复后 Dark 可读。SceneView/缩略图不作为主题色差比较对象。

结论：**可见 OnDemand 表面与启用 Texture Cache 的本次窗口路径更新得到图像证据**；没有把开关打开等同于所有 Widget 都实际命中 Texture Cache，也没有证明隐藏/浮动窗口的完整交互和所有输入状态均已通过。

### Native input / deferred acceptance（用户要求暂缓，不阻塞）

- `native-input-accurate.json`：真实光标位置 + WM 鼠标事件经过原生窗口路径，对象选取读回 GUID `b5dcd483-d040-4cd0-839f-de05f4b9cdee`，通过。
- 同一测试的 Play/Pause/Stop 没有读回预期模式变化，**未通过 / 原因待查**；不能用 automation 应用主题成功代替 Toolbar 业务按钮回归。
- Dock 拖放/浮动窗口、Preferences 和 StyleThemeEditor 的原生按钮/键盘/滚轮、保存业务的完整交互回归尚未闭环。源码路径已统一，不能据此宣称原生交互验收通过。

### M1 acceptance checklist

- [x] Dark/Light 与命名样式加载，保存再读的全字段一致性（既有精度容差）。
- [x] Theme/EditorStyle 成对切换、活跃 preset/path 持久化；原生 UI 展示入口已实现。
- [x] 活跃路径热重载和非活跃路径隔离（焦点触发扫描）。
- [x] 本轮非交互视觉范围：可见主窗 OnDemand/启用 Texture Cache 路径的实际更新与恢复已有 PNG 证据。
- [ ] 【用户暂缓，不计入本轮 Gate】隐藏/浮动表面重新显示与完整输入场景的视觉验收。
- [x] 损坏输入保持旧完整 pair，日志与恢复通过。
- [x] 旧配置默认 Dark、旧资源与 dock layout 启动并正常关闭；未覆盖原始 Dark/Light 主题文件。
- [ ] 【用户暂缓，不计入本轮 Gate】完整 Editor 功能回归：原生 Play/Stop、Pause 基线限制、Dock、保存/输入仍未验收。

**M1 Gate = PASSED（按 D010 用户修订范围）。这是非交互范围的通过，不代表暂缓交互已通过或整个 B-1 视觉目标已完成。**

### Noninteractive closeout audit（2026-10-29）

- 读取并复核最终 `texture_acceptance/result.json` / `rpc.json`：86 次请求，9 次预期拒绝，53 次成功主题状态样本；全部命名样式/Popup Blur 存在，状态序列 Revision 不倒退。
- 四张最终 PNG 均实际存在且通过图像解码完整性检查，尺寸均为 1352×817。
- 当前 Editor.exe SHA256：`aa51fa5866f1001e4d9df7a654c4c6afc74eec34c20fddb08c3f2a66426ad1ec`；本轮核查的 8 个相关编译输入均未晚于该二进制。本轮未修改源码，无需重复编译/启动 Editor。
- `git diff --check` 通过；只有既有运行期文件的行尾提示。
- 审计记录：`noninteractive_closeout_20261029/audit.json`。上述为已有运行证据的当前复核，不冒充新一轮 GUI 测试。

## M2 Implementation / Files

- 新资源：`Editor/Res/UI/EditorStyle_B1Light.json`、`UITheme_B1Light.json`。sRGB 色板来自最终 HTML CSS；保留 M1 外壳高度，未做 M3 的 Toolbar/Workspace/Dock 布局变更。
- `EditorTheme.cpp`、`StyleThemeEditor.cpp`、`EditorPreferencesWindow.cpp`：B1 Light 的成对应用、显式加载识别及预设选择；继续复用 M1 持久化/热重载/失效路径。
- named styles：`Editor.IconButton`（22×22）、`Editor.ToolbarButton`（26px）、`Editor.PropertyInput`（24px、仅底边线）、`Editor.SectionHeader`（20px/10px 字）、`Editor.SecondaryTree`（24px/11.5px 字）、`Editor.AssetTile`（暖灰/8px 圆角表面，实际 Tile 尺寸由后续业务消费）；保留 Primary、WindowControl、Popup、DropdownPopup。
- 默认 Button 12px、最小宽度 0（不强制 80px）；Tree 26px；Input 24px；Table 行 26px/标题 24px；ScrollBar 8px。主面板使用不透明 Surface，仅 Popup named styles 使用 `kBackdropBlur`。
- `Engine/Src/UI/Basic.cpp`：Button 在 Paint 时同步当前状态文字色（状态变化只触发 Paint）；InputBlock 字体/主题重算保留有效 UTF-8 选区，内容替换仍清除选区，空内容重置位置，拖选标志初始化为 false。
- `ImageCaptureTypes.h`、`PngCaptureEncoder.{h,cpp}`、`ImageCaptureService.cpp`、`AutomationCaptureService.cpp`：修正已合成 UI PNG 被二次色调映射造成的灰暗；场景 PNG 默认路径与 DDS 原生输出不变。
- `AutomationThemePreview.cpp`：仅 Debug 外部效果权限下可调用的临时原生控件 popup，关闭后释放；UIManager 持有 popup 和其样例数据源生命周期。它不注册永久 Dock 面板，不替换业务数据。
- `Test/EditorB1ThemeAcceptance.py`：静态资源/字体检查，以及真实 Editor 的预设往返、保存再读、选区状态、热重载、PNG 像素断言；管道连接使用有界重试，finally 关闭样例并恢复原 pair。
- 架构事实更新：`editor-runtime-boundary.md`、`ui-layout.md`、`rendering.md`。

## M2 Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM2_20261029_01/`。延续 Windows 10 build 19045 / GTX 1050 / DPI 96（100%），窗口 1352×817；未声称验证 125%/150%。

### Build / static

- 所有构建均为 `cmake --build --preset build-debug`；最终 `build-debug-verified.log` 编译/链接成功。未使用 develop 构建。
- `python Test/EditorB1ThemeAcceptance.py`：PASS；原 `EditorStyle.json`、`UITheme_Dark.json`、`UITheme_Light.json` 与 Git 基线比较未改动。
- 静态断言涵盖主要色值、命名样式、Popup Blur、紧凑尺寸以及 Toolbar 高度未提前迁移。
- 字体实际来自 `Engine/Res/Fonts/msdf/Open_Sans/{atlas.png,atlas.json}`；字形 95 个，**不含中文**。许可证 `Engine/Res/Fonts/Open_Sans/OFL.txt`。正文 12px、小节 10px，mono 标题暂使用同一 Sans，未下载或打包新字体。中文/等宽差异是既有能力限制，未宣称解决。

### Real Editor / regression

- 后台独立进程 run1/run2/run3 均使用本次 Debug Editor，项目 `F:/AiluEngine/AiluTestProj/empty.ailuproject`、场景 `Assets/scene/empty.almap`；进程级 `AILU_EDITOR_UI_TEXTURE_CACHE=2`，不改持久化缓存开关。
- B1 成对持久化：`run1/persist-before-close.json` 记录 B1 pair；正常关闭后的独立 run2 在 `acceptance_final/result.json` 初始状态确认为 B1 Light。
- 最终二进制命令：`python Test/EditorB1ThemeAcceptance.py --project F:/AiluEngine/AiluTestProj --output F:/AiluEngine/TestArtifacts/LightEditorM2_20261029_01/final_binary_acceptance`。
- 最终 `final_binary_acceptance/result.json`：**static=PASS / live=PASS**。覆盖 B1→Dark→B1、Save→Reload、命名样式、真实原生控件状态渲染（程序化设置）、实际输入选区在绘制后以及主题重新应用后保持。
- B1 热重载使用 F 盘独立 JSON 副本，经 WM_SETFOCUS → 原有 FileWatchService：Tree 行高 26→28、Accent `#D63D14`→`#C2370F`，读回数据、现有输入选区保持和实际 PNG 像素均通过。显式色板 swatch 在验证现有选区保持后重建，以显示更新后的 Token；不把 swatch 的显式颜色 override 当作动态绑定。
- M1 回归：`m1_regression/result.json` PASS，Dark/Light 10 次往返、活跃/非活跃热重载、损坏输入完整回滚与恢复。该回归在选区修复后执行；最后仅补充 InputBlock 拖选初值，最终二进制再次完成上述 M2 全量脚本。
- 一次补充脚本遇到本地 named pipe 短暂忙，保留 `b1_hotreload/` 的部分记录；添加有界连接重试后最终脚本通过，未重写失败证据。
- 三个测试 Editor 均 WM_CLOSE 正常结束，最后 WaitForExit=True；临时样例已关闭，最终活跃 preset/paths 恢复阶段起始 Light。未执行测试场景保存。

### Capture / visual acceptance

最终 5 张 PNG 与 `capture.json` 均 completed，均 1352×817，均 `tone_map_hdr=false`：

- B1：`final_binary_acceptance/b1/session_1/window_0000.png`
- Dark：`final_binary_acceptance/dark/session_2/window_0000.png`
- 恢复 B1：`final_binary_acceptance/b1_restored/session_3/window_0000.png`
- 保存再读：`final_binary_acceptance/roundtrip/session_4/window_0000.png`
- 热重载：`final_binary_acceptance/hotreload_capture/session_5/window_0000.png`

实际打开并检查 B1、Dark、恢复和热重载图；脚本对 B1/恢复/roundtrip 三图的平面像素逐项断言：

| 语义 | 期望 / 实测 RGB | 结果 |
| --- | --- | --- |
| Accent | (214,61,20) / #D63D14 | 精确一致 |
| Surface | (247,246,242) / #F7F6F2 | 精确一致 |
| Border | (211,207,196) / #D3CFC4 | 精确一致 |
| Selected | (246,226,217) / #F6E2D9 | 精确一致 |
| 热重载 Accent | (194,55,15) / #C2370F | 精确一致 |

- 样例展示真实 Button normal/hover/pressed/focused/disabled/Primary、Input focus/选区/disabled、Tree/List/Table selected、SectionHeader 和 Popup Blur。Primary 白字已从 PNG 观察到；输入选区与焦点底线可见。
- Tree 行距 26/24px，对应选中平面填充 24/22px（扣两边缘像素）；Table 选中填充高 26px。样例输入/图标/小节按 24/22/20px 布置，主题数据与读回尺寸一致。
- 图像统计只使用样例 UI 平面，排除实际 SceneView、缩略图与动态文本。最终 RPC、SHA256 和逐图色值保存在 `final_binary_acceptance/{rpc,result}.json`；汇总见 `final-visual-analysis.json`。
- 主窗口 PNG 修正仅改变导出编码；不能把旧 M1 的 Reinhard PNG 与本次直接比较亮度后归因于实时渲染变化。
- 该结论不代表所有 Widget 都实际命中 Texture Cache，也不替代原生鼠标/键盘/滚轮验收；这些交互继续按用户指示暂缓。

### M2 acceptance checklist

- [x] 独立 B1 pair 可加载、选择、持久化；原 Dark/Light 不覆盖。
- [x] 四个主要 sRGB 色值在实际 PNG 中精确验证。
- [x] Button/Input/Tree/List/Table/Collapsible/Popup 的主题状态与样例渲染可读；业务硬编码色留后续阶段。
- [x] Compact 默认/命名样式尺寸、程序化焦点和选区渲染通过。
- [x] Dark 回退及 B1 恢复通过。
- [x] 实际字体、许可证、无 mono/CJK 的偏差已记录。
- [x] Debug 编译、最终后台截图、数据与图像证据齐全。
- [ ] 【用户暂缓、不阻塞】原生鼠标/键盘操作、菜单实际导航、Dock/浮动窗口及完整业务交互。

**M2 Gate = PASSED（按用户修订范围）。仅完成本阶段通用控件与可选主题，不宣称整个编辑器已达到 B-1。**

## Historical Blockers / Cleanup（旧阶段记录，当前以文首为准）

当前 M3 修订范围内无阻塞。原生交互按用户要求暂缓，详细缺口保留在上文。

### 非阻塞的清理待办

- 自动审批先前两次拒绝恢复运行期辅助文件，理由是可能覆盖预存用户修改；未绕过拒绝，本轮也未重试恢复。
- `Editor/dock_layout.json`、`ObjectDetailLayout.json`、`imgui.ini`、`FileAppender_log.txt` 及 Debug 二进制目录下 `EditorConfig.json`（Light）仍保留测试运行写入状态；这些不是 M1 预期提交内容。
- 实际启动前备份：`dock_layout.before.json`、`EditorConfig.before.json`；当前副本另存 `cleanup_pending_backups/`。这项清理不影响主题专项测试结果，后续获得明确恢复授权再处理。

## Next Step

以文首“下次会话直接续接”为当前入口：Toolbar 布局与主题往返已落地，继续补 hover/pressed/focus、项目菜单原生点击，
然后按九区域清单推进 Outline VIS/LOCK、其他区域残差、DPI 与性能；不要回退执行 M6。

## Known Follow-ups

- Regular/SemiBold/Mono 本地图集已接入并验证；仍为 ASCII 95 字形，CJK 能力未扩展。
- 原生交互暂缓；运行期辅助文件清理仍是既有非阻塞待办，未绕过先前自动审批拒绝。

## Outcomes

M1–M5 已按修订范围通过；M5 完成左侧浏览/输出与 Inspector 的主要视觉、已覆盖操作回归及后台抓帧。原生交互与边界案例仍有明确暂缓项；M6/M7 尚未实施，不宣称整个 B-1 已完成。

## Resume Protocol

先读 README / 本文；M5 已按修订范围通过。继续时只加载当前 M6 执行文件；保留现有 dirty changes 和清理待办。

## M3 Implementation / Files

- Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM3_20261029_01/`.
- 新增兼容默认值的 window/panel/workspace 高度与 overlap 字段；B1 40/32/34/24，旧主题保持原几何。HostTitleHeight 由真实 DockTab 传给 Window/Node 内容项；KeepTabBar 识别 Workspace。
- Toolbar 三组真实控件按 Canvas 定位；Play 整窗居中，保留 Play/Stop/Save 回调。原 Open/Pause 无实现，显示为 disabled。StatusBar 强制浅字，保留模式色与实际场景/选择/FPS 数据。
- RenderView/SceneView/AssetBrowser 固定标题偏移迁移到共用 TitleContentOffset；新增尺寸字段经过主题校验。
- 最终 Debug 构建、后台捕获与像素分析已完成，实际证据如下。

## M3 Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM3_20261029_01/`。

### Source / build

- 唯一构建命令：`cmake --build --preset build-debug`。最终 `build-debug-final-verified-02.log` 编译/链接成功。
- Editor.exe SHA256：`3A8B11ACAD176E032336F6E5DFDAD15F470BE5227287EDB220472359BBA49B6C`（`binary-hash.json`）。反射文件由 AiluHeadTool 正常更新，未手改。
- 中间失败仅 Editor target：局部激活线实现尝试覆盖 `Border::RenderImpl`（final/private），再调用 `Text::RenderImpl`（private）均被编译器拒绝。最终使用 Editor-local `DockTabHeader`，显式绘制其子 Text 与 2px 实色线，不改变 Engine UI 接口；最终编译及运行通过。
- `Test/EditorChromeAcceptance.py` 保存可复用后台验证；`Test/EditorB1ThemeAcceptance.py` 的旧“Toolbar 尚未迁移”断言更新为 M3 的 40/32/32/34/24 几何契约。
- 修改点包括 EditorStyle / DockWindow / DockManager / EditorLayer / RenderView / AssetBrowser / EditorTheme / Debug 只读 `editor.chrome`。原 Dark/Light 资源不变；不修改第三方代码。

### Real Editor / functional API validation

- Windows 10 / GTX 1050 / DPI 96（100%）；项目 `F:/AiluEngine/AiluTestProj/empty.ailuproject`，场景 `project://scene/empty.almap`，7 entities。
- 最终独立进程：Texture PID 160740，Geometry PID 196836。进程级 `AILU_EDITOR_UI_TEXTURE_CACHE=2/0`，未改持久化开关。
- 最终命令分别为：`python Test/EditorChromeAcceptance.py --project F:/AiluEngine/AiluTestProj --output F:/AiluEngine/TestArtifacts/LightEditorM3_20261029_01/verified_background_texture`，以及同命令输出 `verified_background_geometry`。
- 两份 `result.json` 均 PASS：1920×1080、1600×900、1280×720；实测 Toolbar 40、Workspace 34、普通 Tab/窗口标题 32、StatusBar 24。Tab 内部 HorizontalBox 高度同步，Play 组整窗居中；1280 下保存、播放与窗口控制仍可见。
- 每种尺寸的 SceneView 源 Image rect 与内容 rect 的 border inset 一致；未出现旧 20px 偏移。读回实际 UI 矩形，非仅检查主题 JSON。
- B1→Dark→B1 后 Chrome 几何/颜色刷新；调用真实 `editor.activate_panel` 切换 GameView→SceneView，并独立抓帧。初末 scene GUID、entity count 保持；未保存测试场景。GameView 当前无主相机，真实显示 `no main camera`，不捏造场景数据。
- 最终二进制 M2 回归 `verified_m2_regression/result.json`：static/live PASS，涵盖主题往返、Save→Reload、命名样式、选区保持、焦点通知触发真实文件热重载和 PNG 色值；没有用显式 Apply 冒充文件监听。
- 最终进程均 WM_CLOSE 正常退出；`closeout-verified.json` 记录最后退出，`restored-theme.json` 证实恢复起始 Light pair。一次关闭前诊断遗漏 ExternalEffect 所需上下文权限被拒绝；补齐既有权限后读回/正常关闭成功，未强杀。

### Background capture / visual acceptance

- 用户本轮再次明确“不要前台”。早期测试曾 ShowWindow without activation；不将其作为最终后台证据。最终脚本先移至 `(-20000,-20000)`，再 Show without activation；每张图捕获前断言窗口完全在屏幕外且不是 foreground window。
- 最终两组各 7 张 PNG，共 14 张，均内部 `render.capture_window` completed / `tone_map_hdr=false`，含三尺寸 B1、Dark、B1 restored、GameView、SceneView。没有桌面截图或前台输入操作。
- 主参考图：`verified_background_texture/b1_1920x1080/session_1/window_0000.png`；窄窗：`verified_background_geometry/b1_1280x720/session_3/window_0000.png`；Dark：`verified_background_geometry/dark/session_4/window_0000.png`。已实际打开检查上述代表图及 GameView。
- `analyze_final.py` / `final-visual-analysis.json`：14 张 PNG 解码、SHA256；六个 B1 主图外壳平面/2px 线/视口源图边界断言全部 PASS。
- Geometry 精确 RGB：Toolbar `(247,246,242)`，Workspace `(228,225,217)`，Status `(28,27,24)`，激活线 `(214,61,20)`。Texture 路径低亮度色存在 RGBA8 量化：Status `(28,28,22)`、线 `(214,61,22)`，最大偏差 2/255；不宣称缓存图逐像素完全相同。
- 两条路径均确认橙线两行像素；此前 SDF Border 把橙线混成淡色的问题已由本地实色规则修复。所有色差检查排除 SceneView、资产缩略图和动态文本，不据此声明性能改进。

### M3 acceptance / limitations

- [x] 可用 DPI 96 下三种分辨率实际 Chrome 高度、内容边界、播放居中与窄窗可见性。
- [x] B1 色板、Workspace 顶线、普通 Tab 底线、暗底浅字状态栏与 Dark 回切；最终后台代表图已审查。
- [x] 缓存开启/关闭均完成真实窗口捕获与数值检查；不宣称所有 Widget 均命中 Texture Cache。
- [x] 真实 panel activation API / 场景状态不变 / 最终主题回归 / Debug 构建 / 正常关闭。
- [ ] 【沿用 D010/D015，用户暂缓】原生鼠标键盘 Play/Stop/Save、Tab 点击、标题关闭、Dock 拖动、浮动窗口、多窗口、拾取交互；没有用 API 调用冒充。
- [ ] 【环境未测】125%/150% 系统 DPI；本次只覆盖 100%，未修改系统显示设置。
- Open/Pause 为既有占位业务，Toolbar 明确禁用；本次未实现新业务。字体/CJK 和业务面板内部旧色继续保留后续阶段处理。

**M3 Gate = PASSED（既有用户修订的非交互范围；上述暂缓项不记为通过）。本轮停止于 M3，不开始 M4。**

### M3 decisions / cleanup

- D016：宿主高度通过 IDockTabItem 显式传递，标题隐藏保留 host offset；统一 ContentOffset，不按 Workspace 标题字符串判断。
- D017：最终验收仅使用屏幕外、无激活窗口及引擎内部抓帧；保持用户桌面操作不受影响。
- 临时编辑脚本已移至证据目录 `source_edit_scripts/`；截图/日志/分析均在 F 盘。运行期 dock/layout/log 的既有 dirty 状态保留，不尝试恢复之前被自动审批拒绝的文件。

## M4 Implementation / Files

- Workspace 复用主 `DockNode` / `DockTab` 树；主 Workspace Tab 使用 `kKeepTabBar`， transient 项保留原内容节点与 DockWindow 对象。
- `DockManager` 增加 Workspace 查询、Open/Restore、默认布局模板、布局备份/安全重置与比例重算；恢复锚点使用节点 ID 和区域/比例，不保存裸父节点引用。
- `DockWindow` 标题区和普通 tab header 增加 Workspace / Restore 操作；Workspace 临时项关闭请求还原。`EditorLayer` 增加 44px 工具轨道，并从主 Dock 内容区域扣除轨道宽度。
- 增加 `editor.workspace` 自动化入口、Workspace acceptance 驱动/几何分析脚本及 Dock 关闭/拖放控制流回归；反射生成文件通过正常 Debug build 更新。

## M4 Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM4_20261029_01/acceptance_resume_01/`。

### Build

- 命令：`cmake --build --preset build-debug`；本轮日志 `build-debug-resume-01.log`，Editor / Engine / reflection codegen 编译链接成功。
- 相关工作树改动在构建前已存在；构建后使用产出的 `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe` 完成下列实时验收。

### Functional acceptance

- 命令：`Test/RunEditorWorkspaceAcceptance.ps1 -EditorDirectory F:/AiluEngine/artifacts/out/editor/bin/x64/debug -ProjectFile F:/AiluEngine/AiluTestProj/empty.ailuproject -OutputDirectory F:/AiluEngine/TestArtifacts/LightEditorM4_20261029_01/acceptance_resume_01`。
- 三个独立 Editor 进程 `fresh / existing / reset` 的 driver exit 与 Editor normal exit 均为 0，DPI 96；每阶段读取当前 Editor RPC 的真实 Dock 几何并通过 `result.json`。
- 功能覆盖：无布局时构造默认 B-1 布局；既有用户布局首启保持；SceneView/ObjectDetail/AssetBrowser API Open/Restore 与重复调用；Workspace Tab 状态、布局 reset 请求、旧布局备份、正常关闭写回，以及 reset 后独立进程重启恢复。
- 场景 GUID 与实体数前后不变（7 entities）；未保存测试场景。`restoration.json` 中运行期配置、布局和 session 文件均恢复为测试前哈希/缺省状态。
- 1920×1080、1600×900、1280×720 几何检查通过。默认 1352×817 下实测 rail `[0,40,44,753]`、左栏宽 268、右栏宽 320、AssetBrowser content 高 212 + 32 标题区 = 244；1920×1080 Reset 实测左栏 268、右栏 320、AssetBrowser 总高 244。
- 当前源码 `Test/DockRegression.py --output F:/AiluEngine/TestArtifacts/LightEditorM4_20261029_01/dock_regression_resume_01 --vcvars "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Auxiliary/Build/vcvars64.bat"` 通过 10 项 host-double 回归：浮动节点关闭、有效/无效 drop 转移、拖动取消和 native close 排队语义。vcvars 输出一条非致命 `vswhere.exe` 提示，`cl` 编译与回归进程仍均 exit 0；这不是 Win32 鼠标事件证据。
- 按 D010/D015 用户修订，原生 Tab 点击、Workspace/普通 Dock/floating 鼠标拖放及 hint、splitter 拖动、窗口按钮关闭仍暂缓；本阶段不将自动化 API 操作表述为原生输入验收。

### Background capture / visual acceptance

- 捕获由独立后台 Editor 进程内部 `render.capture_window` 完成，窗口全程在屏幕外且不成为 foreground；fresh/existing/reset 合计 15 张 PNG，尺寸覆盖初始 1352×817、1920×1080、1600×900、1280×720 和 Workspace SceneView 展开/还原。
- `Test/AnalyzeEditorWorkspaceAcceptance.py --output F:/AiluEngine/TestArtifacts/LightEditorM4_20261029_01/acceptance_resume_01` 输出 `visual-analysis.json` = PASS；确认 rail/left/center/right/assets 几何、旧布局区别于模板、Reset 默认几何、PNG 可解码及壳层像素。
- 像素样本：rail `(239,237,231)`、Workspace bar `(228,225,217)`、toolbar `(247,246,242)`、status `(28,28,22)`；后者是 Texture cache RGBA8 量化，容差在分析脚本中有界。
- 已人工检查 `existing/workspace_sceneview/session_2/window_0000.png` 与 `existing/reset_1920x1080/session_4/window_0000.png`：Workspace 展开后 SceneView 占据主内容区并保留真实场景绘制；Reset 图显示 44px rail、左/中/右 Dock、底部 AssetBrowser 和状态栏。业务面板内部配色/文本继续由 M5/M6 处理。

### M4 gate / limitations

- [x] 默认 B-1 模板、旧布局保留、备份 Reset、独立重启恢复。
- [x] Workspace API 对 SceneView、ObjectDetail、AssetBrowser 展开/还原和重复操作回归。
- [x] 3 种指定窗口尺寸的布局几何与真实后台抓帧验收。
- [x] 当前 Debug build 与正常启动/退出证据。
- [ ] 【沿用 D010/D015 用户暂缓、不阻塞】原生鼠标拖放/Tab/关闭/splitter 输入、实际 drop hint 及浮动跨窗手势。

**M4 Gate = PASSED（沿用用户修订的非交互范围；上述原生输入未验收且不计为通过）。M5 可开始。**

## M5 Implementation / Files

- `Editor/Src/Widgets/WorldOutline.cpp`：行色和工具样式接入 B-1 theme tokens；显示真实 Scene 名称与实体数量；未发现可用的实体显隐/锁定业务 API，因此没有伪造 VIS/LOCK 控件。
- `Editor/Src/Widgets/PlaceActor.cpp`：保留注册表条目和原 drag payload/callback，增加搜索、类别筛选与空状态；类别宽度和条目文本调整到实际窄栏可读。
- `Editor/Src/Widgets/OutputWindow.cpp`：紧凑工具栏、级别计数过滤、搜索/模块过滤布局及 B-1 可读级别色；原日志数据和过滤语义保留。
- `Editor/Src/Widgets/ObjectDetail.cpp` / `Editor/Inc/Inspector/ComponentEditorHelpers.h`：移除深色组件卡片，统一命名样式；按标签长度分配 PropertyRow 空间，保留 XYZ 输入；Prefab 操作仅在真实 Prefab 根上显示。
- 四个面板检测 `UITheme::Revision()` 并刷新受主题影响的动态行、条目、Inspector 属性控件和 Output 表格，确保切换回退主题时已打开面板同步更新。
- `Editor/Res/UI/UITheme_B1Light.json`：Tree 行高调整为 26px，并新增选中类别样式。
- 新增 `Test/EditorPanelAcceptance.py` / `Test/RunEditorPanelAcceptance.ps1`：后台 Editor 自动化交互与抓帧，测试配置/场景/材质在退出时备份恢复。

## M5 Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM5_20261029_01/`。

### Build and runtime

- 命令：`cmake --build --preset build-debug`；最终日志 `build-debug-06.log`，AiluHeadTool 反射生成、Engine 与 Editor 编译/链接成功，进程 exit 0。
- 后台运行命令：`Test/RunEditorPanelAcceptance.ps1 -EditorDirectory F:/AiluEngine/artifacts/out/editor/bin/x64/debug -ProjectFile F:/AiluEngine/AiluTestProj/empty.ailuproject -OutputDirectory F:/AiluEngine/TestArtifacts/LightEditorM5_20261029_01/acceptance_run_10`。driver 与 Editor exit 均为 0；窗口在屏幕外、未激活，使用引擎 `render.capture_window` 生成 PNG。
- `result.json` = PASS，共 12 张抓帧，覆盖 1920×1080 以及 1280×720；主题切换期间 Inspector 保持打开，Dark Revision 10 → B-1 Revision 12，截图分别记录 `inspector_dark_theme` / `inspector_b1_theme_restored`。
- 功能读回：WorldOutline 搜索 Light 后仅显示一个行；真实 Directional Light 单选及 Ctrl 多选两实体；Transform 折叠后 InputBlock 数由 11 降至 2；Light 启用 checkbox 操作引起 Scene edit revision 变化；移除 Light 后 `scene.inspect_entity` 确认组件消失；Transform Position 通过 `scene.set_property` + Undo/Redo RPC 往返并恢复原值；PlaceActor 搜索 Cube；Output Warning filter 与 `ImageCap` 搜索正常。
- 测试的 `empty.almap` 与运行配置/材质在 `restoration.json` 中均为 `restored=true`。两份 RenderGraph dot 文件测试前不存在，退出后仍不存在（脚本标记 `hash_unavailable`）。Editor 正常关闭；未把测试场景状态保存到资产。

### Visual review

- 已实际查看最终 Dark/B-1 往返 Inspector 帧和 1280×720 综合布局帧：Dark 恢复为中性深灰；B-1 显示浅暖灰外壳、扁平 Inspector 分组和选中 accent；三轴字段、Light 属性、组件开关/移除入口可见。窄窗中 M5 左/右面板仍可辨认，输出筛选/搜索控件保留。
- 代表帧：`acceptance_run_10/run/inspector_dark_theme/session_4/window_0000.png`、`inspector_b1_theme_restored/session_5/window_0000.png`、`all_panels_1280x720/session_13/window_0000.png`。完整 12 帧记录于 `run/result.json`；图片已解码并人工检查代表帧。
- 1280×720 综合帧暴露 M6 AssetBrowser 窄布局按钮挤压/覆盖；该窗体不属于 M5 改动范围，列为 M6 验收事项，不影响 M5 左/右面板 Gate。

### M5 revised-scope limitations

- [x] B-1 面板样式、真实 WorldOutline 搜索/选择/多选、PlaceActor 搜索与 Output 过滤有实现及运行证据；无假 VIS/LOCK 数据。
- [x] Inspector 单选/多选、分组折叠、组件启用与移除、主题 Dark→B-1 刷新有运行证据；变更只在临时进程中进行并恢复场景。
- [x] 1920×1080 / 1280×720 后台 Editor 抓帧、Debug 构建、正常启动/关闭通过。
- [ ] 【沿用 D010/D015 用户暂缓、不阻塞】WorldOutline 原生树拖放重排；PlaceActor 原生拖放后 Spawn；InputBlock 原生键盘/鼠标提交与焦点取消；实际 Prefab/缺失资源案例；Output 清空/滚动完整交互。RPC 属性值修改和原生消息点击分别按其证据层级记录，没有冒充这些操作。
- [ ] 【后续观察】Inspector 缩至最窄 320px 时所有长字段/组件名、Tooltip 及 125%/150% DPI；本次使用模板 320px Inspector，未执行缩栏极限与系统 DPI 测试。

**M5 Gate = PASSED（D010/D015 用户修订范围）。上列暂缓/未测项目不计作通过，M6 可开始；完整 B-1 目标仍未完成。**

## M6 Implementation / Files

- `Editor/Inc/Widgets/AssetBrowser.h` / `Editor/Src/Widgets/AssetBrowser.cpp`：Grid/List 状态独立于 `_icon_size`；默认 Grid 44px、网格项 68px、List 图标 18px；增加显式 Grid/List 控件和 44–128px 缩放滑杆。
- Dock layout 现在持久化 `_is_list_view` 与 `_icon_size`；旧状态缺字段时保留安全默认 Grid/44px。旧代码从未序列化 `_icon_size`，无需迁移旧的 40px 列表值。
- AssetBrowser 头部与搜索/视图控件按两行重排，加入可见 Search/Size 标签；命名控件采用 B1 style ID，图标和预览继续来自真实 AssetTypeRegistry；选中/hover 改用主题 surface/accent tokens，已打开 AssetBrowser 随 Theme Revision 更新。
- `Editor/Inc/Widgets/RenderView.h` / `Editor/Src/Widgets/RenderView.cpp`：SceneView 工具条减小宽度并采用当前 UITheme 的表面、边线与强调色；浮层由深色模糊块改为浅色不透明度 96% 表面；主题变更后保留当前 TAA、Motion Debug、Camera panel 状态。
- RenderView 与 AssetBrowser 的大小回调继续复用 M3 `TitleContentOffset()`，保持 Dock Tab 几何与 Viewport rect 一致。
- 新增 `Test/EditorAssetViewportAcceptance.py` / `Test/RunEditorAssetViewportAcceptance.ps1`：独立后台 Editor、真实窗口消息输入、layout 双进程持久化、主窗口 capture 与全画幅像素边界检查。

## M6 Validation

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM6_20261029_15/`。

### Build and runtime

- 最终构建命令：`cmake --build --preset build-debug`；AiluHeadTool 正常扫描反射头，Engine 与 Editor 编译/链接成功，exit 0。未执行 build-develop。
- 运行命令：`Test/RunEditorAssetViewportAcceptance.ps1 -EditorDirectory F:/AiluEngine/artifacts/out/editor/bin/x64/debug -ProjectFile F:/AiluEngine/AiluTestProj/empty.ailuproject -OutputDirectory F:/AiluEngine/TestArtifacts/LightEditorM6_20261029_15`。
- 两个独立、隐藏启动的 Editor 进程和 acceptance driver 均 exit 0。窗口截图时位于屏幕外且不为 foreground；输入验证阶段窗口不激活。
- 输入路径实测：Grid → List → Grid；44px Grid 图标和 68px tile；显式 List 为 18px；搜索 `sprite_c1` 将 28 个资产项收窄到 1 个；Ctrl 多选 `sprite_c1` / `sprite_c3`；滑杆将图标从 44px 放大至约 115px。第二进程启动后读回 List 模式。用户场景 GUID 保持 `3df3d38a-e4cc-49e1-97a0-82d8e38d0e44`，实体数始终为 7；2D/Persp 按钮实测切换投影 type 0→1。未保存场景改动。
- `restoration.json` 中 EditorConfig、main_widget、日志、imgui.ini、dock_layout 与项目 session 均恢复为测试前 hash；RenderGraph dot 文件记录 `hash_unavailable`，测试未依赖或改写它们。

### Background capture and visual review

- 最终两进程共 20 张 PNG，覆盖 AssetBrowser Grid/List/搜索/多选、GameView、SceneView 与 Dark/B1 往返；窗口尺寸为 1280×720、1600×900、1920×1080。
- 每张图的 capture manifest 状态 completed、输出尺寸等于 Win32 ClientRect、非黑内容边界覆盖完整 `[0,0,width,height]`。输出尺寸/全画幅检查已在 acceptance driver 自动断言。
- 代表帧：`initial/run/asset_grid/attempt_1/session_1/window_0000.png`（Grid/真实资源）、`asset_multi_select/attempt_1/session_5/window_0000.png`（accent 多选）、`scene_1280x720/attempt_1/session_7/window_0000.png`、`game_1280x720/attempt_1/session_8/window_0000.png`、`scene_1600x900/attempt_1/session_9/window_0000.png`、`scene_1920x1080/attempt_1/session_10/window_0000.png`、`scene_dark/attempt_1/session_11/window_0000.png`、`scene_b1_restored/attempt_1/session_12/window_0000.png`。
- 实测 SceneView Camera output：1280×720 窗口为 768×384，1600×900 为 960×512，1920×1080 为 1152×640；RenderView 几何与输入尺寸随 Dock 窗口调整，无抓帧黑边或 ClientRect 不匹配。
- 测试项目当前没有 Main Camera；GameView 正确展示真实 `no main camera` 状态，GameView 的主摄像机内容未能验收，不伪造场景数据。
- B1→Dark→B1 主题往返后 SceneView 控件保持浅/深主题样式，无旧主题残留；两次正常退出后运行配置和 layout 均恢复。

### M6 revised-scope limitations

- [x] 默认 B1 Grid 图标 44px、68px 项宽、真实混合资源图标；显式 List 与 Grid/List 偏好重启保持。
- [x] Asset 搜索、单选/Ctrl 多选、图标缩放；SceneView 2D/Persp 和 GameView panel 可见；三种尺寸下工具与内容布局、capture 全画幅通过。
- [x] Debug build、两次独立 Editor 启动/正常退出、B1/Dark 往返、真实后台抓帧、scene identity 不变。
- [ ] 【沿用 D010/D015 用户暂缓、不阻塞】资源原生拖放至 SceneView/Inspector、文件夹移动/复制、重命名、删除确认；未用自动化 API 冒充用户鼠标操作。
- [ ] 【沿用 D010/D015 用户暂缓、不阻塞】鼠标/键盘滚动快捷键、场景拾取、相机轨道/Gizmo 输入；125%/150% DPI；空资源目录和大规模资产集专项压力验证。
- GameView 所用 `AiluTestProj/empty.almap` 没有 Main Camera；本次验收的是正确空状态和完整 UI/backbuffer，不代表有效游戏相机输出验收。性能分析留在 M7。

**M6 Gate = PASSED（沿用 D010/D015 用户修订范围；以上原生交互和边界项不计入通过）。M7 可开始；不据此宣称整个 B-1 已完成。**

## M6 后验修复：Toolbar 空白区窗口拖动

- 用户反馈顶部 Toolbar 两处空白无法拖动主窗口。源码确认 WinWindow 的 `WM_NCHITTEST` 只检查单个 `ReserveArea`，M3 Toolbar 将其设为右侧项目标题控件矩形，未包含播放控件两侧的空档。
- `Window` 增加多矩形 `ReserveAreas`；WinWindow 在 `WM_NCHITTEST` 中逐个匹配；EditorLayer 根据左侧、居中播放组、右侧 Toolbar 的实际排列矩形计算两个间隙，同时保留项目标题拖动区域。交互按钮仍不属于拖动区。
- 最终构建：`cmake --build --preset build-debug`，Engine 与 Editor 编译、链接成功，exit 0。
- 最终验收目录：`F:/AiluEngine/TestArtifacts/WindowDrag_20261029_06/`。后台独立 Editor 运行及自动化 driver 均 exit 0，DPI 96；左间隙 client 点 `(501,20)`、右间隙 `(957,20)` 的 `WM_NCHITTEST` 均为 `HTCAPTION (2)`。分别按住拖动后窗口矩形各移动 `(64,36)`。
- 抓帧：`run/capture/session_1/window_0000.png`（1452×840），已检查真实 Editor 画面；窗口控件与顶部布局正常。Editor 正常退出；EditorConfig、主 Widget、日志、ImGui、Dock layout 和项目 session 均已恢复测试前 hash。
- M6 原先验收通过后发现此缺陷；修复与上述复验现已完成。**M6 Gate 维持 PASSED，M7 仍 NOT STARTED。**


## M7 控件级视觉复刻（2026-10-29，进行中）

用户明确要求直接修改真实 Editor，并指出现有实现仅配色/布局接近，控件细节差异大。第一张用户截图及参考 HTML 为目标，第二张为失败基线。M1–M6 的既有修订范围结果保留；不能用这些结果宣称视觉复刻完成。M7 逐区标准已补入 `m7-validation-polish.md`。

### 实现与数据流

- `EditorIconButton.h` 为 Editor 内部原生 Button 子类，只负责线形图标与标签绘制；保留 Button 的命中、焦点、状态和原有业务 delegates。Toolbar 播放组、工具轨、Dock 展开/关闭、PlaceActor 与 Camera 使用它。
- CheckBox 增加默认关闭的运行时 `SetSwitchAppearance` 外观开关；Inspector 启用 26×14 胶囊轨道与白色滑块，包含 checked/off/hover/pressed/focus/disabled/mixed 状态。原 CheckBox 默认绘制不变，未增加资产序列化字段。公共 header 的生成文件通过 Debug build 更新。
- Inspector 复用原对象启用和组件启用回调；对象开关置于名称左侧，Add Component 使用实际弹出菜单，放入 ScrollView 外的 VerticalBox footer。向量输入增加独立 X/Y/Z 轴标记，仍返回并绑定原 InputBlock 指针。
- PlaceActor 从分类左右分栏改为纵向分类标题及双列原生入口；搜索跨已有注册项，mesh/custom drag payload 和 SceneView 落点逻辑不变。没有添加没有注册业务的示意条目。
- AssetBrowser 的原 Image 子类保留真实 Texture/preview，Grid 绘制 44px 圆角卡片、folder 线形图标、选中环和名称徽标；List 继续原紧凑 Image。Folder 的 HTML sRGB 色写入 B1 named border style，通过现有 JSON 色彩转换读取。新建窗口默认目录树比例 0.15；已有持久化比例继续加载。
- TreeViewRow 及空白 drop 区显式清除通用 Border 边框；初始行背景显式发布，不再因颜色未变化而遗漏 override。DirectoryTreeDataSource 提供当前主题文字色，修复浅色主题白字。
- SceneView 浮条显式使用圆角/平面背景，active 按钮橙底白字；Camera 为带图标按钮。浮条背景未改变时不再逐帧 InvalidateStyle；场景相机、RenderGraph 与 Popup backdrop 路径保留。

### 已发现并修正的问题

- 第一轮真实截图显示 UI::Button 的缺省文字及后续 `SetText("WS")` 仍会被图标子类画出；现以构造参数明确区分 icon-only / icon+label，且覆盖普通窗口与 DockTab 的两个创建位置。
- TreeView 初始背景与 `_bg_color` 相同时提前返回，通用 Border 样式留存；已在 row 构造时显式设定背景/零边框。
- 原面板脚本会在 `selection=[]` 时跳过 Inspector 验收仍给 PASS。现在要求真实选中实体；若左键合成事件触发 Tree drag tracking，使用现有原生右键选择路径并 Escape 关闭菜单，单独记录该路径，不宣称左键选择已验收。

### 验证状态

- 多轮 `cmake --build --preset build-debug` 编译/链接通过；最后一轮 source/目标对应关系待最终运行记录闭合。
- Python 语法、B1 JSON 命名样式唯一性、涉及源码 `git diff --check` 通过。
- 第一轮面板运行 `panels/run/result.json` 为 PASS、Editor 正常退出；已打开默认截图审查并修正上述问题。该轮选中数为 0，**不计为 Inspector 视觉通过**。
- 证据根目录：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Fidelity_01/`。后续真实截图与最终结果继续追加，不覆盖第一轮。

**M7 = IN PROGRESS / NOT PASSED。** 字体、Outline 可见/锁定列、Output 紧凑表面以及全部控件状态的逐区复核仍不能由构建/RPC PASS 替代；性能、DPI 和原阶段延期交互也未因此通过。


### M7 用户补充：从 HTML 提取原始图标并使用图集

- 用户明确允许从参考 HTML 抓取图标并合成图集。已替换临时手画图标，生产资源为 `Editor/Res/Icons/B1Controls.{svg,png,json,alasset}`；41 个去重 SVG，512×384 RGBA，8 列、64px 单元、48px 栅格化 glyph、8px 透明隔离边。白色遮罩由控件状态 tint 着色；源中的彩色 AxisGizmo 保留原色。
- `Tools/BuildEditorIconAtlas.py` 直接解析本地 HTML 的 SVG path/rect/circle 等几何，按源 `.ic` 的 1.6 stroke、round cap/join 生成；用独立 headless 浏览器离线栅格化，不访问用户浏览器会话，不把浏览器/HTML 放进运行时。SVG、源 SHA256、单图几何 SHA256、rect 与 UV 清单一并保留。
- 生成器同时输出纹理 `.alasset`（稳定 GUID、无 mip、无压缩）和 `EditorIconAtlasData.h` 的语义枚举/尺寸常量；后者是离线资源生成结果，不是手改 AiluHeadTool 文件。
- `EditorIconButton` 构造时通过现有 `editor://` mount 加载图集，ResourceMgr 复用单个纹理对象，各控件持有 Ref 至其自身销毁；不创建新的全局纹理 singleton 或每帧加载路径。UIRenderer 使用已有 ImageDrawOptions UV 裁切与顶点 tint。
- `TreeItemPresentation` 新增默认全图 UV 和白色 tint 的 transient 字段；TreeViewRow 原有非图集用法不变。WorldOutline data source 与 DirectoryTreeDataSource 持有图集 Ref，并提供 cube/light/folder 的 UV 与主题灰色。字段不参与资产/场景 serialization。
- 资源名称选中态截图发现原 Text 不绘制 style background，造成白字无底色；现使用 Editor 局部 Text 子类绘制真实名称徽标，保留 Text 的测量与内容。
- 离线证据：`icon_atlas_01/`、`icon_atlas_02/`、`atlas_verification.json`；41/41 非空，透明隔离边通过，两次 raster SHA256 一致。图集最终原生运行结果待下方追加。


### M7 本轮最终验证（原始 SVG 图集版本）

- **Debug build PASS**：`cmake --build --preset build-debug`，最终日志 `build-debug-atlas-cache.log`；覆盖 Engine TreeView UV/tint、Editor 图集控件、Inspector/资源卡片及全部调用点。
- **原生面板回归 PASS**：`Test/RunEditorPanelAcceptance.ps1 -EditorDirectory F:/AiluEngine/artifacts/out/editor/bin/x64/debug -ProjectFile F:/AiluEngine/AiluTestProj/empty.ailuproject -OutputDirectory F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Fidelity_01/panels_atlas_02`。driver/editor exit 均 0。真实单选/多选、组件折叠、启停/恢复、删除、主题 Dark/B1 往返、Outline/PlaceActor/Output 搜索以及 1280×720 抓图；Transform Undo/Redo 使用已有 automation 写入，不冒充原生文本编辑验收。
- **资源/视口与重启回归 PASS**：同参数调用 `Test/RunEditorAssetViewportAcceptance.ps1`，输出 `assets_atlas_02`。initial/restart 的 driver/editor exit 均 `[0,0]`，Grid/List、搜索、多选、缩放、GameView、1920×1080/1600×900/1280×720、Dark/B1 往返及 List 跨重启持久化通过。本次两个阶段只读 RPC 超时均为 0。
- **已打开真实 PNG 审查**：`panels_atlas_02/run/inspector_single/session_3/window_0000.png` 与 `assets_atlas_02/initial/run/asset_multi_select/attempt_1/session_5/window_0000.png`。确认原始 Cube/Light/folder 等图标、开关/轴标记/主按钮、资源卡片/选中环/橙色名称徽标实际出现；不是只检查 PNG 存在。
- **离线图集校验 PASS**：41/41 图标非空，RGBA 512×384，8px 隔离边透明；两次独立栅格化 PNG SHA256 一致，见 `atlas_verification.json`。名称徽标平面实测 RGB `[214,61,22]`，参考 `[214,61,20]`，最大通道差 2，未宣称像素完全一致，见 `final-evidence-summary.json`。
- **失败保留**：`panels_atlas` 的删除组件合成点击未送达，driver=1/editor=0；输入按下/释放跨 Editor 帧消费后 `panels_atlas_02` 保留同一删除断言并通过。`assets_atlas` 在清空搜索后的 `editor.chrome` 返回 `editor_not_ready`，driver=1/editor=0；只对幂等读取增加有限重试，缓存图集使用 `GetRef` 优先；最终两个阶段没有触发重试。没有将这些记录当作性能通过。
- **原始状态恢复**：所有测试 Editor 已正常退出。收尾发现旧资源 runner 漏备份 `ObjectDetailLayout.json` 和 fixture `empty.almap`；前者被运行时 dump 改写，后者只有 Camera aspect `2.0109 → 2.011` 的末位变化。保存测试后副本后，恢复第一轮开始时的精确备份，原始场景、EditorConfig、Dock、日志、imgui、材质等 12 项全部按哈希/不存在状态复核；见 `ObjectDetailLayout-restoration.json`、`scene-restoration.json`、`final-evidence-summary.json`。已给 runner 补齐备份，保留用户原 dirty 内容。
- Python AST/主题 JSON 命名样式唯一性、相关源码 diff whitespace 检查通过。未提交/重置工作树。

**本轮结果：真实控件细节和原稿图集已落地并完成上述验证；M7 仍为 IN PROGRESS / NOT PASSED。** 未覆盖的硬性视觉差异包括 Outline 完整行号/可见/锁定列、Output 紧凑日志表面、Workspace 提示与 Reset Layout 常驻入口、SceneView 内边距/底部状态牌及部分 Inspector 组件头细节。现有字体与参考不同；DPI、全部 hover/focus/disabled 状态、长期缓存/性能及此前延期交互未全部验收。下一步继续按九区域视觉清单关闭这些差异，不能用本轮自动化 PASS 提前归档本 ExecPlan。


### M7 follow-up：播放组图标/文字垂直对齐（2026-10-29）

- 用户指出 Play/Pause/Stop 的图标与文字不在同一水平线上。原因是 `EditorIconButton` 按 16px 图标框居中，但文字按 12px 字号居中，忽略字体字形实际可见边界/基线。
- 修复仅位于 `Editor/Inc/Common/EditorIconButton.h`：沿用原文本/图标和业务事件；BuildLayout 后以 CalculateTextVisualBounds 计算文字原点，并用同一 layout 绘制，使文字可见边界与图标框共用垂直中心。没有给单独 Play 写固定负偏移。
- `cmake --build --preset build-debug` PASS，日志 `F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Fidelity_01/build-debug-icon-alignment.log`；相关 diff whitespace 检查 PASS。
- 最小后台 Editor 抓图 PASS：`F:/AiluEngine/TestArtifacts/LightEditorIconAlignment_20261029_01/validation_02/run/capture/session_1/window_0000.png`，driver/editor exit 均 0；12 项测试前文件哈希/不存在状态恢复通过。
- 已打开真实 PNG 与 `playback-aligned-4x.png` 审查三按钮。Play 高亮白像素包围盒中心：修改前 icon=19.5、text=22.5（差 3px）；修改后 icon=19.5、text=20.0（差 0.5px，栅格化边界），见 `alignment-analysis.json`。本项对齐修复通过，不代表整个 M7 Gate 通过。

### M7 continuation：Workspace、左栏密度、Outline 与视口边界（2026-10-29）

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Continuation_01/`。

- 当前机器没有旧 Fidelity_01 外部证据目录；先使用现有源码执行 Debug 基线构建和独立 Editor 面板回归，
  `baseline` driver/editor 均 exit 0。参考 HTML 在独立 headless Edge profile 中渲染为 `reference.png`，
  未使用用户浏览器会话，运行时仍为原生 UI。
- Workspace 顶栏增加真实 `Reset Layout` 按钮，复用 `RequestResetDefaultLayout()` 的延迟重置及备份路径；
  增加右对齐拖入提示，窄宽度隐藏提示。按钮不在输入回调中销毁 Dock 树。
- 默认左列 Outline 分配比例从 0.46 改为 0.29，接近 HTML 在 1080 高度下的 283px Outline 与 390px PlaceActor。
  只影响新建/Reset 模板，未覆盖用户持久化布局。
- WorldOutline 增加真实可见行序号与 NAME 列头、搜索图标和原生添加图标。TreeView 的行号开关默认关闭且不序列化；
  保留原 ID/选择/树层级/搜索。修复每次 Refresh 重建 empty-drop Border 时遗漏透明/零边框样式的问题。
  未添加没有业务支撑的假 VIS/LOCK 操作。
- 窄 B1 Output 改为时间/级别/消息三列及无表头平面日志；省去工具按钮行和详情分割区，保留级别计数和搜索/模块筛选。
  More 菜单复用 Clear/Repeat/Tail/Copy；宽视图与 Dark 保留完整五列及详情区。尺寸/主题改变时才重建列及样式。
- B1 SceneView 增加四边 12px 留白和圆角画面；源图尺寸、相机输出尺寸及浮条/相机面板/相机预览位置同步处理。
  实测发现 legacy Canvas slot 不自动应用 padding，改为显式 slot 位置，未改变通用 Canvas 语义。
  底部状态牌读取实际投影/实体/选择数量；字体缺失的中点改为可读 ASCII 分隔。Dark/GameView 不加该留白。
- AssetBrowser 进入目录时展开当前目录，显示真实子目录；保留用户选择、目录 ID 和资源缩略图。
- `build-final.log`：`cmake --build --preset build-debug` 成功（Engine/Editor 编译链接 exit 0）。首轮新增代码的
  Padding 加法编译错误保留在 `build-01.log`，已改用既有类型/API 并重建通过。
- `panels-02` driver/editor exit 0；新增原生 Workspace Reset 点击后 layout revision 增加、模板 active，
  Outline 行号连续，既有 Inspector/搜索/主题回归继续通过。已打开其 1920×1080 真 PNG，确认行号和均匀视口留白实际出现。
  该轮状态牌中点缺字随后已修复；最终代码的截图复验继续追加。
- Asset 旧脚本假定启动持久化图标大小为 44px，当前用户布局为 51.4px；前三轮保留失败记录和正常退出。
  原生 slider 调整未送达，未将其当作通过。最终测试改为 initial 阶段明确重置 B1 默认模板验证 44px，
  restart 阶段继续验证真实持久化 List；runner 退出恢复原配置。最终资产/三尺寸四边留白检查待追加。
- 当前 Git status 因 `.git/objects/pack/pack-61e6cc930ebd4184fd4f511aa220679b5a5a9799.pack` 读取 Invalid argument
  阻塞；已中断本轮查询，未 reset/checkout/修复对象库，未宣称 diff 检查通过。

**M7 仍 IN PROGRESS / NOT PASSED。** 未关闭项包括真正的 VIS/LOCK 业务、Inspector 组件头菜单/折叠符号、字体与
部分 Asset/Toolbar 层级、DPI/控件状态矩阵和性能/缓存证据；此前 D010/D015 延期项仍按原记录不计作通过。

#### 本轮追加最终证据

- `build-reset-unique.log` 是最终源码的 Debug 构建，exit 0。新增 EditorStyle 可选布尔字段
  `_highlight_focused_window_border` 默认 true，旧主题保留焦点边框；B1 JSON 显式 false，仅保留标签 accent。
  AiluHeadTool 正常生成反射代码，未手改生成文件。
- 为该布尔配置做真实主题切换时，发现 `MergeThemeJson` 用 RapidJSON 的 true/false 细分 type 比较，错误拒绝
  false 覆盖 true；修复为同属 Bool 即允许合并。`panels-final` 保留此失败；修复后的 `panels-final-02`、
  `panels-final-03` 均 driver/editor exit 0，覆盖 B1→Dark→B1。
- 原生 Reset 的连续回归还暴露同秒备份重名；现有备份存在时追加数字后缀，避免覆盖。
  `panels-final-03` 在 RPC reset 后再点击真实 Reset Layout，断言 revision 增加、模板 active、前后备份路径不同。
  最终面板共 14 张截图，含 Inspector 单选/多选/折叠/启用/移除、Output More 菜单、搜索和 1280×720。
- 已打开 `panels-final-02/run/inspector_single/session_3/window_0000.png` 和
  `all_panels_1280x720/session_14/window_0000.png`，确认焦点整圈橙框消除、实际 Inspector 及紧凑 Output 可见；
  最终 backup-only 修复未改变这些 UI 绘制路径。Inspector 组件头与参考稿仍有差异，不计最终逐区验收通过。
- `viewport-final-03` 为明确 `-ViewportOnly` 的独立专项，driver/editor exit 0；7 张 PNG。
  实际 1280×720 / 1600×900 / 1920×1080 的 source image 四边相对 Canvas 均为 `[12,12,12,12]`，
  Dark 为 `[0,0,0,0]`、B1 恢复为 `[12,12,12,12]`；2D/Persp 原生按钮和正确 GameView 空状态通过。
  `viewport-final-02` 的首个几何读回先于 1280 resize，不作为三尺寸几何证明；03 已修正调用顺序。
- 完整资源回归 `assets-final-04` 在默认模板的 Grid/List/搜索后，Ctrl 多选未送达第二个资源而失败。
  没有删除该断言，也没有把 viewport-only PASS 当作资源/重启回归 PASS。此次初始用户持久化尺寸为 51.4px；
  仅默认模板检查显式 Reset 至 44px，退出后恢复用户原值。
- Python AST、B1 JSON 与旧字段默认值静态检查通过；`source-hashes.json` 固定最终源码。
  `continuation-summary.json` 汇总各轮 exit、恢复校验、最终截图与几何。
- 所有本轮独立 Editor 正常退出，备份文件逐项重新计算哈希/不存在状态均恢复。仅将 RPC 明确返回的本轮
  10 个 layout 自动备份移至证据目录 `generated-layout-backups/`，移动前后 SHA256 一致，映射在
  `generated-backups-moved.json`；未移动此前已有备份。

下一步仍按九区域清单推进 Inspector 控件头/字体/Asset 顶栏层级及真实 Outline VIS/LOCK 业务，并调查资源原生多选
输入失败。M7 保持 **IN PROGRESS / NOT PASSED**，未归档、未宣称整体视觉基本一致或性能通过。

#### Inspector 组件菜单追加（2026-10-29）

- 将组件头直接移除的 Close 按钮改为原生 More 菜单，菜单中 `Remove Component` 复用现有移除及结构失效路径。
  菜单回调校验场景、选择版本和结构版本，避免在选择变化后应用旧操作。
- 首两轮新增实现错误调用会创建内容子控件的 `BuildContext`，触发 Border 重复子控件及崩溃；失败证据保留在
  `panels-inspector-menu` / `panels-inspector-menu-02`。第二轮挂起的本轮测试进程已终止，runner 执行恢复。
  修复为只读取校验版本，不再调用构建内容的函数。
- `build-inspector-menu-fixed.log` Debug 构建 exit 0；`panels-inspector-menu-03` driver/editor 均 exit 0。
  15 张真实截图，新增打开菜单并依据真实菜单文字几何点击移除，断言 LightComponent 已移除；原面板回归继续通过。
  已打开 `inspector_component_menu/session_7/window_0000.png` 审查实际 More 入口与菜单；用户配置和场景恢复哈希通过。
- 此项仅完成组件菜单，组件折叠箭头、字体等剩余视觉差异仍未通过；M7 保持 IN PROGRESS。

#### Inspector 折叠箭头追加（2026-10-29）

- 组件头加入 12px 原生图集折叠箭头，18px 命中宽度；点击复用 CollapsibleView::SetCollapsed。
  箭头读取真实折叠状态，标题点击或程序修改也会同步方向并使绘制失效。控件随 Header 销毁，不持有额外场景状态。
- CollapsibleView 写入 Header 视觉覆盖后补充样式失效/解析，和既有 Content 路径一致，保证主题切换更新覆盖。
- `build-inspector-disclosure.log` Debug 构建 exit 0；`panels-inspector-disclosure` driver/editor 均 exit 0。
  回归实际点击箭头并强制断言 InputBlock 数减少，再通过原标题点击展开；组件菜单移除和 Dark/B1 切换继续通过。
- 已打开 inspector_single/session_3 与 inspector_transform_collapsed/session_6 真 PNG，确认下/右箭头与内容显隐。
  字体字重、组件头排版及其他区域仍有差异，未宣称整个 Inspector 或 M7 视觉验收通过。
- `assets-selection-diagnostic` 明确记录首个资源选择路径并重新读取第二项几何后点击，仍未通过 Ctrl 多选断言；
  第一项选择成功，第二项后仍为单项路径，原因尚未确定。driver exit 1、Editor 正常退出，不计资产回归通过。
  本轮两项 runner 的原配置/场景哈希重新验证通过，自动 layout 备份移入 F 盘证据目录，映射见
  `disclosure-restoration.json`。测试 Python AST 检查通过，源码哈希已更新。

### M7 typography / input routing continuation（2026-10-29）

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Fonts_01/`。

- B1 改用本地 IBM Plex Sans Regular MSDF 字库，未修改上游 TTF；许可证、上游 commit、SHA256 和生成命令位于
  `Editor/Res/Fonts/IBMPlexSans/`。当前使用既有 ASCII 95 glyph 路径；Mono、字重和 Unicode 仍未完成。
- EditorStyle 增加可选 `_ui_font_atlas` / `_ui_font_metrics` 逻辑 URI。应用前加载、检查字形/尺寸/行高/distance range，
  失败保留现有主题；UIManager 持有字体，TextRenderer 的测量和绘制统一读取，空配置回退既有启动字体。
  不替换 ResourceMgr 的 runtime 默认字体，不引入 Engine 对 Editor 的依赖。反射代码通过正常构建生成。
- `build-font.log` 首次因 Font::Create MSDF 重载未导出导致 Editor 链接失败；补充该接口导出后
  `build-font-02.log` exit 0。`panels-font` driver/editor exit 0，实际打开 inspector_single PNG 审查字形变化。
  主题读回：B1 的实际 atlas URI 为 editor://Fonts/IBMPlexSans/atlas.png，Dark 为 engine://Fonts/msdf/Open_Sans/atlas.png；
  12px `Workspace` 测量宽分别为 60.2445 / 61.9365，切回 B1 恢复 60.2445。
- 资源多选诊断 `assets-selection-probe` / `assets-route-probe` 保留失败。临时日志确认第一项点击到达
  SelectEntry，第二项鼠标屏幕坐标正确但未到达 UILayer。最终定位旧 ImGui Common 窗口始终开启，imgui.ini 中
  位置 [1333,510]、尺寸 [278,530] 覆盖第二资源及图标滑条；原 MainWindowUI capture 在 ImGui 合成之前抓取，
  因此旧 PNG 看不到它。不能继续将这些失败归为资源业务未实现或仅泛称输入未送达。
- Common 现由 EditorLayer 持有 transient 可见状态，默认关闭，Menu > Window > Common Debug 可显式切换，
  标题关闭按钮同样生效，保留其内容及其他 debug windows。临时诊断日志已移除。
- `build-common-debug.log` 最终源码 Debug 构建 exit 0；`assets-common-closed` 完整 initial/restart 两轮
  driver/editor 均 [0,0]，真实 Ctrl 多选、图标滑条、Grid/List/搜索、三分辨率视口、Dark/B1 和 List 重启持久化通过。
  此项替代此前资产交互失败的当前结论，历史失败证据保留。
- `panels-presented` driver/editor exit 0，原生 Common Debug 菜单打开/关闭及缺失字体拒绝后主题保留通过。
  实际桌面截图 presented_common_open / presented_common_closed 已打开，确认 Common 覆盖和关闭后的主 UI。
  但其首次 presented_b1_inspector 是全黑，不能当作有效呈现证据。
- 为禁止黑图误算通过，桌面捕获增加有界重试、黑图检查及窗口状态记录。`panels-presented-02` / `03` 均在初次
  呈现持续黑图而失败，Editor 正常退出；03 短暂前台激活/DwmFlush 仍未解决，捕获后恢复原前台。
  该呈现问题继续诊断，不能用此前 capture transport PASS 代替实际初始桌面视觉通过。

#### 本轮最终追加：实际呈现验证

- `panels-presented-04` 的窗口状态 sidecar 证明黑图时 HWND 仍位于 [-20000,-20000]，不是 Editor 渲染黑帧。
  截图脚本未声明 SetWindowPos 的 Win32 参数类型，64 位下负数 HWND_TOPMOST 传参失败；修正 HWND/BOOL 签名，
  检查调用成功及窗口确实在屏幕内，不再静默截取屏幕外区域。
- `panels-presented-05` driver/editor exit 0；原生面板回归、缺失字体拒绝/主题保留、Common 菜单开关继续通过。
  三张桌面呈现图均首次捕获非黑，窗口为 [0,0,1920,1080]，未激活 Editor，捕获后撤销置顶并移回屏幕外。
  已逐张打开 presented_b1_inspector_attempt_1、presented_common_open_attempt_1、presented_common_closed_attempt_1，
  验证默认主 UI 可见、显式开启后 Common 覆盖、关闭后覆盖消失。该专项初始呈现问题已关闭。
- 这证明本轮代码的桌面呈现及调试窗行为，不替代九区域所有控件/状态的视觉验收；M7 仍未通过。
- 本轮 9 个 runner 的原始配置/场景文件逐项重新核对哈希/不存在状态均恢复。15 个 RPC 明确返回的本轮 layout
  自动备份已移入 F 盘 generated-layout-backups，复制后校验 SHA256 再移除原件；用户原有备份未移动。
  汇总与映射在 validation-summary.json，源码/生成反射/字库及最终 Editor.exe、Engine_d.dll 哈希在
  source-manifest.json；测试 Python AST 检查通过。所有本轮 Editor 已退出。

M7 保持 **IN PROGRESS / NOT PASSED**。字体字重/Mono、Outline VIS/LOCK、Asset 顶栏、DPI/状态矩阵、性能及完整
视觉验收仍有未完成项；不宣称整体与 HTML 基本一致。

### M7 AssetBrowser 顶栏/底栏 continuation（2026-10-29）

Evidence root: `F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_AssetHeader_01/`。

- 对照实际 reference.png 再核对 HTML 最终结构：导航/路径/搜索/Grid/List 在标题栏右侧，图标尺寸滑条在底栏。
  DockWindow 增加可选原生 header-actions 容器，保留独立的 Fill 拖动区及现有 Workspace/关闭按钮。
- AssetBrowser 持有 navigation/view-controls 两行的 Ref，以 AddChild 重挂同一控件，保留回调、文本、模式及焦点模型。
  B1 独立标题且宽度 >=600 时放入标题栏；Workspace、隐藏独立标题、较窄面板及其他主题回内容区。
  1920/1600 下搜索 200px，紧凑标题 160px；Grid/List 使用真实图集按钮，Back 使用 ChevronLeft。
- 尺寸滑条移动到 24px 底栏，保留原值/回调/持久化；底栏显示真实可见 item 与 selection 数，继续保留逻辑路径信息。
  搜索图标实际聚焦 InputBlock；输入框增加 transient placeholder，仅空且未聚焦时绘制，不改变内容/光标/剪贴板/序列化。
- 标题路径限制当前文件夹宽度，祖先进入真实导航菜单，防止深目录挤出右侧控件；回内容区恢复完整路径按钮。
  重建路径时清空旧 _path_title，避免 ClearChildren 后主题更新继续访问旧 Text。
- `build-header.log` 新 Image::SetTexture 参数误传 shared_ptr 编译失败，已改为既有缓存 atlas 的 Texture 指针；
  `build-header-02.log`、`build-header-placeholder.log`、`build-header-footer.log`、`build-header-count.log` 均 exit 0。
- `assets-header` 在新增 Workspace 内容区回退断言失败：Workspace 仍保留独立标题，仅判断标题是否可见不能触发回退。
  显式识别 IsWorkspaceWindow 后，`assets-header-02` initial/restart driver/editor 均 [0,0]，覆盖 Header/Workspace/Dark/B1
  重挂、三分辨率、资源选择与尺寸/List 持久化。`assets-header-focus` 同样 [0,0]，新增只点搜索图标后直接输入并验证筛选。
- `panels-header` driver/editor exit 0，18 张 PNG 含三张真实桌面呈现；已打开其 presented_b1_inspector，以及
  assets-header-02 的 1920 Grid、1280 紧凑、Workspace PNG，确认标题分组、底栏与控件回退实际出现。
  该面板轮次在最后的路径菜单/目录树同步修正前，最终导航专项证据继续追加。
- `assets-header-path` 在“Back 回根后再次选择同一目录”失败。源码确认 NavigateToPath 只改变内容路径，目录树仍保留
  原选择，第二次点同一行不会触发 selection_changed。现增加延迟同步选择标志，在 Update 中展开并无通知选择当前路径，
  已知路径不重建完整数据源；未知节点才请求既有目录树刷新。保留失败证据，最终修正回归尚待追加。

本轮不将 AssetBrowser 区域或 M7 直接标为视觉 PASSED；字体字重/Mono、Outline VIS/LOCK、其他控件状态、DPI 与性能仍待完成。

#### AssetHeader 本轮最终证据

- `assets-header-navigation` 修正目录树选择后 initial/restart [0,0]。后续 `assets-header-final` 暴露标题手势传播导致布局
  漂移，保存前 List 点击未送达；driver 本身仍 exit 0，但独立持久化检查正确拒绝 `_is_list_view=false`，不计 PASS。
- header-actions 在容器处消费 MouseDown/MouseMove，避免按钮手势武装外围 Dock 拖动。新增导航前后矩形相等断言，
  保存前要求所有缩略图尺寸确实处于 List 范围。`assets-header-gesture`、`assets-header-flat` 均 initial/restart [0,0]。
  后者为最终 `build-header-flat-mode.log`（Debug exit 0）代码；还包含 B1 灰底 Grid/List 状态和专用圆形 AssetZoom 样式。
- `panels-header-final` 最终代码 driver/editor exit 0，包含三张实际桌面捕获与原有完整面板回归。
  已打开最后的正常 Grid 截图、1280/Workspace 截图，以及 `asset-header-comparison.png` 原比例参考/修改前/当前裁切。
  本轮检查了结构、正常/选中/搜索聚焦与主题/Workspace 往返；未检查的状态和 DPI 不算通过。
- `validation-summary.json` 汇总全部轮次与恢复校验；仅移动 RPC 明确返回的本轮布局备份，原配置/场景重新核对哈希均恢复。
  `source-manifest.json` 固定源码、生成代码和实际 Editor/Engine 二进制。M7 保持 IN PROGRESS。


### 2026-10-29 Typography 字体角色与实际呈现（继续，M7 未通过）

证据根目录：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_FontRoles_01/`。

- 本地新增 IBM Plex Sans SemiBold / Plex Mono Regular，与 Regular 使用相同上游固定 commit、OFL 许可证、
  ASCII 95 字形、64px MSDF / 8px range；各目录保存原 TTF、atlas/metrics、source.json 哈希及重建命令。
- UIManager 持有 Body/Emphasis/Monospace 字体引用和 family revision。主题先验证全部字体，再整体提交；缺省 role
  回退 Body/启动字体。Text 缓存包含 family revision，Button/Input/Table 的测量、绘制、选区和命中使用同一字体。
  新字段默认 Body，既有主题和资产无需迁移；反射代码由正常 Debug 构建生成，未手改生成文件。
- B1 Dock 标题、对象名、选中树行和主按钮使用 Emphasis；数值输入、分组标题、行号和状态文字使用 Mono。
  Collapsible 仅显示标题转大写，逻辑 GetTitle / 序列化标题保留大小写；Dark 恢复原字体与标题大小写。
- `build-roles.log` TableRenderer 缺 TextRenderer include 编译失败，补显式 include 后 `build-roles-02.log` exit 0；
  最终 `build-role-oracles-02.log` build-debug exit 0。
- `panels-roles` driver/editor [0,0]；新增运行时 oracle 后 `panels-role-oracles` driver=1/editor=0：错误地用现有
  包围尺寸 API 断言等宽 advance。保留失败证据，改为实际 FontChar::_xadvance：'1'/'W' 均 0.6000000238。
  `panels-role-oracles-02` driver/editor [0,0]，覆盖三套实际 atlas URI、Dark 两个 role 回退 Body、无效 Body/Mono
  分别导致整套主题拒绝且 revision/path/三套字体保持不变，及原有完整面板回归、18 PNG 与实际桌面截图。
- `assets-roles` 完整 initial/restart driver/editor 均 [0,0]；独立保存检查 List=true，覆盖搜索聚焦、目录导航、
  多选、缩放、Grid/List、Workspace/主题重挂、三分辨率和 Scene/Game 回归。
- 已实际打开 B1 presented Inspector、Dark Inspector、1280 资产截图和 `inspector-font-comparison.png` 原比例
  HTML/native 裁切。字体分工更接近，但对象头组织、属性密度、分隔和部分视觉字重仍有差距；该比较场景组件不同，
  不把内容差异当作 UI 通过或失败依据。本轮不宣称 Inspector 区域整体 PASSED。
- `validation-summary.json` 重新核对四轮原配置/场景哈希均恢复，仅将 RPC 返回的本轮 7 个布局备份移至证据目录；
  `source-manifest.json` 固定源码、字体、生成代码与实际二进制。测试 Editor 均正常退出。
- M7 仍 IN PROGRESS：继续逐区修复 Outline VIS/LOCK、Inspector 残差及其适用控件状态；DPI/性能尚未验收。
  Git pack 读取异常仍限制 git diff 检查，本轮不声称已完成 Git diff 验证。


### 2026-10-29 Inspector section insets（M7 继续）

- 重新检查 WorldOutline/TagComponent/Selection：Scene::SetEntityEnabled 控制实体启用，并非 Editor visibility，
  未找到实体锁定业务接口。VIS/LOCK 仍缺少正确业务契约，不能直接把 Enabled 开关换成眼睛图标冒充完成。
- 对照 HTML 最终 `.sec` 12px 横向 padding、`.sh` 20px / 10px / #3a362f：B1 SectionHeader 原有内部 12px
  与 ObjectDetail 外层 8px 叠加，现内部改为 4px（合计 12px），标题颜色对齐，节分隔从 header 底移到 content 底。
  仅修改 B1 命名样式，未修改组件数据、回调和 Dark 样式。
- 证据：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_InspectorInsets_01/`。
  首次脚本读取 HTML 使用系统 GBK 失败，后续显式 UTF-8 修正；`panels` 是混合编辑时序辅助轮次，不作为最终状态证据。
  `panels-final` 最终样式完整面板回归 driver/editor [0,0]；`build-debug.log` exit 0。
- 已打开 `inspector-comparison.png` 原比例参考/修改前/最终实际桌面裁切，确认内容横向空间扩大、标题缩进减少与节底线。
  整体 Inspector 仍未 PASSED：对象头组织、数值输入边线/控件外观、未检查状态等继续处理；不将不同组件内容当作样式偏差。
- `validation-summary.json` 原配置与场景哈希全部恢复；仅移动本轮 RPC 返回的布局备份；二进制/样式哈希见 manifest。
  M7 保持 IN PROGRESS，VIS/LOCK、其他区域状态、DPI 与性能验收仍未完成。


### 2026-10-29 UI border coverage（M7 继续）

- 从 Inspector 底线输入与节内容区的淡四边残影追到 default_ui.hlsl：原 border alpha 是 outer*(1-inner)，
  两条重合的零厚度边在抗锯齿过渡区仍留下 alpha。改为 saturate(outer-inner)，且 border quad 不再重复乘外圆角 mask。
  保留现有 left/top/right/bottom thickness、圆角、UIRenderer/缓存路径与材质混合契约。
- 证据：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_BorderCoverage_01/`。
  `build-debug.log` exit 0；`panels` driver/editor [0,0]；`assets` initial/restart driver/editor 均 [0,0]。
  无效字体测试产生的预期 ERROR 与既有 CHierarchy 查询日志不作为 shader 编译失败；runtime PSO failed=0。
- 已打开 `border-comparison.png` 同实体/同主题/同1920尺寸 before-after：Transform 输入和节内容的零厚度侧边/顶边
  残影消失，底线保留；`dark-border-review.png` 确认 Dark 完整输入边框、组件圆角/描边仍出现。
  `border-analysis.json` 固定静态 Transform ROI：[1680,150,220,90]，变化1465像素，最大通道差10。
  该数值只量化局部变化，不代表整窗视觉通过；适用状态完整矩阵、DPI和性能仍待验收。
- 完整资产回归覆盖 Grid/List、选择/搜索、导航/Workspace/主题往返与重启持久化；本轮未逐张审查全部资产状态图，
  不将运行通过等同于全部视觉状态通过。validation-summary 记录配置/场景哈希恢复与本轮布局备份归档，manifest 固定shader。
- M7 保持 IN PROGRESS。下一步继续 Inspector 对象头/属性布局及真实 VIS/LOCK 契约，随后补状态/DPI/性能门禁。


### 2026-10-29 Inspector object metadata header（M7 继续）

- B1 单选将原 TagComponentEditor 的真实 Tag/Layer 选择器并排放到对象名称下方；仍使用同一个组件编辑器/回调，
  没有复制数据模型。Tag 的 Collapsible header 折叠为 layout-collapsed，整个 block 移至 name 后；使用命名样式
  Editor.ObjectMetadata。Dark/多选恢复原组件块，B1/Dark 改变布局标志时重建条目，清理由既有组件条目 owner 负责。
- 找到 PropertyInput 下拉样式无效的原因：Dropdown 解析 UIButtonStyle，既有 PropertyInput 只有 InputStyle；
  ApplyEditorPropertyStyles 又统一写 ToolbarButton。新增 B1 Editor.PropertyDropdown 按钮样式（底线及正常/hover/
  pressed/focus/disabled 状态），帮助器仅在当前主题提供该样式时选用，其他主题保持原 ToolbarButton。
- 证据根：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_ObjectHeader_01/`；三次 build-debug 均 exit 0。
  `panels` 初版 driver/editor [0,0]；`panels-metadata` 最终版完整面板 driver/editor [0,0]。
- 最终回归新增 Tag/Layer 同行且先于 Transform 的几何检查；原生点击 Tag 改 MainCamera，scene edit revision 增加，
  Dark/B1 往返重建仍显示 MainCamera，再恢复 Untagged。原有多选、折叠/启停/移除、弹出菜单、字体回滚、1280 仍通过。
  旧的绝对 Y 查找测试改为相对 Light 标题识别 checkbox，避免布局改变后误点。修改未保存场景。
- 已打开 `object-header-comparison.png` HTML/前一版/最终实际桌面原比例裁切，确认对象头元数据层次及下拉底线。
  普通非 Prefab 实体不伪造参考稿 Prefab 操作；下拉箭头字形、Persistent ID/Copy 拥挤和其他 Inspector 残差继续修复。
  不将该局部修复声明为 Inspector/M7 PASSED。
- validation-summary 重新核对两轮原配置/场景哈希均恢复，归档本轮 RPC 返回布局备份；manifest 固定源码/生成代码/样式/二进制。


### 2026-10-29 Dropdown indicators / GUID row（M7 继续，验证收集中）

- Dropdown 保留既有 Text 占位及序列化层级，但清除字母 v，以两条原生 1px 线绘制 ChevronDown，沿用当前 visual
  的文字色和真实 popup/input 路径。PostDeserialize 清除旧占位文字；没有 Editor 图集反向依赖。
- Persistent ID 将 GUID label/Copy 放一行，完整 GUID 放下一行 10px Mono，消除文本和按钮互相覆盖；复制回调不变。
- 证据根 `F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Indicators_01/`，两次 build-debug exit 0。
  首版箭头依赖空 Text 的矩形而不可见，后改用 Dropdown 自身矩形定位；已打开最终 before/after 裁切及 Dark Inspector，
  确认 Chevron 可见、GUID 完整且不与 Copy 重叠。
- panels / panels-02 / panels-04 在 Transform 折叠检查失败；panels-03 在第二次 Common 菜单定位失败。
  保留全部失败证据。重新查询控件坐标/关闭 popup 未充分解决；实际 presented_common_closed 图暴露 Common 仍打开。
  测试连续 MouseMove/MouseDown 让 ImGui 使用上一帧 hover 路由，移动后新增 0.08s 帧间隔，菜单层级在操作前后原生关闭。
  panels-05 完整 driver/editor [0,0]，已打开最终 presented_common_closed，确认 ImGui Common 与菜单均确实关闭。
- assets 初次 driver/editor [0,0]、独立 List 持久化检查通过；restart driver=1/editor=-1073741819，首次 RPC 前退出。
  启动日志在字体纹理载入附近截断，当前无可用事件日志故障模块/转储，尚不能归因。不能算完整资产/重启 PASS。
  已启动独立完整 assets-02 复验，结果待追加；启动崩溃记录不因之后成功而删除。


本轮最终补充：assets-02 完整 initial/restart driver/editor 均 [0,0]，未改二进制重复验证；先前启动访问冲突仍保留为
未解决稳定性问题，当前没有足够证据归因或宣布修复。validation-summary 汇总 7 轮（5 panel + 2 asset）并核对原配置/
场景哈希全部恢复；仅将本轮 RPC 返回的布局备份归档，source-manifest 固定源码/二进制。M7 仍 IN PROGRESS：继续
VIS/LOCK 正确业务契约、各区适用状态、DPI/性能及这次启动崩溃调查，未完成项不计 PASSED。

### 2026-10-30 Toolbar 对齐（M7 继续）

- 按 HTML 最终 `.tx/.vr/.ib` 与品牌结构修改真实 Toolbar：左 padding 12px、26px 品牌徽标、14px SemiBold 品牌名、
  徽标后 9px / 品牌后 10px、品牌与 Menu 之间 1×18 分隔；Menu 为 15px 图标 + 12px 标签；左侧按钮统一 26px 高并收紧到
  66/78/80px；播放组固定 224px、组内 6px 间距，Play 13px 图标/18px 左内边距，Pause/Stop 使用描边样式。
- 右侧改为真实项目入口组件：7px accent 圆点、12px 项目名、chevron，点击打开含 `Project Settings` 的原生菜单并复用
  既有 `ProjectSettingsEditor`/Dock 路径；之后是 11.5px Mono FPS、1×18 分隔和 22×22 的 Minus/Expand/Close 图标按钮。
  复用原 Play/Stop/Save/窗口控制回调；Open/Pause 仍按既有事实保持 disabled 占位，没有伪造业务。
- 为 Toolbar 新增 B1 命名样式 `Editor.ToolbarBrand`、`Editor.ToolbarButtonOutlined`、`Editor.ToolbarProject`。
  `ApplyToolbarButtonStyle` 在 Dark/旧主题缺少这些 ID 时回退到已有样式或主题默认按钮，不把 B1 命名样式写入旧主题。
- 左组 Canvas 宽度改为 364px，使 Save Scene 后的空白进入既有 gap drag area；原先的多矩形 `Window::ReserveAreas` 拖动
  逻辑未改。未给 Project Settings 菜单增加占位菜单项。
- 文件：`Editor/Inc/Common/EditorIconButton.h`（可配置图标尺寸/间距、项目入口按钮）、`Editor/Inc/Widgets/EditorLayer.h`、
  `Editor/Src/Widgets/EditorLayer.cpp`、`Editor/Res/UI/UITheme_B1Light.json`。
- 最终 `cmake --build --preset build-debug` PASS，`build-debug-06.log`；AiluHeadTool 正常生成反射代码，未手改生成文件。
  主题 revision 变化后额外请求 Toolbar 根节点重绘两帧，避免 OnDemand 缓存继续显示旧主题字形/颜色。
- 干净 B1 专项：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261029_Toolbar_01/probe-04`（最终二进制），
  1920×1080/1280×720 两轮 driver exit 0、`result.json` PASS，2 张 `render.capture_window` PNG 已实际打开。
  几何读回：徽标 `[12,7,26,26]`、品牌名 x47/宽78、品牌分隔 `[141,11,1,18]`、左按钮高 26、中心组 224 宽且窗口居中、
  项目按钮 136 宽并位于 FPS 前、三个窗口图标均 22×22 且最右端为 `width-12`。probe-03 为同一布局的中间二进制证据。
- 主题往返专项：`roundtrip-02`（B1→Dark→B1），恢复后 0.3s 与 2s 各抓一张；Toolbar 品牌、Menu、Pause/Stop
  禁用标签、项目入口和 FPS 在 restored 图中与正常 B1 裁切一致，未发现持续残影。
- 完整面板回归：`panels-06` driver exit 0、`result.json` PASS；15 张引擎抓帧 + 3 张实际桌面呈现图。已打开
  `no_selection_1920x1080`、`all_panels_1280x720`、`inspector_dark_theme`、`inspector_b1_theme_restored`、
  `presented_b1_inspector` 及关键 6× 裁切。正常 B1、Dark 回退、1280 布局、项目入口和按钮层级实际出现；
  Inspector 字段值与 Toolbar 标签在恢复图中存在，先前全窗缩略图上的“空白”判断已用原尺寸裁切纠正。
  Editor 无残留进程，`restoration.json` 11 项均 restored。
- 测试辅助：`Test/EditorPanelAcceptance.py` 两次主题切换后的等待由 0.25s 改为 1.0s，避免在字体/样式缓存尚未稳定的
  过渡帧抓图；未改业务代码，旧 0.25s 轮次保留为历史证据。
- 失败记录保留：`build-debug-01.log` 因 `UIButtonStyleOverride` 无 `SetCornerRadius` 编译失败；`panels-02` 启动期
  `UIElement.h:310 slot != nullptr` 断言失败，原因是把 Canvas 子项误当 `LinearSlot` 读取，移除该无效槽位访问后修复；
  `build-debug-02/03/04/05.log` 为中间通过版本。`Test/EditorChromeAcceptance.py` 仍按旧 SceneView 直接 Image 子项检查，
  在 `Image` 不存在时 StopIteration 失败，未作为本轮 Gate 证据，也未改旧脚本。
- 相关源码 `git diff --check` PASS。未提交、未 reset 工作树，保留其他 dirty changes。
- **未完成/未验证**：项目入口菜单未做原生鼠标点击回归；hover/pressed/focus、DPI、性能、Outline VIS/LOCK 和其他区域
  仍未关闭；本轮只证明 Toolbar 正常/禁用/主题往返的视觉布局，不宣称整个 M7 或所有控件状态通过。
  M7 保持 **IN PROGRESS / NOT PASSED**。


### 2026-10-30 项目菜单原生点击与 FPS 槽位（M7 继续）

- 已读取 README / progress / 当前 M7；Workspace Reset Layout 和拖入提示已有实现及证据，本轮不重复修改。
- 为真实项目入口增加 `ToolbarProject` 语义名，扩展既有 Panel acceptance，在 1920×1080 与 1280×720 下使用
  原生鼠标打开项目菜单、点击 Project Settings、确认唯一内容窗及 Layers、关闭后再打开/关闭主 Menu，确认输入恢复。
  窄窗点击辅助不再强制改回 1920；测试备份新增项目文件，未点击 Save / Reset Defaults。
- 首轮完整回归通过，但逐张查看截图发现 FPS 文本超出 98px 槽位、向左侵入项目按钮边缘；修复为 132px，右组从
  360px 同步扩为 394px，保留窗口按钮右侧位置。最终截图中项目按钮与 FPS 已分离。
- 证据根：`F:/AiluEngine/TestArtifacts/LightEditorM7_20261030_ProjectMenu_01/`。
  `build-debug.log`、`build-debug-02.log` 均 exit 0；`panels` / `panels-02` driver/editor 均 [0,0]、result PASS。
  最终两种尺寸菜单 opened/closed/input_restored 均 true，client size 断言通过；保留首轮重叠证据，不以首轮 PASS 代替视觉判断。
- 已打开四张首轮菜单/设置抓帧，以及最终两种尺寸菜单 RGB 3× 裁切和 1280 设置抓帧，确认菜单文字、项目名、chevron、
  FPS 分隔及设置 Layers 内容实际存在。裁切先转 RGB，避免非不透明 capture alpha 在缩放时导致黑块；原图未修改。
- `validation-summary.json` 独立核对两轮 13 项配置/场景/项目恢复（不存在的 render_graph 文件也确认仍不存在）；
  仅归档本轮 RPC 返回的布局备份至各轮 layout-backups。`source-manifest.json` 固定源码/脚本/最终 Editor 哈希。
  Python AST 与相关源码 `git diff --check` PASS；保留其他 dirty changes，未提交。
- 本轮关闭“项目入口菜单未做原生点击回归”缺口。源码复核：实体 enabled 会影响更新和渲染，现有 Selection 仅有全局
  选择开关，不能直接复用为编辑器逐实体 VIS/LOCK；该业务契约仍未实现。本轮未覆盖所有 hover/pressed/focus、DPI、
  性能或先前启动访问冲突调查。M7 保持 **IN PROGRESS / NOT PASSED**。


### 2026-10-30 Toolbar hover / pressed / focus（用户限定项完成）

- 用户本轮限定：完成 Toolbar 状态与项目菜单原生点击这一项，其余剩余任务暂不处理。本项完成不代表 M7 整体验收通过。
- 对照 HTML 最终 `.tx:hover` / `.tx.ac:hover` / `.tx.sg:hover` / `.ib:hover` 与 `button:focus-visible`：
  普通按钮 hover 为 #e4e1d9，Play 为 #c2370f，描边项目入口/Stop 为 #f0eee8；按住沿用 hover 底色，去掉旧粉色 pressed 底。
  普通 Toolbar 按钮圆角统一 6px。Play 新增局部 `Editor.ToolbarPlay` 样式，不改变其他 Primary 控件；Dark 回退 Primary。
- Toolbar 复用原 Button 命中、事件、启停与主题生命周期；增加 opt-in 的 2px accent 外圈，向外 3px（保留 1px 间隔），
  避免只用内边框改变内容区。项目按钮/文本按钮/窗口图标使用同一外圈。仅 Toolbar 的释放处理重新判断 hover，修复
  原生按住移出后松开仍遗留 hover 的问题；其他区域按钮未启用此路径。
- 为已有 debug `editor.chrome` 增加只读 hovered/pressed/focused 数据；既有 Panel driver 新增 `--toolbar-states-only`，
  包装脚本新增 `-ToolbarStatesOnly`，继续复用配置/场景/项目备份恢复，不引入新的测试应用。
- 原生状态覆盖：Menu、Save Scene、Play、项目入口、最小化/最大化/关闭，以及播放态 Stop，逐一 hover → down →
  移出松开取消点击 → focused；数据断言和截图对应。Open Scene / Pause / 编辑态 Stop 验证禁用外观，未强行启用业务。
  焦点截图来自原生鼠标操作后的真实 Button focus；没有将其描述为全局 Tab 导航验收，本轮不增加键盘导航机制。
- 证据根 `F:/AiluEngine/TestArtifacts/LightEditorM7_20261030_ToolbarStates_01/`；四次规定 build-debug 均 exit 0。
  `states-04`、最终 `states-05` driver/editor 均 [0,0]、result PASS；最终 45 次抓帧，含 43 张 Toolbar 状态/主题裁切，
  独立保留编辑态与播放态 Stop。真实点击 Play/Stop 正常返回编辑态；1280 项目菜单打开设置、关闭及后续输入均通过。
  上轮 1920/1280 项目菜单证据继续有效。
- 已打开 `states-review-final.png` 全部按钮状态对照和 Dark/B1 往返 Toolbar 裁切，核对图标文字基线、hover 底色、按下态、
  焦点外圈与禁用态。`disabled-pixel-check.json` 验证三个禁用按钮内部 hover/down 像素不变；排除裁切边缘相邻按钮
  外圈（原全裁切比较会把邻居外圈变化算入），没有修改原始 capture PNG。
- 失败证据保留：states 首轮窗口被遮挡导致 hover 清除；states-02 暴露取消按下后的 hover 残留，已局部修复；
  states-03 对禁用按钮错误要求 hovered，改为 disabled 不进入 hover。states-04 功能 PASS，但 Stop 两种状态截图同名，
  states-05 改为独立标签并选取最新完成 capture，避免旧图片混入验收。
- `validation-summary.json` 独立核对五轮 13 项恢复（原不存在文件仍不存在）；`source-manifest.json` 固定源码/主题/脚本/
  Editor/Engine DLL 哈希。JSON/Python AST、相关文件 git diff --check PASS；Editor 正常退出，无残留进程。
- **本项完成**：Toolbar hover/pressed/focus 与项目菜单原生点击缺口关闭。VIS/LOCK、DPI、性能、其他面板状态与先前启动
  崩溃调查按用户要求暂缓；M7 总状态仍为 **IN PROGRESS / NOT PASSED**，不归档整个 ExecPlan。

### 2026-10-30 B1 Dark 全主界面控件级视觉校验与专项修复

- 用户选定范围：**全主界面九个区域**；目标主题 **B1 Dark**，不是旧 `Dark`。项目
  `C:/Users/liusongchen_e/OneDrive/AiluTestProj/empty.ailuproject`，场景
  `project://scene/empty.almap`，Debug Editor
  `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`；窗口 1920×1080、1280×720；系统 DPI 96（100%）。
- 参考 HTML：`reference/b1_dark_html/Alt-dark.dc.html`（SHA256 `5A3DE67E...25240E`）。通过本地 HTTP 在 headless Edge
  以精确 1920×1080 / DPR 1 渲染，记录最终 computed style 与元素矩形；参考文件未修改。
- 证据根目录：`F:/AiluEngine/TestArtifacts/B1DarkVisual_20261030_01/`。保留基线、失败轮次、修复前后图、RPC、主题读回、
  source-hashes、theme-validation、restoration 和最终 `report.md`；没有把旧 B1 Light 的 PASS 当作本次 target PASS。
- 基线 `baseline_run_02` 暴露的主要差异：B1 Dark 主题缺少 Emphasis/Mono 字体路径及 Toolbar/Dropdown/ObjectMetadata
  命名样式；Dock 标题仍使用 `WS`/`x` 文字占位；Reset Layout 不是描边按钮；AssetBrowser 顶栏操作在内容区而非标题栏；
  WorldOutline 无数显占位与列头 `VIS/LOCK`；SceneView Camera/激活按钮颜色与状态小牌不符合 Dark 语义；
  状态栏/FPS 用三空格而非分隔；Inspector 下拉框退化为白底输入框。旧 Dark 的蓝色强调色已在基线中单独确认，未混用。

#### 实现与文件

- `Editor/Res/UI/UITheme_B1Dark.json`：按 B1 Light 当前结构补齐 `Editor.ToolbarBrand`、
  `Editor.ToolbarButtonOutlined`、`Editor.ToolbarProject`、`Editor.ToolbarPlay`、`Editor.PropertyDropdown`、
  `Editor.ObjectMetadata`，补齐按钮/小节字体角色与 `_title_font_role`/`_uppercase_title`；色值使用 Dark HTML
  的冷黑/青强调色，不复制 Light 橙色。ToolbarButton disabled 改为无边框，普通按钮圆角统一 6。
- `Editor/Res/UI/EditorStyle_B1Dark.json`：补齐 `_ui_emphasis_font_*` 与 `_ui_monospace_font_*` 本地字体路径。
  读回实测三类 atlas 分别为 IBMPlexSans / IBMPlexSansSemiBold / IBMPlexMono，Mono 窄/宽 advance 均为 0.6。
- `Editor/Src/Dock/DockWindow.cpp`：Dock 面板与 Workspace 条的 `WS`/`x` 文本占位替换为图集 Expand/Close 图标；
  Workspace Reset Layout 在 B1 使用 `Editor.ToolbarButtonOutlined`，旧主题无该 ID 时回退 ToolbarButton。
- `Editor/Src/Widgets/AssetBrowser.cpp`：B1 且标题栏可见、宽度 ≥600 时，导航/路径/搜索/Grid/List 重挂到标题栏；
  主 Workspace 内的 AssetBrowser 也使用标题栏，窄面板仍回内容区。没有复制控件或第二套输入模型。
- `Editor/Src/Widgets/WorldOutline.cpp`：搜索框增加 transient `Search` placeholder；场景标题改为
  `SceneName  N objects`；添加按钮在 B1 使用描边样式，旧主题回退 IconButton。VIS/LOCK 仍无业务契约，未伪造。
- `Editor/Src/Widgets/RenderView.cpp`：Camera 使用 surface/border/text 语义而非 text_primary 反色；激活按钮文字
  使用 surface 作为 on-accent ink；场景状态小牌改为 surface alpha 0.9、border、radius 7、padding 3/7、正文色。
- `Editor/Src/Widgets/EditorLayer.cpp`：B1 状态栏使用 ` | ` 分隔，FPS 使用 ` FPS | ms`；旧主题保持原格式。
- `Editor/Inc/Inspector/ComponentEditorHelpers.h`：`AddDropdownRow` 优先 `Editor.PropertyDropdown`，旧主题回退
  `Editor.ToolbarButton`，修复 Inspector 下拉框白底矩形。
- `Editor/Src/Automation/AutomationService.cpp`：Debug `editor.chrome` 元素增加只读 `style_id` 字段，用于核对
  实际命名样式解析；没有改变主题或业务状态。
- 测试适配：`Test/EditorPanelAcceptance.py` / `RunEditorPanelAcceptance.ps1` 增加 `--preset` / `--compare-preset`
  及专项诊断/容错参数；因 Dock 关闭按钮已由文字 `x` 改为图标，Project Settings 关闭断言改为标题栏最后一个
  button。`--toolbar-states-only` 不再硬编码 B1 Light。

#### 验证与证据

- 构建：最终 `cmake --build --preset build-debug` exit 0（`build-debug-assetheader.log`）；未使用 build-develop。
- 主题读回：`final_b1dark_run_02` 的 `theme.readback` = preset `B1 Dark`，style/ui path 成对指向
  `EditorStyle_B1Dark.json` / `UITheme_B1Dark.json`；三类字体 atlas 正确；theme JSON 无重复命名样式/无缺失结构字段。
- 真实 Editor：`final_b1dark_run_02` 在 reset default layout 后捕获 1920×1080、1280×720，布局读回 rail 44 /
  left 268 / right 320 / AssetBrowser 212+32 / status 24；1920 下工具栏、Workspace、左栏、AssetBrowser、Inspector、
  SceneView overlay、StatusBar 均已打开原图检查。
- 选中态：原生右键选中 WorldOutline 的 Directional Light（非 API 伪造选择），Inspector 显示对象头、Tag/Layer、
  Transform、Light、Persistent ID、Add Component；原生点击资源 `c2` 显示 accent 边框、accent-soft 外环与青色名称徽标。
- Toolbar 状态：`toolbar_states_b1dark_10` driver/editor exit 均 0，45 张抓图，覆盖正常/禁用/按下/鼠标 focused、
  Play→Stop 业务恢复、项目入口菜单→Project Settings→关闭及后续输入恢复。按下/焦点图证明状态绘制；
  **hover 未取得**：当前工作站被 LockScreenBackstopFrame 覆盖，真实光标不在 Editor 命中窗口，driver 将对应图标记
  `_hover_unavailable`，不伪造 hover 通过。鼠标 focused 外圈已单独记录；键盘 focus-visible/Tab 顺序未测试。
- 回退：`final_b1light_run_02` 在相同 reset/selected 流程下正常，B1 Light 字体、Toolbar、AssetBrowser 标题栏、
  SceneView 相机/状态小牌、下拉框均未退化；`legacy_dark_run_01` 旧 Dark 正常启动/抓图，蓝色强调与旧格式保持。
  旧 Dark 不使用 B1 命名样式，新增代码走显式回退。
- 失败与限制：B1 Dark 主题首次同步后 Toolbar Menu 的灰框经像素核对确认是相邻 disabled Open Scene 的边框，不是
  Menu 样式；已按 disabled 无边框修正。原生 hover 受锁屏阻挡，相关轮次保留为失败证据。
- 恢复：所有最终 driver/editor 正常退出，无残留 Editor 进程；配置/场景/布局/日志/imgui 的 13 项哈希恢复，
  不存在的 render_graph dot 仍不存在。运行时 `EditorConfig.json` 不在原 wrapper 备份列表内，已按开始时读到的值
  单独恢复为 B1 Light / 1280×720 / empty.almap / aspect 2.0，并把测试后副本保存在证据目录。
  RPC reset 产生的 11 个 `dock_layout.backup-20261030-11*/12*/13*.json` 已移入
  证据目录 `generated-layout-backups/` 并保留 SHA256 映射；没有覆盖用户原有备份。

#### 遗留差异（本次不宣称通过）

- WorldOutline：真实 editor-only VIS/LOCK 业务仍不存在，列头/眼睛/锁定图标未画；场景标题的 name/count
  尚未拆成 Emphasis + Mono 两段；面板显示名仍为 `WorldOutline` 而非参考 `World Outline`。
- Output：窄 B1 仍有 level 计数/模块筛选行，参考稿为纯时间/级别/消息日志；属于功能性筛选入口与目标稿的差异。
- SceneView：工具条仍使用 `TAA` / `Motion` 短标签与固定 72px 按钮，参考为 `TAA Jitter Off` / `Motion Debug`
  与自适应宽度；浮条宽度/分组分隔仍未完全对齐。
- Inspector：颜色字段仍以整行色块显示；未获得 Dark 参考中的颜色行直接对照。键盘 focus-visible、Tab 顺序、
  混合值/mixed、完整 hover 状态未测试。
- Toolbar：Open Scene/Pause/Stop 仍按真实业务禁用或占位；参考稿为启用示意。最大化为产品窗口能力，未按参考隐藏。
- 字体：IBM Plex Mono atlas 仍为 ASCII 95，FPS/状态/场景小牌用 `|` 代替参考中间点 `·`；Medium/字距/CJK 未扩展。
- DPI 125%/150%、AssetBrowser 原生拖放/重命名/删除、SceneView Gizmo/拾取等仍沿用 D010/D015 暂缓项。
- **本次结论：B1 Dark 九区域基线与高影响差异已修复并复验；范围仍未达到可宣称全部通过的 Gate。M7 保持 IN PROGRESS。**




