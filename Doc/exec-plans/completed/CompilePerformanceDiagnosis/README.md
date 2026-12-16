# C++ 编译性能诊断

## Purpose / Scope / Non-goals
对当前 dirty checkout 的 Editor 及其依赖执行现有 Debug Rebuild，采集 Build Insights / binlog，诊断源码依赖、头文件、模板、阶段分布、并行和关键路径。交付可复用工具及中文报告。不修改业务源码、工程架构、编译参数；不实现优化。

## Architecture Constraints
保留现有 CMake generator instance、Debug 参数、PCH、Unity 设置。只指定 Editor，排除独立 Smoke Test target。正常反射生成流程可能更新 generated files，必须检查并记录，不手工覆盖。原始及中间产物仅写任务 F 盘目录。

## Baseline / Target Outcome
2026-12-14；现有 build-debug 位于 F:/AiluEngine/build/debug，绑定 VS 18 BuildTools。E:/VS2026 的 vcperf 2.7 Level3/noadmin 采集成功，0 dropped events。正式Rebuild基线1031.524690s，原始ETL/binlog、转换JSON及核验结果全部保留。
目标：有来源、可复算的 top30 TU/header、include chains、模板位置、阶段和工程依赖诊断；缺失能力明确标记。

## Relevant Files
Tools/BuildDiagnostics/；CMakePresets.json；根目录、Engine、Editor CMakeLists.txt；Engine/Inc/pch.h；Doc/architecture/{index,reflection-codegen,editor-runtime-boundary,rendering,asset-system}.md。

## Milestones
1. m1-capture.md：工具定位、Rebuild、原始采集及完整性检查。
2. m2-analysis.md：结构化分析与源码根因。
3. m3-report.md：报告、复用说明和工具验证。

## 全局规则 / Known Follow-ups
区分墙钟、累计工作和关键路径；嵌套 inclusive spans 不直接相加。Level3 有采集开销，无未采集对照，不声称生产构建耗时完全相同。优化实施及 A/B 属后续任务。

## Resume Protocol
本任务已完成并归档。读 progress 获取交付与限制，报告位于 Doc/performance/2026/2026-12-14-cpp-build-diagnosis.md。
需要复算时读取任务 F 盘 capture.json 和 verification.json，按工具README运行分析；无须再次Rebuild。优化实施属于新任务。
