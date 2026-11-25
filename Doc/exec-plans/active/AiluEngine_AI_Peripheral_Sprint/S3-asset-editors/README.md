# S3 — 编辑器资源工作流完善 · ExecPlan

## Purpose

以现有 AssetEditor、TexturePreviewWidget、AssetPreviewViewport3D 等为基础，逐个完善资源编辑器的预览、诊断与操作效率。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不修改资源序列化、AssetRegistry、ResourceMgr、渲染核心、共享 AssetEditor 基类、Widget Editor、Asset Browser 全局操作入口、主题或布局框架。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

S3 拥有资源编辑器内的单资源预览/编辑；S4 拥有跨资源扫描和依赖导航；S7 拥有帧捕获纹理诊断。共享预览能力只读复用，缺口提交审批。

### Write Allowlist

- `Editor/Inc/Editors/**（仅已有具体资源编辑器及其私有辅助文件，排除 AssetEditor.h、ProjectSettingsEditor.h、Widget/**）`
- `Editor/Src/Editors/**（同上，排除 AssetEditor.cpp、ProjectSettingsEditor.cpp、Widget/**）`
- `Test/AssetEditorWorkflow/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S3-asset-editors/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s3-asset-editors`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S3\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

Editor/Inc/Editors 下已有 Texture、Mesh、Material、AnimationClip、Skeleton、SkeletonMesh、Sprite、SpriteAtlas、AudioClip、InputAction 等编辑器；AssetEditor 负责 Open/Close/Save/Discard/OnAssetReloaded，AssetEditorRegistry 负责注册。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 以现有 AssetEditor、TexturePreviewWidget、AssetPreviewViewport3D 等为基础，逐个完善资源编辑器的预览、诊断与操作效率。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Editor/Inc/Editors/AssetEditor.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Editors/AssetEditor.h)
- [`Editor/Inc/Editors/TexturePreviewWidget.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Editors/TexturePreviewWidget.h)
- [`Editor/Inc/Animation/AssetPreviewViewport3D.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Animation/AssetPreviewViewport3D.h)
- [`Editor/Inc/Render/AssetPreviewGenerator.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Render/AssetPreviewGenerator.h)
- [`Editor/Inc/Widgets/AssetEditorRegistry.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Editor/Inc/Widgets/AssetEditorRegistry.h)
- [`Doc/architecture/editor-runtime-boundary.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/editor-runtime-boundary.md)
- [`Doc/architecture/ui-design-system.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/ui-design-system.md)
- [`Doc/architecture/ui-layout.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Doc/architecture/ui-layout.md)

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [逐编辑器基线与共享行为约束](m0-audit.md) | NOT_STARTED |
| M1 | [Texture / Mesh / Skeleton 预览](m1-texture-mesh.md) | NOT_STARTED |
| M2 | [Material / Sprite / Atlas 编辑体验](m2-material-sprite.md) | NOT_STARTED |
| M3 | [动画 / 音频 / Input 编辑器](m3-animation-audio-input.md) | NOT_STARTED |
| M4 | [统一体验与回归关闭](m4-acceptance.md) | NOT_STARTED |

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
