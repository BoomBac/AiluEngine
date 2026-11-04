# M2 validation — 2026-11-04

**M2 PASS / USER_ACCEPTED：2026-11-04 用户明确确认“M2测试通过”。结合已有自动化与构建证据，M2 验收关闭；本轮只收尾 M2，M3 待下一轮执行。**

## Source and scope

- Checkout：`C:\Users\liusongchen_e\OneDrive\AiluEngine`，`master`，基线 `b45b594d`；`CMAKE_HOME_DIRECTORY` 已核对指向此 checkout。
- 机器：Intel Core i7-8700 @3.20 GHz，6C/12T；GTX 1050，驱动 `31.0.15.5161`；Debug、D3D12 debug layer。`evidence-manifest.json` 记录实际构建/运行 EXE、DLL、Smoke、源码及全部 PNG 哈希；构建与运行副本 SHA256 一致。
- 保留原 `RenderView.cpp`、`dock_layout.json`、`Widget.cpp` dirty；构建不是 clean-checkout 证明。
- 证据根目录：`F:\AiluEngine\TestArtifacts\ui-animation-m2-20261104-001`。全部项目、运行副本、日志与 PNG 在该目录；旧 M1 证据保持原位。
- 本阶段仅 Button / 原生 IconButton 接入颜色和状态过渡。其他元素支持通用 opacity，非 Button 颜色 Tween 请求拒绝。自定义 Button painter 需要读取 `GetPresentedVisual()`；不全面改写 Editor toolbar 的特殊状态映射。
- 旧主题默认零时长/零 mask；测试 demo 使用本地 override 显式开启，不修改已有主题资产。

## Implementation

- `UITransitionStyle` 和 `UIControlVisual::_opacity` 通过正常 reflection codegen/序列化；基础元素 opacity 默认 1，Presentation multiplier 与呈现视觉不序列化。
- 颜色按 runtime linear RGBA 插值；Theme/local override 只存目标，稳定呈现数据按需分配。事件状态立即生效，颜色/opacity 只使 Paint Dirty。
- Theme revision 与状态变化从当前值 retarget。显式动画优先；完成后刷新并回到最新目标，Tick 中新建的返程过渡下一 Tick 才推进。取消保留当前值并释放优先权，重新挂载取消并对齐最新 resolved 样式。
- Brush 的 type/resource/UV/slice 身份不插值；兼容时只插值 tint，不兼容时立即离散切换。边框尺寸/圆角不 Tween。
- Render scope 合成父级 × 元素 opacity × multiplier × visual opacity；`AppendNode` 只对新增顶点 alpha 应用一次。RGB、blend、scissor 和 draw 顺序不变；缓存复制已合成顶点，缓存 RT 保留原 premultiplied composition。这不是 Group Opacity。
- Debug 菜单 `UI Style Animation Demo` 与 `editor.ui_animation_demo` 的 `visual_*` 操作共用真实控件；普通、嵌套 Canvas、原生图文 IconButton、禁用以及父子 opacity 演示。

## Acceptance evidence

| 层级 | 当前结果 | 证据 |
| --- | --- | --- |
| 源码审计 | PASS | `progress.md` M2-0 表；独立复核 Alpha、生命周期与通道竞争 |
| Driver 静态语法 | PASS | Node syntax + Python AST；未以此替代运行 |
| Engine + Editor Debug | PASS | `build-debug-03.log`，exit 0；正常生成字段与 Serializer |
| CPU / runtime smoke | PASS | `cpu-smoke-01.log`、`runtime-smoke-02.log`，exit 0；保留 M1 全覆盖 |
| 状态 / 中断 / Revision / 显式优先 | PASS | 正常、Hovered、Pressed、Focused、Disabled 优先级，RGBA 中途接管；显式完成返回最新目标，取消不残留占用；detach/remount |
| 旧 Theme 与序列化 | PASS | Light/Dark 新字段 roundtrip，递归删除 `_transition`/`_opacity` 的旧 JSON；base opacity 保存，runtime multiplier 不保存 |
| Alpha / 裁切 / 缓存 | PASS | 实际绘制顶点：父 .5 × 子 .5=.25；Quad/Border/Line/Image/Text、Button Text/Icon、scissor、重复 repaint / cache replay |
| 双主题中间帧与 Alpha PNG | PASS | `visual-01/result.json`、`visual-01/image-analysis.json`；两主题 normal/middle/hover/focused/faded，共 10 PNG |
| 原生输入 | PASS / USER_ACCEPTED | 用户先确认移出释放通过，再于2026-11-04明确确认“M2测试通过”；本项采用用户人工验收确认 |
| 100 活跃颜色 Transition 性能 | PASS | `runtime-smoke-02.log`；1000 真按钮，12 暖帧 + 60 采样；见下表 |

## Latest user verification

- 2026-11-04 用户明确确认“M2测试通过”。整体用户验收门槛关闭，M2 标记 PASS / USER_ACCEPTED；不将此前工具授权超时当作当前阻塞，不补造分项鼠标日志。以下保留修复过程中的历史记录。
- 用户确认“按住 → 移出 → 松开”通过。
- 偏好窗口打不开的直接原因是保存位置 y=842 超出791高的客户端；已仅将该节点和对应 placement 的 y 改为100，其他布局不改。备份与两项 JSON 差异记录在 `preferences-window-recovery-01/recovery-result.json`；无需构建。
- 用户明确要求不抓帧，改完自行确认。停止后续抓帧/审图，测试实例已退出，测试自动保存已恢复；可见性由用户重启后确认。

## Floating panel recovery on explicit open

- 用户建议开启时修正位置。`DockManager::AddDock` 与 `ActivateDock` 恢复浮动根节点位置，保留大小和有效位置；不修改停靠子节点、FullSize 根节点及实时拖拽。主窗使用 MainDockArea，辅助 host 使用本地窗口范围，过大面板对应轴靠起点。
- Debug 构建 PASS：`dock-open-recovery-01/build-debug.log`。仅真实 `editor.activate_panel` + `editor.chrome` 回读，无抓帧：`(1540,842,1039,620)` → `(382,147,1039,620)`；重复激活保持位置，激活 WorldOutline 保持停靠几何。`readback-02/result.json` PASS；首轮等待会话超时，复用已有缓存后重试通过。
- 证据/新运行副本：`F:\AiluEngine\TestArtifacts\ui-animation-m2-20261104-001\dock-open-recovery-01`，启动 `RunDockRecoveryEditor.cmd`。测试后恢复 Dock/main_widget 原始字节，包括此前 y=100 修复和用户 dirty。用户自行确认实际显示，不作视觉验收声明。

## Pointer release correction after user acceptance

- 用户报告：Hover → 按住 → 移出 → 松开后样式未恢复。新增测试通过 `Widget::OnEvent` 执行真实 HitTest/Enter/Exit/capture/Up/Click 路由，而非直接 SetHovered/SetPressed。
- 原因：`UIElement::OnEvent(kMouseMove)` 无条件恢复 Hovered；捕获的边界外 Move 在 MouseExit 之后又把 Hovered 设 true。修复前原始记录为 `hover_after_exit=1, hover_after_up=1, pressed_after_up=0`；与用户现象吻合。
- 修复：移除上述 MouseMove 状态写入，让 Hover 由 Widget Enter/Exit 维护；保留捕获目标的 MouseMove delegate，未改命中、事件优先级、capture 和点击生成语义。
- 8 组回归：Light/Dark × Button/IconButton × 0ms/120ms。移出释放、另一按钮上释放、移出再移回点击、根外释放、重复打断，验证真实 click/double-click 次数；focused 状态允许保留，但不能残留 Hovered/Pressed。Slider 越界拖动到两端和外部释放也通过。
- 证据目录：`F:\AiluEngine\TestArtifacts\ui-animation-m2-20261104-001\pointer-release-fix-01`。`runtime-repro.log` 为旧实现 FAIL；`build-fixed-02.log` 为修复 Debug PASS；`runtime-fixed.log` exit 0，含 8 组事件路由、全部原有 M1/M2 数值/生命周期、Alpha/缓存和性能检查。首轮测试编译遗漏 Input/EKey 头已补齐，失败日志未覆盖。
- 新 DLL SHA256=`BE30F136A733424E7285C1C5C67A12E62FB53AD61AAA77D488A2FD190DE9ABD3`；完整来源及用户新 dirty 基线保留核对见修复目录 `evidence-manifest.json`。
- 新的可复验 Editor 位于修复目录 `editor-runtime`，项目参数为 `..\project\animation.ailuproject`；前一轮运行副本保持原样。用户人工验收后产生的 Dock/main_widget 修改是本轮新基线，已备份并保留。
- 最终状态：事件路由自动化通过，用户随后确认移出释放通过，再明确确认“M2测试通过”；M2 PASS，本轮未实施 M3。

## Performance

Debug 800×400，D3D12 debug layer，固定 UI dt=1/60；1000 个真 Button、100 个背景色 Theme transition。无 Editor 并发；每组 12 暖帧、60 采样。数值为 mean / P95。

| 指标 | 静态 1000 | 100 活跃颜色 Transition | 完成后静态 1000 |
| --- | --- | --- | --- |
| Layout count | 0 / 0 | 0 / 0 | 0 / 0 |
| Widget Update count | 0 / 0 | 0 / 0 | 0 / 0 |
| cache hit / miss | 每帧 1 / 0 | 每帧 0 / 1 | 每帧 1 / 0 |
| paint build ms | 0 / 0 | 10.1607 / 12.7266 | 0 / 0 |
| Animation Tick ms | 0 / 0 | 0.0483617 / 0.0662 | 0 / 0 |
| RenderUI wall ms | 104.470 / 116.710 | 112.232 / 132.281 | 95.3839 / 109.789 |

活跃颜色只触发 Paint，不要求 Widget Update；完成后无持续 dirty。保留整个 1000 按钮 Widget 重画成本；wall 含 GPU/Present 等工作且明显波动，不是受控前后 FPS 对比或固定性能改善。M1 Transform 组仍执行并通过（活跃时 Widget Update=1/帧）。

## Images and failed controls

- 已实际查看双主题 normal/middle/hover/focused/faded 图片，布局固定、图标/文字/背景同步，淡出无残留或越出面板。Focused 图只证明程序化逻辑状态与绘制，不证明原生键盘 focus-visible。
- 固定 Alpha RGB 容差 5、最小中间色差 2：Light 半透明实测/预期均 `(239,218,213)`，最大误差 **0**；Dark 实测 `(26,115,130)`，预期 `(26,114,130)`，最大误差 **1**。无阈值放宽。
- Hover 实际 RGB：Light `(214,61,20)` → middle `(211,60,19)` → `(194,55,15)`；Dark `(34,211,238)` → middle `(50,214,240)` → `(103,232,249)`。这些是独立时点截图，不声称连续帧捕获。
- `build-debug-01.log`：Engine/Editor PASS，测试 target FAIL，原因是测试误用 private `JsonArchive::FindNode`；已改用仓库现有 RapidJSON 公共 API 构造旧资产夹具，无生产 API 扩张。
- `runtime-smoke-01.log`：FAIL，旧 roundtrip 测试要求原始/恢复线性值误差 <1e-4；现有 JSON sRGB 存储限制四位小数。原值 `.920000017` 存储 `.9639`，独立解码 `.919834821`，生产恢复 `.919834971`。测试改为验证实际编码量化边界和独立解码 oracle，浮点误差阈值 8×f32 epsilon；动画 Near 容差未改。
- `native-01`：隐藏实例无法被原生工具枚举，终止本轮自有测试 PID 后保存日志。`native-02` 可枚举，但应用访问授权超时；该实例后来按帧上限自然退出。原生鼠标与点击没有验收证据。

## Preservation and reproduction

- 首个图像 Editor 与 `native-02` 均记录 normal exit/lifecycle PASS；无遗留 Editor 或 Smoke 进程。
- Debug 日志仍含既有 Material/Render teardown 诊断，本阶段未做全引擎归因；动画生命周期 smoke PASS 不等于全引擎无泄漏证明。
- Dock 恢复到运行前用户 dirty 内容，SHA256=`A859CA6DFD95B8A3D29611FD64C0063CBDB0EF329A0E95EE6C43706D4E25FC77`。保存各轮自动保存后的副本。Editor 退出自动给原本干净的 `main_widget.json` 写入两个默认 opacity 字段，已先保留证据再仅撤销这两行及新增末尾换行，Git diff 归零。
- 图像 driver 在 finally 恢复原主题 Light 及原 UITheme/EditorStyle 路径；原 `RenderView.cpp` / `Widget.cpp` dirty 未修改。
- 本阶段已通过用户验收，创建 M2 独立提交（提交号见 `progress.md`）。保留原 RenderView.cpp / Widget.cpp、用户 Dock/main_widget 修改；用户提供的未跟踪计划基线不自动纳入提交。
- 构建：`cmake --build --preset build-debug`。Smoke 从证据根 `runtime` cwd 运行 `UIAnimationSmoke.exe --runtime ..\project\animation.ailuproject .\EngineConfig.json`。
- 图像：`node Test/UIAnimationM2Validation.mjs <isolated-project-dir> <fresh-F-output-dir> <expected-pid>`；随后 `python Test/UIAnimationM2ImageValidation.py <output-dir>`。
- M2 已验收，不重复运行人工场景。本轮无代码变动，只核对既有证据、更新文档与提交；不重新构建或抓帧。下一轮按 README/progress 进入 M3。

## Validation boundaries

不声称 Group Opacity、所有控件颜色 Tween、Popup enter/exit、独立逻辑线程编译或全 Editor 设计一致性通过。自定义 shader 需消费顶点颜色 alpha；本阶段不改变其 blend 或 shader 实现。完整结果、失败轮次与恢复哈希保留，独立提交见 `progress.md`。
