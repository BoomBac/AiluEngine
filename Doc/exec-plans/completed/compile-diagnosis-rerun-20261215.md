# 优化后编译诊断复采

## Purpose / Scope / Non-goals

对当前优化后的源码以原Debug配置完整Rebuild Editor及依赖，采集Build Insights level3和binlog，并与上一轮比较。不修改业务、架构或编译参数，不构建独立Smoke工程。

## Architecture Constraints

复用Tools/BuildDiagnostics，固定上一轮vcperf及官方分析器。保留dirty changes，正常codegen变动单独审计。累计工作、墙钟、WCTR和实际串行门槛分别解释。

## Baseline

F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-session-01：wall141.7292155s，FE2194.7231647s，BE348.0278368s，验证通过。

## Target Outcome / Relevant Files

新目录F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-session-02保留ETL/JSON/binlog/热点/对比；报告位于Doc/performance/2026/2026-12-15-cpp-compilation-rerun.md。
工具：Tools/BuildDiagnostics；架构：Doc/architecture/cpp-build-boundaries.md；按本次实际变化核查源码。

## Milestones

- M1采集：start/build/stop/analyze成功、dropped=0、记录输入稳定性与实际目标范围。未通过不进入成功基线比较。
- M2分析：复用官方工具，统计核验通过，再输出环境/输入差异、热点变化、关键收尾和当前源码根因。

## Current Milestone / Progress

M1/M2均已通过。start/build/stop/analyze均exit=0，wall120.3604938s，四项dropped=0。

## Decision Log

使用原命令cmake --build --preset build-debug --target Editor -- /t:Rebuild；同一/noadmin /level3模式，不额外构建。

## Surprises & Discoveries / Validation / Blockers

1780非generated、280generated输入前后hash一致。raw.etl=3338665984 bytes；timetrace.json=266181002 bytes。
与上一轮相比非generated新增28/修改362，generated新增24/修改55；并非隔离单项优化。
环境/工具版本相同，分析器从session-01复制并校验SHA256，无额外工具编译。
复用成功后，外层shell把空LASTEXITCODE误判为失败，已按PowerShell成功语义继续；未重复采集，无采样失败。

## Known Follow-ups

单次插桩前后差异是观测变化，不能隔离为单项优化加速比；精确模板触发行和完整OS wait DAG仍非当前导出能力。

## Outcomes

报告：Doc/performance/2026/2026-12-15-cpp-compilation-rerun.md；完整热点及comparison在session-02目录。
931唯一路径/932实例，FE1893.7116385s、BE296.0521576s，累计比上轮减少13.88%；模板事件减少13.02%。
wall减少21.369s，其中MSBuild减少14.604s、外层减少6.765s；上轮CMake重生成不能归因于源码优化。
官方Top30交叉核验通过、JSON1045537事件可解析、binlog无失败或未配对事件，跟踪TU完整。
模板导航补充bool变量模板识别，真实本机xutility:1518验证，30/30项有声明候选；不伪造精确触发行。
没有业务源码、架构、编译参数改动或额外业务测试；报告更新已完成/剩余问题，不重复推荐已落地项目。
报告经独立只读复核，修正当前generator行号，数据及剩余候选核对通过；完成归档。

## Resume Protocol

读取本文件、session-02/capture.json及日志；只处理自身session，不重复启动构建或停止他人任务。M1后才分析，再归档计划。
