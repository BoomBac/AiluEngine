# S4 — Asset Doctor 资源健康检查与依赖查看器 · ExecPlan

## Purpose

建立只读资源健康检查工具，能够解释资源引用、潜在孤立资源、磁盘占用以及构建风险，提供 CLI 与可选 Editor 面板。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不修改 AssetRegistry/ResourceMgr/BuildAssetGraph、GUID、序列化和依赖规则；默认不写资源，不修复、删除或清理 cache；不将未被 build closure 使用等同于可删除。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

S4 消费 AssetDB/BuildGraph 导出或已证实只读接口；S6 拥有构建执行和发布报告。S3 不修改其跨资源扫描；导航请求使用现有 API，注册由集成者处理。

### Write Allowlist

- `Tools/AssetDoctor/**`
- `Editor/Inc/AssetDoctor/**`
- `Editor/Src/AssetDoctor/**`
- `Test/AssetDoctor/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S4-asset-doctor/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s4-asset-doctor`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S4\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

AssetRegistry 提供 handle/revision 与资源依赖信息，BuildAssetGraphCollector::Collect 提供确定性 typed build closure（运行时、build input、optional）。BuildGraphRequest/Result 已带路径、诊断、graph hash；现有 AssetBrowser 不需要被重写。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 建立只读资源健康检查工具，能够解释资源引用、潜在孤立资源、磁盘占用以及构建风险，提供 CLI 与可选 Editor 面板。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Engine/Inc/Assets/AssetRegistry.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Assets/AssetRegistry.h)
- [`Engine/Inc/Assets/AssetDocument.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Assets/AssetDocument.h)
- [`Engine/Inc/Assets/DerivedDataCache.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Assets/DerivedDataCache.h)
- [`Engine/Inc/BuildPipeline/BuildAssetGraph.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/BuildPipeline/BuildAssetGraph.h)
- [`Doc/architecture/asset-system.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/asset-system.md)
- [`Editor/Inc/Widgets/AssetBrowser.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Widgets/AssetBrowser.h)

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [只读扫描与 schema](m0-scan.md) | NOT_STARTED |
| M1 | [诊断与引用图](m1-rules.md) | NOT_STARTED |
| M2 | [磁盘与缓存分析](m2-size.md) | NOT_STARTED |
| M3 | [CLI 与 Editor 入口](m3-presentation.md) | PASS standalone |
| M4 | [新增原生 Dock 与生命周期](m4-native-panel.md) | see progress |
| M5 | [原生输入与双主题验收](m5-panel-acceptance.md) | see progress |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries

唯一进度入口：[progress.md](progress.md)。M0–M4 已通过相应独立 Gate；M5 原生面板验证保留项目切换/无项目宿主的公共入口阻塞，不能标整体完成。

## Validation

各 M 文件包含实际任务验收要求；遵循全局协议。基线已有失败保留，新增失败不能通过放宽 oracle 解决。阶段通过须包含实际命令、结果和证据链接，单独记录集成后验收。

## Known Follow-ups

公共接入、不可读数据、现有 API 缺口记录于 `integration-request.md` / `feature-requests.md`，不得擅自扩展核心。若阻塞本阶段必需交付，保持 BLOCKED 而非跳过。

## Outcomes

已交付离线 CLI 与真实反射 Dock 面板；原生扫描、取消、诊断/依赖、导航/报告和双主题多尺寸检查见 progress/M5。M5 项目生命周期阻塞及正式菜单集成仍开放。

## Resume Protocol

阅读根 AGENTS、全局协议、本 README、progress、当前 M 文件及对应源码。仅当前 M Gate PASS 后再加载下一阶段。

2026-11-25 follow-up: 用户明确要求实现原生 Asset Doctor Dock；以 M4/M5 扩展，覆盖此前可选面板范围。S2 GPU preview已取消，不在本任务。公共菜单仅使用协调者批准的临时单行patch进行私有验收，正式注册待集成。
