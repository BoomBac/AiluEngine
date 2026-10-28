# M4 — Build CLI、Editor Build Profiles 窗口与自动化接口

**Prerequisite**: M3 PASS. **Deliverable**: `AiluBuild.exe` 单一构建入口，Editor 作为前端复用 CLI；可见进度/取消/日志/报告，供 Codex/Claude/CI 调用。**Do not start M5 until M4 PASS.**

## Purpose

把 M0-M3 验证过的建包能力变成日常工作流：一个可脚本化的 BuildTool，使用统一的 BuildRequest/Profile、稳定退出码和可机器解析报告；Editor 从既有项目 UI 调用相同命令，并复用 Output、Terminal、ProgressService、TaskService，而不是又建一套异步进程系统。

## Scope

- 新增 `AiluBuild` CMake target/executable；配置解析、工程路径安全、`build/validate/collect/verify` 等必要子命令。
- BuildPipeline orchestrator，协调 Validate -> Collect -> Cook -> (optionally build Player) -> Stage -> Verify -> Commit；可中止、安全清理。
- `--project`、`--profile`、`--no-build-player`、`--rebuild-assets`、`--report`、`--output` 等 CLI options，稳定错误码和详细输出。
- Editor Build Profiles 独立窗口：profile/platform/config、场景列表、additional assets、Build/Build&Run、Open Folder、进度/日志/失败详情。
- 可选独立 C# Windows Forms 前端：调用同一 `AiluBuild.exe`，覆盖常用 CLI 命令、项目/Profile 选择、输出目录、取消与结构化进度；不得复制 BuildPipeline 规则。
- Editor 使用既有 `EditorTaskService` 创建子进程、`EditorProgressService` 表示阶段进度、Output/Terminal 显示诊断，避免阻塞主线程。
- 结构化日志 JSON lines / Report、自动化回归 CLI、取消时的状态一致性测试。

## Non-goals

不引入大型可视化 Build Graph Editor、不直接复用 Editor 主进程已经加载的 GPU Object 做 Cook、不复制 Python/MSBuild 第二套构建逻辑、不做远程 CI/CD 管理 UI、不设计通用任务调度插件体系。

## Architecture Constraints

1. BuildPipeline 的业务实现必须可在没有 Editor UI、窗口和完整 GraphicsContext 的进程运行。
2. Editor 只是构建前端：修改 profile/启动 AiluBuild/查看进度和报告。CLI 与 UI 生成的阶段 DAG、闭包与 manifest 语义必须一致。
3. 不在 `EditorLayer.cpp` 长期堆砌大量 Build UI；新建独立 Dock window/controller，旧按钮改为打开窗口或调用当前 profile。
4. 不在 Editor UI 线程直接同步运行大型 import/cook；不调用 `ResourceMgr::SaveAllDirtyAssets()` 作为隐式操作。Dirty 资产：提示“保存并构建/取消”或明确构建已保存快照，不能静默忽略。
5. CLI 构建命令/路径全参数化，不把用户给的项目路径拼进 `cmd.exe /c` 导致注入；尽量使用 `EditorTaskService` 的 direct Process Request 和参数引用正确处理 Unicode/空格。
6. 支持失败后的继续编辑：失焦/关闭 Build 窗口不能停止 TaskService 子进程或造成 use-after-free；Editor shutdown 时停止新任务并协调取消。
7. CI 标准输出同时人类可读和机器可读：使用固定 `AILUBUILD_EVENT:` 前缀加 JSON object（或 `--events=jsonl` 专用 stdout）；错误/取消/程序异常总能产出可检查报告（磁盘无法写时至少 exit code+stderr）。
8. `--clean` 与 `--output` 的安全规则沿用 M2，不允许用户传入任意磁盘根目录和递归删除。

## Baseline

- `CMakePresets.json` 有 `package-player-debug` 和 `package-player-release` Workflow，`Player/CMakeLists.txt` 有 `package_player` target。
- `Editor/Src/Widgets/EditorLayer.cpp` 的 toolbar `Build/Package Player` 按 Debug/Release 组装 `cmd.exe /d /s /c "cmake --workflow ..."`。
- `EditorTaskService` 已有任务状态、进程 stdout/stderr 捕获、终端 transcript、取消和有限并发任务管理。
- `EditorProgressService` 已有任务级进度与状态，独立于 Widget；Build 不需再造服务。
- `Editor/Src/Editors/ProjectSettingsEditor.cpp` 目前以 Layers/Tags 编辑为主，不适合混入大块构建逻辑。

## Target Outcome

```powershell
AiluBuild.exe validate --project "D:\Games\Demo\Demo.ailuproject" --profile windows_development
AiluBuild.exe collect  --project "D:\Games\Demo\Demo.ailuproject" --profile windows_development --report "D:\Reports\collect.json"
AiluBuild.exe build    --project "D:\Games\Demo\Demo.ailuproject" --profile windows_development
AiluBuild.exe build    --project "D:\Games\Demo\Demo.ailuproject" --profile windows_development --no-build-player
AiluBuild.exe verify   --package "D:\Games\Demo\Build\Windows-x64\windows_development"
```

- 成功 exit code `0`；配置/输入错误 `2`；构建阶段失败 `3`；验证失败 `4`；取消 `5`；内部异常 `10`（建议契约，实际保持稳定即可）。
- Editor 选择相同 profile 并调用 Build，最终得到相同资产闭包与 payload hashes；Run 使用发布目录内 `Player.exe`，不是 Editor Run/PlayScene。
- `--events=jsonl` 或 stdout `AILUBUILD_EVENT:{...}` 能可靠显示步骤百分比、当前 asset、诊断代码、构建 ID、已用时间。

## Relevant Files

- `Editor/Src/Widgets/EditorLayer.cpp`, `Editor/Inc/Widgets/EditorLayer.h`, `Editor/Src/Editors/ProjectSettingsEditor.cpp`。
- `Editor/Inc/Common/{EditorTaskService,EditorProgressService}.h`, `Editor/Src/Common/{EditorTaskService,EditorProgressService}.cpp`。
- `Editor/Src/Widgets/{OutputWindow,TerminalWindow}.cpp`, `Editor/Src/EditorApp.cpp`, `Editor/Inc/Dock/DockWindow.h`。
- `CMakeLists.txt`, `CMakePresets.json`, `Player/CMakeLists.txt`, `Test/CMakeLists.txt`。
- M0-M3 的 `BuildProfile`, `BuildAssetGraph`, `Cook`, `PackageManifest/Builder/Verifier`。
- 建议新增 `Tools/AiluBuild/CMakeLists.txt`, `Tools/AiluBuild/Src/{BuildMain,BuildPipeline}.cpp`，与 `Editor/Inc/Widgets/BuildWindow.h` / `.cpp`（目录按项目惯例调整）。

## Milestones

当前执行 **M4**，任务顺序：M4.1 CLI/Core → M4.2 BuildWindow → M4.3 Task/Progress Bridge → M4.4 CLI/UI parity。全部通过后进入 M5。

## API & Event Contract

建议最小形态（已有 M3 数据结构可复用）：

```cpp
struct BuildRequest
{
    WString _project_file_path;
    String _profile_name;
    WString _output_directory;
    bool _build_player = true;
    bool _rebuild_assets = false;
    bool _clean = false;
};

struct BuildProgressEvent
{
    String _build_id;
    String _stage;
    u64 _completed = 0u;
    u64 _total = 0u;
    String _asset_guid;
    String _message;
};

class IBuildReporter
{
public:
    virtual ~IBuildReporter() = default;
    virtual void OnProgress(const BuildProgressEvent &event) = 0;
    virtual void OnDiagnostic(const BuildDiagnostic &diagnostic) = 0;
    virtual bool IsCancellationRequested() const = 0;
};
```

不要另建通用 `IJobRunner`/大量每步 virtual dispatch；固定阶段直接函数调用。若后续需要增量重试，则依靠可重入 stage 逻辑和 immutable request/snapshot。

事件示例：

```text
AILUBUILD_EVENT:{"version":1,"buildId":"b001","kind":"stage","stage":"Collect","completed":0,"total":120}
AILUBUILD_EVENT:{"version":1,"buildId":"b001","kind":"progress","stage":"Cook","completed":81,"total":120,"assetGuid":"..."}
AILUBUILD_EVENT:{"version":1,"buildId":"b001","kind":"diagnostic","code":"MISSING_GUID","severity":"error","message":"..."}
AILUBUILD_EVENT:{"version":1,"buildId":"b001","kind":"finished","success":false,"exitCode":3,"report":"..."}
```

- 自由文本日志仍显示在 Terminal；JSON lines 解码失败只能警告，不可崩溃或认为构建成功；超过日志限制时须保留最终报告。
- 进度完成数量由真实已完成 items 推动，不能按 CPU 时间猜 percent；M2/M3 Stage/Verify 也有明确项数。

## Implementation Steps

### M4.1 — BuildCore 聚合与 CLI

1. 确定 M1-M3 的类/函数目录，拆出一个轻量 `BuildCore` 静态/Engine-agnostic 模块；构建层引用 Engine 资产/文档定义，但不依赖 Editor UI。
2. 增加 `AiluBuild` CMake target，接受 `.ailuproject` 路径；读取 Profile 后构造**不可变** `BuildRequest/BuildPlan`；开始执行后不直接读取 Editor 内存状态。
3. CLI parser 对未知参数、缺少值、重复选项、非法组合（如 `verify` 同时带 `--project` 和 `--output` 的歧义）给出 help+exit code；正确支持 Win Unicode 和包含空格路径。
4. 命令：`validate`（仅 profile/path）、`collect`（M1 graph）、`build`（完整打包）、`verify`（已有包内容校验），首版不提供没有实际用途的几十个参数。
5. 编译 Player 步骤：调用现有对应 CMake configure/build preset 或复用已构建 `Player.exe`（`--no-build-player`），按明确输出目录寻找 target files；不要依赖发起者 cwd 或可变全局 `PATH` 的意外顺序。
6. `--no-build-player` 在二进制不存在/版本或架构不匹配时 fail；默认 Build 如果 CMake 失败立即停，不继续使用旧二进制假装成功。
7. 返回 BuildResult 后写 build-report JSON（包含 schema/commit/profile/开始结束时间/每阶段/错误码/asset hash/cache stats/输出目录/可选启动验证结果）。保证 `stdout` 最后一条事件与 exit code 一致。
8. 针对 SIGINT/CTRL+C、关闭窗口、fatal exception、磁盘空间不足，明确取消/失败路径，保证 M2 的旧包回滚不变量。

### M4.2 — Editor Build Profiles 编辑

1. 新增独立 `BuildWindow : DockWindow`，不要把所有 UI 放进 `EditorLayer`。入口可以是菜单 `Build > Build Profiles`，旧 `Build/Package Player` 改为打开该窗口，过渡期保留 legacy 工具菜单项而非无提示删除。
2. 读取项目 `Config/BuildProfiles.json`；列出现有 Profile，可新增/复制/删除 Profile（若 UI 工作量过大，M4 最低接受只编辑当前 Profile 和配置文件，新增/删除作为明确 follow-up）。
3. 显示 Target Platform=Windows x64（只读）、Configuration=Development/Release、Included Scenes 列表（Asset Browser scene asset 选择器）、AdditionalAssets、输出路径、默认 startup scene（从 ProjectDescriptor 显示）。
4. 任何场景 list 编辑必须保持 GUID/URI 可解析，并突出 startup scene；如果用户试图移除 startup scene，直接展示验证错误，不悄悄生成另一套 startup。
5. 保存策略：显式 `Save Profile` 写配置；Build 时如存在未保存 Scene/Material/Project，显示 `Save and Build` / `Build Last Saved` / `Cancel`，并明确报告 snapshot 基线；不能自己覆盖编辑器未保存状态。
6. `Build`, `Build & Run`, `Open Folder`, `Cancel` 根据当前 task state 可用；`Build&Run` 仅在 Verify success + commit success 后使用发布目录的 Player exe。

### M4.3 — 子进程与进度桥接

1. Editor 通过 `EditorTaskService` 启动 AiluBuild，优先 `EEditorTaskLaunchMode::kDirect` + executable/args；仅在现有 ProcessFactory 真不支持参数数组时用集中 `QuoteWindowsArgument`，并加空格/Unicode/恶意 shell 字符测试。
2. 记录 `_build_task_id` + `_build_id`，监听相应 task transcript 新增行或 report 文件，用 `AILUBUILD_EVENT` 解析增量进度。桥接不保存 DockWindow raw pointer 给 worker callback；跨线程事件先队列，UI 线程合并。
3. `EditorProgressService` 创建一个 top-level task，显示 `Validate/Collect/Cook/Build/Stage/Verify`；完成/失败/取消由**子进程 final exit code + report final state**共同决定，不只依赖某条“finished”文字。
4. Output/Terminal 复用旧服务，保留 stderr、诊断文件路径和点击跳转资源（能定位则跳，不能则显示字符串）。任务结束后窗口关闭/再打开可找回最近报告。
5. Cancel：通过 TaskService 发出取消请求，若 CLI 可支持 cooperative request 最好；不能协作时终止子进程且确保 M2 stage 目录与上次包隔离。显示 `cancel requested` 与 `canceled` 的区别。
6. Editor 关闭阶段请求取消仍在运行的 BuildTool，避免留下僵尸进程；并发构建同一 profile 应串行化或显式拒绝，防止两个进程同时操作输出目录。

### M4.4 — 自动化/CLI parity

1. 用一份相同 fixture/profile 分别 CLI 和 Editor Build。比较 `manifest.assets` 的 GUID、type、payload hash，忽略 timestamp/build id 等明确非确定字段；结果逻辑一致。
2. 加入 `Test/BuildCliSmoke` / Python/C++ orchestration（按现有 smoke 风格），测试 `validate`/`collect`/`verify` 的 exit code 与稳定错误码。
3. 在路径包含空格/中文/引号的项目下运行：`AiluBuild` 参数解析与 Editor direct process 参数安全。引号和反斜杠要覆盖 Win32 quoting 规则。
4. 人为制造 compile fail、cook fail、manifest fail、stage fail、取消，检查最终 task state = CLI exit status = build-report，旧包仍 intact。
5. GUI 空闲下确认主线程响应正常，Terminal 可打开、关闭、切页不丢运行中的 task；BuildWindow 关闭不导致 crash。

## Validation Matrix

| Situation | Expected |
|---|---|
| CLI validate bad profile | deterministic nonzero + diagnostic + report |
| CLI collect CPU-only | no GPU, exact M1 closure |
| CLI build with clean cache | standalone M2 package, M3 cook behavior |
| CLI second incremental build | M3 all applicable hits |
| GUI Build same profile | same closure/payload hashes as CLI |
| GUI Build & Run | launches newly published package, not Editor Player test binary |
| GUI window close/reopen | running task persists, progress/report reacquired |
| Cancel during Cook / Stage | not marked success; old package unharmed |
| Quoted/Unicode path | launches correct executable with correct args; no shell injection |
| Build Player compilation fails | build stops; no stale Player silently packaged |

## Acceptance Criteria

- [ ] `AiluBuild` 完整实现单一 `build/validate/collect/verify` 接口，有稳定 help、exit code、JSON report 和结构化 progress。
- [ ] 独立 C# 前端可启动 CLI 并显示进度/日志；其可运行性需单独验证，不替代 Editor UI 验收。
- [ ] Editor BuildWindow 编辑/选择 Profile、Scene、AdditionalAssets、Build/Build&Run、Cancel；窗口不阻塞 UI。
- [ ] Editor 复用 `EditorTaskService/EditorProgressService/Terminal/Output`，不引入第二套进程生命周期。
- [ ] Dirty project/asset 的交互有明确用户选择，构建报告明确 source snapshot；旧文件/未保存状态不会被悄悄覆盖。
- [ ] CLI 与 Editor 相同请求的 Manifest asset set/payload hashes 完全一致（排除非确定性元数据）。
- [ ] 失败、取消、关闭窗口、退出 Editor 均有可追踪的 task state；没有中途覆盖旧包。
- [ ] 路径带空格/Unicode/特殊字符稳定；M0~M3 regression 通过；`progress.md` 有证据，M4 PASS。

## Failure Modes / Boundaries

- **把 UI 功能搬到 BuildCore**：与后台自动化目标冲突；只传 JSON 参数与进度/错误。
- **使用 shell 拼接任意输入**：易出现注入与 Windows 路径转义错误，必须使用 process direct args。
- **进度假结束**：TaskService `exited-draining` 仍可能尚未读完 stdout，只有完整 exit status + report 才算成功。
- **用户打开 BuildWindow 时自动 SaveAllDirtyAssets**：会悄悄保存未确认修改；不允许。
- **Editor 自己扫描一次闭包**：CLI/Editor 形成两份规则，后续必然漂移；只通过 BuildCore/CLI 获取结果。

## Current Milestone

M4 — CLI + Editor；需要 M3 PASS。

## Progress

以 `progress.md` 记录 CLI commands、进程/报告协议、UI 交互与 parity 测试状态。

## Decision Log

stdout 结构化协议、Editor 未保存资源处理、并发相同 profile 的锁策略都要写明。

## Surprises & Discoveries

记录 TaskService cancellation、process stdout draining 和 Win32 quoting 的具体例外。

## Validation

保存 CLI 命令/exit code、GUI-CLI manifest hash 比较、Build & Run 的真实启动结果及取消/失败 task state。

## Known Follow-ups

更复杂 Profile 模板、远程构建、批量平台和通用 Build Graph UI 不在本期。

## Outcomes

M4 所有 Acceptance 通过后，写 M4 PASS 并解锁 M5。

## Resume Protocol

只读 README、progress、M4；先确认 CLI correctness，再推进 UI，避免调试两套流程。
