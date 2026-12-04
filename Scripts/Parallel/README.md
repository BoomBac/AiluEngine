# AI Peripheral Sprint：本地并行环境

这里只准备环境，不启动 S1–S7 实现 Agent。实际验证见 [VALIDATION.md](VALIDATION.md)。要求 Windows、PowerShell 7.2+、Git、CMake 4.1+、VS 2026 x64 工具链；MCP 另需可构建 net8.0 的本机 .NET SDK/引用包。

## 当前已准备的环境

- Suite：`F:\AiluEngine\Parallel\ai-peripheral-env-20261124`。
- 共同源码基线：`8cc61d39542de835ec6566fcfa91da7268eea0fd`，未复制主工作树 dirty 源码。
- 两个保留供检查的 Worktree：`worktrees\verify-a`、`worktrees\verify-b`。
- 测试证据：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-env-20261124`。
- 额外 cleanup-probe / cleanup-probe-2 已归档，分支和证据保留；不是 S1–S7 任务。

## 创建共同基线环境

从协调者 checkout 执行。每个 Suite 只初始化一次，已存在的目录会被拒绝覆盖；新 Suite 必须直接位于 `F:\AiluEngine\Parallel` 下。

```powershell
$tool = 'C:\Users\BoomBac\OneDrive\AiluEngine\Scripts\Parallel\PeripheralWorkspace.ps1'
$suite = 'F:\AiluEngine\Parallel\my-sprint'
& $tool -action Initialize -suite_root $suite -baseline '8cc61d39542de835ec6566fcfa91da7268eea0fd'
```

默认从协调者的 `Engine\Ext\Packages` 读取 FBX SDK、DXC、Jolt；`-packages` 可指定现有安装目录。
`-freetype` 默认 `F:\AiluEngine\build\debug\_deps\ailu_freetype-src`，必须为已解包的 2.13.3。
只复制必要依赖到全新快照，再设置仅该快照的只读 ACL；原 SDK、主 checkout 和旧 build 的 ACL/文件不变。
FreeType 禁止联网下载；Jolt 强制检查固定 commit。Streamline、FSR、OIDN GPU、Tracy 默认关闭，不继承旧缓存的 ON。

可通过 Initialize 的 `-plan_relative_path` 和 `-task_readmes`（任务名到计划内 README 的 hashtable）选择其他已存在的计划；省略时保留旧 Sprint 映射。参数写入 suite，New 从 suite 读取，旧 suite 自动回退旧行为。自定义计划不继承旧 S1–S7 权限。

计划文档单独快照到 `instructions`，记录来源和 SHA256；它可能含协调者尚未提交的计划，与共同源码基线分开标注。
若共同基线已包含计划，任务保留其已提交版本。

## 为指定任务创建 Worktree

```powershell
& $tool -action New -suite_root $suite -task s1
& $tool -action New -suite_root $suite -task s2
& $tool -action New -suite_root $suite -task s4
& $tool -action Status -suite_root $suite | Format-List
```

任务名使用小写字母、数字和连字符，最长 40 字符。分支为 `codex/ai-peripheral/<suite>/<task>`；所有任务使用 Suite 初始化时固定的 SHA。
Git 创建/初始化操作应串行执行，CPU 编写与运行可在创建后并行。只使用本机 Submodule 对象库作为 reference，逐一核验 gitlink SHA；
每个 Worktree 拥有独立 Submodule checkout/index，不共享可写第三方源码目录。原对象库需继续保留。

每个任务生成 `tasks\<task>.json` 与 `<证据根>\<task>\START-HERE.md`，后者包含实际路径、基线、计划来源、任务 README 和启动命令。
`s1` 至 `s7` 及其带后缀的名称会映射到相应 Sprint 计划。当前只是创建环境，功能开发仍需另外下达任务。

## 路径隔离

| 数据 | 每任务位置 |
|---|---|
| 源码、generated | `<suite>\worktrees\<task>` |
| CMake、obj、PDB、第三方 build | `<suite>\build\<task>` |
| Engine/Editor/Test/Tools 二进制 | `<suite>\artifacts\<task>` |
| Player、install 输出 | `<suite>\artifacts\<task>\player` / `install` |
| AHT exe/config/cache | `<worktree>\AiluHeadTool\bin\x64\debug\AHT`，exe 在其上一层 |
| 两个 Editor 插件 | `<worktree>\Plugins\<plugin>\bin\debug` |
| 测试项目、AssetDB、DDC | `<证据根>\<task>\project`，DDC 位于 `Library\Artifacts` |
| Cook Cache、package | 项目 `Intermediate\BuildCache` / `Build` |
| Editor config/layout/log/cwd | `<证据根>\<task>\runtime` |
| TEMP、.NET home、NuGet、报告 | `<证据根>\<task>\temp` / `dotnet-home` / `nuget` / `reports` |
| MCP obj、bin、session | `<build>\mcp-obj` / `<artifacts>\mcp` / `<project>\.ailu\editor_session.json` |

Editor wrapper 显式传 `--editor-user-dir <runtime>` 和私有 `--dock-layout`，仅设置 cwd 不足以隔离新版 Editor 配置。New 在基线含 Empty 模板时复制其 Main 场景并分配独立 GUID/启动 URI；旧基线缺模板时保留空项目行为。

AHT 根据目录层数找源码，不能把它的 exe 直接移到任意 staging 目录。不要把整个 Engine/Ext、AHT、源码或测试项目 Junction 到其他 Worktree。
允许读取 OneDrive Cloud Reparse 来源；可写环境拒绝路径别名。

## 配置与构建

```powershell
& $tool -action Check -suite_root $suite -task s1
& $tool -action Configure -suite_root $suite -task s1
& $tool -action Build -suite_root $suite -task s1
# 环境最小验证，可选择现有 target：
& $tool -action Build -suite_root $suite -task s1 -targets @('AiluHeadTool', 'ailu_reflection_codegen', 'RhiDeviceCapsSmoke')
```

Configure 使用 `cmake --preset debug`；Build 使用 `cmake --build --preset build-debug`，默认并行 target 数为 2。
全量编译仍须安排机器余量，避免多个 Engine `/MP` 编译同时耗尽内存。

由于用户 presets 不能覆盖同名项目 presets，每个**私有 Worktree** 将原项目配置转成隐藏的 `upstream-*` bridge，
再在 `CMakeUserPresets.json` 生成隔离的 `debug/build-debug`。原始文件备份在任务证据目录；主 checkout 的 `CMakePresets.json` 不修改。
这两个本地文件和复制的计划快照属于环境，不要 `git add -A` 将其提交。工具保存其哈希并在清理时识别；业务提交显式选择文件。

启动前会核验 preset 哈希、CMakeCache 源码/构建/二进制/安装/依赖路径、Submodule revision、项目相对目录、Session 项目和 PID，以及可写目录中的链接。
已有 `AILU_*` 环境变量会被拒绝，避免继承上一任务的路径或测试注入设置。需要测试开关时，在经过审计的任务 runner 内设置并记录。

## Editor 与 MCP

先完成该任务完整 Debug 构建，再准备 MCP；本次环境验证只构建了最小 CPU targets，没有构建完整 Editor。

```powershell
& $tool -action PrepareMcp -suite_root $suite -task s1
& $tool -action Editor -suite_root $suite -task s1
# Editor 命令会阻塞并持有独占锁。在另一 PowerShell / MCP 客户端进程中：
& $tool -action Mcp -suite_root $suite -task s1
```

Editor 使用任务自己的空白 `.ailuproject`、cwd/config，并显式传入 `--dock-layout`。配置的旧 `_scene_path` 已清空，不引用真实 AiluTestProj。
MCP 使用已构建的 DLL 和显式 `--project`，启动前校验 Session；不向上猜测项目，不编辑全局 MCP 配置，不自动附着其他任务。
Mcp 与本任务已持锁的 Editor 配对，因此不二次抢锁；MCP stdout 保留给协议通信。

PrepareMcp 只使用本机已有 NuGet 引用包作 input-only fallback，空的任务源禁止联网恢复；新 obj/bin/NuGet 写入均独立。
子进程禁用 MSBuild 节点和 C# compiler server 复用，避免继承其他任务的 TEMP/运行环境。
若引用包不齐，明确失败，不自动安装 SDK。环境禁止 .NET 首次运行证书生成和遥测。

## 统一 GPU / 原生桌面互斥

```powershell
& $tool -action Invoke -suite_root $suite -task s1 -resource Cpu `
    -command_path '<本任务 CPU 测试 exe 或 ps1>' -command_args @('<参数>')
& $tool -action Invoke -suite_root $suite -task s7 -resource Gpu `
    -command_path '<本任务 GPU 测试 exe 或 ps1>' -command_args @('<参数>')
& $tool -action Invoke -suite_root $suite -task s3 -resource Desktop `
    -command_path '<本任务原生输入验收 runner.ps1>'
```

GPU、Editor、Player 视觉/桌面输入使用同一固定锁：
`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\_locks\gpu-desktop.lock`。
通过 OS `FileShare.None` 持有；文件存在不表示占用。记录 task/run/PID/child PID/时间/机器，冲突返回 `WAITING_FOR_RESOURCE`，不忙等、不自动杀进程。
每任务还持有独立执行锁，防止同一任务边运行边构建或清理。异常退出释放 OS 锁；若上次子进程仍活着，拒绝新占用。
正常中断会等本次子进程结束后释放；紧急操作只能处理明确属于自己任务的 PID。
子进程身份同时比对 PID 和启动时间，避免 PID 复用。受保护进程的 `StartTime` 不可读时只读回退 CIM 创建时间（保守处理微秒精度）；
仍无法核实时返回 `WAITING_FOR_RESOURCE`，不会因为时间为空而解锁或处理该进程。

所有任务必须通过 wrapper 运行 GPU/原生测试。脚本会检查已有 Editor/Player/Tracy/RenderDoc 等进程；浏览器、驱动工具及手工绕过 wrapper 的 workload 仍需维护者协调停止。
MCP/原生输入只操作已核实的当前任务 Session。普通命令不能标为 Cpu 启动 Editor.exe/Player.exe。

## 状态与安全清理

```powershell
& $tool -action Status -suite_root $suite | Format-List
& $tool -action Remove -suite_root $suite -task s1          # 仅预览
& $tool -action Remove -suite_root $suite -task s1 -apply   # 显式执行
```

清理拒绝运行中的任务、staged/dirty/untracked 业务改动、被编辑的托管文件、错误归属和链接路径。
执行前归档完整 Worktree（包括源码树内的 AHT/插件产物），逐文件比对 SHA256，再注销/移除工作目录。
保留 branch、build、所有二进制、测试证据和归档，不自动 prune 其他 Worktree、不删分支、不 merge/push。
已提交的任务历史留在原分支；未提交的业务改动必须先自行处理。

Git for Windows 若在注销后留下文件，只清理与已验证归档完全一致的残留；恢复点记为 `removing`，再次运行 Remove -apply 可继续。
归档发生变化或出现新文件会停止。Initialize/New 失败保留原现场，应先检查 manifest 的 `preparing` 状态，再选择全新 Suite/任务名；不自动覆盖半成品。
archive 是内容备份，不是可直接使用的 Git Worktree；需要恢复开发时，从保留分支新建 Worktree，再取回归档中必要的本地文件。

## 重现环境验收

```powershell
# 新 Suite 初始化完成后：
& 'C:\Users\BoomBac\OneDrive\AiluEngine\Scripts\Parallel\Test-PeripheralIsolation.ps1' -suite_root $suite
& 'C:\Users\BoomBac\OneDrive\AiluEngine\Scripts\Parallel\Test-PeripheralGuards.ps1' -suite_root $suite
```

前者创建 verify-a/b 并执行真实配置/最小 build-debug/CPU 测试，后者额外创建 cleanup-probe 测试实际清理。
已有验证 Worktree 的补测可使用前者的 `-reuse_tasks`，证据写入新的 run 目录；保护脚本重跑应指定新的 `-cleanup_task`。
DDC/Cook/Session 目录哨兵不是实际 Cook 或 MCP 握手；GPU/Editor 真实视觉和输入验收仍由各功能任务另外执行。
