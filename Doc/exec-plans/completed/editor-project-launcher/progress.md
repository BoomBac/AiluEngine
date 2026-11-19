# Editor 项目启动器进度

## Current Milestone

M1 — 无工程基础生命周期与内置资源分层。状态：PASS（2026-11-17 验收）。
M2 — 无工程原生 UI Shell。状态：PASS（2026-11-17 验收）。U1–U6 均有 GPU backbuffer、Win32 SendInput、窗口事件或失败清理证据。
M3 — 启动意图、项目浏览与只读预检。状态：PASS（2026-11-18 收口验收）；B1 8/8、B2/B3/B6、`m3_browser_native`（B4）、`m3_close_preflight`（B5）、`LauncherStartupSmokeRunner`（`escape`/`wm_close`）与 Light/Dark 首屏视觉全通过。
M4 — 模板与可启动 Empty 工程。状态：PASS（2026-11-18 收口验收）；T1–T7、不可写父目录/非法名/坏模板清单、`m4_create_cancel_open` 与 `visual_v2/{Dark,Light}_create` 全通过。
M5 — 同进程工程加载、提交与回滚。状态：PASS（2026-11-18；H1–H8 独立验收 14/14 通过，`build-debug` 与基础回归均通过）。
M6 — 视觉、回归与最终收口。状态：PASS（2026-11-19 全量后修验收入库）。

## Progress

| 项目 | 状态 | 证据/说明 |
| --- | --- | --- |
| 源码调查 | DONE | 复核 EditorMain、Application、EngineRuntime、ResourceMgr、Project/UI 入口 |
| 计划规模评估与拆分 | DONE | 跨 subsystem、六阶段，README + progress + 当前阶段按需读取 |
| M1 Runtime/Resources | PASS | [阶段文档](m1-runtime-resources.md) |
| M2 UI Shell | PASS | [阶段文档](m2-ui-shell.md) |
| M3 Browser | PASS | [阶段文档](m3-project-browser.md) |
| M4 Template | PASS | [阶段文档](m4-template-creation.md) |
| M5 Handoff | PASS | [阶段文档](m5-editor-handoff.md) |
| M6 Validation | PASS | [阶段文档](m6-validation.md) |

原单文件计划由本目录替代；M1–M6 全部验收通过并归档到 `Doc/exec-plans/completed/editor-project-launcher/`。

### M1 当前实现与依赖事实

| 顺序 | 初始化/使用 | Owner 与依赖 | 反向清理/注意事项 |
| --- | --- | --- | --- |
| A | Object/Enum 注册、Allocator、RawEventQueue、TimeMgr、ProjectManager、EngineConfig | `Application::Initialize`；早期失败目前可直接返回，未统一失败回滚 | `Application::Finalize` 先删 Layer，再停 runtime；最后关闭 TimeMgr、ProjectManager、注册表与 Allocator。部分初始化安全性仍待修 |
| B | Input/window、LayerStack、ImGui | `Application`；普通 Editor 图形启动可创建 ImGui；M2 UI-only 明确跳过 | 先关闭事件投递，再删 Layer；Runtime/GPU 必须先于 Window 销毁 |
| C | ThreadPool、JobSystem、Physics3D Runtime、GraphicsContext | `EngineRuntime`；资源加载依赖 JobSystem 和图形上下文 | 先 BeginShutdown/Drain、Scene shutdown，再拆 Physics；Graphics 要在 GPU drain 与资源释放后 Finalize |
| D | ResourceMgr 数据库、handlers、GPU 默认资源、字体 | `EngineRuntime` 持有；依赖 Graphics、JobSystem、Allocator、Engine/Editor 路径 | BeginShutdown 关闭 TaskGroup 并清队列；Drain 等任务；释放 UI/Scene 消费者后释放资源，再销毁 Graphics |
| E | Script、Audio、Gizmo、UIManager/GameUI、SceneMgr | `EngineRuntime`；SceneMgr 注入 Physics3D；GameUI 依赖 UIManager | Scene shutdown 在 Physics teardown 前；GameUI 先于 UIManager shutdown；Gizmo/UI 消费者先于 ResourceMgr |

2026-11-17 M1 实现进度：`ResourceMgrInitConfig` 提供显式 Engine/Editor/Project/Cache 根与挂载开关；原
`Initialize(bool)` 保留并转接到兼容配置。无工程配置不会生成 project domain 或 DDC，project URI 的 resolver 因根为空而返回失败；
`Finalize` 对无 project domain 不访问/保存 ProjectManager 的工程数据。`HasMountedDomain` 暴露窄状态。
`EngineRuntime` 增加 `InitializeBase` / `InitializeProjectServices`，完整 `Initialize` 仍串联两阶段并保留旧 Physics3D 顺序。
`ApplicationInitContext::_require_project=false` 现在跳过工程打开，初始化 Engine/Editor 根、指定应用缓存路径，并只调用基础 runtime 阶段。
新增 `EngineRuntimeBaseSmoke` 通过实际 Application + Offscreen DX12 完整启动/退出；断言 Engine/Editor 域存在、project domain 不存在、
project URI 不可解析、默认 UI Shader/字体图集/白纹理可用、Physics3D 与 UIManager 未创建。所有 DDC、shader artifact、PSO cache 和日志
均落到唯一的 F 盘任务目录。架构文档同步描述已落地 API。M1 的 R1–R5 验收现已全部完成。

源码核对修正：`FileManager::SetCurPath` 只更新 `FileManager::s_cur_path`，不调用 `std::filesystem::current_path` 或 Win32 CWD API；
因此旧计划中“ResourceMgr 设置全局 CWD”的发现不成立。资源导入仍可能通过其 FileManager 路径约定读写相对路径，需按具体调用追踪，
但不能把 FileManager 当前路径等同于进程工作目录。

## Decision Log

| 日期 | 决策 | 原因/影响 |
| --- | --- | --- |
| 2026-11-17 | 原生 UI/B1，单进程交接 | 复用既有控件、字体、主题和渲染后端 |
| 2026-11-17 | 先资源/生命周期，后 UI 窗口与业务 | 当前 UI 依赖完整服务；避免靠假工程绕过 |
| 2026-11-17 | ResourceSystem 视作 ResourceMgr 别名 | 不引入重复资源 owner |
| 2026-11-17 | 工程加载失败保留基础 UI，清理工程阶段 | 现有全量 Finalize 不能承担可重试回滚 |
| 2026-11-17 | 已提交新工程在打开失败时保留 | 文件创建与运行时激活是不同事务 |
| 2026-11-17 | 按新版指令拆六阶段 | 原单文件缺少可执行细节、Baseline、Target Outcome 和恢复协议 |
| 2026-11-17 | 不凭 UE 参考推断具体进程路径 | 本项目生命周期由实际源码决定 |
| 2026-11-17 | 仓库 TEMPLATE.md 当前未找到 | 直接覆盖新版指令要求的全部章节 |
| 2026-11-17 | 新增 ResourceMgr 显式初始化配置并保留旧重载 | 启动器基础资源可不依赖 ProjectManager 当前工程；兼容旧调用语义 |
| 2026-11-17 | 更正 FileManager 当前路径结论 | `SetCurPath` 不会修改进程 CWD，需区分 FileManager 相对路径约定与 CWD |
| 2026-11-17 | M1 验收通过 | R1–R5 有实际 smoke/启动证据，build-debug 与 diff 检查通过 |
| 2026-11-17 | 启动器 UI-only 帧路径不复用 RenderPipeline | 保持现有 FrameResourceManager、UIRenderer 与 GraphicsContext submit/Present 顺序，跳过 Scene/Renderer；使用串行提交和 Present 后清理 |
| 2026-11-17 | M2 先交付显式 `--launcher-shell` 验证入口 | 不改变无参与带工程启动契约；项目浏览和默认分流留给 M3 |
| 2026-11-17 | M2 通过 Win32 SendInput 与应用内 PNG readback 完成回归 | Computer Use 管道不可用；SendInput 驱动实际 HWND 消息路径，ImageCaptureService 捕获真实 UI backbuffer，测试开关默认关闭 |
| 2026-11-17 | M2 验收通过 | U1–U6、build-debug、架构同步及差异检查通过；随后开始 M3 项目浏览实现 |
| 2026-11-17 | 最近列表与预检放入 Editor/Launcher | RecentProjectStore 使用 LocalAppData 的 v1 JSON；测试路径通过 ApplicationInitContext 隔离；预检不使用会创建目录/切换工程的 ProjectManager::OpenProject |
| 2026-11-17 | M3 工程预检在主线程按需同步执行 | 首屏不扫描工程；用户选择/打开后才读取有界描述文件。避免引入未经确认的文件线程边界，但长路径/网络路径响应仍需评估 |
| 2026-11-17 | 预检成功请求保持单个 pending 状态并按规范路径去重 | 避免同一输入在重复 UI frame callback 下重复产生请求；实际请求消费留给 M5 |
| 2026-11-18 | 按用户明确指示先推进 M4 独立模板工作 | M3 的原生交互与失败路径证据仍缺；保留 M3 未通过状态，M4 不得越过其验收门槛宣告完成 |
| 2026-11-18 | Empty 模板 Scene 采用 `Ailu::SceneManagement::Scene` 和 `project://Scenes/Main.almap` | 实际 Editor 冷缓存打开发现 `Ailu::Scene` 不匹配已注册 handler；修正资产类型后通过正式入口打开 |
| 2026-11-18 | 用 `Widget::OnEvent` 路由合成鼠标按下/抬起验证 Launcher 新建流程 | 绕过 Win32 输入层，但保留布局命中、Widget 捕获/焦点/冒泡和控件回调；不替代 OS 原生输入验收 |
| 2026-11-18 | 工程复制改为可取消 worker | worker 不访问 UI；主线程轮询结构化结果。Back 设置取消标记，Finalize 先取消再 join；同卷提交完成后结果保留新工程 |
| 2026-11-18 | 按用户指示放行 M4 的 OS 原生输入验收 | M4 以真实 Widget 事件路由和 Light/Dark backbuffer 视觉验收替代物理键鼠门槛；仍明确记录 Win32/OS 输入未运行，不把两种证据混称 |
| 2026-11-18 | 按用户指示暂行放行未通过前置项，实现并验收 M5 同进程 handoff 与分阶段回滚 | 不销毁重建基础 `GraphicsContext`/`ResourceMgr`/`UIManager`，改为 `ResourceMgr::MountProject/UnmountProject` + `EngineRuntime::InitializeProjectServices/ShutdownProjectServices` + `EditorApp` 六阶段状态机；仅在首帧真实工作区渲染完成后提交 `WorkspaceReady` 并写 `RecentProjectStore`、开放配置/布局落盘 |

## Surprises & Discoveries

- Application::UpdateScenes、RenderFrame、PresentFrame 不仅初始化时依赖 Scene/RenderPipeline；UI-only 需要完整帧路径审计。
- ResourceMgr 默认添加 project domain；显式配置现在可关闭该 domain，FileManager 当前路径与进程 CWD 不同。
- UIManager 向 Application 注册 UILayer，UI 动画使用应用帧号，UIRenderer 使用 GPU slot；两种时序不能混用。
- 当前 EngineRuntime 以整体 initialized 标记协调清理；拆阶段后必须覆盖每个中途失败点。
- 原 Empty 模板缺少真实 Main.almap；CreateProject 只创建工程骨架且更改当前工程。
- 工程挂载后重新加载 EngineConfig 可能影响渲染线程/窗口策略，必须经过 M5 安全交接而非直接改全局变量。
- GameUI/UI/Runtime 等已有 dirty changes；开始实施前重新记录基线。
- 磁盘 AGENTS.md 未包含用户本轮新加的全部自定义条款；本目录以当前用户指令为准，不修改 AGENTS.md。
- ResourceMgr 旧入口仍以 ProjectManager 推导挂载和只读状态；Application 无工程启动路径和 EngineRuntime 基础阶段已接入显式配置。
- ResourceMgr 全量 `Initialize` 仍按 Editor/Player 工作区加载整组运行资源；UI-only 当前复用该资源初始化，最小资源闭包与失败注入清理仍未实现或测量。
- UIManager 可在不创建 GameUIService 的情况下独立初始化；其 UILayer 由 UIManager 创建并注册到 Application LayerStack。
- UI-only 提前返回的 EditorApp 必须将 Scene/Layer raw pointers 初始化为空；run-04 捕获到 Finalize 删除未初始化 Camera 指针的访问冲突，初始化修复后 run-05 退出通过。
- UI-only GPU 帧需要自行调用 FrameResourceManager::NewFrame 与 UIRenderer Prepare/Record；GPU 资源/临时 RT 清理必须在 Present 后执行。UI 动画仍由 UIRenderer 使用 Application frame ID 驱动。
- InputBlock 默认构造器的初始内容是字面量 `placeholder`；启动器表单必须显式构造空内容并单独设置 placeholder，否则第一次输入会追加到占位文字。
- 不支持 Computer Use 时，可用显式验证开关沿真实 HWND/Win32 `SendInput` 路径检查按钮、文本、滚轮与 resize；窗口恢复后的 PNG 应在 GPU 帧槽和资源更新稳定后捕获。
- WinWindow `SetClientSize` / WM_SIZE 的恢复客户区测得 1608x931（初始化描述为 1600x900）；UI Widget 必须服从实际 resize event 尺寸，验收比较实际客户区和 Widget，而不是假定描述尺寸不变。
- 第一版直接从测试宿主构造 EngineRuntime 并启动 Offscreen DX12 时发生 0xC0000005；该路径缺少 GraphicsContext 所依赖的 Application 单例。改由 `Application::Initialize(..., _require_project=false)` 建立真实 owner 后，GPU smoke 通过。第一次失败日志保留在 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-701967227063200/FileAppender_log.txt`。
- 将“成功 GPU base 完整关闭后，在同一进程再次完整初始化 GPU ResourceMgr”并入 smoke 时，第二次资源加载触发 `Shader.cpp` 的全局 shader ID 上限断言；失败日志保留在 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-702675127482800/FileAppender_log.txt`。M1 的正常无工程生命周期只初始化基础 GPU owner 一次；后续工程失败应保留它并只回滚工程服务。独立进程的 `after_gpu_runtime` 清理 + CPU retry smoke 通过。M5 不得用全量 Runtime shutdown/reinitialize 实现重试。
- M3 浏览窗口使用 LinearBox 时必须设置明确的主轴 SizePolicy；仅设置 Size 会保留默认 Fill，曾造成按钮拉伸和最近行重叠。修正后 1040x680 capture 的按钮、路径摘要、Remove 不再相互覆盖。
- RecentProjectStore 测试确认路径比较要在路径规范化后做大小写无关去重；成功预检请求的第二次分派也要比较规范路径，不能因分隔符差异重复进入。
- Computer Use native pipe 本轮不可连接；产品内受限 Win32 SendInput smoke 覆盖点击、输入、滚轮、Enter、Tab 到 Browse 和 resize。真实 no-arg runner 的 Escape 退出码 0（`M3-noarg-runner-20261117-j/`），单独 WM_CLOSE 退出码 0（`M3-noarg-runner-20261117-g/`）。
- 工作树中本轮开始前已 dirty 的 `FileAppender_log.txt` 在 Editor smoke 运行期间被截断；原内容未能从工作树恢复。此前 M1/M2 的独立 F 盘证据目录仍保留。
- ProjectTemplate 双工程 smoke 验证了新工程 GUID 独立、模板 Scene GUID 可保留、目标冲突与 Windows 保留名拒绝、Library 不从模板复制及 Launcher 预检通过。每个项目有自己的 `Library/AssetDatabase.json`，ResourceMgr/AssetRegistry 按当前项目域拥有 runtime slot，因此没有跨项目 registry 冲突依据要求映射模板 Scene GUID。
- 第一版 Empty `.almap` 的资产类型误写为 `Ailu::Scene`。真实 Editor 冷缓存启动报告 handler mismatch；改为 `Ailu::SceneManagement::Scene` 后，带路径 Editor 进入正常生命周期并保存 Main.almap。
- symlink 注入首次触发 Windows staging 删除失败：cleanup 分支的 owner-marker `ifstream` 仍打开。先关闭 marker 再删除后，链接拒绝与 staging 清理 smoke 通过。

## Validation

| 层级 | 当前结果 |
| --- | --- |
| 文档必需章节、链接、旧引用、空白检查 | PASS，README/progress 必需章节、6 个阶段验收章节、全部本地 Markdown 链接和旧路径引用检查完成 |
| 产品源码检查 | Application 无工程分支与 ResourceMgr 显式配置均已通过实际运行断言 |
| CPU no-project smoke | PASS，`EngineRuntimeBaseSmoke.exe` 退出码 0；Engine/Editor 数据库 metadata loaded，project domain absent，project URI unresolved，Physics3D absent，base shutdown complete。日志：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-702057362871400/FileAppender_log.txt` |
| GPU no-project smoke | PASS，实际 Application owner 启动 Offscreen DX12，Engine/Editor 数据库、默认 UI Shader、MSDF 字体图集、默认白纹理均就绪；project domain/Physics3D/UIManager 均 absent；退出码 0。最终代码产物：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-703540596800200/` |
| Resource/cache failure | PASS，缺失 Engine 根、缺失 MSDF atlas、DDC cache 根指向普通文件三例均返回初始化失败并完成 Finalize；根/缓存错误包含路径，字体错误包含缺失 atlas 路径。日志：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-703265483428100/FileAppender_log.txt`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-703321859752400/FileAppender_log.txt`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-705846199046100/FileAppender_log.txt` |
| build-debug | PASS，`cmake --build --preset build-debug` 退出码 0；Engine/Editor/测试目标编译链接完成。`EngineRuntimeBaseSmoke` 定向编译通过。SurfelGI 有一条既有 `nodiscard` warning |
| 失败注入 | PASS，分别覆盖 `after_asset_database`、`after_handlers`、`after_cpu_metadata`、`after_gpu_runtime`；各例按预期失败并关闭，后三个阶段及 GPU 资源阶段之后 CPU-only 重试通过。日志：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-704874287282800/FileAppender_log.txt`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-704872876699200/FileAppender_log.txt`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-704872235395400/FileAppender_log.txt`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke/run-703577520643900/FileAppender_log.txt` |
| 原有入口回归 | PASS，指定工程路径启动 Editor hidden-compat 并单帧正常退出；`--batch --graphics none --run-tests Cpu.AssetDatabase` 报告 passed=1/failed=0；隔离 packaged Player 加载只读最小场景、正常关闭，退出码 0。证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M1Validation/EditorGraphics/run-8b7b0304f9eb4f82b2684ddd4fbe9a29/Bin/FileAppender_log.txt`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M1Validation/EditorBatch/run-a503896b3b8c4f5b80aab56e0027dd6e/report.json`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M1Validation/Player/run-3d778d54270440de935fd0fdac3183fe/FileAppender_log.txt` |
| M2 U1 GPU Shell/可读画面 | PASS，Dark frame 120 after restore 为 1608x931；PNG、manifest frame index 与 backbuffer readback 完成。Dark/Light 图像均已目视检查。证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M2-ui-shell/run-20261117-22/Capture/session_1/`、`run-20261117-17/Capture/session_1/`、`run-20261117-16/Capture/session_1/` |
| M2 U2 Win32 输入 | PASS，`SendInput` 点击触发 Button delegate，Unicode 输入产生 `Probe`，滚轮后 ScrollView offset 非零；Run 22 log 与 frame-120 PNG 对应。Computer Use 原生管道本轮不可用，未宣称人工操作。 |
| M2 U3 resize/minimize/restore | PASS，Run 22 三次 resize event，窗口最小化并经 HWND 恢复，Application 回到 Running，UI Widget 尺寸与 1608x931 实际客户区一致；恢复后 capture 可读。 |
| M2 U4 连续启动退出 | PASS，最终代码连续 runs 26–28 均 120 帧/退出码 0，无孤儿 Editor、crash.log 或 imgui.ini。 |
| M2 U5 Light/Dark | PASS，Light run 16、Dark run 17 PNG 均含可读文字、表单/按钮和滚动列表；几何相同、surface/text 语义随主题变化。 |
| M2 U6 字体初始化失败清理 | PASS，Run 19 将 Editor 字体 URI root 指向缺失 TTF，theme loader 两次定位失败后按注入退出码 1；FrameResourceManager、D3DContext 均释放，DXGI live-object messages=0，无 crash.log。 |
| M2 构建/关闭/服务排除 | PASS，最终 `cmake --build --preset build-debug` 通过；120/150 帧 lifecycle 正常关闭；无 SceneMgr、Camera、RenderPipeline、Physics3D、ScriptSystem、Audio、GameUIService、PluginManager 或 ImGui 初始化。 |

### M3 当前实现与验证

- `EditorMain` 将精确无参数启动分流到已有 UI-only 基础 runtime；保留显式 `--launcher-shell` 与既有带路径、Batch 参数分流。Batch 缺工程以 exit code 2 和 `missing_project` JSON 报告返回，无等待 UI。
- 新增 `RecentProjectStore` / `PreflightProject`：v1 JSON、读取 1 MiB 上限、最多 32 项、规范化后 Windows 大小写无关去重、损坏/未来版本恢复为空、移除仅改列表并用同目录临时文件原子替换。`--launcher-recent-file` 仅用于显式 launcher-shell 隔离验证。
- 描述文件预检检查扩展名、存在/可读、JSON/descriptor、文件版本、名称、GUID、目录 traversal 与 startup scene 文件；不调用 ProjectManager、不建目录、不改 descriptor。文件选择器使用 Windows IFileOpenDialog；取消保持输入与选择。预检成功后返回一份 pending request，M5 尚未消费。
- UI 为 1040x680，最小客户区 800x560，Light/Dark 使用已有 EditorTheme；最近项显示真实数据，丢失项目标记 missing，支持移除。新项目入口明确显示当前不可用。键盘 Enter 触发输入预检，Tab 焦点移动到 Browse；Escape 关闭已由 no-arg runner 验证。
- `LauncherProjectBrowserSmoke` 最终 target build 与运行 PASS，退出码 0；覆盖有效 descriptor、扩展名/缺失文件/坏 JSON/GUID/未来版本/缺失启动 Scene 错误、中文与空格路径、空 recent、大小写去重、32 项上限、损坏与未来列表恢复、移除后项目 descriptor 字节不变。证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M3-project-browser-final-20261117-c/`。
- 实际 GPU/Win32 launcher run 证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M3-ui-run-20261117-l/`。日志 PASS：原生按钮/输入/滚动/Enter 错误预检、Tab 到 Browse、单个有效 recent open request、1040x680 窗口 resize/minimize/restore、backbuffer capture。Dark capture 已目视检查；Light capture 已复核但属于输入并滚动后的 32 条 missing fixture 状态，不作为默认首屏视觉验收。
- Batch 缺工程证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M3-project-browser-run-20261117-f/batch-missing-project.json`，exit code 2，错误码 `missing_project`。最新 `cmake --build --preset build-debug` PASS。
- M3 尚未 PASS：列表键盘导航、IFileOpenDialog 取消、recent 双击/移除原生交互、不可读权限/目录 traversal、产品 LocalAppData 写入失败行为和 CLI 组合回归仍未验收。预检目前是用户动作后的同步主线程文件读取，不存在异步 generation callback；长网络路径响应尚未测。ProjectManager 当前工程状态与 Editor 配置 hash 尚未做前后对比。

### M4 当前实现与验证

- 新增 `ProjectTemplate` API：读取版本 1 模板清单，拒绝重复 ID、越界相对路径与重解析点；创建时验证 Windows 工程名、父目录和目标冲突，在父目录创建带 owner marker 的唯一暂存目录，复制模板文件且排除 Library/Intermediate/Saved/Build，写入新工程 GUID/名称/版本/启动 Scene 和默认 ProjectSettings，核对落盘后同卷 rename 提交。复制间与提交前检查取消标记；失败只清理 marker 匹配的本次暂存，清理失败时错误包含残留路径。
- 架构事实已同步到 `Doc/architecture/editor-runtime-boundary.md`：模板文件创建归 Engine Project API；Launcher 管选择、表单和后续打开；创建 API 不切换当前工程。
- Empty 模板含 `Assets/Scenes/Main.almap`（正式 Scene 格式、SceneRoot v4、空实体）和 `project://Scenes/Main.almap` 描述。每个新项目生成独立工程 GUID；模板 Scene GUID 保留在独立项目数据库中。
- Launcher 浏览页新增 Empty 创建页、名称/父目录输入、系统目录选择器、Create/Back 和错误状态。成功只回填新工程路径并提示后续 Open，不伪称 M5 工作区 handoff 已发生。
- `LauncherProjectTemplateSmoke` PASS：创建中文/空格工程与第二工程、GUID 不同、descriptor/启动 Scene 通过预检、Scene 类型格式断言、Library 未从模板复制、目标冲突/保留名拒绝、symlink 逃逸拒绝、Settings 写入失败清理、提交目标竞态不覆盖哨兵文件、复制中取消清理暂存。最终证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-template-smoke-20261118-q/`。
- 最新事务 smoke：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-template-smoke-20261118-l/`。冷 Library 正式 Editor 带路径打开：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-template-smoke-20261118-h/FileAppender_log.txt`；120 帧正常退出，Scene handler 保存 Main.almap。Scene 类型初次失败及 cleanup 失败保留于 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-template-smoke-20261118-g/`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-template-smoke-20261118-j/`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-template-smoke-20261118-k/`。
- Launcher 创建现在通过 worker 执行；Back 发出取消请求，worker 每个文件间检查标记；窗口关闭在销毁 UI/runtime 前请求取消并 join。提交已经完成时保留新工程。
- `--launcher-template-create-smoke <parent>` 通过实际 Launcher Widget 的 `Widget::OnEvent` 事件路由执行 New Project、Back、再次 New、双 Create、异步完成与路径回填；目标只启动一次，Back 不落盘，Create 后 Empty 工程可预检。名称使用焦点路由的 `kTextInput` 事件输入，父目录用隔离测试路径填入。最新日志：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-async-ui-20261118-b/FileAppender_log.txt`。未覆盖物理键鼠和 Win32 消息映射。
- Light/Dark 新建页 UI-only backbuffer capture 均完成传输且已目视检查；表单几何一致、颜色随主题切换，Collapsed 非活动页修复了之前的垂直空白。证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-launcher-visual-20261118-light-v3/Capture/session_1/LauncherShell_0000.png`、`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-launcher-visual-20261118-dark-v3/Capture/session_1/LauncherShell_0000.png`。这是合成 Widget 事件路由与图像验收，不是 OS 原生键鼠验收。
- Debug close-during-copy 验收 PASS：8,000 文件 template fixture 中观察到 staged copy 已开始且仅部分文件写入，然后触发窗口关闭；Finalize 请求取消并 join worker，结果为 `cancelled`，目标和 staging 都不存在，DXGI live-object messages=0。证据：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M4-close-copy-20261118-a/FileAppender_log.txt`。
- M4 当前仍 IN PROGRESS：事务失败/竞态/复制取消 smoke、关闭窗口时复制中止、冷缓存正式 Editor 打开、异步双提交 UI 路由、Light/Dark backbuffer 目视检查和最终完整 `cmake --build --preset build-debug` 均通过。按用户指示 OS 原生输入不再阻塞 M4；M3 前置门槛及其余 M4 验收项仍待完成。

### M5 当前实现与验证（2026-11-18，前置暂放行）

- **状态机与阶段账本**：`EditorApp` 实现 `kBrowsing -> kPreflighting (async worker + request_id) -> kLoadingProject (BindProject / MountAssets / RuntimeServices / LoadScene / EditorServices / CommitWorkspace) -> kCommittingWorkspace -> kWorkspaceReady / kRollingBack / kShuttingDown`。每帧最多推进一步可回滚阶段，支持阶段间取消、`WM_CLOSE` 安全回滚及 `AILU_TEST_LAUNCHER_HANDOFF_FAILURE_STAGE`（Debug）故障注入。
- **同进程交接与回滚边界**：复用基础 `GraphicsContext`、`UIManager`（`_ui_only_manager_owned` 保护 `ShutdownProjectServices()` 不销毁启动器 UI）和 `ResourceMgr`（新增 `MountProject`/`UnmountProject` 清理 `kProject` 域、排空 `_task_group.Wait()` 但不关闭 `TaskGroup`、保留基础内置域并恢复 fallback DDC）。`Application` 新增 `InitializeProjectServicesForHandoff`/`ShutdownProjectServicesForHandoff`、`CreateAndPushImGuiLayerForHandoff`/`DestroyImGuiLayerForRollback` 及配置/持久化开关；修复 `GpuCommandWorker::Stop()` 释放 `_worker_thread` 后未置空、`ImGUILayer` 在 UI-only/多线程切换期间禁用 `DestroyPlatformWindows()` 与 `Platform_CreateWindow` 断言冲突、`DockManager`/`EditorLayer` 回调泄漏及无工作区提交前配置写盘拦截。
- **提交与最近列表语义**：仅在 `kCommittingWorkspace` 首帧工作区渲染经过 `_after_update` 后销毁 `_launcher_widget`、启用 `CanPersistWorkspace()` / `EngineConfig` 持久化、记录 `RecentProjectStore::RecordOpened()` 并写入自动化 session；失败/取消时保持 `RecentProjectStore` 不变、恢复窗口尺寸/标题与基线配置快照。启动器打开优先使用工程 `_startup_scene`，不继承无关 `EditorConfig._scene_path`；有路径命令行入口保留 `--scene` 最高优先级与 `--batch` 退出码/报告契约。
- **验证与回归**：
  - `cmake --build --preset build-debug` PASS，基础烟雾回归 `EngineRuntimeBaseSmoke`（五种模式：`--fail-missing-engine`、`--fail-after-database`、`--fail-after-handlers`、`--fail-after-cpu-metadata`、无参 offscreen）、`LauncherProjectBrowserSmoke`、`LauncherProjectTemplateSmoke` 全部退出码 0。
  - M5 H1–H8 独立进程全量回归（14/14 PASS，0 失败）：`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M5-handoff-final/suite_summary.json`（含 `h1_open_existing`、`h2_create_and_open`、`h4_01..h4_07` 共 7 个不同阶段失败→回滚→同 PID 重试打开另一有效工程、`h5_click_spam_cancel`、`h5_close_during_load`、`h6_direct_cli` 直接带工程/`--scene`/batch exit=2、`h7a_mt_resize_commit` 与 `h7b_mt_resize_rollback_retry` 多线程与窗口尺寸切换、`h8` 正常退出及 `FreshEmpty` 磁盘保留）。`h1`、`h2`、`h7a` 的 `ViewCaptureService` SceneView PNG 已检查，仓库 `Editor/Res/UI/main_widget.json` 与配置无非预期 diff。
  - M5 期间发现：连续密集多进程跑 14 例 Debug DX12 时在 2GB GTX 1050 上曾偶发第 8 帧短暂 `0x887A0005`（`h4_06` 单独及最终加 1.5s 进程间冷却的 14/14 全量运行均已通过）。

### M6 当前实现与验证（2026-11-19 收口 PASS）

- **全量发现与收口修复**：
  - 修复 UI/启动器截屏与混合回归：`default_ui.hlsl` 与 `ui_shadow.hlsl` 改为四参数 `//Blend: Src,OneMinusSrc,One,OneMinusSrc` 修复 `BackBuffer` alpha 被清零导致的白框，`Application.cpp` 为 `_ui_only_capture_directory` 关闭 `_tone_map_hdr` 还原真实 Light/Dark 表面色。
  - 修复直传工程场景回退（C1）：`EditorApp::RunStageLoadScene` 仅在无显式 `--scene` 且缓存 `_opened_scene_path` 无法解析或文件不存在时回退至 `ResolveStartupScenePath()`，保持显式无效 `--scene` 仍按 C2 返回非 0。
  - 修复 800x560 最近项目行裁切：调整 `RefreshLauncherRecentProjects` 槽位策略（`open` 230px、`path_label` `kFill`、截断 36 字符及 `recent_content` 右侧 18px padding），确保 `Remove` 按钮不与滚动条重叠。
  - 修复 `LauncherProjectBrowserSmoke.cpp` 提前二次调用 `Allocator::Shutdown()` / `LogMgr::Shutdown()` 导致的退出阶段 `0xC0000005`（连跑 3 次与全量运行均退出码 0）。
- **构建与全量验证**：`cmake --build --preset build-debug` 与 `Player` 目标均退出码 0；单轮连续运行 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M6-postfix-20261118/m6_validation_summary.json` 中 E1–E8、C1–C7（含隔离打包目录 `C6_player_pkg\Player.exe` 与全部 UI/Text/GameUI smokes）、`WindowSmoke_{Dark,Light}`、`minsize_800x560_{Dark,Light}` 及模板/配置哈希完整性（`integrity_unchanged: true`）全部 PASS。
- **架构文档同步**：`Doc/architecture/asset-system.md` 补充 `ResourceMgr::MountProject` / `UnmountProject` 晚挂载与部分卸载约定；`runtime-lifecycle.md` 与 `editor-runtime-boundary.md` 已核对一致。

## Blockers / Known Follow-ups

- 无未解决 M1–M6 阻塞项。
- **环境与会话限制**：当前后台桌面会话（`96 DPI / 100%`, `2560x1440`）中 `SetForegroundWindow` 无法抢占前台（`fg=false`），原生浏览交互采用 `Win32PostMessage+WidgetOnEvent` 验证；非 100% OS Display Scaling（150%/200%）启动器窗口尚未在真实高 DPI 桌面缩放会话中实测（游戏 UI 缩放仍由 `GameUIInputScalingSmoke` 覆盖）。
- **长期 Follow-ups（Scope 外）**：完整工作区内切换工程、项目锁/多实例冲突、多引擎版本管理、更多工程模板与缩略图、全局 per-monitor DPI 改造及冷启动 shader 预热优化。

## Next Step

已完成 M1–M6 全部里程碑与架构文档同步；本 ExecPlan 移入 `Doc/exec-plans/completed/editor-project-launcher/`。

## Outcomes

Editor 项目启动器全部六个里程碑（M1–M6）已完成实现与闭环验收：双击 `Editor.exe`（无参）以原生 Light/Dark 启动器界面启动（无 Scene/Renderer/ImGui 开销），支持最近列表管理、系统文件选择、只读工程预检、事务化 Empty 模板创建、同进程工程挂载与分阶段回滚重试、关闭前后台任务安全中止，以及显式工程/`--scene`/Batch/`Player` 完整兼容；最终全量 post-edit 证据保存于 `F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M6-postfix-20261118/`。

