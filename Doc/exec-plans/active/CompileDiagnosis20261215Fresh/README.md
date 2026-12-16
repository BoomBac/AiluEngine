# 当前源码 C++ 编译性能诊断（新采集）

## Purpose / Scope / Non-goals

对当前 dirty workspace 完整 Rebuild Editor 与依赖，使用现有 Debug preset、Build Insights level3、MSBuild binlog。
输出源码根因、Top30、依赖/包含链/模板、PCH、失效预测、阶段/并行/关键路径分析和可复跑工具。
不修改业务源码、架构或编译参数；正常构建生成结果可能更新。既有诊断仅用于复用工具，不冒充本次证据。

## Architecture Constraints / Baseline / Target Outcome

以现有 cache 的 generator instance 为准，不切换到用户提供的 IDE 安装；累计工作量、墙钟和关键路径贡献分别报告。
保留所有用户修改。原始 ETL、JSON、binlog、工具及输入审计保存在 F:/AiluEngine/TestArtifacts 的全新任务目录。

## Relevant Files

Tools/BuildDiagnostics/；Doc/architecture/cpp-build-boundaries.md；Engine/Editor/CMakeLists.txt；实际热点源码。

## Target Outcome / Delivery

M1/M2 已通过；最终报告 Doc/performance/2026/2026-12-15-cpp-build-diagnosis-fresh.md，
附录为同目录 cpp-build-hotspots-fresh / cpp-build-architecture-fresh，附 timeline-fresh.svg。
本轮产物：F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-fresh-01/。

## Milestones / Milestone Overview

1. [M1](m1-capture.md)：定位、真实采集、构建/退出码/丢事件/输入稳定性验证；失败则不进入成功基线分析。
2. [M2](m2-analysis.md)：官方分析器与补充脚本、交叉核验、当前源码根因、报告与复跑说明。

## Global Rules / Known Follow-ups

禁止修改业务与编译参数；不运行 Editor 或无关 Smoke；不删除旧证据。只有本次成功数据可成为本次基线。
单次 level3 instrumentation 不证明无插桩速度；不做未经授权的优化或 header-touch 实验。

## Resume Protocol

读本文件、progress.md 和当前 milestone；核查本次产物/capture 状态再继续；不重复启动采集，不停止他人的进程/session。
