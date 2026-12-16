# 当前编译基线重采集

## Purpose / Scope / Non-goals

按当前源码完整 Rebuild Editor 与实际依赖，采集 Build Insights / binlog，覆盖项目、TU、头文件、模板、包含链、阶段、并行与失效范围。
不修改业务源码、架构或编译参数；构建自身的正常 CMake / codegen 输出允许更新。失败时保留真实证据，不伪装完整基线。
后续用户例外授权仅修复构建阻断的头依赖/声明；最新要求处理后暂停，等待命令才可再次 Rebuild，此状态见 progress.md。

## Architecture Constraints / Baseline / Target Outcome

沿用 build-debug 现有 generator instance 和配置，排除独立 Smoke 目标；原始比较依据为 2026-12-14 首次诊断。
累计 elapsed、墙钟和关键路径分别报告；优化后数据不能倒推单项因果收益。

## Relevant Files

Tools/BuildDiagnostics；Doc/performance/2026/2026-12-14-cpp-build-diagnosis.md；当前实际热点源码与 architecture 对应文档。
成功产物：F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-rerun-4/。此前失败轮保留独立目录，不作为成功基线。
交付报告：Doc/performance/2026/2026-12-15-cpp-build-diagnosis.md；完整 Top30 数据附录为同目录 2026-12-15-cpp-build-hotspots.md。

## Milestones

1. [M1 采集](m1-capture.md)：真实 Rebuild、ETL/JSON/binlog、环境与源码审计。
2. [M2 分析交付](m2-analysis.md)：官方分析、结构化核验、源码根因及报告。

## Known Follow-ups / Resume Protocol

本任务 M1/M2 已通过，状态与历史见 progress.md。后续优化仅为诊断建议，未实施；精确单项 A/B、无采集对照与 header-touch 增量实验尚未进行。
读本文件、progress.md、当前 milestone 及新目录日志；不要重启或停止其它采集 session，不修改业务来让采集通过。
