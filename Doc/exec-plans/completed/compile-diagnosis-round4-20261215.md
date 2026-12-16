# 第四轮编译诊断

## Purpose / Scope / Non-goals

当前优化源码按既有Debug配置完整Rebuild Editor及依赖，Build Insights level3与binlog采集，直接对比session-03并记录四轮趋势。不改业务、架构或参数，不运行Editor、独立Smoke/Player。

## Architecture Constraints

保持同vcperf/官方分析器，复制并校验SHA256。产物写F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-session-04；保留dirty changes。区别累计、墙钟、union、WCTR与实际串行门槛。

## Baseline / Target Outcome

session-03已验证：wall146.1268949s、FE1922.4320973s、BE312.8909148s，933源/934实例；包含-force与bootstrap状态差异。目标为完整新热点、输入/生成状态/环境审计和源码根因。

## Relevant Files

Tools/BuildDiagnostics；Doc/architecture/cpp-build-boundaries.md；报告Doc/performance/2026/2026-12-15-cpp-compilation-round4.md。

## Milestones

- M1：同配置采集、退出码/dropped检查、源码与启动前/结束后项目快照、实际工程范围。
- M2：官方/SDK交叉核验、上一轮对比与四轮趋势、当前源码及生成状态解释，完成报告。

## Current Milestone / Progress

M1/M2均已通过。wall114.8838597s，start/build/stop/analyze均exit=0，四项dropped=0。

## Decision Log

增加只读项目引用闭包快照，保留重生成前后XML；不以条件未求值XML替代实际命令。不预先configure，不消除本轮正常重生成开销。

## Surprises & Discoveries / Validation / Blockers

1786/282输入前后hash一致，相对session-03仅两份PCH加future（Editor另有换行差异）；生成代码未变。
启动前/结束后12工程快照均已保存；启动前codegen无-force、Engine无bootstrap源，实际增量生成0.376s。
raw.etl=3186622464 bytes，timetrace.json=245074170 bytes；与第三轮生成状态不同，不能将墙钟下降全部归因PCH。

## Known Follow-ups

单次插桩结果不是单项优化隔离收益；不伪造精确模板触发行、CPU/IO归因或完整ready-time DAG。

## Outcomes

报告Doc/performance/2026/2026-12-15-cpp-compilation-round4.md；本轮完整热点/comparison及四轮trend保留session-04。
933源/934实例；FE1745.2115091s、BE284.9316881s，累计2030.1431972s，较第三轮-9.18%；模板事件4830790（-3.21%）。
wall较第三轮-31.243s，约16.778s来自ZERO_CHECK/codegen任务恢复；不能全归于PCH。
future/ppltasks解析145→3，future累计28.728→0.305s；PCH创建Engine1.884s/Editor1.780s。
官方Top30匹配、JSON961109事件可解析、binlog无错误/未配对/失败工程；源码/项目/Cache前后稳定。
新增项目快照工具已通过语法检查和本轮12工程前后集成验证；没有额外业务构建、业务源码/架构/参数修改。
最终报告经独立只读复核，无必须修正事实错误；24个项目快照hash、报告链接和Top30产物检查通过，已生成原始校验和及delivery.json并归档。

## Resume Protocol

读本文件和session-04/capture.json，只处理自身session；M1通过后验收M2。保留旧证据，完成后归档。
