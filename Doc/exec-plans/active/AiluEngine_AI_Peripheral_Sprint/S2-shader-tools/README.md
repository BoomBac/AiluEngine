# S2 — Shader 开发与诊断工具链 · ExecPlan

## Purpose

增强现有 VS Code Shader Tools，并提供独立编译、反射、依赖与变体诊断能力，减少 Shader 开发与排错成本。

## Scope

以以下 Milestone 的明确交付为限。各里程碑独立可验收，先完善既有能力，再增加缺失功能；不保证所有设想已具备现成接口，M0 以源码核实为准。

## Non-goals

不修改 Shader metadata 语义、引擎 Shader 编译器、ShaderInterop、PSO key/cache 格式、运行时 HLSL 或 RenderGraph；不开发 Material Graph。

## Architecture Constraints

必须先读 [全局并行开发协议](../PARALLEL_PROTOCOL.md)。

S2 拥有源码级 Shader metadata、编译诊断、反射、静态变体和 Shader artifact 分析；S7 拥有运行时 PSO 观测及帧性能，只读取已有证据，互不修改格式。

### Write Allowlist

- `Tools/AiluShaderTools/**`
- `Tools/ShaderDiagnostics/**`
- `Test/ShaderTools/**`
- `Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S2-shader-tools/**`

除上述范围外默认只读；共享文件即使位于允许目录也由集成者独占。计划目录内可增加 `integration-request.md`、`feature-requests.md` 和 `maintainer-guide.md`。若范围描述与实际文件冲突，先停止并请求维护者确认。

### Independent Execution

- Worktree：`ai/s2-shader-tools`，独立构建目录、项目、运行 session、测试产物。
- 不等待其他 S 任务；只使用共同基线已有 API。可交付独立 CLI/工具/harness 和集成 patch，公共接入由维护者串行完成。
- 产物：`F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\S2\<run-id>\`；测试证据不提交 Git。

## Baseline

仓库参考 SHA [`61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79)，仅为编制文档时读取的版本，不代表已经本地构建/验收。

Tools/AiluShaderTools 已有 TypeScript parser/schema、completion、definition、hover、diagnostics、semantic tokens、测试。Engine 内已有 ShaderArtifactCache、ShaderDependencyRegistry、ShaderInterop、PSO 设施，Tools/dxc 为现有工具。

M0 必须以实际 checkout SHA 和当前实现重新核实，并记录 baseline 差异；不要覆盖维护者并行工作。

## Target Outcome

- 增强现有 VS Code Shader Tools，并提供独立编译、反射、依赖与变体诊断能力，减少 Shader 开发与排错成本。
- 独立测试入口、真实验收证据、简洁的 `maintainer-guide.md`、可回滚的 milestone commits。
- 共享注册/接口缺口以请求形式交付，最终集成 Gate 与独立功能 Gate 分开记录；未验收不称完成。

## Relevant Files

- [`Tools/AiluShaderTools/README.md`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Tools/AiluShaderTools/README.md)
- [`Tools/AiluShaderTools/src/parser.ts`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Tools/AiluShaderTools/src/parser.ts)
- [`Tools/AiluShaderTools/schema/shader_meta_schema.json`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Tools/AiluShaderTools/schema/shader_meta_schema.json)
- [`Engine/Inc/Render/ShaderArtifactCache.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Render/ShaderArtifactCache.h)
- [`Engine/Inc/Render/ShaderDependencyRegistry.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Render/ShaderDependencyRegistry.h)
- [`Engine/Inc/Render/ShaderInterop.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Render/ShaderInterop.h)
- [`Engine/Inc/Render/PsoRecipeCache.h`](https://github.com/BoomBac/AiluEngine/blob/61d80838f855df2d6ed6da53bbc3cde12963ea79/Engine/Inc/Render/PsoRecipeCache.h)
- `Tools/dxc`

## Milestones / Milestone Overview

| Milestone | Scope | 初始状态 |
|---|---|---|
| M0 | [现有扩展补强](m0-metadata.md) | PASS |
| M1 | [独立 DXC 编译与错误导航](m1-compile.md) | PASS |
| M2 | [反射、依赖图与 Variant 浏览](m2-reflection.md) | PASS |
| M3 | [诊断工作流与预览工具](m3-delivery.md) | PASS |

## Current Milestone / Progress / Decision Log / Surprises & Discoveries

唯一进度入口：[progress.md](progress.md)。M0–M3 已实际实现并通过独立功能 Gate；共享集成 Gate 未执行。

## Validation

各 M 文件包含实际任务验收要求；遵循全局协议。基线已有失败保留，新增失败不能通过放宽 oracle 解决。阶段通过须包含实际命令、结果和证据链接，单独记录集成后验收。

## Known Follow-ups

公共接入、不可读数据、现有 API 缺口记录于 `integration-request.md` / `feature-requests.md`，不得擅自扩展核心。若阻塞本阶段必需交付，保持 BLOCKED 而非跳过。

## Outcomes

已交付 metadata/include 导航、显式 DXC CLI/VS Code 编译、真实 dump 反射、条件/循环依赖图、预算 Variant 浏览、JSON/HTML、
可配置 lint、独立文档与只读缓存统计。最终 VSIX 已在私有 VS Code Insiders profile 实际安装、激活、命令测试和卸载。
支持矩阵/用户手册见 `Tools/AiluShaderTools/README.md`；维护、回滚和验证见 [maintainer-guide.md](maintainer-guide.md)。
GPU 预览未实现；原生键鼠/人工视觉未运行；runtime variant/cache 等价不支持。无核心/共享接入改动，未 merge/push。

## Resume Protocol

阅读根 AGENTS、全局协议、本 README、progress、当前 M 文件及对应源码。仅当前 M Gate PASS 后再加载下一阶段。
