# S6 · Progress

## Purpose / Scope

构建、发布与安装工具 的唯一恢复与状态记录；详细范围见 README 和当前 milestone。

## Non-goals / Architecture Constraints

不得代替其他任务进度；遵循 README 和全局并行协议。

## Baseline

- Reference SHA: `61d80838f855df2d6ed6da53bbc3cde12963ea79`
- Actual checkout SHA: `b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`；branch `codex/ai-peripheral/ai-peripheral-wave2-b1fc386c/s6`；worktree `F:/AiluEngine/Parallel/ai-peripheral-wave2-b1fc386c/worktrees/s6`。
- 构建 `F:/AiluEngine/Parallel/ai-peripheral-wave2-b1fc386c/build/s6`；二进制 `artifacts/s6`；证据 `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s6`。契约与已知历史失败见 [baseline-contract.md](baseline-contract.md)。

## Target Outcome / Relevant Files

见 [README.md](README.md)。

## Current Milestone

M2 — M4 GUI 行为与取消验证 · NOT_STARTED

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | `7a6b0433` | `s6/m0-cpu-02/baseline-result.json`；`s6/m0-desktop-01` |
| M1 | PASS | 本阶段独立提交（见 git log） | `m1-tests-05` 29 CPU checks；`m1-cli-03` 7 executions；`m1-desktop-01` 原生三项 PASS |
| M2 | NOT_STARTED | — | — |
| M3 | NOT_STARTED | — | — |
| M4 | NOT_STARTED | — | — |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D000 | — | 初始计划 | 无实现决策 |
| D001 | 2026-11-26 | 冻结 b1fc386c 为实际基线；只提交 S6 allowlist | 用户授权独立实现与 milestone commits；preset bridge 排除 |
| D002 | 2026-11-26 | M0 先建立 CPU 验收 runner；大型构建由协调者确认时段 | 协调者已确认 M6 让出当前 Debug 构建时段；原生 GUI/Player 另预约 |

## Surprises & Discoveries

当前 Report 没有 duration/timestamp/type bytes 字段；下游显示 unavailable，不推导为 0。WinForms Cancel 是强杀整个自有进程树，CLI 的合作式取消契约须分开验收。原 BuildPipeline M4/M5 未整体通过，LT-001 只在 LightTransport M5 获用户放行。

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-26 | M0 | coordinator wrapper `-action Check -task s6` | PASS | 隔离路径/SDK/preset guard |
| 2026-11-26 | M0 | coordinator wrapper `-action Configure -task s6` → `cmake --preset debug` | PASS | 私有 build/s6/CMakeCache.txt |
| 2026-11-26 | M0 | PowerShell Parser: `Test/ReleaseTools/InvokeBaseline.ps1` | PASS | 源码检查，非运行验收 |

共享接入状态：NOT_RUN。实际 Editor/Player、GPU、人工操作分别记录。

## Blockers

M0 无未关闭阻塞。当前已归还大型构建与 M0 Desktop 时段；M2 原生 Editor/Player 操作须另行协调。

## Known Follow-ups

现有 CPU targets 缺少 runtime DLL staging，见 integration-request.md。首次 `m0-cpu-01` 失败保持 FAIL，不覆盖；`m0-cpu-02` 运行通过。

## Next Step

M1 PASS。读取 m2-gui.md 和现有 UI/TaskService 消费代码，固定 CLI parity/cancel/orphan oracle；先申请准确的构建与桌面/Player时段。

## Outcomes

M0 交付 CPU baseline runner、持 Desktop 锁的 WinForms launcher、当前契约审计与可复查证据。只覆盖当前基线 CPU/WinForms collect，不代表 Editor、Build & Run、Player、GPU 或完整 M5 发布验收。

## Resume Protocol

先读本文件、README、../PARALLEL_PROTOCOL.md 和当前 milestone；按最新证据恢复，不重新扫描全部文档。必需 Gate 未 PASS 不得推进。

### M0 最终验证（2026-11-26）

- wrapper Build targets `AiluBuild,BuildCliSmoke,PackageBuilderSmoke` → `cmake --build --preset build-debug --target AiluBuild BuildCliSmoke PackageBuilderSmoke --parallel 2`：PASS，退出 0。
- 首轮 `m0-cpu-01`：FAIL（CLI 子进程 loader 缺少 DLL；原始日志保留）。PE import 与当前 CMake 源码确认需要 WinPixEventRuntime/libfbxsdk/dxcompiler/dxil。
- `InvokeBaseline.ps1` 只在 S6 二进制目录 staging 上述 4 个 DLL，逐项记源路径/哈希。`m0-cpu-02`：48 checks PASS，包括两个既有 CPU smokes、Unicode/空格路径、Report schema/字段、错误 profile、无 Player、verify 失败和帮助命令。
- WinForms 离线 Debug 编译 PASS，0 errors/0 warnings（SDK preview 提示保留），输出在 `artifacts/s6/ui`；未联网、未安装。
- `InvokeDesktopBaseline.ps1` 经 wrapper `-resource Desktop` 持统一锁：真实窗口输入 project/tool/collect/output 并点击 Run；状态 Completed/100%，真实 report exit 0，正常关闭 exit 0。`desktop-start.json`、`desktop-accessibility.json`、`Reports/collect-report.json`、`desktop-exit.json` 位于 `s6/m0-desktop-01`；截图已在本次工具会话显示。初次窗口激活 capture 短暂未就绪，重新观测后只操作唯一 S6 窗口。
- 精确重跑命令见 [maintainer-guide.md](maintainer-guide.md)。没有 GUI 取消、Editor 双主题、Player 视觉验收；这些仍归 M2/M3。
### M1 当前证据

- 单一 BuildReports.cs 由 CLI、UI、测试链接；无 Engine/C++ 修改，本阶段 Engine build N/A，按协议使用自身 dotnet Debug 编译和测试。
- m1-tests-01 FAIL 是 harness 未捕获 InvalidDataException；保留原记录。修复 harness 和消费者 CLI/UI 错误处理后，m1-tests-02 22 checks PASS。
- 后续缺字段 identity 语义修正后重编译和测试记录在 m1-tests-03。包体 oracle 使用 M0 实际 PackageBuilderSmoke 产物，独立目录扫描核对。
- 按 asset/type/stage/counter 汇总比较；当前 producer 无 stage byte attribution，stage bytes 不可用；不估算耗时。不可覆盖的 SHA256 历史，HTML 全量编码无脚本。

- 协调复核修复：build report/Manifest 双 ID 不一致拒绝，verify/collect 独立测量明确标注 package_attribution。`m1-tests-04` 27 checks PASS，`m1-cli-02` 7 executions PASS；首次故障与中间成功目录均保留。
- JSON/HTML 双输出第二项失败回滚本次新建 JSON，清理失败返回 PARTIAL_OUTPUT 路径；长文件名负例和纠正输出路径重试均通过。
### M1 最终原生验收（本地 2026-11-27，UTC 2026-11-26）

- 用户按 Esc 暂停时未继续原生输入；收到明确“允许恢复 S6 原生验收并在完成后关闭”后，核对 PID 50204/executable、原 wrapper 和独占锁后恢复。
- 原生摘要文件选择与只读窗口：physical 27845 bytes / 52 files，logical attributed 3737 bytes，duration null；`summary-native.jpg`。
- 原生比较：alpha→bravo；physical/logical delta=2，duration delta=null，GUID b 的5→7字节可见。
- 损坏 JSON：主窗口明确记录解析诊断，没有崩溃；正常关闭 exit 0，Desktop wrapper 返回 0 且已归还协调者。
- CUA 模态 element cache/focus 曾滞后，刷新截图后采用同一已观测 S6 窗口坐标和原生键盘输入，无自建 UI automation helper。
- 证据：`m1-desktop-01/native-result.json`、`summary-native.jpg`、`desktop-start.json`、`desktop-exit.json`。
- 最终源码：29 CPU checks + 7 CLI executions PASS，三 managed 项目离线 Debug 编译 0 errors/0 warnings。