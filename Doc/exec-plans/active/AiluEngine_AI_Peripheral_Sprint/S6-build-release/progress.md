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

COMPLETE — M0–M4 实现 Gate 完成；剩余交互 USER_SKIPPED

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | `7a6b0433` | `s6/m0-cpu-02/baseline-result.json`；`s6/m0-desktop-01` |
| M1 | PASS | `f325f829` | `m1-tests-05` 29 CPU checks；`m1-cli-03` 7 executions；`m1-desktop-01` 原生三项 PASS |
| M2 | PASS（用户调整为实现 Gate） | `8d2485f7` | 38 CPU checks；Editor Debug PASS；native-03 Build/dirty/parity；其余交互 USER_SKIPPED |
| M3 | PASS（静态/本机运行；视觉跳过） | `a44ddb16` | m3-static-04 13执行；m3-runtime-01 官方自动退出0 |
| M4 | PASS（实现/非交互） | 与本记录同一提交 | m4-distribution-04 35项；38报告回归+7CLI；delivery两ZIP |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D000 | — | 初始计划 | 无实现决策 |
| D001 | 2026-11-26 | 冻结 b1fc386c 为实际基线；只提交 S6 allowlist | 用户授权独立实现与 milestone commits；preset bridge 排除 |
| D002 | 2026-11-26 | M0 先建立 CPU 验收 runner；大型构建由协调者确认时段 | 协调者已确认 M6 让出当前 Debug 构建时段；原生 GUI/Player 另预约 |
| D003 | 2026-11-27 | 用户明确“跳过交互验收，实现即可” | 停止CUA；未获证据USER_SKIPPED；保留既有真实证据；后续以非交互实现Gate交付 |
| D004 | 2026-11-27 | 原CLI为权威hash，安装目标共享Local Mutex，dump默认不收原文 | 不复制核心verifier；防止本工具跨进程互删；任意dump内存不可声称已脱敏 |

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

当前无实现阻塞。用户于 2026-11-27 明确“跳过交互验收，实现即可”；不再申请原生输入权限。

## Known Follow-ups

现有 CPU targets 缺少 runtime DLL staging，见 integration-request.md。首次 `m0-cpu-01` 失败保持 FAIL，不覆盖；`m0-cpu-02` 运行通过。

## Next Step

交付已完成；由维护者按 integration-request.md 串行集成，不自动合并/push。需恢复用户跳过的交互时，另建新证据，不覆盖现有记录。

## Outcomes

M0–M4 交付报表/历史/比较、构建前端快照/取消、可选运行隔离、发布 verifier、portable zip、owner 安装/升级/卸载、项目导出清单与离线脱敏 crash bundle。实际交付包与所有验证层级见 delivery-report.md；不代表核心原M4/M5或普通Release分发验收。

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
### M2 实施与当前边界（2026-11-27）

- 修改只在允许的两前端：BuildWindow prebuilt Player路径经既有 `--no-build-player/--player`；Build/Build&Run先显示“Build saved version / Cancel”，不隐式保存或丢弃。
- 用户仅build-debug；先通过wrapper构建真实Player，再复用该二进制。前端不会在本次验收触发核心RunPlayerBuild的其他preset。
- WinForms去除机器绝对默认AiluBuild路径；collect只发一次report（显式advanced路径优先）；取消标识实际强杀退出码；关闭等待自有子进程与输出drain。
- EditorTaskService现有CancelTask终止JobObject树并以130返回；WinForms Kill(tree)保留实际进程退出码。合作式5与强杀区别记录，不改共享service。
- 私有运行副本为显式 opt-in，默认沿用原包启动；勾选后后台复制到 Saved/BuildRuns/GUID，只有副本 player.json 写 userDataRoot。取消/复制失败清理仅限本次未完成副本；已完成运行数据保留。
- 首次 Editor/Player Build PASS；CheckBox前置声明调整保持GENERATED_BODY原行，通过正常AHT增量恢复，generated diff为空。
- `m2-cli-01`真实CPU包PASS：10 assets、10 cold cooks、0 diagnostics；published scene SHA256与磁盘saved_scene相同，没有启动Player。
- native Editor双主题、未保存真实编辑、Cancel不启动、CLI/GUI Manifest parity、真实取消/重跑、Build&Run/正常退出尚未运行；等待协调者资源预约，不提前标PASS。
### M2 最终实现 Gate（2026-11-27）

- 授权调整：用户明确“跳过交互验收，实现即可”。运行中取消/关闭、故障重跑、WinForms 新交互、最终修复后的双主题视觉及 Player 视觉均为 `USER_SKIPPED`，不宣称这些人工项 PASS。
- 前端实现：prebuilt Player 原参数路径；显式 saved-files 确认/取消；路径输入原生水平滚动裁剪；WinForms 单 report 参数、等待进程退出与输出 drain；私有运行副本默认关闭，后台准备、取消、错误清理与弱 lifetime。
- 已获真实证据：`m2-native-03` 原生 + 产生1个内存对象，磁盘场景仍为0实体且 SHA256 `B5856561...D366B`；Build→Cancel 无自有构建进程；选择保存版本后 Build exit0，10 assets/10 cache hits，包场景与磁盘哈希相同。
- CLI parity：同 profile、同真实 Debug Player、同 `--no-build-player`，Manifest 除各自 buildId 外语义相同；所有资产/运行支持/PSO 文件 SHA256 相同，见 `parity-result.json`。collect/verify 运行ID语义仍按 M1。
- Build&Run 原生勾选私有副本，确实启动 PID44752，exe/cwd 为 `Saved/BuildRuns/b2a7edc2-76d8-4ecc-af2f-c95ffeb9cac1`；player.json userDataRoot 在该副本。日志有 startup scene loaded 和 runtime shutdown。CUA 对新 Player 返回未获应用授权，未继续输入；Player 退出码未被句柄保留，记 unavailable，不能由进程消失推断0。
- Editor PID44744、wrapper 正常退出0；统一锁已释放。旧 m2-native-02 Session 的 PID 被无关程序复用；仅归档私有陈旧 Session，未操作无关进程。
- main_widget.json 测试前后原始字节均2209，SHA256 `b06147a63e7af2707b799e11c6c66c534ffe5262336e4ec82563f15333f678b1`；退出自动保存可能使 Git stat dirty，但内容无差异；未改写/提交该文件。
- 已观察 Light 弹窗 backdrop 黑底/深文字，在 BuildWindow 本地将 Popup 语义视觉转为实色背景，文本使用当前主题 text_primary，保留按钮 hover/pressed/focused/disabled；不改共享 helper。修后 build-debug Editor PASS，修后视觉 USER_SKIPPED。
- Managed `m2-managed-02` 38 checks PASS；复制取消、只清理自有 GUID、修正后重试、已发布源包逐文件哈希不变均覆盖。最终 C++ Debug 编译/链接 PASS，generated diff为空。
- 运行日志保留核心缺失 terrain texture 诊断、一次 shader not ready 与 Type.cpp 反射静态分配 leak 记录；本任务不消除或关闭这些核心问题。不能据本次启动声称完整生产 release/M5通过，M3将分层报告。

### M3 最终 Gate（2026-11-27）

- `PackageChecks.cs` 为独立只读预检：Manifest v1/windows_x64、Player config 相对目录/启动资产、声明文件大小、reparse/遍历、开发源码排除、根 PE x64 导入与缺包依赖。核心 hash/完整 Manifest 由原 `AiluBuild verify` 执行，不复制生产 verifier。
- 包根统一 TrimEndingDirectorySeparator、ordinal-ignore-case。原包与尾分隔符的6个根 PE及imports一致；输出 JSON/HTML/producer/stdout/stderr 预检避免已有日志被覆盖或启动子进程。
- `m3-static-01` FAIL：真实导入 dbghelp/VCOMP140D 最初未分类；修正 Windows系统/明确外部 Debug OpenMP 分类，未把丢失dxcompiler改成可忽略。`m3-static-02`10执行PASS；最终`m3-static-03`12执行PASS，包括stdout/stderr冲突无副作用拒绝。
- 矩阵：正常、尾分隔符、Unicode/空格移动、同尺寸坏hash(原CLI exit4)、缺payload、缺support、遍历、源码夹带、缺runtime DLL均按预期；纠正后重跑0。JSON/HTML保留实际producer report、命令、exit与依赖清单。
- `m3-runtime-01` 经统一 Gpu wrapper，移动包再复制私有GUID；仅副本EngineConfig关闭多线程/graphics_job以满足原官方 `--e2e-capture 1 2 <frames.csv>` 契约，副本userDataRoot隔离。PATH仅Windows/System32及Windows，无SDK回退，未注入原生输入。
- 实际PID36664，11.08秒自然完成，3行frames、scene loaded、runtime shutdown、进程exit0、源包全部文件哈希未变；wrapper0。官方模式生成capture，视觉未分析，明确USER_SKIPPED。
- 只证明本机已安装系统/CRT与当前GPU环境。PE报告明确MSVCP/VCRUNTIME Debug、VCOMP140D、ucrtbased等外部依赖；不宣称可分发Release或全新未装CRT机器通过。Driver/SDK/核心Render错误不由此工具隐式修正。
- 原producer stage-plan.json包含本机source绝对路径，仅报告隐私提示；M4分发默认排除该非runtime文件。Data内HLSL与Inc头文件为声明的runtime support，不被误判开发源码。
- 原Player日志中的terrain缺项、反射静态分配leak仍保留；本次scene/有界帧/自然退出通过，不等于关闭核心原M4/M5或LT-001。
- 三managed项目离线Debug编译0warning/error；M3无C++修改，无需重复Engine编译。首次FileInfo条件表达式CS0173编译失败已修为显式FileSystemInfo类型，最终真实编译通过。

### M4 最终 Gate（2026-11-27）

- `Distribution.cs` 提供独立 archive/install/uninstall/project-export/crash-bundle。archive/install 必须先原 AiluBuild verify 成功；无注册表、系统环境、全局安装、崩溃handler或网络修改。
- 安装目标规范化后以路径SHA256命名Local Mutex，Install/Uninstall共用、从读取owner覆盖整次变更；忙时INSTALL_BUSY可重试。真实外持锁子进程两项均拒绝且owner未变。
- Fresh sibling stage复制并校验SHA256，提交前再次核对旧树无写入；成功升级保留previous-GUID owner树，失败只清理本次fresh stage；目录切换失败尝试还原旧树，异常明确PARTIAL_INSTALL/路径。目录切换第二步恢复分支未额外注入故障，不扩大测试声称。
- owner清单限定relative path/SHA256。用户新增文件保留；修改过的已安装文件与新版本同名时升级拒绝并保留；卸载仅删除hash仍匹配的owned文件，修改项保留。部分卸载IO失败保留owner并明确PARTIAL_UNINSTALL，实际锁文件失败后纠正重试已通过。
- `m4-distribution-01` FAIL：卸载动作完成后JsonArray自定义值收据序列化错误；原失败证据与用户文件保持。显式JsonSerializerOptions.Default和JsonValue.Create修复，收据输出失败明确PARTIAL_OPERATION。
- `m4-distribution-02`27项PASS；`-03`33项PASS；最终`-04`35项PASS（真实CLI执行与独立断言）。包括实际中途stage复制失败清理/原树不变、mutex、配置冲突、锁文件、升级/卸载保留用户数据、owner遍历拒绝、zip逐条hash/不可覆盖、项目导出不写源树、crash默认脱敏/原dump明确opt-in。
- 原始dump默认省略，原因列入bundle.json；仅include_unredacted_dumps=true收进unredacted-dumps，contains_unredacted_dump=true。文本脱敏为best effort，所有bundle均manual_review_required=true，未上传/未收集实际用户dump。
- 最终三managed项目离线Debug编译0warning/error；序列化变更回归`m4-report-regression`38项、`m4-report-cli-regression`7次CLI均PASS。坏PE输入明确exit2，`m3-static-04`13次CLI最终PASS。
- `delivery` 两个实际managed ZIP，排除PDB/runtimeconfig.dev.json，逐文件SHA256；staged ReleaseTools --help exit0。WinForms最终包启动按用户决定USER_SKIPPED。
- main_widget.json原始2209字节与SHA256始终基线，未改写/提交；preset桥不提交，核心/共享/生成文件无内容变更。自有进程与wrapper全部结束，锁释放。
- 原核心M4/M5、LT-001和Debug外部CRT/GPU环境限制保留，S6完成不关闭其他执行计划。完整交付与重跑见delivery-report.md/maintainer-guide.md。
