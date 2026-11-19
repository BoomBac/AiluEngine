# M2 — 无工程原生 UI Shell

## Purpose / Scope

复用引擎 UIRenderer 在无工程/Scene/Camera 环境绘制真实 Widget，完成帧调度、输入和安全退出。
前置：M1 PASS。只读 README、progress、本文件及 UI 设计/布局、runtime/rendering 对应入口。
产品项目列表与模板表单在后续阶段实现。

## Baseline / Target Outcome

当前 UIManager 向 Application 注册 UILayer，UIRenderer 依赖应用帧号、GPU slot 和内置材质。
Application 的场景更新、RenderFrame 与多线程 Present 假定 RenderPipeline 存在。
目标：一个真实 UI 窗口能独立持续绘制、接收原生输入，且不创建三维场景依赖。

## Relevant Files

Application 的 Tick/LogicLoop/BeginFrame/PrepareRender/RenderFrame/PresentFrame、GraphicsContext/FrameResourceManager、
UIFramework/UILayer/UIRenderer/Widget、EditorApp、EditorTheme/EditorStyle、UI 控件与输入入口。

## Implementation

### 1. 单一窗口与真实控件

- 使用 M1 基础宿主，在主窗口挂载普通 Widget；Shell 业务由 EditorApp 持有，不新增 Application 单例。
- 先放真实 Text、Button、InputBlock、可滚动列表，按钮更新实际状态，避免截图式占位层。
- 将主题加载与完整工作区初始化解耦，复用 EditorTheme 的校验与字体发布事务。
- 字体、图标、主题均来自 Engine/Editor 内置资源，默认 Dark，Light 能成对加载。
- 无工程不加载上次工作区、SceneView、Dock 布局、ImGui 调试窗口或项目资源。
- M2 验证入口需显式、可隔离；最终无参分流由 M3 接入，不能临时破坏原入口。

### 2. UI-only 帧循环

每帧职责：平台事件/输入 → 主线程请求/任务结果 → 时间与 UI 更新 → GPU slot 等待/资源发布 →
UI Prepare/Record → 提交/Present → 帧完成。具体调用顺序复用并核对现有帧实现，不另写并行的后端。

- 审计 UpdateResources/UpdateLayers/UpdateScenes/PrepareRender/RenderFrame/PresentFrame 和 modal resize loop 的无工程访问。
- 显式跳过脚本、SceneMgr、GameUIService、场景 RenderPipeline/Renderer 更新，不能靠空对象维持假运行状态。
- 只初始化 UI 必需的图形全局资源；若底层有非 Scene 的 frame helper，复用其职责，不创建三维渲染器。
- 复用 UIRenderer 的材质、字体、静态图集声明、缓存、clip 与颜色空间，不复制其顶点/文字/合成逻辑。
- UI 动画按应用 frame ID 每帧一次；映射缓冲按 GPU slot fence 后复用，两者日志分开。
- 无 Scene color 时仍有确定的 UI 背景、正确清屏/合成/Present 状态；不采样未初始化的 backdrop。
- 启动器可先主线程提交；进入工程的多线程策略在 M5 的安全边界切换，不能生成未被消费的 render pending 状态。

### 3. 窗口事件与关闭

- resize、最小化、恢复、焦点变化、系统文件对话框前后均不访问不存在的 Scene/Camera。
- 窗口尺寸为零时跳过无效 target 创建；恢复后 UI 排版与命中区域同步。
- 关闭进入统一终止状态，拒绝新请求；解除 UI 回调/捕获/弹窗，等待提交与 GPU，再析构 Widget/字体/材质。
- 无工程关闭不能 SaveEditorConfig/SaveDock/SaveEngineConfig 到用户已有工作区位置。
- UI 初始化中途失败走阶段清理；输入层注册/移除一次，不发生 LayerStack 与 UIManager 双重所有权。

## Validation

使用真实 GPU 窗口与原生输入，执行前读取 render-frame-validation skill 和主题验证指南。
若既有 capture transport 依赖完整 Editor 自动化服务，只补最小采集入口或用原生窗口捕获；
不得为抓图初始化场景与完整自动化子系统。

| ID | 场景 | 必需证据 |
| --- | --- | --- |
| U1 | 无工程启动并绘制至少 120 帧 | UI 捕获可读；阶段计数无工程服务；正常退出 |
| U2 | 输入、按钮、滚动、焦点 | 真实输入后状态变化，截图/结构状态与动作对应 |
| U3 | resize/minimize/恢复 | 多次操作后无非法资源、裁剪/命中错位、空白残留 |
| U4 | 连续三次独立启动退出 | 每次退出码正常，无孤儿进程与配置污染 |
| U5 | Light/Dark | 各有实际画面，文本、图标、边线与输入可用 |
| U6 | UI/字体初始化失败 | 基础层安全关闭；错误可定位，不二次释放 |

不使用 ImGui 覆盖模拟控件状态。120 帧只是稳定性 smoke，不宣称长时间稳定或性能达标。
完成当前检查及 build-debug；记录 GPU 验证消息和退出顺序。

## Current implementation and evidence (2026-11-17)

- Added an explicit `--launcher-shell` path. It uses the M1 no-project base runtime, initializes UIManager independently,
  skips loading the last Editor workspace config, mounts a real Widget tree with Text, InputBlock, Button and ScrollView,
  and loads the selected Editor Dark/Light theme. Its recent rows are fixtures, not project browsing behavior. The button changes
  visible text; the InputBlock starts empty and the list has enough rows to exercise scrolling.
- UI-only frames update input/resources/layers, advance the existing FrameResourceManager GPU slot, call UIRenderer Prepare/Record,
  submit via GraphicsContext and Present. Scene update, RenderPipeline, physics, scripts, audio, GameUIService and ImGui are skipped.
  Render-resource cleanup runs after Present. UI-only cache data uses `%LOCALAPPDATA%/AiluEngine/Cache/Launcher/`; EngineConfig,
  EditorConfig, Scene camera/controller creation and workspace cleanup are suppressed. The current ResourceMgr base path is shared
  with M1; it loads the existing Engine/Editor resource databases and default resource set but does not create a Scene or Renderer.
- Optional `--launcher-capture-dir` captures the actual window backbuffer through ImageCaptureService as PNG. Normal capture waits
  60 application frames for resources/PSOs; the window smoke waits until frame 120, after resize/minimize/restore.
- `--launcher-native-input-smoke` uses Win32 `SendInput` for button click, Unicode text entry and wheel scrolling, then checks the
  Button delegate, InputBlock content and ScrollView offset. `--launcher-window-smoke` resizes the real HWND twice, minimizes it,
  restores it from a timer thread and checks resize-event count, final application state and Widget/client-size agreement. Both are
  explicit validation flags and are off in ordinary startup.
- `--launcher-fail-font-init` redirects the Editor font URI root to a missing test path during theme loading. Theme loading reports
  the missing TTF, the active state is not committed, and EditorApp Finalize closes UIManager, ResourceMgr and GraphicsContext.
- `cmake --build --preset build-debug`: PASS after the final frame, theme-background and validation-hook changes.
- A first launch failed because the default cache resolved under the read-only Editor output directory; this was corrected to the
  user-level Launcher cache. That run briefly wrote its log into the workspace root; the tracked log was restored to its initial content,
  so the first failure detail is recorded here but its full log is not retained.
- A second run created `imgui.ini`; the cause (ImGui layer startup) was removed. The final consecutive lifecycle runs
  `run-20261117-26/` through `run-20261117-28/` each reported `frames=120 normal_exit=true`, exited with code 0, left no process,
  and wrote no ImGui config. GraphicsContext initialized on the NVIDIA GTX 1050.
- Isolated UI startup exposed uninitialized EditorApp raw pointers during early Finalize. They now default to null. The failing
  run and crash stack are retained at `run-20261117-04/`; the subsequent lifecycle runs pass.
- Computer Use native control remained unavailable (`failed to connect native pipe`), so validation used the engine's GPU backbuffer
  capture and explicit Win32 SendInput/HWND test harnesses instead. These inject OS input/messages into the real window; they are
  automated native-path checks, not a person's manual interaction. `run-20261117-13/` and `run-20261117-20/` retain early smoke
  failures caused by an overstrict initial size assertion and overlapping test phases; the assertion/schedule were corrected and
  `run-20261117-22/` passes all three input/window/capture probes.

| Check | Result | Evidence |
| --- | --- | --- |
| U1 GPU UI shell and readable capture | PASS | Dark frame 120 after restore: `run-20261117-22/Capture/session_1/LauncherShell_0000.png`; Light frame 60: `run-20261117-16/Capture/session_1/LauncherShell_0000.png`; manifest records frame, dimensions and completed PNG |
| U2 native input, button, scrolling and focus | PASS | `run-20261117-22/FileAppender_log.txt`: button_clicks=1, input=Probe, scroll_y=-76.9; matching captured image |
| U3 resize/minimize/restore | PASS | Run 22: resize_events=3, minimized=true, state=Running, Widget size matches 1608x931 client after restore; capture at engine frame 120 after restore |
| U4 repeated independent launch/exit | PASS | Final runs 26–28 each exit 0, no orphan process, crash log or ImGui config |
| U5 Light/Dark | PASS | Readable Light run 16 and Dark run 17 captures at 1600x900; same geometry and theme-specific surface/text colors |
| U6 font-resource initialization failure cleanup | PASS | Run 19 reports the deliberately missing Editor TTF twice through theme fallback, then exits 1 as expected; `DXGI live-object report` messages=0, no crash log |
| Scene/project services and ImGui excluded | PASS by implementation path | `ApplicationInitContext::_ui_only`, `InitializeUIOnly`, EditorApp early return, no ImGui layer |
| Final build and source checks | PASS | `cmake --build --preset build-debug`; `git diff --check` |

## Acceptance Criteria

- [x] U1–U6 均完成，实际 GPU backbuffer 与 Win32 输入路径有证据。
- [x] 没有 Scene/Camera/场景 Renderer、物理、脚本、音频或项目插件初始化。
- [x] UIRenderer 原有字体、几何、cache、GPU 同步语义保持；无第二套 renderer。
- [x] 无工程关闭不改用户工作区/工程；GPU 提交已等待，UI 测试回调已解绑。
- [x] build-debug、相关架构事实与 progress/diff 检查完成。

## Handoff

交付可挂载业务 Widget 的 UI Shell、主题加载、请求消费点和捕获方法；M3 在其上实现项目浏览。

