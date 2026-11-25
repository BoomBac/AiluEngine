# 并行开发协议（所有任务强制遵循）

## Purpose / Scope

本协议只用于 S1–S7 外围开发；核心引擎由维护者掌控。每个任务是独立交付单元，不以其他任务先完成为前提。
遵循根目录 `AGENTS.md`；本协议进一步收紧写入权限，不替代仓库的构建、测试、UI 及代码风格规则。

## Architecture Constraints

### 1. 写入权限（deny by default）

- 任务 README 的 **Write Allowlist** 是唯一生产源码写入范围；未列出的文件只能读。新增文件也必须在允许目录内。
- 禁止修改 `Engine/Inc/**`、`Engine/Src/**`、`Player/**`、`AiluMath/**`、`AiluHeadTool/**`、`Plugins/**`、`Engine/Ext/**`、`Engine/Res/**`，除非维护者另行批准独立变更。尤其禁止 RHI、RenderGraph、Renderer、RenderPipeline、Scene/ECS、AssetRegistry、ResourceMgr、ThreadPool/JobSystem、反射、序列化、资源生命周期等契约变化。
- 共享文件由集成者独占：根 `CMakeLists.txt`、`CMakePresets.json`（若存在）、`Editor/CMakeLists.txt`、`Engine/CMakeLists.txt`、`Test/CMakeLists.txt`、`Tools/CMakeLists.txt`、`AGENTS.md`、EditorApp/EditorLayer、全局菜单/窗口/AssetEditor 注册、共享 UI 控件/主题/布局、AutomationRegistry、公共脚本、`.github/workflows/**`、`Doc/architecture/**`、其他 ExecPlan 的 progress。任务不得直接提交对这些文件的修改。
- 公共接入需在任务目录 `integration-request.md` 中记录精确文件、上下文、最小 diff、调用方向、测试命令、回滚及冲突风险。纯注册/CMake glue 可提交为待审 patch 文本，不得混入任务功能提交。任务自身可在自有目录增加 CMake fragment、独立 runner 或临时 harness；若必须通过共享构建接入才能验证，应申请集成者批准的临时 patch，在私有 worktree 应用并记录，最终交付前还原，不能假称集成后已经验证。
- 不为局部便利增加全局 Manager/Singleton、新线程框架、新资源管理、新 UI 框架。新依赖、外部下载、系统级写入、公共 API 和格式更改一律先批准。既有格式只能兼容消费，不能改变 producer。

### 2. Git Worktree 与构建隔离

以维护者选定的共同基线 SHA 创建独立分支，以下 PowerShell 示例从主仓库执行（先确认磁盘空间及路径）：

```powershell
$base = git rev-parse HEAD
$wt_root = 'F:\AiluEngineWorktrees'
git worktree add -b ai/s1-test-platform "$wt_root/s1" $base
git worktree add -b ai/s2-shader-tools "$wt_root/s2" $base
git worktree add -b ai/s4-asset-doctor "$wt_root/s4" $base
```

其他任务按同一方式命名 `ai/s3-asset-editors`、`ai/s5-game-samples`、`ai/s6-build-release`、`ai/s7-diagnostics`。必须先把本任务计划目录和协议放入 worktree（建议维护者先提交文档作为共同基线）。不得在主工作树中运行多个实现 Agent；不得 reset/clean/stash/rebase 其他任务分支或未提交内容。每个 milestone 单独 commit；不得自动 push、merge、force-push。检查 `git status --short`、`git diff --name-only <base>...HEAD`，另检查未跟踪文件及暂存区，防止超范围修改。

- 在每个 worktree 检查实际 preset、CMakeCache、生成文件、bin、SDK 及 DDC 输出路径。默认执行仓库要求的 `cmake --build --preset build-debug`；若 preset 指向共用绝对目录，停止构建，先申请独立本地 preset/配置方案。禁止使用 `build-develop`。共享 SDK 安装目录只读，不并行执行 setup。
- 每个 worktree 需要的 submodule/依赖由维护者准备；不可盲目复制或覆盖共享 SDK。build、bin、generated code、runtime config 必须物理隔离，必要时任务专属 staged executable。
- 编辑器运行时 project、AssetDB、Cook/DDC、layout、config、log、pipe/session id、fixture、package 输出必须分别隔离。不能使用真实 AiluTestProj、共享默认 Editor 配置、全局 MCP session 或其他任务的进程。启动前验证路径及 PID；只终止自己启动的进程。
- 测试产物统一 `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\Sx\<run-id>\`。不同 milestone/run 不覆盖；日志、截图、缓存、fixture、构建/验收报告不得提交到 Git。测试产物根不等于构建目录，后者仍需独立。

### 3. 并行调度与独占资源

- CPU-only 编写与测试可并行（留出机器余量，避免七个全量编译同时运行）。同一机器的 GPU 性能测量、真实 Editor 桌面输入、Player 视觉验证、全局工具安装为独占时段。
- 在 `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\_locks\` 下采用维护者统一协调的独占预约；可实现 OS 文件独占锁（不允许仅靠检测文件存在），锁内记录 task/run/PID/机器；异常退出释放，过期锁先人工确认。无锁机制时由维护者串行安排，不得自行抢占。GPU 性能测量期间其他 GPU workload 停止；实际 Editor/Player 测试必须确认没有别的 session 占用共享桌面/pipe。
- CPU offline 优先，S3/S5/S6/S7 的实际 GPU/Editor 验收分时。若暂时无法取得独占环境，记录 BLOCKED 或 WAITING_FOR_RESOURCE，不跳 milestone、不降低标准。

### 4. 跨任务数据边界

| 边界 | 唯一拥有者 | 其他任务只消费 |
|---|---|---|
| 通用 test manifest、runner、通用结果报告 | S1 | S2–S7 可交付 manifest fragment，不依赖 S1 |
| Shader 源码 metadata / 编译 / 反射 / 静态变体 | S2 | S7 不改 Shader 工具 |
| 单资源编辑、Asset Editor 内预览 | S3 | S4 只发导航请求；S7 不改预览 |
| 跨资源健康扫描、引用与占用分析 | S4 | S3/S6 不复制扫描逻辑 |
| 样例项目、游戏行为 oracle、模板 | S5 | S1 调度、S6 可读取报告，不写 fixture |
| 构建历史、发布验证、安装及 crash bundle | S6 | S4/S5 只调用既有 CLI/读报告 |
| Benchmark/FrameCapture/运行时诊断消费 | S7 | S1 负责调度，不解释性能契约；S2 不改运行时 PSO 分析 |

所有交接优先采用既有文件格式或只读 JSON/CLI；不建立共享新 DLL、强制服务或跨任务编译依赖。新增格式以各任务自有目录为命名空间，version 明确、字段可选性明确，缺失值不是 0。M0 确认 producer 实际字段后再写 adapter；没有可靠数据就标不可用。

### 5. 验收及变更控制

- M0 锁定实际 SHA、工作树状态、现有功能与 oracle，先固定 acceptance fixtures；记录 baseline 已失败项。每阶段按最小充分原则验证，随后 `build-debug`（纯 Python/TS 工具另执行自身测试，若不影响 C++ 可在进度注明 Engine 构建 N/A）。
- 每个 milestone 必须 PASS 才能开始下一阶段。FAIL、BLOCKED、WAITING_FOR_RESOURCE、USER_SKIPPED、NOT_RUN 都不是 PASS；N/A 只能用于事先证明不适用的单个检查，不能代替必需 Gate。缩小 scope 或豁免必须由维护者明确批准并记 Decision Log。不得修改 oracle、放宽阈值、删除失败 case 来取得 PASS。
- UI 任务先读 `Doc/architecture/ui-design-system.md`、`ui-layout.md`、`Doc/editor-theme-visual-validation.md`；B1 Light/Dark 都要核验实际画面/交互，不能用静态截图替代真实输入。渲染/性能任务使用相应 `.agents/skills/ailu-render-frame-validation/SKILL.md`、`ailu-performance-profiling/SKILL.md`。编译、运行、capture、数值、视觉验收分别记录。
- 公共接口缺口：写 `feature-requests.md`，包含现有 API 证据、最小复现、需求、建议最小接口、ownership/lifetime/threading 影响、备选降级、需要谁批准；不擅自实施。若阻塞 Gate，停止该阶段等待决策。
- 每个任务交付维护者指南：Public API、Ownership、Lifecycle、Threading、Data Flow、Dependencies、Failure Behavior、Removal、Validation。禁止把大量实现代码或临时日志复制到文档。默认变量 snake_case、成员 `_snake_case`、静态 s 前缀、常量 kCamelCase、类型/函数 PascalCase、160 列；遵循 AGENTS，不全仓格式化。

## Integration / Resume Protocol

1. 维护者先核查各分支 write allowlist、测试证据和 integration request，确认无核心改动。按独立模块逐个 cherry-pick/merge（由维护者执行）。
2. 优先接入 S1 的独立 runner（不是其他任务前置条件），再 S2/S4、S7 离线工具，后 S3/S6 Editor 接入、S5 模板入口。S1 最后统一登记其他任务 fragment。顺序可随实际完成情况调整，但共享注册必须由同一集成者串行处理。
3. 合并每个分支后检查冲突、完整 build-debug、该任务 smoke 和相关相邻模块回归；Editor/GPU 检查按独占预约。失败回滚该分支及对应 glue，不扩大修复范围。
4. 最后更新长期架构文档、现有 BuildPipeline/GameUI 等真实进度（仅基于证据），生成集成报告，记录不可用检查及后续事项。
5. 实现 Agent 恢复会话只读 `AGENTS.md`、本协议、本任务 README、progress、当前 milestone 和对应源码；不读取其他任务全部文档；共享接口请求交维护者处理。
