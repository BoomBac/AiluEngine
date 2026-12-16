# 第三轮编译诊断

## Purpose / Scope / Non-goals

按当前Debug配置完整Rebuild Editor及依赖，采集Build Insights level3与MSBuild binlog，对比session-02，另保留session-01整体趋势。不修改业务源码、架构或参数，不构建独立Smoke/Player，不运行Editor。

## Architecture Constraints

复用Tools/BuildDiagnostics及同版本vcperf/官方样例；所有原始产物写入F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-session-03。保留dirty changes及正常codegen结果，区分累计/墙钟/union/WCTR。

## Baseline / Target Outcome

session-02已核验：wall120.3604938s、FE1893.7116385s、BE296.0521576s；931源/932实例。目标为完整新热点、输入/环境核验、上一轮对比及当前源码根因报告。

## Relevant Files

Tools/BuildDiagnostics；Doc/architecture/cpp-build-boundaries.md；报告Doc/performance/2026/2026-12-15-cpp-compilation-round3.md。

## Milestones

- M1：采集成功、四项dropped为零、审计输入稳定性与实际目标。
- M2：官方与SDK统计交叉核验，再比较阶段/热点/失效范围/实际收尾并结合当前源码解释。

## Current Milestone / Progress

M1/M2均已通过。start/build/stop/analyze均exit=0，wall146.1268949s，四项dropped=0。

## Decision Log

保持cmake --build --preset build-debug --target Editor -- /t:Rebuild和/noadmin /level3，不额外编译工具；固定分析器并核验复制SHA256。

## Surprises & Discoveries / Validation / Blockers

1786非generated、282generated输入前后hash一致；raw.etl=3254779904 bytes。
相对session-02，非generated新增6/修改64，generated新增2/修改2。
实际命令记录带AiluHeadTool.exe -force；codegen ParallelCustomBuild0.829767→13.184249s，ZERO_CHECK0.106818→4.506881s。
AssetDependency.h.cpp为reflection-bootstrap实际转发TU，不是头校验；后置项目XML已切换真实gen.cpp，不能当完全冻结的执行源图。

## Known Follow-ups

单次插桩前后观测不隔离单项优化；不把头/模板inclusive相加当墙钟收益，不伪造完整ready-time DAG或精确实例化触发行。

## Outcomes

报告Doc/performance/2026/2026-12-15-cpp-compilation-round3.md；新完整热点、comparison和三轮trend保留在session-03。
933源/934实例；FE1922.4320973s、BE312.8909148s，累计较上轮+2.08%，模板事件-2.32%，本轮未测得整体加速。
wall+25.766s，已确认两个生成任务区间差+16.755s；其余CL/Link等也增加，不把全部回退归于codegen或某一项源码优化。
官方Top30匹配、JSON1080785事件可解析、binlog无错误/未配对/失败工程，跟踪TU完整、源码hash稳定。
Undo/AssetEditor/JsonArchive inclusive分别下降90.73%/49.44%/19.94%；已落地项与剩余候选重新排序。
保留bootstrap源与实际-force命令证据，明确后置XML执行图限制；无业务源码、架构、参数修改或额外业务构建。
报告经独立只读复核，无必须修正的事实错误；链接/Top30产物检查通过，已生成原始校验和与delivery.json并归档。

## Resume Protocol

读本文件与session-03/capture.json，确认自身session状态，不重复构建或停止他人进程。M1通过后才验收分析；完成后归档。
