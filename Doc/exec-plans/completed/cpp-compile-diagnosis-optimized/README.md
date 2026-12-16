# Optimized C++ compile diagnosis

## Purpose / Scope
对优化后的当前工作区完整复采 Editor Debug Rebuild，与 2026-12-15 午间基线对照，重新解释全部编译热点。

## Non-goals / Architecture Constraints
只诊断和工具建设；不改业务源码或编译参数。保留 dirty changes；同 preset、目标闭包、collector 和分析器；不构建独立 Smoke。

## Baseline / Target Outcome
Before：F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-current，墙钟 549.900 秒。
After：F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-optimized。保存 raw ETL / JSON / binlog、源码哈希、完整 Top30 和可重跑对比。
区分累计 elapsed、墙钟、关键门槛和理论收益；两轮单次观测不是隔离 A/B。

## Relevant Files
Tools/BuildDiagnostics；Doc/architecture/cpp-build-boundaries.md；当前 Scene/Components、资源、反射、PCH 与 CMake；本轮性能报告。

## Milestones / Global Rules
M1 环境与完整采集；M2 官方分析器和数据核验；M3 源码解释、前后对比与交付。
每阶段通过后再进入下一阶段，只加载当前 milestone；原始失败数据保留，不能冒充成功基线。

## Known Follow-ups
进一步源码优化、增量触头实验和 CPU 调度归因另立任务。

## Resume Protocol
读 README / progress / 当前 milestone，检查本轮 capture.json 与进程状态；避免重复完整 Rebuild。
