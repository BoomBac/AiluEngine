# 当前 C++ 编译性能诊断

## Purpose / Scope / Non-goals

使用现有 Debug 配置完整 Rebuild Editor 及依赖，采集 Build Insights level3 与 MSBuild binlog，诊断源码依赖、头设计、模板、PCH、并行度和关键路径。不修改业务源码、架构或编译选项。

## Architecture Constraints

以当前 CMake cache 的 VS instance 和 build-debug preset 为准；不运行 Smoke 或 Editor。保留用户 dirty changes。正常构建可能更新 generated 输出，单独审计。

## Baseline / Target Outcome

历史计划引用的 F 盘目录当前不存在，不能作为本次证据。重新采集；原始 ETL 与所有测试输出位于 F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-session-01。
目标是可验证基线、完整热点与源码根因报告、可重复执行的工具。累计工作量、墙钟和关键路径分别解释。

## Relevant Files

Tools/BuildDiagnostics/；Engine/Editor/AiluHeadTool/AiluMath/CMakeLists.txt；Doc/architecture/cpp-build-boundaries.md；实际热点源码。

## Milestones / Milestone Overview

1. [M1 采集](m1-capture.md)：定位工具、采集并验证成功状态与输入一致性。
2. [M2 分析](m2-analysis.md)：官方样例与 SDK 导出、数据核验、源码根因与优先级报告。

## Global Rules / Known Follow-ups

不把旧计划中的数字当作本轮数据，不将并行活动累加值称为墙钟节省。权限或组件缺失须如实记录。

## Resume Protocol

读取 README、progress 和当前 milestone，确认自身采集 session 状态再继续，不重复启动构建或停止他人 session。
