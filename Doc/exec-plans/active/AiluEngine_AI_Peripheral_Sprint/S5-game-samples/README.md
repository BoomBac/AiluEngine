# S5 — 游戏模板与示例项目 · ExecPlan

## Purpose

基于现有公开 API 制作可运行、可打包、可重复验收的 2D/3D 游戏示例，用真实玩法检验 AiluEngine 的能力边界。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不修改 Engine/Editor/Player 源码、GameUI/Lua API、BuildPipeline、原有 E2E oracle；不添加游戏业务至引擎；不提交未授权美术或大体积二进制。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

只调用已有公开 Engine/Lua/Automation/CLI；缺接口记录 FeatureRequest，提供最小降级或 BLOCKED；S6 提供发布验收建议但本任务不依赖 S6；独立 sample fixture 不共享 AILU_E2E_FIXTURES 写目录。

### Write Allowlist

- `Samples/**（新增目录，禁止修改其他任务的外部项目）`
- `Tools/SampleProjects/**`
- `Test/GameSamples/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S5-game-samples/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s5-game-samples`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S5\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

已有 GameRecipe/AutomationContentService、GameplayRunSession、Lua API、ProjectTemplate、GameUI 和 E2E 验收；外部 fixture 由 AILU_E2E_FIXTURES 指定。已有 Mario 与 Space Shooter 驱动，不需重复建设底层。GameUI M4 部分人工验收未关闭。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 基于现有公开 API 制作可运行、可打包、可重复验收的 2D/3D 游戏示例，用真实玩法检验 AiluEngine 的能力边界。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Doc/architecture/content-authoring.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/content-authoring.md)
- [`Doc/architecture/e2e-game-acceptance.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/e2e-game-acceptance.md)
- [`Doc/game-ui-workflow.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/game-ui-workflow.md)
- [`Engine/Inc/Project/ProjectTemplate.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Project/ProjectTemplate.h)
- [`Engine/Inc/Framework/Script/ScriptUI.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Framework/Script/ScriptUI.h)
- `Engine/Res/ProjTemplate/empty`
- [`Test/RunE2EGameMcpSmoke.ps1`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/RunE2EGameMcpSmoke.ps1)
- [`Test/RunMarioMechanicsSmoke.ps1`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Test/RunMarioMechanicsSmoke.ps1)

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [模板契约与独立示例 harness](m0-harness.md) | NOT_STARTED |
| M1 | [2D Platformer 与 Top-down Shooter](m1-2d.md) | NOT_STARTED |
| M2 | [3D First Person 与 Rendering Showcase](m2-3d.md) | NOT_STARTED |
| M3 | [UI Showcase 与轻量 2D RPG 示例](m3-showcase.md) | NOT_STARTED |
| M4 | [模板交付与真实打包验证](m4-release.md) | NOT_STARTED |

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
