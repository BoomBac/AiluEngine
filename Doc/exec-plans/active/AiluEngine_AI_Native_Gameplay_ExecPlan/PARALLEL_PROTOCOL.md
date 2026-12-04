# 多 Worktree 并行开发协议（强制）

## 1. 调度与写入边界

采用主会话（Integration Agent）+ S1 Physics、S2 Animation、S3 UI 三个独立实现会话。S0 的共同基线 commit 完成后再分支，三者各自串行执行自身 milestones；彼此无生产代码编译依赖。共享文件由集成者独占，必要的本地验证 glue 必须被明确授权且不进入领域交付提交。

| 领域 | 可修改（严格以实际路径及 M0 审计后的清单为准） |
| --- | --- |
| S1 | `Engine/{Inc,Src}/Physics/**`；`Framework/Script/ScriptPhysics2D.*`, `ScriptPhysics3D.*`、物理专属新脚本 facade；`Engine/Src/Assets/ScenePhysics3D.cpp`、仅物理专用资产文件；物理专属 ComponentEditor、`Editor/{Inc,Src}/Automation/` 中 `AutomationPhysics*`；S1 自己的测试、文档 |
| S2 | `Engine/{Inc,Src}/Animation/**`、`ScriptAnimator.*`、动画专属资产 handler/artifact；`Editor/{Inc,Src}/Editors/Animation*`、AnimatorComponentEditor、`AutomationAnimation*`；S2 自己的测试、文档 |
| S3 | `Engine/{Inc,Src}/UI/**`（原则上只扩展 game UI/公共控件必要能力，不改 Editor Dock 行为）、`WidgetAsset.*`、`ScriptUI.*`；`Editor/{Inc,Src}/Editors/Widget/**`、`AutomationUI*`；S3 自己的测试、文档 |
| 集成者 | `AutomationRegistry.*`, `AutomationReadModel.*`, `AutomationContentService.*`, `AutomationWriteService.*`, `AutomationGameplayService.*`, `AutomationAssetService.*`, `AutomationReflectionService.*`；`GameplayRunSession.*`、`Component.h/.cpp`、`Scene.*`、`EntitySerializer.*`、`PrefabSystem.*`、`AssetDocument.h`、共享 asset handler 注册/BuildAssetGraph、ScriptSystem/ScriptEntity、全局 Inspector 注册、Application/EngineRuntime、全局 CMake、公共脚本/架构文档及根 progress |

表中路径 `Framework/Script` 以 `Engine/{Inc,Src}/` 为前缀。领域新增文件和对应 generated 输出限定在自己的范围；新增 CMake 源/target 或 AHT 注册必须申请集成者。`Engine/Ext`、RHI、RenderGraph、Renderer、现有线程/分配器等非范围文件只读。若文件由多个领域共用（例如某个生成的全局 Lua 绑定），即归集成者。S3 对公共 UI 底层的改动先记录影响与 Editor 回归，不能借此重构 Dock、主题或基础布局系统。禁止对其他分支文件、其他 Agent 项目、公共依赖进行写入。

## 2. 公共接入与交接（避免冲突而不引入过度抽象）

S0 先确认现有扩展方式，确有必要才修改共享 dispatch：领域函数返回 typed result/现有 AutomationValue，由公共入口简单转发。不要发明通用插件注册框架或统一所有资产 schema。优先共用现有错误、校验、事务、引用解析器及 handler；领域验证和算法在领域模块中。

未由 S0 预接入的公共文件修改：

1. 在自己目录建立 `integration-request.md`（可多项，编号 `Sx-IR-001`）；列真实路径、当前 baseline、最小修改/可应用 diff、原有调用语义、为何现有接口不够、影响及回滚、测试与所需 owner 决策。
2. 集成者审查、分配 API/文件/字段所有权，明确 `APPROVED/REJECTED/NEEDS_CHANGE`，不能自认为通过。如果该公共变更阻塞 gate，则停止该 gate 的推进，等待批准；其他 worktree 可继续各自工作。
3. 如果领域本地必须使用公共 glue 进行验收，允许在自己的 worktree 通过审过的 patch 做临时修改。记录 patch/hash、原始状态、真实构建/测试；禁止把 patch 混进领域功能 commit，禁止提交工具管理的 CMakePresets bridge。仅恢复本任务亲自添加的临时修改（检查 git diff，保持用户其他改动），不要用 reset/clean/stash 全树。
4. 如果 glue 成为持续必需的契约，优先由集成者形成明确的共享 commit；同步须由集成者协调，所有分支显式记录新依赖及 commit，避免多份同一改动。可选择 cherry-pick approved shared commit 至各分支、合入时跳过重复共享 commit；或者始终以可复现临时 patch 验证，合并阶段统一施加。每个 request 只选一种，记录 provenance。
5. 最终交付：领域功能 commit、自己的测试/fixture 源代码、progress、integration requests、临时 glue 证据、已知限制/指南。独立通过仅代表该 worktree 的实际配置；使用临时 glue 的检查通过时，Gate 状态仍记 `PASS`，另记 `validation_context=approved_glue` 及 patch hash；必须全部必需检查 PASS 才允许进入下一阶段；未验证合并态不称集成 PASS。

模板：

```markdown
### Sx-IR-001
Status: PROPOSED
Target files / owner:
Current baseline / evidence:
Need and minimal diff (attach patch text):
API / threading / lifetime / serialization impact:
Compatibility / alternatives:
Test commands and expected result:
Rollback / dependencies:
Approval / approved SHA or patch hash:
Local validation receipts:
Integration resolution:
```

## 3. Worktree 与环境隔离

复用 `Scripts/Parallel/PeripheralWorkspace.ps1` 和 `Peripheral.Common.ps1`，禁止另建一套 workspace 管理器。当前脚本要求 suite 是 `F:\AiluEngine\Parallel` 的直属子目录、PS 7.2+、可用本地 SDK/Jolt 版本及 FreeType 2.13.3 provider；初始化会复制共享只读 provider。实际命令以本地脚本为准。

**特别注意**：当前实现会复制旧 `AiluEngine_AI_Peripheral_Sprint` 文档并生成其 task name 映射。为避免启动旧任务，使用 `native-physics` 等非 `s1/s2/s3` 前缀任务名，在各 worktree 直接打开本计划中已提交的 README。`START-HERE.md` 只当环境指引；其旧任务文档/权限不适用于本任务。S0 已提供 `-plan_relative_path` / `-task_readmes` 最小参数化（默认保持旧行为），不改 SDK/锁/清理机制；必须验证旧用法没有被破坏。不要伪造旧目录以让脚本通过。

S0 完成源码契约、文档 commit 后，由主会话运行（PowerShell，示例以 F 盘现有布局为准；替换实际 repo/provider，先确认路径和空间）：

```powershell
$repo = 'F:\AiluEngine'
$tool = Join-Path $repo 'Scripts\Parallel\PeripheralWorkspace.ps1'
$suite = 'F:\AiluEngine\Parallel\ai-native-gameplay-01'
$base = (git -C $repo rev-parse HEAD).Trim()
# HEAD 必须是选定的 S0 共同基线；不得隐式纳入未提交用户修改
& $tool -action Initialize -repo $repo -suite_root $suite -baseline $base -plan_relative_path 'Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan' -task_readmes @{ 'native-physics'='S1-physics/README.md'; 'native-animation'='S2-animation/README.md'; 'native-ui'='S3-ui/README.md' }
$tasks = @('native-physics', 'native-animation', 'native-ui')
foreach ($task in $tasks) {
    & $tool -action New -suite_root $suite -task $task
    & $tool -action Check -suite_root $suite -task $task
}
& $tool -action Status -suite_root $suite
# Configure 可以逐个执行；Build 不要三个全量同时跑
```

初始化不重复执行。若 suite 已存在，先读取 Status 和 manifest 确认正确基线；错误或部分创建记录 blocker，由集成者处理，不强行覆盖。默认实际分支名为 `codex/ai-peripheral/<suite-id>/<task>`，以 manifest 为准，不额外创建另一个同名 branch。

每个 Agent 在对应 `$suite/worktrees/<task>` 开启独立 Codex 会话，使用本任务 README+progress。测试走现有 wrapper：

```powershell
& $tool -action Check -suite_root $suite -task $task
& $tool -action Configure -suite_root $suite -task $task
& $tool -action Build -suite_root $suite -task $task -targets @('<actual-smoke-target>')
& $tool -action Build -suite_root $suite -task $task
& $tool -action Invoke -suite_root $suite -task $task -resource Cpu -command_path '<actual-test-exe>' -command_args @('<actual-args>')
# 仅当需要真实 Editor/MCP 验收，先 PrepareMcp；Editor 占用桌面锁，在另一个终端启动对应 MCP。
& $tool -action PrepareMcp -suite_root $suite -task $task
& $tool -action Editor -suite_root $suite -task $task
& $tool -action Mcp -suite_root $suite -task $task
```

构建 wrapper 内部为 `cmake --build --preset build-debug`；测试 target 和 executable/args 需从实际 CMake 与 manifest 解析，不照抄占位。不得使用 build-develop。未经确认不要从主仓库直接运行 worktree Editor；MCP 必须明确连接自己的 project/session/PID。不能使用共享的 AiluTestProj、默认布局/配置、全局 MCP session。禁止并行改写 SDK、FetchContent provider、生成文件或同一 build/bin。生成的 `CMakePresets.json` bridge/CMakeUserPresets.json 是本地环境，不入 commit；git add 必须按实际 allowlist，不用 `git add -A`。

现有 wrapper 的 artifact root 为 `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\<suite-id>\<task>\`，即使本任务名字不同也沿用该路径（不要直接改校验硬编码）。每个 milestone/run 建子目录；所有产物不入 Git。S4 集成证据单独写 `F:\AiluEngine\TestArtifacts\AI-Native-Gameplay\integration\<run-id>\`。

S0 已针对当前 Editor 补齐 wrapper 的 `--editor-user-dir <runtime>`，仅 cwd 不足以隔离用户状态；New 在基线含 Empty 模板时为项目准备独立 startup scene。现有 suite 的等价修正及来源记录在根 progress。

S0 要核对 worktree/index、submodule revision、CMakeCache/preset、生成代码、bin、project GUID/AssetDB、Cook/DDC、日志、MCP pipe/session、TEMP、runtime config 实际绝对路径。共享 SDK 只读，禁止修改依赖或在线 setup。脚本默认关闭部分可选渲染设施（Streamline/FSR/OIDN GPU/Tracy），若影响验收由集成者明确补充配置，不能声称所有生产配置已验收。

## 4. 资源调度与构建纪律

- 代码编写、静态分析、CPU-only 小测试允许并行，编译资源有限时优先单个全量 build-debug；初次预热/配置可顺序完成。默认脚本限制每任务 build jobs；不盲目提高或同时开三次全量构建。
- GPU、真实 Editor/Desktop 输入、视觉截图及 Player 交互验证采用现有 wrapper resource lock。若跨 suite 的锁不覆盖实际机器共享资源，集成者额外串行安排。禁止在独占时段直接旁路启动另一任务的 Editor。
- 未取得资源时标 `WAITING_FOR_RESOURCE`，不能将仅编译成功算 PASS。释放锁后继续当前 gate。只允许结束本任务拥有的 PID，禁止全局 kill Editor/Player。
- 每阶段先静态/小测试，再最小必要的 `build-debug`（可先目标增量）；阶段 gate 按仓库要求确认 build-debug，集成后完整构建。减少反复全量编译，不减少独立验收。

## 5. 任务启动提示（分别复制到对应 Agent）

**主会话：**

```text
你是 AiluEngine AI Native Gameplay 的集成者。只负责 S0/M0、共享文件所有权、批准并处理 integration requests、S4 集成和 E2E。先读 AGENTS.md、Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/{README.md,PARALLEL_PROTOCOL.md,progress.md,m0-common-contract.md}。在选定干净基线上完成 S0，使用既有 PeripheralWorkspace.ps1 创建三个隔离 worktree。不要在三个领域实现 Agent 工作时并发改动他们的目录。每个 gate 必须 PASS，保留真实证据；不自动 push、删除 worktree 或修改用户现有工作。
```

**S1 / S2 / S3 实现会话（替换占位为下面表格的任务）：**

```text
你只负责 <Sx>/<领域>，当前目录必须是对应的独立 worktree。读 AGENTS.md、本计划根 README/PARALLEL_PROTOCOL，再读 <领域目录>/README.md、progress.md 与当前 milestone。先验证共同基线、S0 PASS 及环境 manifest。只修改本领域 allowlist 内的代码/测试/进度；需要共享接入则提交 integration-request，禁止自行修改公共文件或其它分支。遵循现有架构和代码风格，优先简单直接、复用已有功能。每个 milestone 先测试再 build-debug，记录实际证据、提交该阶段；未 PASS 不进入下一阶段。不读取无关里程碑、不改用户工作树、不自动 merge/push。领域交付后通知集成者分支 SHA、验证、glue 和限制。
```

| Worktree/task | 领域目录 |
| --- | --- |
| native-physics | S1-physics |
| native-animation | S2-animation |
| native-ui | S3-ui |

## 6. 集成、清理与恢复

- 每个 milestone commit 前检查 `git status --short`、`git diff --name-only`、暂存区及未跟踪文件。交付时 `git diff --name-only <base>...HEAD`、`git log --oneline <base>..HEAD`、检查 shared commit 例外及生成文件来源；不包含缓存/SDK/presets/日志。
- 集成者逐分支 cherry-pick 或 merge，按明确的 shared glue 方案接入，冲突只解决实际责任边界，不改其它领域。完整回归通过才标 integrated。
- 不自动 push/force-push/rebase/reset 其它分支。回滚通过维护者的独立 revert 或未提交补丁回退，保留用户工作。
- 所有分支完成 E2E 并获维护者批准后才可 `-action Remove` 预览；实际 `-apply` 会归档再移除，不能自动执行。先保留分支、证据和归档验证记录。
- 任何新会话先读根/领域 progress，核对实际工作树 manifest、当前 commit、上次验证和 blocker，再恢复当前 milestone。
