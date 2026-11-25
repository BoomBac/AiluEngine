# AiluEngine · AI Peripheral Sprint

## Purpose / Scope

七套相互独立的 ExecPlan，目标为外围生产力、工程质量、可用性和示例生态建设。核心架构保留维护者主导。

## Non-goals / Architecture Constraints

不进行核心引擎重构、不引入跨任务强依赖、不为填满额度扩大范围。强制遵守 [PARALLEL_PROTOCOL.md](PARALLEL_PROTOCOL.md)，各任务仅在自己的 write allowlist 工作。

## Baseline / Relevant Files

基于 [AiluEngine master `61d8083`](https://github.com/BoomBac/AiluEngine/commit/61d80838f855df2d6ed6da53bbc3cde12963ea79) 的目录、公开接口与进度文档编制；未运行本地测试。任务 M0 重新验证实际 checkout。长期约束以仓库 AGENTS.md、Doc/architecture/ 和源码为准。

## Target Outcome / Milestones

| ID | 独立 ExecPlan | Milestone 数 | Worktree 分支 |
|---|---|---:|---|
| S1 | [统一测试与回归平台](S1-test-platform/README.md) | 4 | `ai/s1-test-platform` |
| S2 | [Shader 开发与诊断工具链](S2-shader-tools/README.md) | 4 | `ai/s2-shader-tools` |
| S3 | [编辑器资源工作流完善](S3-asset-editors/README.md) | 5 | `ai/s3-asset-editors` |
| S4 | [Asset Doctor 资源健康检查与依赖查看器](S4-asset-doctor/README.md) | 4 | `ai/s4-asset-doctor` |
| S5 | [游戏模板与示例项目](S5-game-samples/README.md) | 5 | `ai/s5-game-samples` |
| S6 | [构建、发布与安装工具](S6-build-release/README.md) | 5 | `ai/s6-build-release` |
| S7 | [性能分析与可视化诊断工具](S7-diagnostics/README.md) | 5 | `ai/s7-diagnostics` |

## 并行安排

| 批次 | 建议安排 | 原因 |
|---|---|---|
| Wave 1 | S1 + S2 + S4 | 离线/CPU 优先，写域独立 |
| Wave 2 | S3 + S7 + S6 | 可并行实现；Editor/GPU/真实发布验收必须分时 |
| Wave 3 | S5 + 已完成模块的集成 | S5 本身不依赖前两批，可提前启动脚本/fixture 工作；真实 Player 验收分时 |

可以按算力和工作量调整，不存在强制任务完成依赖。优先 3–4 个 worktree 并行，不同时启动七个全量编译。各阶段 Gate 不通过不得进入下一阶段。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries / Validation / Known Follow-ups / Outcomes

本目录不记录实现进度。每个任务的 progress.md 是状态唯一来源；维护者使用 [integration-status.md](integration-status.md) 记录跨任务集成、共享变更和验收。所有任务初始 NOT_STARTED。

## Resume Protocol / 使用方式

1. 将整个目录放入仓库 `Doc/exec-plans/active/`，先提交文档，选定共同基线。
2. 按并行协议创建独立 worktree。每个 Agent 仅分配一个任务 README 的路径。
3. Agent 读取 AGENTS.md、全局协议、自己的 README、progress 和当前 M 文件，开始当前阶段；不要读取其他任务实现计划。
4. 完成后由维护者按协议合并、串行接入公共注册和回归。

### 可直接交给 Codex 的启动指令

```text
执行 Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/<任务目录>/README.md。
先读取 AGENTS.md、PARALLEL_PROTOCOL.md、本任务 progress.md 和当前 milestone。
仅在当前任务独立 worktree 及 write allowlist 内工作；核心及共享文件默认只读。
公共接入提交 integration-request.md；缺 API 提交 feature-requests.md，未经批准不得修改核心。
先确认实际基线与独立 build/project/artifact 路径；每阶段真实验收 PASS 后才进入下一阶段。
每阶段更新 progress、保留证据并独立 commit；不要自动合并或 push。
```
