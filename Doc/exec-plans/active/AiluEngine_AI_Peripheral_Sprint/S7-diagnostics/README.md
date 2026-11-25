# S7 — 性能分析与可视化诊断工具 · ExecPlan

## Purpose

将现有 Benchmark、FrameDebugger、ImageCapture、DiagSessionProfiler 数据转化为可比较、可导航、可定位问题的开发工具，不擅自修改被测系统。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不修改现有 Benchmark oracle、采样契约、计时点、FrameCapture schema、RHI/RenderGraph/PSO、现有 FrameDebuggerWindow/RenderGraphTextureWindow；不依据报告自动修改引擎性能。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

S7 拥有已采集性能、帧 capture、GPU resource/PSO 运行时观测的离线分析；S1 拥有运行调度及通用回归报告；S2 拥有 Shader 静态/编译诊断；S3 拥有资产纹理预览。

### Write Allowlist

- `Tools/DiagnosticsDashboard/**`
- `Tools/DiagSessionProfiler/**（排除已有公共输出 schema 的破坏性改动）`
- `Editor/Inc/Diagnostics/**`
- `Editor/Src/Diagnostics/**`
- `Test/DiagnosticsDashboard/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S7-diagnostics/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s7-diagnostics`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S7\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

已有 Test/Benchmark 系列与测量契约、Tools/DiagSessionProfiler、FrameCaptureTypes/Writer、FrameDebuggerWindow、RenderGraphTextureWindow、ImageCapture encoders。FrameCapture 已区分 executed/recorded/skipped 等事件状态；Benchmark 有独立 GPU timing/geometry oracle。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 将现有 Benchmark、FrameDebugger、ImageCapture、DiagSessionProfiler 数据转化为可比较、可导航、可定位问题的开发工具，不擅自修改被测系统。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Test/BenchmarkUsage.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/BenchmarkUsage.md)
- [`Test/BenchmarkMeasurementContract.py`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/BenchmarkMeasurementContract.py)
- [`Test/BenchmarkSchema.json`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/BenchmarkSchema.json)
- [`Tools/DiagSessionProfiler/README.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Tools/DiagSessionProfiler/README.md)
- [`Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h)
- [`Engine/Inc/Render/FrameDebugger/FrameCaptureWriter.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Render/FrameDebugger/FrameCaptureWriter.h)
- [`Editor/Inc/Widgets/FrameDebuggerWindow.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Widgets/FrameDebuggerWindow.h)
- [`Editor/Inc/Widgets/RenderGraphTextureWindow.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Widgets/RenderGraphTextureWindow.h)

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [数据契约与离线 Adapter](m0-adapters.md) | NOT_STARTED |
| M1 | [Performance Dashboard 与 CPU Profile Analyzer](m1-benchmark.md) | NOT_STARTED |
| M2 | [Frame Capture / RenderGraph Viewer](m2-capture.md) | NOT_STARTED |
| M3 | [PSO、显存与历史浏览](m3-diagnostics.md) | NOT_STARTED |
| M4 | [独立 UI、报告与集成](m4-delivery.md) | NOT_STARTED |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries

唯一进度入口：[progress.md](progress.md)。初始 M0，所有阶段尚未执行。

## Validation

各 M 文件包含实际任务验收要求；遵循全局协议。基线已有失败保留，新增失败不能通过放宽 oracle 解决。阶段通过须包含实际命令、结果和证据链接，单独记录集成后验收。

## Known Follow-ups

公共接入、不可读数据、现有 API 缺口记录于 `integration-request.md` / `feature-requests.md`，不得擅自扩展核心。若阻塞本阶段必需交付，保持 BLOCKED 而非跳过。

## Outcomes

尚未执行。结束时填写可用功能、未完成项、测试范围、回滚说明和维护者指南。

## Resume Protocol

阅读根 AGENTS、全局协议、本 README、progress、当前 M 文件及对应源码。仅当前 M Gate PASS 后再加载下一阶段。
