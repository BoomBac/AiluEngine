# S6 — 构建、发布与安装工具 · ExecPlan

## Purpose

在已有 BuildPipeline、AiluBuild、AiluBuildUI 和 BuildWindow 之上完善发布外围能力与验收，而不改变 Cook、Manifest、Player 或资源生命周期契约。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不修改 Engine/BuildPipeline、Player、AiluBuild.cpp CLI 协议、PackageManifest、共享 TaskService/ProgressService、Scripts/setup_ext.ps1 或原计划 progress；不上传、联网安装或收集用户数据。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

S6 消费原 BuildResult/report、Manifest、CLI 事件，拥有构建历史/包体/发布验证；S4 仅检查资源健康；S1 只调度现有 build smoke；S5 使用已存在 CLI，无前置依赖。

### Write Allowlist

- `Tools/AiluBuildUI/**`
- `Tools/ReleaseTools/**`
- `Editor/Inc/Widgets/BuildWindow.h`
- `Editor/Src/Widgets/BuildWindow.cpp`
- `Test/ReleaseTools/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S6-build-release/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s6-build-release`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S6\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

BuildPipeline::Execute/WriteReport 与 IBuildReporter 已存在；BuildResult 有 build id、包/报告/graph 路径、资产数、cook/cache hit 与 stage/diagnostic。现有 M4 CLI/GUI 编译通过，live GUI/Build & Run/cancel、M5 release validation 仍有未关闭项；M1 无 DX12 oracle 延后。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 在已有 BuildPipeline、AiluBuild、AiluBuildUI 和 BuildWindow 之上完善发布外围能力与验收，而不改变 Cook、Manifest、Player 或资源生命周期契约。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Engine/Inc/BuildPipeline/BuildPipeline.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/BuildPipeline/BuildPipeline.h)
- [`Engine/Inc/BuildPipeline/PackageManifest.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/BuildPipeline/PackageManifest.h)
- [`Tools/AiluBuild.cpp`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Tools/AiluBuild.cpp)
- [`Tools/AiluBuildUI/README.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Tools/AiluBuildUI/README.md)
- [`Editor/Inc/Widgets/BuildWindow.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Widgets/BuildWindow.h)
- [`Doc/exec-plans/active/AiluEngine_BuildPipeline_ExecPlan/progress.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/exec-plans/active/AiluEngine_BuildPipeline_ExecPlan/progress.md)
- [`Test/BuildCliSmoke.cpp`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/BuildCliSmoke.cpp)
- [`Test/PackageBuilderSmoke.cpp`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/PackageBuilderSmoke.cpp)
- [`Scripts/setup_ext.ps1`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Scripts/setup_ext.ps1)

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [M4/M5 基线与命令契约](m0-audit.md) | NOT_STARTED |
| M1 | [Build Report / History / Comparison](m1-reports.md) | NOT_STARTED |
| M2 | [M4 GUI 行为与取消验证](m2-gui.md) | NOT_STARTED |
| M3 | [M5 可移动包与干净环境验证](m3-release-validation.md) | NOT_STARTED |
| M4 | [安装、归档与 Crash Reporter](m4-distribution.md) | NOT_STARTED |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries

唯一进度入口：[progress.md](progress.md)。初始 M0，所有阶段尚未执行。

## Validation

各 M 文件包含实际任务验收要求；遵循全局协议。基线已有失败保留，新增失败不能通过放宽 oracle 解决。阶段通过须包含实际命令、结果和证据链接，单独记录集成后验收。

## Known Follow-ups

公共接入、不可读数据、现有 API 缺口记录于 `integration-request.md` / `feature-requests.md`，不得擅自扩展核心。若阻塞本阶段必需交付，保持 BLOCKED 而非跳过。

## Outcomes

M0–M4 已按用户调整后的实现 Gate 完成。交付：[delivery-report.md](delivery-report.md)，重跑/运维：[maintainer-guide.md](maintainer-guide.md)。
未完成的原生交互/视觉项保留 USER_SKIPPED；不关闭核心原M4/M5或LT-001。

## Resume Protocol

阅读根 AGENTS、全局协议、本 README、progress、当前 M 文件及对应源码。仅当前 M Gate PASS 后再加载下一阶段。
