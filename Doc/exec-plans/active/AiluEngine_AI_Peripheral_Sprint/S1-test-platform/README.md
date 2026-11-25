# S1 — 统一测试与回归平台 · ExecPlan

## Purpose

将分散的 Smoke、回归、Editor 自动化、GPU 与 Benchmark 执行入口统一为可重复、可追踪的测试调度与报告平台。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不重写测试判定、Benchmark 测量契约、现有渲染测试脚本；不创建另一套 Editor Automation；不为测试通过而改生产代码。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

测试执行平台拥有 case manifest、统一执行结果、资源锁和报告格式；S7 只消费报告及 Benchmark 原始数据。其他任务的 smoke 可独立执行，集成后再登记。

### Write Allowlist

- `Tools/TestPlatform/**`
- `Test/TestPlatform/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S1-test-platform/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s1-test-platform`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S1\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

Test/CMakeLists.txt 已注册大量独立 C++ smoke；Test/RunBenchmark.py、BenchmarkCases.json、RunEditorPanelAcceptance.ps1 及诸多 Analyze*.py、*.mjs 已形成独立 oracle。现有测试有外部 fixture、SDK、GPU、Editor 进程等不同前置条件。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 将分散的 Smoke、回归、Editor 自动化、GPU 与 Benchmark 执行入口统一为可重复、可追踪的测试调度与报告平台。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Test/CMakeLists.txt`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/CMakeLists.txt)
- [`Test/BenchmarkUsage.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/BenchmarkUsage.md)
- [`Test/RunBenchmark.py`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/RunBenchmark.py)
- [`Test/RunEditorPanelAcceptance.ps1`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/RunEditorPanelAcceptance.ps1)
- [`Test/RunE2EGameMcpSmoke.ps1`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/RunE2EGameMcpSmoke.ps1)
- [`Doc/architecture/e2e-game-acceptance.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/e2e-game-acceptance.md)

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [测试清单与执行契约](m0-inventory.md) | NOT_STARTED |
| M1 | [独立 Runner 与环境隔离](m1-runner.md) | NOT_STARTED |
| M2 | [统一报告与历史比较](m2-report.md) | NOT_STARTED |
| M3 | [本地入口、CI 与扩展注册](m3-integration.md) | NOT_STARTED |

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
