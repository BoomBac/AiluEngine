# Current C++ compilation diagnosis

## Purpose / Scope
对当前 dirty workspace 的 Editor 及其实际依赖做完整 Debug Rebuild，采集 C++ Build Insights 和 MSBuild binlog，定位源码与模块边界成本。

## Non-goals
不修改引擎业务源码，不调整编译参数、PCH、依赖架构，不启动 Editor 或无关 Smoke 工程。

## Architecture Constraints
遵守现有 build-debug preset 和 generator instance；只添加 Rebuild 和采集日志参数。保留既有修改与原始 ETL；分析器编译在采集停止后进行。

## Baseline
现有 F:/AiluEngine/build/debug；VS18 x64 Debug、v145。IDE E:/VS2026 与 CMake 实际 BuildTools instance 分别记录。旧报告仅供工具复用，不冒充当前采样。

## Target Outcome
当前采样证据、完整 Top30 与 include chains、源码成因与收益/风险排序、可重跑脚本；累计工作量、墙钟和关键路径分别解释。

## Relevant Files
Tools/BuildDiagnostics/*；CMakePresets.json；Engine/Editor/AiluHeadTool CMakeLists；Doc/architecture/cpp-build-boundaries.md；本轮性能报告。

## Milestones / Milestone Overview
1. M1 环境定位与完整采集，见 m1-capture.md。
2. M2 官方分析器、结构化导出与核验，见 m2-analysis.md（M1 通过后建立）。
3. M3 源码诊断与交付，见 m3-report.md（M2 通过后建立）。

## Global Rules
产物仅写 F:/AiluEngine/TestArtifacts/ 的新目录。失败原样保留，不能把失败构建或旧采样当作成功基线。
每个阶段验证并更新 progress 后再进入下一阶段；不把并行或嵌套 span 相加后宣称墙钟收益。

## Known Follow-ups
任何源码优化与 A/B 验收均属于后续独立任务。

## Resume Protocol
读 README、progress、当前 milestone；检查 capture.json、进程/session 和输出目录；不要无故重跑完整构建。
