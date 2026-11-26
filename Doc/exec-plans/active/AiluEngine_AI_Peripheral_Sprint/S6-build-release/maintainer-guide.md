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