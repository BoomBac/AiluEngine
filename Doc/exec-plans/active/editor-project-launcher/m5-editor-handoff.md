# M5 — 同进程工程加载、提交与回滚

## Purpose / Scope

将 M3 打开请求和 M4 新建结果接到完整 Editor，在复用基础服务的前提下建立工作区；
工程加载失败后回到仍可操作的启动器，并能成功加载另一工程。
前置：M4 PASS。只读 README、progress、本文件及生命周期/线程/资源/Editor 边界对应入口。

## Baseline / Target Outcome

EditorApp 初始化在场景失败时调用全量 Finalize，工程配置与旧 _opened_scene_path 可能来自启动前配置。
目标：分阶段加载与回滚，明确提交点和配置来源，失败不销毁基础 UI、不污染下一次请求。
M1/M2 已有基础能力，本阶段不借机扩展为成功工作区内热切换项目。

## Relevant Files

EditorApp::Initialize/Finalize、EditorMain、Application 配置/线程切换、EngineRuntime 阶段接口、
ProjectManager/ResourceMgr 项目挂载、SceneMgr、PluginManager、EditorLayer/Dock、automation/watch/capture 服务。
实施前核对这些服务真实创建顺序；阶段表是目标职责，不强迫不安全重排。

## Implementation

### 1. 状态机与请求所有权

建议状态：Browsing → Preflighting → LoadingProject → CommittingWorkspace → WorkspaceReady；
失败经 RollingBack → Browsing；任意可关闭阶段可进入 ShuttingDown。
状态/request ID 由 EditorApp 持有，所有转换在主线程指定帧边界执行，Widget 只发请求。

- 同一时刻最多一个打开/创建请求，过期后台结果按 request ID 丢弃。
- Preflighting 可取消；LoadingProject 仅在可回滚阶段边界取消，不承诺中断同步 GPU/插件初始化。
- Closing 立即拒绝新工作，在安全点完成回滚/排空后最终关闭；不强杀线程。
- 有路径非交互/自动化失败保持原退出码和报告，不弹启动器；普通无参交互失败返回浏览窗口。
- 工程提交成功后不提供“退回启动器再开另一个工程”，避免隐含热切换范围。

### 2. 工程加载阶段与清理账本

| 阶段 | 主要动作 | 失败时撤销 | 必须保留 |
| --- | --- | --- | --- |
| Preflight | 读取描述/路径与支持版本 | 本次请求/临时读取状态 | 基础服务、UI/内置资源 |
| BindProject | 建立当前工程与配置快照，确定根/启动场景 | 清当前工程、恢复路径/配置快照 | 原启动器主题/窗口 |
| MountAssets | 项目域、数据库、DDC、依赖与资源任务 | 停任务、移除项目域/句柄/缓存绑定 | Engine/Editor registry 身份 |
| RuntimeServices | 物理、脚本、音频、SceneMgr/GameUI 等实际依赖 | 按真实依赖反向清理、解绑全局回调 | 基础图形/输入/UI |
| LoadScene | 加载 startup scene 与实际引用 | 释放场景和 GPU 引用、drain | 启动器仍可绘制 |
| EditorServices | 项目插件、watch、automation、工作区所需业务 | 关 listener/pipe/watch、drain 插件任务并卸载 | 公共基础服务 |
| CommitWorkspace | 建立工作区、首个有效帧、发布成功 | 未提交则撤销本次工作区与服务 | 启动器恢复入口 |

创建顺序与销毁顺序要结合实际服务相互依赖核实，尤其插件回调与场景资源。
使用显式阶段记录/RAII owner，不能在每个 catch 复制一套不同清理代码。
初始化结果返回阶段、稳定错误码、消息及路径，UI 显示真实错误；不吞异常后继续进入 WorkspaceReady。
预期内的可恢复失败与设备丢失/不可恢复基础层错误分开；基础层损坏时明确失败退出，不伪装还能重试。

### 3. 配置、场景与线程交接

- 区分基础窗口/UI 配置与项目运行配置，加载项目前保存需恢复的实际状态。
- 无参启动器打开工程：优先工程 descriptor 的 startup_scene，不使用其他项目上次保存的场景。
- 有路径入口：保留已支持的 --scene 最高优先级与既有配置兼容；记录当前实际 fallback，不能静默更改旧语义。
- 明确 engine config、editor config、工作区/Dock、缓存和 resource roots 的来源与保存资格。
- 无工程/半初始化/失败回滚时禁止保存工作区和项目成功状态；不得覆盖用户原有配置。
- 应用项目多线程渲染、窗口/输出尺寸等设置前先完成 render/main/GPU 同步，再切换对应模式。
- 窗口/设备保留，但工作区 resize、SceneView 输出及输入坐标必须更新；不能只改 desc 而不改实际 swapchain。
- 每个 watcher、automation pipe、插件、capture tick 和 LayerStack 订阅都有 owner；失败重试不得重复注册。

### 4. 可响应加载与成功提交

将耗时加载拆为可观测阶段，在阶段之间处理 UI/关闭请求，显示阶段名称和不确定进度。
只把确认线程安全的文件/准备工作放任务系统；场景、GPU、注册和 UI 仍在其规定线程。
不显示假百分比。单个同步阶段仍可能阻塞时，记录实际时长和限制；
若阻塞导致无法满足正常加载时 UI/关闭可响应的验收，继续拆分该阶段，不仅用进度文字遮盖。

提交条件：工程、必要资源、startup scene、必要业务服务和工作区创建成功，并完成首个有效工作区帧。
成功后关闭/注销启动器 Widget 与任务回调，更新最近成功记录，再启用工作区持久化。
加载中启动器可显示覆盖状态，但不得提前销毁唯一错误恢复 UI。
最近列表写失败只给非致命诊断，不回滚已进入的工作区。
项目 autoload 插件的可选/必需失败语义沿用现有约定，不能把所有可选失败升级成整体失败。

### 5. 回滚与恢复

停止接收本请求的工作 → 取消/等待任务与订阅 → 关闭本次 Editor/插件业务 →
停止并释放场景与运行服务 → 等待 render/GPU 消费结束 → 释放项目资源/句柄 →
卸载项目域与当前工程 → 恢复基础配置/主题/输入焦点 → 显示阶段错误。
实际顺序可随已确认依赖调整并记录；释放 GPU consumer 时其 allocator/resources/device 必须仍存活。

ProjectManager::OpenProject 会创建目录，资源路径可能改变全局状态；不能只 reset _project 就宣称完整回滚。
验证 registry、mount、shader/cache 根、静态场景/相机指针、LayerStack、服务订阅和任务计数恢复到基线。
失败打开既有工程可能留下已有流程生成的合法缓存，不承诺磁盘事务回滚，也不能删除用户原有文件。
新工程创建已提交时始终保留，只回滚运行时激活。

## Validation

| ID | 场景 | 判定 |
| --- | --- | --- |
| H1 | 最近/浏览打开既有工程 | 同 PID、同 device/UI 基础实例进入可编辑工作区 |
| H2 | 创建并打开 Empty | 工程/场景正确，真实工作区首帧，最近列表仅此时更新 |
| H3 | 描述/挂载/资源/运行服务/场景/必要插件/工作区阶段失败 | 对应清理完成，基础层仍可绘制，阶段错误准确 |
| H4 | 每个可恢复失败后打开另一有效工程 | 不仅“返回窗口”；实际成功且无旧场景/挂载/回调残留 |
| H5 | 加载中重复点击/关闭/可取消阶段取消 | 请求唯一；在安全点响应，无挂起任务和进程 |
| H6 | 有路径及 Batch 初始化失败 | 原报告/退出码契约，无新 GUI |
| H7 | 多线程开关、窗口尺寸、场景参数与旧配置 | 应用/恢复正确，输入与 render frame 无死锁 |
| H8 | 成功后正常退出 | Scene/插件/UI/GPU 依赖销毁顺序正确，已提交新工程保留 |

至少执行 5 次“可恢复失败 → 有效工程成功”独立进程场景，覆盖不同阶段；
资源/订阅数量以相同稳定点比较，排除内置合法缓存增长后解释差异，不用 GPU 内存曲线单独证明无泄漏。
故障注入验证实际生产加载/回滚路径，不只测试独立模拟状态机。
每例记录 PID、阶段序列、请求 ID、根/场景、计数、配置快照、退出码和证据。完成后 build-debug。

## Acceptance Criteria

- [x] H1–H8 完成；所有可恢复阶段均有回滚后实际成功打开的证据（`F:/AiluEngine/TestArtifacts/EditorProjectLauncher/M5-handoff-final/suite_summary.json`，14/14 用例通过）。
- [x] 基础设备/UI 不重复初始化；项目服务、回调、场景与挂载无残留（同 PID 与同一 `GraphicsContext`/`UIManager`/`ResourceMgr` 实例指针对比通过）。
- [x] 明确提交点、最近列表更新时间、配置保存资格、插件可选/必需失败语义（仅首个有效工作区帧渲染完成后提交、记录 `RecentProjectStore` 并开放 `EngineConfig`/`EditorConfig`/Dock 保存资格）。
- [x] 真实加载状态和安全关闭可用；加载阶段按帧推进，Preflight 线程与阶段间支持取消，关闭时先取消/回滚并排空后退出（同步单阶段初始化内仍不中断）。
- [x] 自动化失败语义与显式 `--scene` 兼容，正常退出通过（`--scene` 仅Direct路径覆盖且保留最高优先级，启动器 handoff 使用工程 descriptor 的 `_startup_scene`）。
- [x] `build-debug`、实际架构事实、progress/diff 检查完成（2026-11-18）。

## Handoff

M3/M4 前置门槛按本轮用户明确指示暂时放行以推进并完成 M5 实现与 H1–H8 独立验收；M3/M4 仍保留真实 `IN PROGRESS` 状态，进入 M6 前需补齐 M3/M4 剩余验收项。


