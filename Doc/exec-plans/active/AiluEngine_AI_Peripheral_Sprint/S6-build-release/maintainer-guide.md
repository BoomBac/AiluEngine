# S6 维护者指南

## Public API / Dependencies

`Test/ReleaseTools/InvokeBaseline.ps1`：PowerShell 7.2；参数 binaries、packages、evidence_root；消费现有 Debug AiluBuild/BuildCliSmoke/PackageBuilderSmoke。
`InvokeDesktopBaseline.ps1`：参数 executable、evidence_root，仅启动本任务 WinForms 并等待正常关闭；必须经统一 wrapper Desktop 运行。
当前未增加 production API、第三方依赖或新 schema producer。

## Ownership / Lifecycle / Threading / Data Flow

runner 拥有自有子进程和证据目录；CPU 子进程超时 180 秒仅停止自有进程树；stdout/stderr 并发读取后统一等待。
CPU 测试无 GPU/Editor/Player 启动；Desktop launcher 全生命周期由外围 wrapper 持 task/desktop OS 锁。
SDK 输入只读；runtime DLL 只复制到任务 binaries，记录 SHA256；不覆盖已有不同 hash 文件。
CLI/report/Manifest 保持原 producer，不写真实项目、共享配置或全局 session。

## Failure Behavior / Removal

fresh evidence 目录已存在时拒绝覆盖；失败仍保存 baseline-result.json 与已执行命令/退出码。未知缺字段失败，不静默构造值。
回滚 M0 独立提交即可移除 runner/审计文档；测试证据和既有核心保持。

## Validation

本次实际目录：suite `F:/AiluEngine/Parallel/ai-peripheral-wave2-b1fc386c`，任务 `s6`；证据根为同 suite-id 的 `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/.../s6`。
以下命令从 S6 物理 worktree 执行；`$tool` 指向协调者 wrapper。每次重跑必须更换证据目录后缀。

```powershell
$tool = 'C:/Users/BoomBac/OneDrive/AiluEngine/Scripts/Parallel/PeripheralWorkspace.ps1'
$suite = 'F:/AiluEngine/Parallel/ai-peripheral-wave2-b1fc386c'
$wt = "$suite/worktrees/s6"
$ev = 'F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s6'
& $tool -action Check -suite_root $suite -task s6
& $tool -action Configure -suite_root $suite -task s6
& $tool -action Build -suite_root $suite -task s6 -targets @('AiluBuild','BuildCliSmoke','PackageBuilderSmoke')
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path "$wt/Test/ReleaseTools/InvokeBaseline.ps1" `
    -command_args @('-binaries',"$suite/artifacts/s6/out/test/bin/x64/debug",'-packages',"$suite/deps/Packages",'-evidence_root',"$ev/m0-cpu-02")
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path dotnet -command_args @('build',
    "$wt/Tools/AiluBuildUI/AiluBuildUI.csproj",'-c','Debug','--source',"$ev/offline-source",
    '-p:RestoreFallbackFolders=C:/Users/BoomBac/.nuget/packages','-p:NuGetAudit=false','-p:UseSharedCompilation=false',
    "-p:BaseIntermediateOutputPath=$suite/build/s6/ui-obj/","-p:OutputPath=$suite/artifacts/s6/ui/",'-nodeReuse:false')
# 独占预约后；持锁直到 UI 正常关闭：
& $tool -action Invoke -suite_root $suite -task s6 -resource Desktop -command_path "$wt/Test/ReleaseTools/InvokeDesktopBaseline.ps1" `
    -command_args @('-executable',"$suite/artifacts/s6/ui/AiluBuildUI.exe",'-evidence_root',"$ev/m0-desktop-01")
```

CPU：48 checks PASS；WinForms collect：Completed、真实 report success/exitCode=0、正常退出 0。M0 不声明 Editor/Player/GPU 或完整发布通过。
## M1 Public API / Data Flow

`Tools/ReleaseTools/BuildReports.cs` 只有只读消费与显式输出，没有常驻 owner：`Summarize`、`Compare`、`Record`、`WritePair`。
由独立 CLI、WinForms 和测试直接链接同一文件；无共享 DLL、无核心 schema 修改、无共享 CMake 接入。
`summary/history` 输入 producer report，package 可显式覆盖；`compare` 输入 S6 schema 1 摘要。
`command=build` 的 report/Manifest 双 ID 不一致立即拒绝，避免历史报告关联到后续替换的同名包；verify 的运行 ID 不作等值假设。
JSON/HTML 都是本工具命名空间。历史由显式目录保存，SHA256 filename 不随 basename 冲突；相同摘要导入幂等。

### M1 Ownership / Lifecycle / Threading / Failure Behavior

离线 adapter 同步完成，没有 background service。目录扫描在当前 CLI 线程，支持外部传入的 CancellationToken。
WinForms 新增 Report History 只显示已生成 JSON，不扫描包、不启动进程、不隐式写历史。窗口由 using scope 在关闭后释放。
原文件和 Manifest 只读；输出使用独立临时文件和不覆盖 move。JSON/HTML 第二个输出失败回滚本次新建 JSON，清理失败会报明确 PARTIAL_OUTPUT。
HTML 无脚本/外链并编码输入；损坏 JSON、未知版本、负值、unsafe path 和缺 payload 失败。不复制核心 hash verifier。
删除 M1 独立提交即移除 adapter/工具/viewer（csproj linked source 一并回滚），M0 runner 可保留。

### M1 Validation

先创建过的 `$tool/$suite/$wt/$ev` 同上；实际使用 `m1-tests-05` / `m1-cli-03`，下次须使用新目录。

```powershell
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path "$wt/Test/ReleaseTools/BuildManaged.ps1" `
    -command_args @('-worktree',$wt,'-build_root',"$suite/build/s6",'-binary_root',"$suite/artifacts/s6",
    '-offline_source',"$ev/offline-source",'-fallback_packages','C:/Users/BoomBac/.nuget/packages')
# $pkg 是 m0-cpu-02 下唯一 PackageBuilderSmoke_*/Build/Windows-x64/windows_development；只读，不执行其文本 Player。
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path dotnet -command_args @(
    "$suite/artifacts/s6/release-tests/ReleaseToolsTests.dll","$ev/m1-tests-05","$ev/m0-desktop-01/Reports/collect-report.json",$pkg)
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path "$wt/Test/ReleaseTools/InvokeReportTools.ps1" `
    -command_args @('-tool_dll',"$suite/artifacts/s6/release-tool/ReleaseTools.dll",'-test_data',"$ev/m1-tests-05",
    '-producer_report',"$ev/m0-desktop-01/Reports/collect-report.json",'-evidence_root',"$ev/m1-cli-03")
```

29 CPU checks 和 7 CLI 执行 PASS；独立目录扫描核对真实 PackageBuilderSmoke 包字节；缺失耗时 null，逻辑/物理字节分开。
损坏 JSON、历史同名包被替换、verify 独立 ID、长文件名使 HTML 第二输出失败后的清理均覆盖。
三 managed 项目 Debug 离线编译 0 warning/error；本阶段无 C++ 修改，Engine build N/A。原生 viewer 检查另见 progress。
M1 原生 Report History：摘要/比较/损坏 JSON 三项 PASS；m1-desktop-01/native-result.json、summary-native.jpg，正常退出0。用户Esc暂停和后续明确恢复授权保留在progress，不视为失败被豁免。

## M2 前端与运行隔离

Editor Build Profiles 勾选 Use prebuilt Player 并选 wrapper build-debug 编出的 Player.exe，前端使用既有 `--no-build-player --player`。
Build/Build&Run 入口明确选择 Build saved version 或 Cancel；仅消费磁盘已保存版本，不调用 SaveAll/Discard。
全局 Save/Discard API 不在本任务公开契约内；既有磁盘快照语义完整保留。

Private run copy 默认关闭；普通发布包启动行为保持。勾选后 filesystem copy 在后台，UI 线程只轮询/启动进程；
副本仅使用现有 player.json.userDataRoot，完成后可保留日志/cache。未完成副本失败/取消时仅清理本次新建 GUID；清理失败明确 PARTIAL_RUN_COPY。
WinForms 关闭等待本任务正在运行的子进程和输出 drain，取消不再触发 RunAfter。

实际构建：wrapper `-action Build -targets @('Editor','Player')`，最终 UI 修正后 `-targets @('Editor')`；都仅 build-debug。
Managed 离线构建命令复用 M1 BuildManaged.ps1；38 checks 结果 `m2-managed-02/test-result.json`。
真实 native-03 的 saved snapshot/parity/build-run 证据见 progress；交互剩余项按用户决定 USER_SKIPPED，不再作为实现提交阻塞。
回滚本阶段提交移除新增前端选项和 RunCopies；原核心/manifest/player/runtime service 无变更。

## M3 发布检查与非交互运行

```text
ReleaseTools verify <published-package> <AiluBuild.exe> <fresh-result.json>
ReleaseTools prepare-run <published-package> <explicit-run-root> <fresh-run.json>
```

verify 输出 JSON/HTML、`.producer.json`、stdout/stderr；0=外围静态及原CLI hash通过，4=原CLI拒绝，2=输入/预检错误。
任何已有输出均拒绝；输入包只读；子进程仅 AiluBuild verify，120秒失败终止自身进程树。报告不把静态PASS当作干净机器/视觉PASS。
prepare-run 显式创建GUID副本并返回exe/cwd/userDataRoot，未启动Player。副本失败清理继承M2边界。

```powershell
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path "$wt/Test/ReleaseTools/InvokeReleaseValidation.ps1" `
    -command_args @('-tool_dll',"$suite/artifacts/s6/release-tool/ReleaseTools.dll",'-build_tool',"$suite/artifacts/s6/out/test/bin/x64/debug/AiluBuild.exe",
    '-package',$pkg,'-evidence_root',"$ev/m3-static-03")
& $tool -action Invoke -suite_root $suite -task s6 -resource Gpu -command_path "$wt/Test/ReleaseTools/InvokeMovedPlayer.ps1" `
    -command_args @('-tool_dll',"$suite/artifacts/s6/release-tool/ReleaseTools.dll",'-package',$pkg,'-evidence_root',"$ev/m3-runtime-01")
```

每次使用fresh证据目录。Gpu runner使用原Player官方e2e-capture自动退出，没有CUA；若自然前台握手不可得，失败记录保留，不能伪造foreground。
600秒上限只终止本runner持有的子进程树；exact exe/cwd/args/PID/exit/环境及源文件不变oracle保存于runtime-result.json。
需Windows x64/DX12 GPU与驱动；Debug包实际导入开发CRT/OpenMP，不作为普通用户Release安装包认证。

## M4 安装、归档与离线诊断

```text
ReleaseTools archive <package> <AiluBuild.exe> <fresh-portable.zip>
ReleaseTools install <package> <AiluBuild.exe> <target-directory> <fresh-receipt.json>
ReleaseTools uninstall <owner-marked-directory> <fresh-receipt.json>
ReleaseTools project-export <project.ailuproject> <fresh-inventory.json>
ReleaseTools crash-bundle <explicit-request.json> <fresh-bundle.zip>
```

archive/install先写相邻`.verification.json`及原CLI日志；已存在任一验证输出时选新输出路径重试。0=完成，2=输入/外围失败，原权威验证结果在验证报告中。
结果与HTML写入失败若动作已完成，明确PARTIAL_OPERATION；先检查实际target/receipt位置，不把错误码当成“没有发生变更”。
所有目标/输出需与source分树；不接受reparse或文件系统根。安装目录必须全新或带有效`.ailu-install-owner.json`。
先关闭使用安装目录的应用；工具不停止外部进程。同目标跨进程install/uninstall返回INSTALL_BUSY时稍后重试。
升级先staging，核对旧树未变化，再原子目录切换；成功的`<target>.previous-GUID`保留完整旧树。回滚需维护者在关闭应用后显式处理旧/新目录；
可用uninstall清理owner备份内未修改的管理文件，用户文件仍保留。工具不自动清理旧备份或用户数据。
用户修改与incoming文件冲突时升级失败保留原件；先自行备份/协调修改再重试。卸载只删原SHA256仍匹配的文件；未列出/修改过文件全部保留。
PARTIAL_UNINSTALL且owner仍在时，排除IO错误后使用新receipt重试；已删除项会被跳过。PARTIAL_INSTALL含stage/previous路径，保留现场后处理，不递归删除未知目录。

portable zip内`.ailu-release-inventory.json`逐文件SHA256/bytes，默认排除stage-plan与本地日志；保留声明的HLSL/头文件。
project-export只输出descriptor+Assets+Config的清单，不复制Library/Intermediate/Saved/Build/.ailu；输出必须在项目外。

crash request示例（仅显式列出的本地输入；路径由调用者选择）：

```json
{
  "schema": 1,
  "files": [{"path": "F:/task/logs/engine.log"}, {"path": "F:/task/crash.dmp"}],
  "redact_roots": ["F:/task/private-project"],
  "environment": {"engine_version": "version", "build_id": "build", "os_version": "Windows", "gpu_name": "adapter", "driver_version": "driver"},
  "include_unredacted_dumps": false
}
```

只读取log/txt/json/dmp，最多64文件、文本每份32MiB、dump每份128MiB、总输入256MiB。环境仅五个显式版本字段，不自动枚举用户系统。
文本处理用户目录、指定roots（含转义路径）、常见secret赋值与邮件；这是best effort，任何bundle分享前必须自行检查。
原始dump包含任意进程内存，无法可靠脱敏，默认只列省略原因；true显式选择后归入unredacted-dumps并明确标记。工具永不上传、发消息或安装handler。

```powershell
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path "$wt/Test/ReleaseTools/InvokeDistributionValidation.ps1" `
    -command_args @('-tool_dll',"$suite/artifacts/s6/release-tool/ReleaseTools.dll",'-build_tool',"$suite/artifacts/s6/out/test/bin/x64/debug/AiluBuild.exe",
    '-package',$pkg,'-evidence_root',"$ev/m4-distribution-04")
& $tool -action Invoke -suite_root $suite -task s6 -resource Cpu -command_path "$wt/Test/ReleaseTools/PrepareDelivery.ps1" `
    -command_args @('-binary_root',"$suite/artifacts/s6",'-evidence_root',"$ev/delivery")
```

重跑均换fresh目录；本次已存在目录是证据。工具ZIP要求.NET8（UI需WindowsDesktop runtime）；不包含系统/全局runtime安装。
ReleaseTools/AiluBuildUI为独立工具，删除本阶段文件/回滚M4提交不会修改Player加载器或发布Manifest。
