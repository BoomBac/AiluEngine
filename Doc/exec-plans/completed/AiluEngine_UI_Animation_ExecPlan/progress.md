# UI Animation — Progress & Resume State

> 更新时间：2026-11-04　|　状态：**M1 PASS / M2 PASS / M3 IN PROGRESS**　|　代码实施：**本次只执行 M3**

## Current Milestone

- **M3：Popup & Performance（缩放文本修复与自动化通过，待用户视觉/原生输入复验）**。
- M1、M2 已全部验收；用户于2026-11-04明确确认“M2测试通过”。本次仅执行 M3，不追加新 Milestone。
- 完成度：2/3 Milestones。
- **下一次只需读取**：`README.md`、本文件、`m3-popup-optimization.md`；用户要求不抓帧、自行确认。

### 2026-11-04 — M3 用户验收：缩放文字抖动

- 用户反馈：Demo 缩放动画中的文字抖动，M3 不得视为视觉通过。
- 源码原因：`TextRenderer::AppendTextLayout` 将 raster 字形先变换、再逐字形 round 到像素网格；只排除旋转，未排除缩放。字形分别越过取整阈值，产生字距/基线跳变。布局 cache 与字体 em/atlas 不随 Presentation scale 变化。
- 修复边界：非单位缩放使用连续的矩阵变换坐标；保留静态单位变换下的 hinted 字形像素对齐，不按动画缩放重建字号或 atlas。
- 回归：显式加载 IBM Plex Sans raster face（原 Smoke 默认 MSDF 未覆盖此分支），DPI=1/1.25/1.5/2、各60个细步 uniform/nonuniform 缩放及 reflection，校验真实 Renderer 顶点、静态像素对齐、布局不重建及 atlas 重用。旧实现 `runtime-red-02.log` 在连续坐标断言失败；修复后 `runtime-fixed.log` 全套 exit 0。
- 构建：`build-debug-fixed.log`、`build-release-fixed.log` 均 exit 0。初版夹具误用未导出的 DrawerBlock ctor/dtor 导致链接失败，改由 Renderer 生成顶点；首跑漏掉 atlas 发布更新点导致夹具未就绪，补正常 Manager Update 后才取得上述旧实现失败。过程日志均保留，不把夹具失败当作产品证据。
- 交付：新目录 `RunPopupAnimationDemo.cmd` 及 `final-binary-hashes.json` 指向修复后的 Debug DLL，上一轮包与性能证据保留不覆盖。测试覆盖共用绘制路径的真实顶点，不将其当作连续图像/人工视觉验收。
- Evidence：`F:\AiluEngine\TestArtifacts\ui-animation-m3-text-scale-20261104-001`。仍不抓帧，最终视觉由用户复验。

### 2026-11-04 — M3-0：关闭矩阵与实施边界

- Baseline：`master / 37f65a47`，源码/构建 cache 指向当前 OneDrive checkout。原 main_widget.json、dock_layout.json、RenderView.cpp 与 Widget.cpp Profile 注释修改保留。
- 外部非右键释放：UILayer 按 Popup Group 外点关闭或顶层 Hide；默认同步，opt-in 延迟最终化。ESC 保留 Menu/Graph 等调用者的既有处理，不新增全局 ESC 行为。
- 菜单项、Dropdown 选项、代码 Hide：默认路径不启用 transition，同步出栈/注销/回调（物理 root 销毁仍在下一次 Manager Update）。仅显式 exit 配置将回调延后。
- 子菜单：现有 Menu 默认同步保留；Group 请求按当前 ID 快照从顶到底处理，回调重开不卷入同一次请求。Closing 保留栈位置；顶层重复 Hide 幂等，不穿透关闭下层。
- Modal：忽略动画配置，保留同步关闭、遮罩与输入阻断。普通 Popup root Canvas 持有 offset/opacity 通道，不修改 Widget 绝对位置或布局尺寸。
- Window close、浮动 native host 回收、Manager shutdown：同步 ClosePopups，取消动画、清 root，不等未来帧，关闭过程拒绝 callback 重开；shutdown 在 Renderer 释放前执行关闭回调。
- Closing：立即清 capture/focus/hover/path 与元素 pressed/hovered/focused，保留注册/绘制/z-order；输入 guard 仅作用 Popup，保留 Designer 手动转发。
- Evidence root：`F:\AiluEngine\TestArtifacts\ui-animation-m3-20261104-001`。已有 M2 binary runtime 基线 PASS；新代码尚待最终 Debug 与 runtime 验证。未抓帧。
- 验收约束：M3 明确要求 Release/等价专项验收；复核用户本轮“严格执行当前 Milestone”的授权，将此作为日常默认 Debug 之外的专项构建（仍不使用被禁止的 build-develop），待 Debug runtime 完成后执行既有 build-release。M1/M2 基线均已含动画模块，不能冒充动画模块加入前基线。

### 2026-11-04 — M3-1～M3-3：实现与 Debug 自动化

- Changed：runtime opt-in `UIPopupTransition`；Opening/Open/Closing + 单调 ID、Weak content、两通道；保留 Closing 栈顶身份，Group 快照/就绪顺序；窗口/shutdown 强制关闭与同步 root drain，禁止 teardown callback reopen。
- Safety：FocusLost 清理前强引用树快照，Widget Destory 保活，pending queues 本地 swap；默认即时/Modal 清 focused flag 但不增加旧版没有的 FocusLost delegate，opt-in 过渡正常通知。Designer 禁全局路由后仍可手动转发。
- Renderer：Backdrop 使用已变换 arranged rect，仅额外合成一次 root multiplier；新时钟采样/Widget wake counters；Popup 三缓存请求沿用 Geometry 回退；OpaqueTexture 根透明时回退 Geometry，恢复不透明后重建再命中。
- Demo：原生 `Menu > UI Animation Demo` 包含 Move/Scale/Rotate、Button transition、Fade 和 Popup enter .18/exit .12；新增 popup_show/popup_close/fade schema，旧 show/visual_show 保留时钟基线。
- Verified：`build-debug-08.log`、`cpu-smoke-04.log`、`runtime-smoke-04.log` exit 0。默认/半途转 exit/重复 Hide/Group 顺序与重开、真实 UILayer ESC/外点、跨 host、FocusLost 改树、delegate 析构重入、Designer 转发、取消/root replacement、实际 app.Finalize 未完成 Exit 均 PASS；三实际缓存 + opaque root fallback + 10 Popup 渲染回归 PASS。保留 M1/M2 全用例。
- Perf：12 warmup/60 samples，1000 Buttons、100 transform/color/opacity；Layout=0，transform 唤醒一个 Widget，paint-only 不唤醒 update；完成后 Update/Paint/Tick=0、cache hit=1/miss=0。runtime03/04 raw 数据见报告，不从整帧 wall 波动宣称固定收益。
- Failures retained：build02 为避免重复构建而终止；build03 Editor 因统计字段重复声明失败，修复后完整 build04～08 PASS。测试日志分别保存，不覆盖旧轮次。
- Remaining：此处为首轮记录；最终专项构建、原始基线及双主题程序化功能结果见下方 M3-4。用户 M3 实际视觉/原生输入尚未确认，不标 PASS、不归档、不创建完成提交。

### 2026-11-04 — M2-0：绘制与 Alpha 审计

- Baseline：`master` / `b45b594d`；原 `RenderView.cpp`、`dock_layout.json`、`Widget.cpp` dirty 保留；本轮只执行 M2，不读取 M3 详文。
- 单一合成点：`UIElement::Render` 用轻量 RAII scope 合成父 scope × 元素 opacity × Presentation multiplier × 当前 visual opacity；`DrawVisual` 不再次乘 visual opacity。
- 最终写入点：统一在 `UIRenderer::AppendNode` 对本次新增顶点的颜色 alpha 乘 scope 一次；保持 RGB、材质、混合、scissor 与 draw 顺序。

| Draw 类型 | 颜色来源 | 顶点/混合路径 | scope Alpha 应用 |
| --- | --- | --- | --- |
| Quad / Border / Brush / WindowQuad / Shadow | brush tint / border color | AppendQuadToBlock → AppendNode；straight alpha | AppendNode 新增顶点 |
| Text / TextLayout / WindowText | Text `_color` / 调用颜色 | TextRenderer → AppendNode；straight alpha | AppendNode 新增顶点 |
| Image / Icon | ImageDrawOptions tint / icon content | DrawImage → AppendNode | AppendNode 新增顶点 |
| Line / Box / Bezier | 调用颜色 | DrawLine → AppendNode | AppendNode 新增顶点 |
| Geometry cache / Window preview | 已合成的源顶点 | 直接复制已有顶点 | 不重乘 |
| Texture cache composite | 已 premultiply 的缓存 RT | 原 One / OneMinusSrc 混合、白色 quad | 不重乘 |

- Button 使用当前 visual 并赋给子 Text；Text/Image/Icon/Border 走上述公共入口；Canvas 不独立绘制，ScrollView 裁切保持原语义；Popup 只作为独立 Widget root，不修改关闭生命周期。
- 决策 D14（M2）：上述一次性 Alpha 合成，不做 Group Opacity；brush 非 tint 身份/UV/slice 不插值，不兼容时立即切换；transition 默认关闭，只给专项 demo 显式开启。
- Evidence root：`F:\AiluEngine\TestArtifacts\ui-animation-m2-20261104-001`；已备份原 dirty patch 和 Dock 文件。M2-0 源码审计完成；编译/测试/视觉尚未执行。

## Progress

| 阶段 | 状态 | 已完成内容 | 证据 |
| --- | --- | --- | --- |
| M1 | PASS | Tween core、Presentation、唯一 Tick、生命周期、原生演示和全部本阶段门槛 | [m1-validation.md](m1-validation.md) |
| M2 | PASS / USER_ACCEPTED | 样式过渡、元素 Alpha、事件回归和窗口位置修复；自动化通过，用户确认“M2测试通过” | [m2-validation.md](m2-validation.md) |
| M3 | IMPLEMENTED / VALIDATING | Popup 进退场、关闭幂等/强制清理、输入/重入、缓存回退与性能；尚未总体验收 | [m3-validation.md](m3-validation.md) |

### 2026-11-04 — M2 用户验收通过与收尾

- 用户原话：“M2测试通过”。据此关闭剩余用户验收门槛，结合已有 Debug、CPU/runtime、双主题图像/像素、性能与窗口坐标回读，M2 标记 PASS / USER_ACCEPTED。原工具授权超时与修复前失败保留为历史记录。
- 本轮只更新验收记录、检查 diff 并创建 M2 独立提交；没有代码变动，不重复构建/抓帧。用户未提供分项操作日志，用户验收证据为本次明确的整体通过确认。
- 按此前 M1 提交边界，只提交本阶段实现/测试/架构与 M2 验证报告；原有 RenderView.cpp、Widget.cpp、用户 Dock/main_widget 布局及用户提供的未跟踪计划基线保持原样，不自动纳入提交。
- Current Milestone 转为 M3 待执行；本轮不读取/实施 M3，不归档整个计划。

### 2026-11-04 — M2-4：显式开启时恢复浮动窗口位置

- 用户建议开启时修正位置，按此实现 `DockManager::AddDock` / `ActivateDock` 共用位置恢复。只处理浮动根节点；主窗使用 MainDockArea，其他 host 使用本地窗口范围；保留大小与有效位置，尺寸超出区域时该轴靠起点。停靠子节点、FullSize 根节点和实时拖拽不参与。
- Build：`cmake --build --preset build-debug` PASS，`dock-open-recovery-01/build-debug.log`。
- 无抓帧坐标回读 PASS：真实 `editor.activate_panel` 将偏好窗口从 `(1540,842,1039,620)` 恢复为 `(382,147,1039,620)`；二次激活不移动，激活 WorldOutline 不改变停靠几何。首轮因新运行目录缺缓存导致等待会话超时，复用已有缓存后重试通过；未添加测试专用生产接口。
- Evidence：`F:\AiluEngine\TestArtifacts\ui-animation-m2-20261104-001\dock-open-recovery-01`，`readback-02/result.json`。测试后 Dock/main_widget 与运行前字节一致，无抓帧。新启动器 `RunDockRecoveryEditor.cmd` 包含本次构建。
- 用户确认移出释放通过；窗口实际显示继续由用户确认。M2 其余原生验收未完成，不推进 M3。

### 2026-11-04 — M2-4：移出释放用户 PASS / 偏好窗口位置恢复

- 用户确认“按住 → 移出 → 松开”通过，该项原生复验关闭；不据此认定全部 M2 通过。
- 用户报告偏好窗口无法打开。源码与当前布局核对：窗口已存在，保存位置 `(232,842)`，主窗为 `1421×791`；ActivateDock 只激活已有窗口，不移动位置。
- 仅将 `Editor/dock_layout.json` 中偏好窗口节点及 `_window_placements` 的 y 从842改为100，x=232、大小与其他布局保留；JSON 结构差异检查只有这两项。无代码修改，无需重新构建。
- 原布局及本轮测试自动保存副本保存在 `preferences-window-recovery-01`。用户要求不抓帧、自行确认后，不再发起抓帧或审图；已收尾自有测试实例，恢复测试自动保存，只保留两处坐标修复。
- Next：用户重启 Editor 后确认 `Menu → Window → Editor Preferences` 可见，继续剩余 M2 原生验收；M3 不推进。

### 2026-11-04 — M2-4：用户原生 FAIL 与移出释放修复

- User evidence：按钮 Hover → 按住变暗 → 移出 → 松开，样式未恢复。本项原生验收明确 FAIL，M2 不推进。
- Reproduced：新增 `Widget::OnEvent` 事件路径回归（不直接写状态），旧实现 `hover_after_exit=1 / hover_after_up=1 / pressed_after_up=0`，`runtime-repro.log` exit 1。
- Root cause：Widget HitTest/Enter/Exit 已清除 Hover；捕获目标仍收到边界外 MouseMove，`UIElement::OnEvent` 又无条件 `SetHovered(true)`。松开只清 Pressed，错误 Hover 留存。
- Changed：仅去掉 MouseMove 对 Hover 的推断，Hover 保持由 Widget 的命中路径 Enter/Exit 维护；MouseMove delegate、capture、Up 和 Click 分发保留。
- Tests：Light/Dark × Button/IconButton × 0ms/120ms 共 8 组事件回归，覆盖移出取消、移到另一按钮、移出再移入释放、根外释放、各 5 次重复；检查真实点击/双击计数、捕获/hover/pressed 与最终 focused 颜色。附 Slider 双向越界拖动/释放回归，保证捕获 Move 继续交付。
- Build：`build-fixed-02.log` PASS。完整 M2 runtime 结果与最终哈希见 `m2-validation.md` 修复记录。
- Preservation：新证据与运行副本在 `F:\AiluEngine\TestArtifacts\ui-animation-m2-20261104-001\pointer-release-fix-01`；用户人工验收后的 Dock/main_widget 作为本轮新基线备份保留，不恢复旧轮次配置。
- Next：使用修复目录下 `editor-runtime` 的新 DLL 复验同一鼠标序列；M2 仍未验收通过，不读取/实施 M3。

### 2026-11-04 — M2-1～M2-4：实现及独立验证，保留原生输入门槛

- Changed：Color/opacity typed Tween、Theme channel、lazy stable visual、最新目标恢复、取消释放优先权、owner/reload 清理；Button / 原生 IconButton 读取 Present，子 Text 同帧同步；可序列化 transition/base opacity/visual opacity；公共 draw 一次性 Alpha，旧主题默认零时长。
- Changed：Debug `UI Style Animation Demo`、`visual_*` automation、双主题中间值/10 PNG/固定像素 oracle；扩展现有 Smoke 而不引入测试框架；架构更新 `Doc/architecture/ui-layout.md`。
- Build：`cmake --build --preset build-debug` 最终 PASS（`build-debug-03.log`）。首轮只因测试 private API 调用失败，改用已有 RapidJSON 公共 API；未修改生产 API 来迁就测试。
- Tests：`cpu-smoke-01.log`、`runtime-smoke-02.log` PASS。M1 用例全部保留；覆盖颜色/opacity、快速状态打断、逻辑优先级、Theme revision/旧 JSON、explicit 最新目标/取消、Brush 兼容、重新挂载、Paint-only、实际顶点 Alpha/裁切/缓存。
- Discovery：既有 JSON sRGB 仅存四位小数，旧 roundtrip 测试误把序列化量化当动画线性误差（`runtime-smoke-01.log` FAIL）。已改为独立解析存储值、标准 transfer oracle 与机器浮点误差检查；动画/图像容差未放宽。
- Images：`visual-01/result.json` 和 `image-analysis.json` PASS；已查看 Light/Dark normal/middle/hover/focused/faded 共 10 张。Alpha RGB 最大误差 Light=0、Dark=1（固定容差5）；中间色与两端均不同。不声称连续帧或原生键盘焦点证据。
- Perf：Debug 800×400、1000 Button、100 活跃颜色 transition，12 暖帧+60采样；Layout=0、Widget Update=0，active Tick mean/P95=0.0483617/0.0662 ms、paint=10.1607/12.7266 ms；完成后 cache hit=1/miss=0、paint/tick=0。完整数据与 wall 波动限制见报告。
- Preservation：原 `RenderView.cpp` / Widget Profile dirty 保留；测试 Dock 恢复前后 SHA256 匹配。自动写入干净 `main_widget.json` 的两个默认字段及末尾换行已保留副本并撤销；原计划基线仍未跟踪。本阶段未验收，不作完成提交。
- Blocker：Computer Use 已枚举可见隔离 Editor，但访问时返回 `Computer Use app approval timed out`；没有点击、鼠标快速穿越、按下移出松开的成功证据。首个图像实例与第二个 native 实例均自然退出，无遗留进程；隐藏 native 探测实例已仅结束自有 PID。
- Next：只补 M2-4 原生交互验收，之后才可判断 M2 PASS；本轮不推进 M3，不读取其详文。

### 2026-11-04 — M1-1～M1-3：核心、Presentation 与生命周期

- Changed: 新增 `UI/Animation/UIAnimation.h`、`UIAnimationSystem.h/.cpp`；Manager owner + 单一 TickFrame；Element 非序列化按需层、Update/Arrange 共用合成、owner/destroy/reload 取消；Widget 析构/根替换/注销协同。
- Build: `cmake --build --preset build-debug` 最终 PASS（`build-debug-07.log`）。首轮 Engine 新头向量 namespace 错误已修复；未绕过构建 target。
- Tests: `UIAnimationSmoke` 离线及 `--runtime` PASS；线性/四种 easing、异常数值、40% Replace、generation、回调重入/捕获析构、父/子/Widget 删除、序列化重载、非平移父子矩阵、HitTest、ScrollView clip 数值全部覆盖。
- Discoveries: 仅平移测试漏掉旧矩阵乘序错误；新增独立三角函数 oracle 后修正 row-vector `local * parent_world`。首跑 CPU 夹具需 TimeMgr，已补生命周期，原用例与 Profiler 保留。
- Evidence: `cpu-smoke-03.log`、`runtime-smoke-03.log`；详细命令/结果见 `m1-validation.md`。
- Commit: 见本文件 Outcomes 的 M1 独立提交记录。

### 2026-11-04 — M1-4：演示、真实绘制与性能验收

- Changed: Debug `UI Animation Demo` 菜单、程序化同路径入口、双主题 capture driver、固定阈值像素 oracle；修正圆角/边框局部 UV anchor，保持 Shader/顶点格式。
- Tests: `visual-01` 与 `visual-02` 实际图像 FAIL，均保留；修复后 `visual-03/result.json`、`visual-03/image-analysis.json` PASS，已查看 4 PNG。旧三角形失败控制面积比仍约 0.43，最终 Light/Dark 为 0.9640 / 0.9883，阈值未放宽。
- Perf: Debug 800×400、12 暖帧 + 60 采样，1000 真按钮/100 Tween；三组 Layout=0，活跃更新=1/帧，完成后更新/paint=0、cache hit=1/miss=0。最终 active Tick mean/P95=0.062825/0.0834 ms，paint=9.60921/15.2375 ms；完整 wall/CPU 微基准见报告，不声称固定 FPS 改善。
- Preservation: 全部测试产物在 F 盘任务目录；运行副本 SHA256 匹配构建。测试 Editor 自然退出；主题恢复；Dock 保存先备份后哈希恢复到运行前用户 dirty 内容。原 `RenderView.cpp`、Widget Profile 注释、计划目录跟踪状态保留。
- Blockers: M1 无剩余阻塞；人工鼠标输入、独立逻辑线程编译、连续帧视觉与既有 pivot/奇异缩放边界不在本次已验证范围。
- Next Step: 下次执行 M2；本次停止。

### 2026-11-04 — M3-4 专项收尾

- 构建：Release01 完整 Engine/Editor/smoke 编译链接通过。最后审计补 `ClearLayoutTree` / `CloseFloatWindow` 在释放 owner 控件前同步 ClosePopups，避免既有 Dropdown `[this]` 关闭回调晚于 owner；最终 `build-debug-09.log` + `build-release-02.log` 均 exit 0。
- 最终回归：同一最终 Debug09 binary 的 `cpu-smoke-05.log`、`runtime-smoke-05.log` 均 exit 0，来源见 `runtime-binaries-05.json` / `final-test-results.json`。默认 FocusLost 兼容、关闭/重入/输入、三缓存和真实 shutdown 全用例保留通过。
- 原始基线：M1 前 `da907319` 的 detached worktree 位于 F 盘 `original-ui-source`，精确提取历史 submodules、离线 FreeType；原 Engine/Inc/Src/generated 与该 commit Git diff 为0。`original-ui-compile-options.json` 核对 profiler/Tracy/PIX/assert/D3D debug/Lua/ImGui 等与当前 Debug 相同。原始 Engine + 专属 idle harness 构建、`original-ui-runtime-01.log` 均 exit 0；没有将历史 Editor 全构建或 M2 binary 冒充原始基线。
- 无编译或测试 Editor 负载时顺序测量：同 800×400 / 1000 Buttons / 12 warmup + 60 samples，原始 idle wall mean/P95=119.290/188.606ms，当前05=103.732/121.644ms；两者 Layout/Update/Paint=0，cache hit/miss=1/0。未观察到 idle 退化，wall 含等待/提交且有波动，不宣称固定收益。其余100 Transform/Color/Opacity、三缓存、10 Popup 数值见报告。
- 无抓帧 Demo：`Test/UIAnimationM3Validation.mjs` 仅允许 theme/chrome/demo RPC，有 PID/session 校验及恢复。functional01～03 的启动/pipe timeout 失败日志全部保留。等待首次 Present 且无构建负载后 functional04 Light/Dark 全部 PASS：popup/fade/reverse、稳定 invalidation、Geometry、重复关闭、Button presented colors；driver exit 0，WM_CLOSE 后自有 Editor 正常退出。补充的自定义主题路径恢复通过 node --check；本次实际恢复标准 Light 配置，未另测自定义路径组合。
- Preservation：main_widget.json、dock_layout.json、RenderView.cpp 原哈希一致；保留 Widget.cpp 原 Profile 注释 hunk。测试产物全部位于 F 盘专属目录，未抓帧。
- 本轮不做图像/连续帧分析。程序化数值/Editor RPC 不替代实际视觉/原生输入；当前仅该人工验收门槛待用户确认，保持 M3 PENDING，不创建完成提交或归档。

## Decision Log

| ID | 决策 | 依据 / 日期 | 状态 |
| --- | --- | --- | --- |
| D01 | 不将 UI 动画绑定到通用 AnimationController；采用专用 Tween Core | 减少与骨骼/关键帧系统耦合；2026-11-04 | 已确定 |
| D02 | Transform 动画使用相对 Presentation（Offset / Multiplier） | 保留布局与基础变换；2026-11-04 | 已确定 |
| D03 | 同通道同属性 Replace；从当前可见值继续；显式动画优先 | 避免抢值与闪跳；2026-11-04 | 已确定 |
| D04 | 不做 Layout Tween / Group Opacity / 通用反射式属性绑定 | 控制第一版范围；2026-11-04 | 已确定 |
| D05 | Theme Transition 默认 opt-in；不静默修改旧交互外观 | 兼容存量 UI；2026-11-04 | 已确定 |
| D06 | Callback 在遍历完动画列表后发送；销毁取消不触发完成回调 | 避免重入和 UAF；2026-11-04 | 已确定 |
| D07 | Popup 默认保持立即关闭；可选动画逐步集成 | 不破坏已有调用；2026-11-04 | 已确定 |
| D08 | 唯一求值点为 `UIRenderer::Prepare()` 取 dt 后、采集 Widget 列表与 NeedsUpdate 前；`Animations().TickFrame(Application::Get().GetFrameCount(), TimeMgr::s_delta_time)` 先记录帧号再 Tick | 默认事件在窗口 OnUpdate 分发；独立逻辑模式在 UpdateInputAndEvents 排空事件后进入 Prepare；Prepare 发生在异步 command recording 前。使用应用帧号而非循环 GPU slot；2026-11-04 / M1 | 已验证 |
| D09 | 完成 Hold Endpoint、取消/离树 Hold Current；同 Widget reparent 保留，跨 Widget reparent/detach/unregister 取消；隐藏/禁用仍推进，未挂 Widget 的 To 拒绝 | 保留现有交互/布局语义并避免孤儿实例；2026-11-04 / M1 | 已验证 |
| D10 | slot + 64-bit generation，generation 耗尽后退休槽；完成回调在 Tick 求值遍历后发送，显式 Complete/零时长先排队，回调创建的动画下一 Tick 推进；销毁/离树也抑制尚未发送的完成事件 | 扩容/复用与回调删除其他完成目标安全；2026-11-04 / M1 | 已验证 |
| D11 | 行向量世界矩阵为 local * parent；保留既有 self-slot pivot，demo 使用定位 Canvas 和局部零 Slot | 非平移独立 oracle + HitTest + 实际图片；2026-11-04 / M1 | 已验证 |
| D12 | 四边形逐顶点 rect.xy 编局部 UV 重建 anchor、zw 为边长，不新增 Shader 或顶点属性 | 固定阈值失败/成功像素控制、默认 UI/图像/Preview 消费者审计；2026-11-04 / M1 | 已验证 |
| D13 | M1 提交只含本阶段代码/测试/架构与新验证报告；不自动提交原有 dirty 和用户提供的未跟踪计划基线 | 保留原修改及归属；2026-11-04 / M1 | 已执行：b45b594d |
| D14 | Element Render scope 合成父×base opacity×multiplier×visual opacity，AppendNode 对新顶点 alpha 乘一次；缓存回放不重乘 | 全部内置绘制入口审计及真实顶点/像素验证；2026-11-04 / M2 | 已验证 |
| D15 | 颜色首批仅 Button / 原生 IconButton；其他元素颜色 Tween 拒绝，通用 opacity 通过公共绘制路径；自定义 Button painter 必须消费 Present | 避免接受但不呈现的动画，不全面重写 Editor 特殊状态 painter；2026-11-04 / M2 | 已验证并记录边界 |
| D16 | Theme revision/state 从当前呈现 retarget；不兼容 Brush 身份立即切换；explicit 完成刷新最新目标，返程下一 Tick 推进；取消 Hold Current 并释放优先权；remount snap 最新样式 | 生命周期/中断/资源语义；2026-11-04 / M2 | 数值/运行时通过 |
| D17 | 保留原生鼠标验收门槛，不用程序化 setter 或 PNG transport 替代 | 工具应用授权超时后由用户自行验收；2026-11-04 / M2 | 用户确认“M2测试通过”，已解除 |

| D18 | Closing 留栈/可绘制但禁输入；Hide 顶层幂等；Group 快照稳定 ID、同帧就绪顶层先回调 | 防穿透关闭父菜单、回调重开与 slot 顺序；2026-11-04 / M3 | Debug/runtime 验证 |
| D19 | Modal/旧调用即时；仅 opt-in exit 延迟 on_close；默认不新增 FocusLost delegate；强制关闭拒绝重开并同步 drain | 默认兼容与 shutdown/host lifetime；2026-11-04 / M3 | Debug/runtime 验证 |
| D20 | OpaqueTexture 保持不透明 surface 的 owner 契约，根透明时 Geometry 回退，恢复后重建 | opaque composite 强制 alpha1；2026-11-04 / M3 | 实际缓存/源顶点验证；视觉待用户 |
| D21 | 用户本轮严格执行 M3 的专项 Release 验收覆盖日常默认 Debug 范围；不用 build-develop | 明确阶段要求优先于默认方式；2026-11-04 / M3 | Debug09 / Release02 PASS |

### 2026-11-04 — M1-0：源码时序与生命周期审计

- Changed: 审计 `Application.cpp`、`RenderPipeline.cpp`、`UIRenderer.cpp`、`UIFramework.cpp`、`UIElement.cpp`、`Widget.cpp`；未读取 M2/M3 详文。
- Baseline: checkout `C:\Users\liusongchen_e\OneDrive\AiluEngine`，`master` / `da907319`。已有 dirty：`Editor/Src/Widgets/RenderView.cpp`、`Editor/dock_layout.json`、`Engine/Src/UI/Widget.cpp`，以及本未跟踪计划目录；保留。
- Timing: 窗口事件/逻辑事件排空 → Manager deferred cleanup / Layer Update → RenderPipeline 同步 Prepare → 动画 TickFrame → NeedsUpdate → Widget PreUpdate/Update → Paint → 异步录制。动画与 Widget Update 同一调用线程，不新增线程。
- Clock: 使用既有 UI `TimeMgr::s_delta_time`；全局固定 dt override 与 UI 时钟已有差异，本阶段不改全局时钟。`SEPARATE_LOGIC_THREAD` 当前未启用，仅完成源码审计，未声称该配置编译通过。
- Lifetime: 单靠元素析构不足以覆盖保留外部 Ref 的 detach、Widget Destory 和 unregister；均需显式取消，且完成队列仍须可撤销。
- Build / Tests / Perf: 本审计子步未执行；后续执行 Debug 构建与 M1 专属验证。
- Evidence root: `F:\AiluEngine\TestArtifacts\ui-animation-m1-20261104-001`。
- Next Step: 完成最小核心与 Presentation 后运行逻辑/生命周期/Transform/Dirty 测试，再运行 `cmake --build --preset build-debug`。
- Commit: 未提交。

## Surprises & Discoveries

- 2026-11-04 M1 实测：首轮双主题 automation 数值/生命周期与 PNG transport PASS，但实际查看 PNG 发现 Scale 偏移、Rotate 移出 Popup；该轮**视觉 FAIL**，不能用 driver PASS 代替验收。`TransformCoord` 使用行向量，旧 `CalculateWorldMatrix` 却按 `parent_world * local` 组合，使父级位移也被子级 scale/rotate 变换。当前修正为 `local * parent_world`，补非平移层级 oracle 后重新验收。保持既有 self slot/pivot 语义，不改数学库。
- Demo 使用定位 Canvas 包裹局部原点为零的目标，默认 Border 的不透明主题 surface；M1 不依赖 Popup backdrop blur 的视觉行为。首次截图 Light 的 backdrop 对比度不足，保留失败证据不覆盖。
- 第二轮 `visual-02` 的位置/主题/driver PASS，但实际 Rotate 圆角背景仍被切成三角形；像素 oracle 读得 Light/Dark 面积比 0.4303/0.4297，**视觉 FAIL**。原因是旧 UI 顶点路径把屏幕轴对齐 rect 用来重建 SDF 局部 UV。现将 AppendQuad/DrawImage 共用的逐顶点 `rect.xy` 编为局部 UV 重建 anchor、`zw` 编为变换后边长，保留原 Shader、顶点格式、缓存和 Preview 路径；用同一固定阈值 0.85～1.15 复验后才可接受。
- CPU 首跑夹具因既有 Arrange Profiler 要求 TimeMgr 而断言；已补离线 TimeMgr 生命周期并通过 CPU 测试，不删除 Profiler 或缩减用例。首跑产生的默认日志已备份，确认任务开始时该文件干净后恢复原内容；后续全部从 F 盘隔离 cwd 运行。
- 取消回调的捕获对象析构也可重入：Release 必须先失效槽；Replace 必须先登记新实例再释放旧捕获，以允许销毁钩子取消创建中的动画；UnRegisterWidget 需局部 Ref 保活覆盖递归注销。均已补回归。

- 上传包显示 `UIManager::Update()` 发生在 `Application::UpdateInputAndEvents()` 内，`UIRenderer::Prepare()` 则决定哪些 Widget 真正执行 `Update()`；需确认多线程模式与事件/渲染帧关系。
- `UIControlVisual` 当前未有 opacity 字段，`UIControlVisualOverride::ApplyTo` 不处理已有 opacity override。
- `UIElement::InvalidateTransform()` 会递归标记子控件并使 Widget 绘制缓存失效；动画性能必须真实测量。
- `UIManager::HidePopup()` 目前立即移除；支持退场必须维护明确的 Closing 状态或独立安全延迟销毁机制。
- 2026-10-30 上传包与后续实际分支可能不同；需要执行前重新检查。

## Validation

- [x] M1：编译/数值/生命周期/Transform/无 Layout Dirty 全部通过。
- [x] M2 总体验收：2026-11-04 用户明确确认“M2测试通过”；已有自动化及构建证据保留。
- [x] M2：Theme 兼容/状态中断/子文本/Alpha 渲染、真实图像与 100 颜色性能通过。
- [ ] M3：Popup 关闭路径/弹窗栈/OnDemand/基准对比全部通过。
- [x] M1/M3 性能数据已记录（环境、样本数、平均值与 P95）；M3 已取得 da907319 模块前原始 UI 基线，独立 source/compile-options/hash 证据保留。
- [x] M1 无新增反射字段；M2 新增 transition / opacity 字段通过正常 codegen 与旧 JSON 兼容/保存重载验证。

### 运行与测试证据

- Build：`build-debug-07.log` PASS。
- Tests：`cpu-smoke-03.log`、`runtime-smoke-03.log` PASS。
- Screenshots：`visual-03` 两主题 forward/neutral 共 4 PNG；程序化、实际图像与像素 oracle 均 PASS。
- Benchmarks：`runtime-smoke-03.log`；汇总见 `m1-validation.md`。
- 根目录：`F:\AiluEngine\TestArtifacts\ui-animation-m1-20261104-001`；来源与恢复哈希见 `evidence-manifest.json`。

## Blockers

- M1 无剩余阻塞。当前证据是保留原 dirty 的工作树构建，不是独立 clean-checkout 构建或人工鼠标输入验收。
- M2 无剩余验收阻塞：用户已明确确认“M2测试通过”；此前工具授权超时不再作为当前阻塞。M3 已实施并完成默认兼容、Release、原始 idle 及程序化演示；用户实际视觉/原生输入尚未确认。

## Next Step

等待用户 M3 视觉/原生输入确认：从 `F:\AiluEngine\TestArtifacts\ui-animation-m3-text-scale-20261104-001\RunPopupAnimationDemo.cmd` 启动，进入 `Menu > UI Animation Demo`，先复验缩放文字，再核对 Light/Dark 的首显、进退场、Fade、快速重复关闭，以及菜单/Modal/浮动窗口操作。只读取 `README.md` + 本文件 + `m3-popup-optimization.md` 并参考 `m3-validation.md`；确认前不得标记 PASS/Complete、创建完成提交或归档，不追加第四阶段。不抓帧。

## Known Follow-ups

- LayoutTransition、Group Opacity、Sequence/Parallel、可视化编辑与高级动画混合（当前任务不做）。

## Outcomes

- M1：**PASS**，必要 API、Presentation、生命周期、时序、原生演示与全部阶段门槛已落地。
- M1 独立提交：`b45b594d` — `UI: complete M1 transform animation core and presentation`（21 个 M1 文件，原有三处 dirty 与用户计划基线未纳入）。
- M2：**PASS / USER_ACCEPTED**；实现、独立自动化和构建通过，用户于2026-11-04确认“M2测试通过”。独立提交：`37f65a47` — `UI: complete M2 style transitions and element opacity`（26 个 M2 文件；原有修改、用户布局与用户提供的计划基线未纳入），详见 `m2-validation.md`。
- 本计划验收通过为 2/3 Milestones；当前 M3 已实施并进入验收；未全部通过前保持 active，不创建完成提交。

## Resume Protocol

1. 确认当前里程碑并阅读 `README.md` + 对应 `mX`。
2. `git status` / 最近提交与本文件比对；不得覆盖用户其他未提交修改。
3. 优先执行 `Next Step`；完成后写日志，更新 Validation 与 Blockers。
4. 只有当前所有 Acceptance Criteria PASS，才把下一个 Milestone 设为 Current，并开始读取其细节。
