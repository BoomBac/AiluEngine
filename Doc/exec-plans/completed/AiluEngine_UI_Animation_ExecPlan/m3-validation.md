# M3 — Popup & Performance 本轮验证记录

> 日期：2026-11-04。状态：**PENDING / 待用户验收**。Debug/Release 全构建、CPU/runtime、真实 shutdown、缓存回退、双主题真实 Editor 程序化验证及加入动画模块前的原 UI idle 对比通过；唯一必要未闭合项为用户 M3 视觉/原生交互确认。不得将 M3 或整个 ExecPlan 标记 PASS / Complete，不归档、不提交。

## 范围与来源

### 用户验收补修：缩放文本抖动（当前最新代码）

- 用户实际反馈缩放动画文字抖动，原有数值通过不能替代此视觉失败。根因在 `TextRenderer::AppendTextLayout`：raster 字形经过缩放后分别取整，各自跨半像素阈值时字距/位置跳变。原 Smoke 默认 MSDF，没有覆盖 Editor 的 raster 分支。
- 修复仅限制 draw-time origin snapping 到 identity 2D linear transform；缩放、反射、旋转及 shear 保持连续坐标，普通 unit-scale 平移保留静态 hinted 对齐。不改变字号、布局、UV 或 atlas，不引入每帧 rasterization。
- 最新证据：`F:\AiluEngine\TestArtifacts\ui-animation-m3-text-scale-20261104-001`。旧实现 `runtime-red-02.log` 在真实 raster 顶点连续性断言失败；修复后 `build-debug-fixed.log`、`build-release-fixed.log`、`runtime-fixed.log` 均 exit 0。完整 CPU/runtime、Popup/缓存/shutdown 用例保留通过。
- 新回归显式使用 IBM Plex Sans raster face，DPI=1/1.25/1.5/2，各60个 uniform/nonuniform 细步缩放，另测 reflection 和静态 snap；所有实际 prepared vertices 对照独立矩阵 oracle，缩放时 text layout count=0，rasterized glyph count不增加。它验证共用绘制路径，没有直接模拟父子 Tween 或执行图像验收。
- 初版夹具链接失败及未发布 atlas 的 setup 失败日志保留；补齐正常 Renderer/Manager 更新点后才取得真正旧实现失败，不混为同一证据层级。
- 新版用户启动器：`F:\AiluEngine\TestArtifacts\ui-animation-m3-text-scale-20261104-001\RunPopupAnimationDemo.cmd`，入口仍为 `Menu > UI Animation Demo`。`final-binary-hashes.json` 保存新包来源；旧包和下文 runtime05 性能证据保持原样。
- 仅待用户实际缩放动画与 M3 其他视觉/原生交互复验，仍不抓帧、不标 PASS、不提交、不归档。

### 首次交付的完整基线证据

- Checkout：`C:\Users\liusongchen_e\OneDrive\AiluEngine`；本轮在保留原有 dirty 的工作树上实施 M3。
- 前置：M1、M2 已 PASS；M2 独立提交 `37f65a47`。本轮只实施 M3，不增加第四阶段。
- 证据根：`F:\AiluEngine\TestArtifacts\ui-animation-m3-20261104-001`。
- 构建：`cmake --build --preset build-debug` 的 `build-debug-09.log` 与专项验收 `cmake --build --preset build-release` 的 `build-release-02.log` 全构建 PASS / exit 0；未使用 build-develop。
- 首次交付 `cpu-smoke-05.log`、`runtime-smoke-05.log` 均 exit 0 / `UIAnimationSmoke PASS`，退出码见 `final-test-results.json`；05覆盖默认 FocusLost 兼容、全套生命周期与性能。二进制来源见 `runtime-binaries-05.json`。
- 双主题真实 Editor 功能验证：`functional-04/result.json` 为 PASS，`functional-editor-04-lifecycle.json` 记录 driver_exit=0、normal_exit=true；`functional-editor-04-native.log` 确认 WM_CLOSE 后正常退出。此证据没有图像捕获或原生鼠标/键盘验收。
- 历史 `build-debug-04.log`、`cpu-smoke-01.log`、`runtime-smoke-01/02/03/04.log` 及对应清单保留在证据目录作为过程记录；当前测试与性能表统一取05，不将01旧 opaque 夹具或03旧二进制清单视为最终依据。
- 原始无动画模块基线：`original-ui-result.json`、`original-ui-source-manifest.json`、`original-ui-compile-options.json`，历史独立构建与 runtime 均 exit 0。
- 用户要求不抓帧、由用户自行视觉确认。本轮未采集 PNG 或执行图像/连续帧分析；运行时提交成功与数值通过不等于实际视觉验收。

CPU 经本机注册表核实为 Intel Core i7-8700 @ 3.20GHz。`machine.json` 枚举到 NVIDIA GeForce GTX 1050（驱动 `31.0.15.5161`）、Intel UHD Graphics 630 及多个虚拟显示适配器；该枚举本身不证明本轮渲染实际选择的适配器。

runtime05 清单 SHA256：`Engine_d.dll`=`C63E352B859FBF005C61F5F31D997BB989C201DCB8687327DA1965E81B178587`；`UIAnimationSmoke.exe`=`75FA468BEFFB3808B76223D8395CACD9BA72BD3C7C79F919748368FC69D4CBE2`。文件位于证据目录的 `runtime` 子目录，来自首次交付 Debug09 构建。

## 实现与公开 API

```cpp
struct UIPopupTransition
{
    f32 _enter_duration = 0.0f;
    f32 _exit_duration = 0.0f;
    f32 _enter_offset = 6.0f;
    f32 _exit_offset = 4.0f;
    EUIEase _ease = EUIEase::kOutCubic;
};
```

`ShowPopupAt` 的最后一个可选参数为 `const UIPopupTransition &transition = {}`。原调用不传参数时仍瞬时关闭；Modal 忽略 transition，保持即时生命周期。配置只在运行时生效，不新增反射/序列化字段。

- 非模态 Enter/Exit 作用于 Manager 创建的 Canvas：Y translation offset 和 opacity multiplier；不改 Widget position、size 或布局 slot。
- Enter 起始值在首个 Prepare 前写入。Opening 被 Hide 打断时从当前呈现值继续退出。
- Closing 保留注册、排序与 `GetPopupWidget()` 身份；连续 Hide 顶层 Closing 条目为 no-op，不会继续关闭下层父菜单。Closing 不参与 Group 命中，停止鼠标/键盘输入，并立即清 Capture/Focus/Hover/click 与元素状态。
- `on_close`：默认即时 Hide 在返回前调用一次；opt-in Exit 延迟到最终化调用一次。默认路径实际 root 销毁仍在下一 Manager Update，不能将同步 callback 等同于同步物理释放。
- 默认即时/Modal 关闭用 `SetFocused(false)` 清 focused 状态，不新增旧路径没有的 FocusLost delegate；仅 opt-in 过渡关闭用 `SetFocusedInternal(false)` 通知。runtime05 已通过兼容断言：默认 `legacy_focus_lost=0` 且状态清除。
- Entry 使用单调 ID 和 Handle；完成回调捕获 ID。Finalize 先移除身份再取消/注销/调用业务回调。Group 请求快照当前 ID，回调创建的新 Popup 不并入同次请求；相同退出时长按顶层先回调，不同退出时长按实际就绪收尾。
- `ClosePopups(Window *window = nullptr)` 为强制同步路径；指定 host 或全部 host，取消动画、最终化 callback、清理待销毁 root，强制期间拒绝重新 Show。应用窗口关闭、浮动 host 回收、Manager shutdown 使用此路径。
- Widget 内部生命周期钩子 `Ref<Widget> OnWidgetDestroying(Widget *widget)` 与 UnRegister 协同清理 Popup。`Widget::Destory()` 在整个调用期间持有钩子返回的 Ref，避免 callback 重入清空 Manager owner 后销毁正在执行的 Widget；这不是要求普通调用方调用的关闭 API。状态清理和 deferred destroy 使用强引用/本地快照，避免 FocusLost、委托捕获析构重入时使容器引用失效。
- Opening/Closing 的动画外部取消、root 替换、内容 detach 由下一 Manager Update 兜底最终化。坐标 API 没有 anchor owner 关联：与 Popup 内容无 ownership 关系的 anchor 销毁不自动关闭 Popup。
- `UIAnimationStats` / `UIRenderStats` 增加每 UI 帧时钟采样数及由动画使休眠 Widget 进入 update-dirty 的计数。Idle 仍有一次 O(1) clock sample，但没有活跃实例求值；paint-only 动画不计为 Widget Update 唤醒。

## 关闭矩阵

| 路径 | 状态/时机 | runtime05 自动化证据与边界 |
| --- | --- | --- |
| 旧 API Hide / 代码关闭 | Open → Closed；同步注销及 callback，下一 Update 销毁 root | legacy 同步断言通过 |
| Enter 50% 时 Hide | Opening → Closing → Closed；当前值接续、退出后 callback | 线性独立 midpoint oracle、Hide 连续三次、一次回调通过 |
| Closing 再 Hide | Closing 保留顶层身份；不关闭下层 | 子菜单 Closing、父 Popup 仍交互的断言通过 |
| 普通外部释放 | UILayer 非右键释放；非 Modal 顶层或 Group 关闭 | 默认/动画 outside-release 路径通过；不是原生鼠标证据 |
| 菜单 ESC | 控件自己的 ESC handler 调用 HideGroup | 真实 Menu delegate + Widget event 路径通过；不新增全局 ESC 规则 |
| Button / Dropdown / Graph 代码关闭 | 原业务 handler 继续调用 Hide / HideGroup | 旧调用默认即时；全部 Editor 菜单的原生人工操作未复验 |
| Group / 子菜单 | 当前 ID 顶到底快照；关闭父子、保留未请求的父级 | Group 顺序、重复请求、callback 同组重开快照通过 |
| Modal 返回 | 忽略 opt-in；即时最终化，保持 modal query | Modal handle 数为零、同步 callback/解除 query 通过；遮罩实际视觉未验收 |
| UnRegister / Widget Destory | 强制最终化，不等未来动画帧 | 直接 teardown、callback 清空 owner 和析构保活回归通过 |
| 内容 detach / root 替换 / CancelAll / CancelWidget | 下一 Update 清孤儿 Entry / Handle | Opening/Closing 的取消、root replacement、内容 detach 回归通过 |
| 父/host 窗口关闭 | ClosePopups(host) 同步收尾，拒绝 callback reopen | 选择性跨窗口关闭通过；完整原生 host 销毁操作未验收 |
| Manager shutdown | 禁止 Show、同步关闭、cancel，再释放 Renderer / Widget | 真实 Application shutdown 带未完成 Exit：callback once、Weak released、UIManager null 全通过 |

## 构建与逻辑验证

| 层级 | 当前证据 | 结论 |
| --- | --- | --- |
| Debug 编译/链接 | `cmake --build --preset build-debug`；`build-debug-09.log`，exit 0 | 全构建通过 |
| CPU smoke | `cpu-smoke-05.log`，exit 0 | 通过 |
| Runtime smoke | `runtime-smoke-05.log`，exit 0 | 全套通过，含默认 FocusLost 兼容 |
| shutdown / 更强捕获析构保活 | 真实 Application shutdown、Widget owner 清除、FocusLost 改树、委托释放重入 | 通过 |
| OpaqueTexture root fade fallback / 真正不透明 surface 夹具 | root opacity=0.5 后6帧 Geometry，Reset 后 cache Hit；真实 RT 重绘及几何 Alpha | 通过；未执行 GPU 像素读回/视觉验收 |
| Release 编译/链接 | `cmake --build --preset build-release`；`build-release-02.log`，exit 0 | 全构建通过 |
| 引入动画模块前原 UI idle | `original-ui-result.json`，build/runtime exit 0；对应最终 runtime05 | 未观察到 idle 退化；不作固定 wall 收益声明 |
| 双主题真实 Editor 程序化功能 | `functional-04/result.json`、对应 lifecycle/native 日志 | Light/Dark PASS、driver 0、WM_CLOSE 正常退出；非像素或原生输入验收 |
| 实际双主题视觉/原生输入 | 用户自行验收；未抓帧 | 待用户确认 |

CPU05 保留了 M1/M2 的 easing、finite input、zero duration、40% replacement、parallel properties、generation/growth、延迟 callback/重入、frame guard、矩阵/逆命中/ScrollView clip、opacity/paint-only/zero-alpha 等用例。

Runtime05 另保留 Light/Dark × Button/IconButton × instant/transition 的鼠标移出释放回归、旧 Theme 默认和颜色存储 roundtrip、最新样式目标恢复、实际 Quad/Border/Line/Image/Text 顶点 alpha 与裁切/缓存回放检查。Popup 生命周期、UILayer 外部释放、跨窗口选择性清理、Group 回调重开、Designer 手动转发、FocusLost 树修改和 pending 委托释放重入断言均显示 PASS。它们是程序化事件/数值与真实 Renderer 数据证据，不替代用户实际操作验收。

审计发现并修复：Widget Designer 的 `_is_receive_event=false` 仍需支持直接转发；Backdrop arranged rect 已包含动画位移不能再次加；FocusLost 可同步改树需保活快照；pending destroy 不可遍历共享队列时运行析构回调。build09 与 runtime05 覆盖上述实现及回归。

### 无抓帧真实 Editor 功能验证

`Test/UIAnimationM3Validation.mjs` 仅允许 `editor.theme`、`editor.chrome`、`editor.ui_animation_demo`，按预期 PID/session 校验目标，保存原始 RPC 与 JSON，不含 capture 方法、不重发已发送的 mutation。自有隔离 Editor PID=233428；functional04 的 Light/Dark 都完成 popup_show → fade → reverse → idle双次读回 → popup_close三次 → Popup消失/ActiveCount=0，再执行 visual_show / visual_normal / visual_hover / visual_close。实际 Button hovered state 和最终 presented colors 改变；idle invalidation_count 各主题两次读回一致（Light=1354，Dark=1375），Popup cache_status=Geometry。

该驱动通过 action、invalidation 和完成状态验证 Transform demo fade，Chrome 未暴露该 demo opacity，不声称直接读回它的 Alpha。Widget Update 休眠由 runtime smoke 验证；Editor Chrome 仅验证稳定 invalidation/cache。退出时恢复原主题，WM_CLOSE 正常关闭自有 Editor。当前脚本另保留 original_theme 的 ui_path/style_path 以恢复 custom pair，`node --check` 通过；functional04 执行时使用默认 Light pair，之后的微小 finally 路径恢复补丁不改变其动作/读回结果，未单独重跑自定义 pair。用户实际视觉/原生输入仍需另行确认。

## 首次交付性能数据（runtime05）

以下数值来自 **`runtime-smoke-05.log`**。配置：Debug、800×400、固定 UI dt=1/60、12 warmup + 每组60样本，1000 个真实 Button；Transform、Color、Opacity 各100活跃实例。原始基线与当前05在无并行构建或 Editor 负载下顺序运行。wall 含整帧等待/提交，不能与动画 Tick CPU 等同，也不能从组间波动推算固定 FPS 收益。历史01～04日志保留，未覆盖。

| 场景 | wall mean / P95 ms | Tick mean / P95 ms | Paint Build mean / P95 ms | Layout / Widget Update（每帧） | frame cache hit / miss |
| --- | --- | --- | --- | --- | --- |
| 静态1000 Button | 103.732 / 121.644 | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 0 |
| 100 Transform | 116.069 / 127.255 | 0.06887 / 0.0842 | 9.91883 / 11.0394 | 0 / 1 | 0 / 1 |
| Transform 完成后 | 104.386 / 116.456 | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 0 |
| 100 Color transition | 113.819 / 125.289 | 0.0483117 / 0.0570 | 9.94532 / 10.7596 | 0 / 0 | 0 / 1 |
| Color 完成后 | 108.478 / 144.088 | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 0 |
| 100 Opacity | 111.845 / 120.331 | 0.0418233 / 0.0508 | 9.91234 / 11.1115 | 0 / 0 | 0 / 1 |
| Opacity 完成后 | 98.8901 / 106.990 | 0 / 0 | 0 / 0 | 0 / 0 | 1 / 0 |

所有上述组每帧 animation_samples=1。活跃组每帧 evaluated=100；完成后 active/evaluated/widget_wakes=0。Transform 组每帧唤醒1个 Widget，Color/Opacity 组唤醒0个 Widget update；后两者仍每帧 Paint Build，说明 paint-only 与无重绘不是同一件事。

`cpu-smoke-05.log` 的离线600样本：empty Tick mean/P95=`0.0000731667 / 0.0001 ms`；100 active tick+invalidation=`0.0203315 / 0.0306 ms`。该测试不包含实际布局/Renderer/提交，不能替代上表。

### 缓存（60样本/阶段）

| 请求模式 | 活跃 opacity Paint mean / P95 ms | 活跃 Tick mean / P95 ms | 活跃 frame hit/miss | 活跃 texture hit/miss | 完成后 frame / texture hit |
| --- | --- | --- | --- | --- | --- |
| Geometry | 0.0509383 / 0.0679 | 0.00574833 / 0.0069 | 0 / 1 | 0 / 0 | 1 / 0 |
| OpaqueTexture（不透明 surface，子项淡出） | 0.0456683 / 0.0494 | 0.00548 / 0.0063 | 0 / 1 | 0 / 1 | 1 / 1 |
| Texture | 0.04744 / 0.0517 | 0.00595833 / 0.0074 | 0 / 1 | 0 / 1 | 1 / 1 |

三组 Layout=0、Widget Update=0；完成后 Paint/Tick=0、frame cache miss=0。OpaqueTexture 夹具已加入真正不透明 surface，检查子项 opacity 动画引发真实 RT 重绘及几何 Alpha 变化；随后将 root opacity 设0.5，连续6个真实渲染帧均断言 Geometry；Reset root opacity、12帧后断言真实 texture cache Hit。该证据覆盖缓存选择、重绘、几何数据与恢复，不是 GPU 像素读回或最终图像检查。Popup 本身沿用 Geometry fallback，不因请求 Texture/OpaqueTexture 静默显示过期缓存。

### Popup 10次开关

`popup_10_enter_and_open` 汇总300样本：wall mean/P95=`12.4134 / 16.0222 ms`，Tick=`0.00279567 / 0.0096 ms`，Paint=`0.0161197 / 0.0596 ms`。该组包含创建/打开期，Layout mean=0.133333、P95=0，不能称整个组零布局；稳定动画不改布局与创建 Popup 的初始布局要区分。

最终移除所有 Popup 后60样本：wall=`11.4836 / 12.9979 ms`，active/evaluated/Tick/Layout/Widget Update/Paint/frame cache hit/miss 均0；因为没有剩余 Popup，frame cache hit=0是预期，不能误写成“已关闭 Popup 持续命中缓存”。日志同时断言每次 callback once、Widget/animation ownership 回归起点。Color 完成后 idle wall P95=144.088ms 表明仍有整帧波动；对应 Paint/Tick 与缓存计数正常，不据此声称稳定整帧收益。

### 模块引入前原始 UI 对比

原始基线为 M1 前 `da907319a108a039eb34f70ae70bf556225b8038`。独立 detached worktree 的 Engine/Inc、Engine/Src（含 generated）相对该 commit diff=0，精确历史 submodules 与离线 FreeType；仅新增专属 idle harness 和独立构建输出配置。原始 Engine + harness 构建、运行均 exit 0，不声称历史 Editor 全构建。`original-ui-source-manifest.json`、`original-ui-compile-options.json`、`original-ui-result.json` 保存来源、哈希及匹配的 profiler/Tracy/PIX/assert/D3D debug/Lua/ImGui 开关；未修改当前 checkout 的 Ext/generated。

两边构建及测试 Editor 全退出后顺序测量，相同 Debug、800×400、1000 Buttons、Geometry/OnDemand、固定 UI dt=1/60、12暖帧/60采样。原始 `original-ui-runtime-01.log` wall mean/P95=`119.290 / 188.606 ms`；当前05=`103.732 / 121.644 ms`。两边 Layout/Widget Update/Paint Build均0，cache hit/miss均1/0；当前 evaluated/widget_wakes=0，仅一次 O(1) clock sample。未观察到持续 idle 失效或整帧退化，但单轮 wall 含等待/提交且有波动，不据此声称固定性能改善或统计显著性。

M2 对照 `baseline-m2-runtime-02.log` 静态 mean/P95=`103.223 / 113.762 ms` 保留为增量参考；它已经含动画模块，不能替代上述真正模块前基线。

## 演示与兼容边界

- 现有 Debug `UI Animation Demo` 集成 Move/Scale/Rotate、本地 Button Theme Transition、`Fade targets`（opacity 1↔0.25），原生入口开启 Popup 180ms enter / 120ms exit；原 `render_backdrop=false` 保留。实际菜单路径为 **Menu → UI Animation Demo**（`EditorLayer.cpp` 将该项直接加入 Menu entries，与 Window 子菜单同级）。
- 历史首次交付启动器：`F:\AiluEngine\TestArtifacts\ui-animation-m3-20261104-001\RunPopupAnimationDemo.cmd`（缩放文字复验使用上方新版启动器）；本轮不抓帧，用户自行检查平滑、首次显示及真实输入。
- `popup_show` / `popup_close` 覆盖 animated Popup；`fade` 切换目标透明度。旧 `show` / `visual_show` 保持无 Popup transition，避免改变 M1/M2 自动化时钟和目标几何。旧动作名称继续可用。
- 普通元素 opacity 仍为 draw-level alpha，不是 Group Opacity；Modal 动画、LayoutTransition、Timeline/Sequence、Spring 不在本轮交付范围。
- 现有生产菜单/Dropdown/Dialog 未全局自动开启动画；依赖同步 OnClose 的调用方保留旧默认。未来 opt-in 调用方必须让 callback 捕获存活到最终化。
- 旧 Theme/Widget JSON 本轮不新增动画配置字段；原存储兼容用例在05保留并通过。测试自动保存的用户布局/资源差异应按本轮 preservation 备份核对并恢复，不能作为 M3 实现一起提交。

## 文件范围与回滚

M3 实现范围：

- `Engine/Inc/UI/UIFramework.h`、`Engine/Src/UI/UIFramework.cpp`：配置/Entry状态、最终化/强制关闭、生命周期快照。
- `Engine/Src/UI/Widget.cpp`、`Engine/Src/UI/UILayer.cpp`：Popup event gate、Destory 保活、键盘路由。
- `Engine/Inc/UI/Animation/UIAnimation.h`、`Engine/Src/UI/Animation/UIAnimationSystem.cpp`、`Engine/Inc/UI/UIRenderer.h`、`Engine/Src/UI/UIRenderer.cpp`：统计、Backdrop alpha、缓存兼容回退。
- `Engine/Src/Framework/Common/Application.cpp`、`Editor/Src/Dock/DockManager.cpp`：host 关闭前同步清 Popup。
- `Editor/Src/Widgets/UIAnimationDemo.cpp`、`Test/UIAnimationSmoke.cpp`：最小演示和回归/性能。
- `Editor/Src/Automation/AutomationService.cpp`：既有 animation demo action schema 加入 `popup_show`、`popup_close`、`fade`。
- `Test/UIAnimationM3Validation.mjs`：无抓帧、双主题真实 Editor RPC 功能驱动与原主题恢复。
- `Doc/architecture/ui-layout.md`、当前 ExecPlan 的 M3 记录：当前契约、证据和进度。

快速停用动效：调用方不传 transition 或将 enter/exit duration 设0，恢复默认即时 Popup。需要源码回滚时只逐 hunk 撤销上述 M3 增量；不回滚 M1/M2，也不使用 reset/checkout 覆盖 `Widget.cpp` 原有 Profile 注释、`RenderView.cpp`、Dock/main_widget 布局、材质等用户原有或测试生成差异。尚无 M3 独立提交可引用。

## 验收状态

- [x] build-debug09 / build-release02 全构建 exit 0，CPU05/runtime05 全套 exit 0；历史二进制SHA256及日志保留。
- [x] Popup 全部程序化关闭路径、取消/root/content 生命周期、callback 幂等及重入回归通过。
- [x] 真实 Application shutdown 带未完成 Exit：callback once、Weak 释放、Manager null 通过。
- [x] 真正不透明 surface、OpaqueTexture root fade → Geometry连续6帧 → Reset恢复 cache Hit 通过；含真实 RT 重绘和几何 Alpha，未声称像素验收。
- [x] 1000静态/100 Transform/Color/Opacity/三缓存模式/10 Popup 数值与 perf 已记录，idle 无残留 dirty/evaluation。
- [x] M1/M2 原逻辑、Theme/旧 JSON/顶点 alpha/程序化鼠标状态回归保留并通过；手动 Designer 转发仍有效。
- [x] 默认即时/Modal FocusLost 兼容：状态清除且不新增 delegate，runtime05 通过。
- [x] functional04：Light/Dark 真实 Editor Popup/fade/reverse/idle/重复关闭及 Button 最终颜色程序化验证通过；driver 0，WM_CLOSE 正常退出。
- [ ] 用户 M3 实际视觉/原生交互验收（含本次缩放文字修复复验）：Popup 平滑、首次无闪现、双主题菜单/Modal/窗口操作。
- [x] da907319 真正模块前原始 Engine + idle harness 构建/运行通过，与当前05配对基准已记录；M2仅作补充。

本轮实现和自动化结果已取得可复查证据；仅保留上述用户实际视觉/原生输入验收项。**M3 保持 PENDING，ExecPlan active，未归档、未提交**。完成用户验收等全部门槛后再核对最终 diff、preservation 和文档，决定独立提交与收尾。

原生日志仍包含 Material.cpp 分配器泄漏告警；本报告只以 Popup 专属 Weak/Entry/Handle 断言证明其释放，不声明整个 Editor 零泄漏。
