# M0 — Standalone Player Bootstrap 与基线路径隔离

**Prerequisite**: none (first milestone). **Deliverable**: Player 不再假设存在 Editor 项目/源码目录；能用手工准备的最小只读数据目录独立启动。**Do not start M1 until M0 PASS.**

## Purpose

把构建系统最基本的不变量提前落实：`Player.exe` 复制到全新目录后可以通过其旁边的启动配置找到引擎资源、项目资源、启动场景和适当的运行时配置；不再被编译期源树路径或 `ProjectManager::OpenProject("")` 阻断。

## Scope

- 审计/修正 `PlayerApp -> Application -> ProjectManager -> ResourceMgr -> EngineRuntime -> SceneMgr` 初始化路径。
- 明确 Editor/Player 两种启动上下文：Editor 依赖真实 `.ailuproject`；Player 依赖发布目录内**只读** runtime project context。
- 清理启动场景硬编码，使用版本化 `player.json`，支持 engine/project 相对 mount。
- 修正资源根路径被二次覆盖、发布模式写入源码/资源目录、无意义 DDC 初始化；增加启动失败诊断。
- 在没有发布 manifest 的情况下，使用**手工构造的最小兼容数据目录**测试运行时 mount；M2 再接 Manifest。

## Non-goals

此阶段不收集依赖、不 Cooking、不设计 GUI、不自动发布任何真实项目、不做 Pak/VFS；**不得**为了过关把本机 `.ailuproject` 绝对路径写入 Player 启动文件。

## Architecture Constraints

- 保持 `ApplicationInitContext` 默认行为不变，Editor / 已有测试不回归；`_require_project` 目前虽然存在但未真正生效，修改前核对所有使用点。
- Player 应保有可查询的 `ProjectManager` / 项目元信息上下文（尽量避免现有 `CurrentProject()` 调用点空指针），但不能调用需写源文件的 Editor 初始化。
- 推荐方案：`ApplicationInitContext` 增加明确 `kPackagedPlayer` 启动模式或同等标志；`ProjectManager::OpenRuntimeProject(...)` 创建**内存中的只读 Project 描述**，无需 `.ailuproject` 文件也无需 `PrepareProjectDirectories()`。如审计显示更小的可靠方案，可先记录 Decision Log 再选型。
- `Application::GetAiluRoot()` 适合 Editor/源树测试，**不适合**运行时发布目录根的唯一确定方法；Player 使用 EXE 所在目录 + launch config 相对路径。
- 只读资源输入与可写缓存/日志/存档路径分开，不在 `Data/Project` 创建 `Library/Intermediate`、不回写 AssetDB。
- 任何失败必须返回非零并留下诊断，而非加载某个默认测试场景后“看似成功”。

## Baseline

- `Player/Src/PlayerApp.cpp`：`LoadLaunchConfig` 读取 `resourceRoot` 与 `startupScene`，并先调用 `ResourceMgr::ConfigEngineResRoot()`；后续 `Application::Initialize(desc)` 使用默认空 `_project_file_path`。
- `Application.cpp`：初始化阶段无条件 `ProjectManager::OpenProject(init_ctx._project_file_path)`，之后又 `ConfigEngineResRoot(GetAiluRoot()+L"Engine/Res/")`。
- `Player/CMakeLists.txt`：通过 `file(GENERATE)` 和 `player.package.json` 硬编码 `WaterTest/empty_scene.almap`；CMake 定义的 `AILU_SOURCE_ROOT` 会影响 `GetAiluRoot()`。
- `ResourceMgr::Initialize(bool cpu_only)` 固定创建 DDC、加载 engine/editor/project AssetDB，编辑器行为与发行行为尚未明确隔离。
- 以上为 GitHub 静态审阅，尚无启动/编译证据，执行时重新核对。

## Target Outcome

`Player.exe` 运行时仅根据 `player.json`、EXE 目录和给定 `Data` 目录构造：`engine:// -> Data/Engine`、`project:// -> Data/Project`；能在资源齐全的最小样例里加载 startup scene；故意改错路径/场景则启动失败且输出清楚原因。Editor 原有项目打开逻辑未受损。

## Relevant Files

- `Player/Src/PlayerApp.cpp`, `Player/Inc/PlayerApp.h`, `Player/Src/PlayerMain.cpp`。
- `Engine/Src/Framework/Common/Application.cpp`, `Engine/Inc/Framework/Common/Application.h`, `Engine/Src/Framework/Common/ResourceMgr.cpp`。
- `Engine/Src/Project/Project.cpp`, `Engine/Src/Project/ProjectManager.cpp`, `Engine/Inc/Project/{Project,ProjectManager,ProjectDescriptor}.h`。
- `Engine/Src/Framework/EngineRuntime.cpp` / 实际 EngineRuntime 入口；`Engine/Src/Scene/Scene.cpp`；`Player/CMakeLists.txt`；`Test/CMakeLists.txt`。

## Milestones

当前执行 **M0**，任务顺序：M0.1 基线复现 → M0.2 runtime bootstrap → M0.3 配置/路径安全 → M0.4 独立 Player 验证。四步均通过，才进入 M1（见 README）。

## Design / Implementation Steps

### M0.1 — 固定基线并复现缺陷

1. `git status --short`、`git rev-parse HEAD`，记录实际提交及本地改动；不得覆盖未提交工作。
2. 查找所有 `ProjectManager::CurrentProject`、`GetProjectRootPath`、`GetAiluRoot`、`ConfigEngineResRoot`、`ConfigProject` 和 AssetDB 初始化调用，写一张启动时序图到测试记录。
3. 使用仓库已有 `CMakePresets.json` 的 `player-debug` 或 `package-player-debug`，先构建当前 Player；记录配置、命令、exit code。可用命令示例：`cmake --workflow --preset package-player-debug`。
4. 复制 Player 及必要 DLL 到临时**与 repo 不同的路径**；使用最小 JSON，启动并记录错误（退出码/日志）。先有失败基线再改代码。
5. 特别检查早退失败的 cleanup：`LogMgr::Init`、`Application::Initialize` 半初始化后是否可以安全退出；不借改需求大规模重写生命周期。

### M0.2 — 明确且实现 Runtime Bootstrap Mode

1. 为 Player 选择显式初始化模式：优先 `ApplicationInitContext::_runtime_mode`/`_host_mode`，不要靠 `_project_file_path.empty()` 自动猜测；默认保持 Editor 语义。
2. 在 `ProjectManager` 提供只读 `OpenRuntimeProject()`（推荐）或等价轻量 context；需创建 `CurrentProject` 可查询的 descriptor/root 信息，但跳过新建资产/Library 文件夹和 project 保存。
3. Runtime descriptor 的最小字段：project guid/name（来自发布信息）、逻辑 project assets root（`Data/Project`）、startup scene、只读标志、可写用户数据 root（单独）。不得伪造与另一个已存在项目 GUID 冲突。
4. `Application::Initialize` 按模式分支：Editor 调 `OpenProject(path)`；Player 调 runtime bootstrap；其余 ObjectRegister、EngineRuntime 生命周期尽量复用。
5. 如果 `EngineRuntime`、脚本或其它模块需要完整 Project，列出字段/用途，逐项选择运行时合法默认值，而不是用 null 忽略崩溃。
6. 确认 `ResourceMgr::Initialize` 在包内只做只读 AssetDB（M0 临时兼容 DB）与运行时资源创建，不初始化可写 DDC/资源导入缓存；`Finalize` 不回写发行 DB。

### M0.3 — 配置 Schema 与路径优先级

建议启动 JSON **v1**（M2 继续扩展）：

```json
{
  "version": 1,
  "assetMode": "loose_compat",
  "engineRoot": "Data/Engine",
  "projectRoot": "Data/Project",
  "startupScene": "project://Scenes/main.almap",
  "windowWidth": 1280,
  "windowHeight": 720,
  "developmentMode": true
}
```

1. `PlayerApp::LoadLaunchConfig` 校验字段类型/必要字段，解析相对路径时以**可执行文件所在目录**为基准，而不是进程工作目录。若 `GetWorkingPath()` 确认返回 EXE 路径，可以复用，但必须有测试覆盖从任意 cwd 启动。
2. 拒绝 `..` 穿越、网络/盘符绝对路径以及逃出包的符号链接/重解析点；Debug 外部资源调试例外只能放在明确的 dev-only 开关里，不作为发布默认行为。
3. `engine://`、`project://` 映射在 ResourceMgr 中初始化一次，之后不得被 `GetAiluRoot()` 二次覆盖。`editor://` 在 packaged mode 不挂载。
4. 将旧 `resourceRoot` 作为临时兼容字段仅限 Debug legacy 模式；**包的新契约为 `engineRoot/projectRoot`**。不默默把 `WaterTest/...` 当做缺失字段默认值，缺失 startup scene 要报错。
5. 禁止 `Application::Initialize` 默认覆盖由 Player 指定的 `EngineConfigPath`；不能直接复制带 Editor/debug-only 配置的完整 `Editor/EngineConfig.json` 为未来 Release 契约。
6. 将路径解析封装在一个确定位置，单元测试验证 normalizing、前导分隔符、重复 `..`、错误类型、JSON 缺字段等情况。

### M0.4 — 最小测试 fixture 与安全关闭

1. 在 `Test/` 增加小型 `PlayerBootstrapSmoke`（名字按已有测试约定）并生成临时目录：`<tmp>/StandaloneFixture/Player.exe + DLL + player.json + Data/Engine + Data/Project`；M0 可使用测试 fixture 内固定资源，不依赖发布工具。
2. 若现有 Scene 对 GPU 有前置要求，将静态 config/mount 测试与真正 Player 图形启动测试分开；后者指定 Windows/DX12 可用 GPU/桌面环境，不能把静态测试视为图形验收。
3. 加载真实的最小 `.almap`、必要资源与最小 AssetDB：若当前 ResourceMgr 强制加载固定路径的 AssetDB，则创建只读 compat 数据。日志中记录实际 resolved roots，允许测试明确断言不包含 repo 路径。
4. 在可用 GPU 环境启动，确认 scene/camera 选择有效；若无 camera，记录 fallback 行为且必须可解释；退出无崩溃。
5. 从另一个 cwd 用绝对 EXE 路径运行；挪动整个 fixture 到新目录后再次运行。
6. 配置错误（缺 `player.json`、缺 scene、错误 root、无效 JSON）必须给出非零退出/可读错误，不能静默成功。

## Test Matrix / Validation

| Test | Expected |
|---|---|
| Editor 原有打开 `.ailuproject` | 无变化，原有测试通过 |
| 独立 Player，EXE 目录不在源码树 | startup scene 成功加载，至少 1 帧渲染或可证明的真实渲染完成 |
| 任意 cwd 启动 | 路径始终以 EXE 目录为基准 |
| 搬迁到不同绝对路径 | 无需修改 JSON，仍可启动 |
| 不存在启动场景 | 非零退出并指出路径/GUID |
| 缺资源根/配置 | 非零退出并指出失败字段 |
| 尝试资源根 `../../outside` | 拒绝并不读取包外文件 |
| 无图形环境的单元测试 | config/mount/错误分支均可验证；图形 smoke 另记 blocked |

## Acceptance Criteria

- [ ] 记录 pre-fix reproduction 与本地 commit；证明后续修改针对真实问题。
- [ ] Player 通过显式 runtime init context 初始化；无空 `.ailuproject` 访问、无 Editor-only mount 依赖。
- [ ] `engine/project` 两个 mount 均能正确解析；`AILU_SOURCE_ROOT` 不影响 release runtime file resolving。
- [ ] 只读包内不存在无意的 AssetDB/Library/DDC 写入；日志/用户数据可写路径独立。
- [ ] `player.json` 必填字段/错误路径有具体诊断；不再硬编码 WaterTest fallback。
- [ ] 单元测试 + Editor regression 通过；可用 GPU 时独立 Player 启动、真实场景加载并渲染成功。
- [ ] `progress.md` 有测试命令、exit code、artifact/fixture 位置、失败或 PASS 结论。

## Common Failure Modes / Troubleshooting

- **只改 `_require_project=false`**：当前 Application 可能没有检查它。查实际分支，不可凭字段存在就宣布通过。
- **在 Player 先 `ConfigEngineResRoot`**：Application 可能再覆盖。核对初始化最终值和 ResourceMgr mount creation 时机。
- **依赖 `GetAiluRoot()`**：源码编译宏在 Release 仍可能指向旧仓库。测试必须在不同绝对路径运行。
- **跳过 ProjectManager 造成空指针**：审计所有 `CurrentProject()`；偏向内存只读 runtime Project，而不是大面积到处加 null guard。
- **未检查 SceneMgr::OpenScene 结果**：不要仅依赖日志；确保场景实际成为 active scene，渲染或可核验资源加载发生。

## Current Milestone

M0 — Player Bootstrap；进入状态由 `progress.md` 记录。

## Progress

执行期间仅在 `progress.md` 标记完成的子任务与代码文件，本文不维护第二份进度真相。

## Decision Log

启动模式和 RuntimeProject 初始化方案如果不同于本文推荐，先写入 `progress.md` 并解释兼容性原因。

## Surprises & Discoveries

记录当前项目初始化中每个不可无损绕开的强依赖，和原有执行顺序与本文不一致之处。

## Validation

保留精确编译命令、输出/退出码、包搬迁路径、任意 cwd 启动证据、错误分支日志；图形启动必须在真实 Windows GPU 环境验证。

## Known Follow-ups

M1 的依赖闭包、M2 的 Manifest 和 M3 的 DDC Cook；M0 不提前实现它们。

## Outcomes

仅当所有 Acceptance Criteria 通过并有可复核 Evidence 时写 M0 PASS，解锁 M1。

## Resume Protocol

下次只读 `README.md`、`progress.md` 与本文；从首个未完成的 M0.X 任务继续并复核工作树和最后测试。
