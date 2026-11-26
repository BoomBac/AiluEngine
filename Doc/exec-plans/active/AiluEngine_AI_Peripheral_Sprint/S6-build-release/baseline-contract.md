# S6 M0 当前契约审计

- 实际源码基线：`b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`；分支 `codex/ai-peripheral/ai-peripheral-wave2-b1fc386c/s6`。
- 物理工作树：`F:/AiluEngine/Parallel/ai-peripheral-wave2-b1fc386c/worktrees/s6`。
- 构建/二进制：同 suite 的 `build/s6` / `artifacts/s6`；证据根 `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s6`。
- 参考计划 SHA `61d8083` 只保留为历史。实际基线已经包含后续 BuildPipeline 和 LightTransport 变更。
- `Check` 和 `Configure` 已实际通过；本地 managed presets 只用于隔离，禁止提交。

## CLI 与 producer 来源

`Tools/AiluBuild.cpp` 的 `ParseArguments`、`PrintUsage`：`validate/collect/build/verify`；使用宽字符 argv，重复和未知参数失败。
`verify` 仅接受 package，不接受 project/profile/output；validate 不接受 Player 选项。CLI 使用直接进程参数，默认输出 JSONL。
`ConsoleControlHandler` 设置原子取消标志；`IBuildReporter::IsCancellationRequested` 由 BuildPipeline 轮询。
取消不等于进程强杀：当前 WinForms `CancelProcess` 使用 `Kill(entireProcessTree:true)`，不能据此声称已有事务式取消报告。

`Engine/Inc/BuildPipeline/BuildPipeline.h`：0 success；2 usage；3 build failed；4 verify failed；5 canceled；10 internal error。
`Engine/Src/BuildPipeline/BuildPipeline.cpp::ReportJson`：`schema:1`，字段 command/buildId/success/exitCode/profile/project/package、
assetCount/cookedCount/cacheHitCount、graphReport/dependencyReport、stages/diagnostics。
CLI 事件独立 `version:1`，带 kind；不是 report schema。未提供 duration、timestamp、asset type bytes、压缩比；未来消费者不得用 0 伪造缺失值。
Manifest 是独立 version:1，生产者及 hash/path validation 只读消费，不修改。

## 已有验证边界

`Test/BuildCliSmoke.cpp` 仅启动 AiluBuild collect、错误 profile validate、`build --no-build-player` 缺失 Player 失败；不会启动 GPU/Editor/Player。
`Test/PackageBuilderSmoke.cpp` 生成文本 Player.exe，调用 PackageBuilder，验证 typed Cook/cache、Manifest、损坏可选 PSO、必需字体缺失、保留旧包；不会启动文本 Player。
本任务 runner 额外固定 Unicode/空格路径并检查真实 report 字段与退出码。所有 fixture 均在本任务证据根，不读取真实 AiluTestProj。

## 当前历史未关闭项

原 BuildPipeline progress：M4 GUI/CLI parity、实时进度、Cancel、关闭/重开、Build & Run、dirty-state 选择未验收；M5 整体发布验收未关闭。
M1 no-DX12 oracle 明确延后；M5.2 Shader 是限定通过，历史 packaged Player shutdown FAIL 仍保留。
LT-001 Open / M5 user-released with known defect：仅 LightTransport M5 放行，不自动豁免 M6/M7，S6 不修改其代码或状态。

## 最小后续实现清单

M1 只消费现有 report/Manifest，新增 S6 history/summary/comparison adapter；不复制 S4 扫描与 S7 性能解释。
M2 核验既有 WinForms/Editor 行为，真正桌面预约后才能执行 GUI 输入和 Player 启动。
M3/M4 按当前 milestone 逐项加载及验收；任何核心接口缺口走 feature/integration request。