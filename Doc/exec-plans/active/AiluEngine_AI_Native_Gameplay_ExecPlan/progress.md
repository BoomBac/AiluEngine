# Integration Progress · AI Native Gameplay

## Current Milestone

S0-M0 · IN_PROGRESS。已完成已提交源码审计和 contract.md，正在准备隔离 suite；S1/S2/S3 未开始。

## Progress

| Gate | State | Commit / Evidence |
| --- | --- | --- |
| S0-M0 | IN_PROGRESS | 源码基线 974fa4a2；契约与隔离环境验证中 |
| S1-M1/M2/M3 | NOT_STARTED | 见 S1-physics/progress.md |
| S2-M1/M2/M3 | NOT_STARTED | 见 S2-animation/progress.md |
| S3-M1/M2/M3 | NOT_STARTED | 见 S3-ui/progress.md |
| S4-M1 | NOT_STARTED | 待集成 |
| S4-M2 | NOT_STARTED | 待 E2E |

## Decision Log

- D001：三条领域开发线使用独立 Worktree + 独立 Agent，集成者独占共享文件。
- D002：沿用现有 Engine/Editor API 和 Automation/GameplayRunSession；不创建 AI runtime 层。
- D003：优先功能闭环；每个 milestone 必须独立验收，集成后还需联合验证。
- D004：沿用现有 PeripheralWorkspace 环境隔离；旧任务指引不等于新任务权限，使用本计划路径显式启动。
- D005：本文中的接口示例为设计建议，S0 锁定具体字段与现有兼容方式，差异在此记录。

## Surprises & Discoveries

- 静态审查发现现有 `asset.create` 未直接覆盖动画/Widget，GameplayRunSession 主要记录 2D 物理。部分历史 Game UI 缺口已由后续实现填补。
- 并行脚本含旧 Sprint 路径、任务名映射及生成指引，不能把它当作新任务计划自动下发器。

## Validation

源码审计依据 974fa4a2fed7ed33bf9318813ef369d72138f5bf；不包含主工作树 dirty 改动。集成分支 codex/ai-native-gameplay-integration，位于 F:\AiluEngine\Worktrees\ai-native-gameplay-integration。S0 实测待填：基线 SHA、dirty status、SDK hash、worktree/build/runtime/project/MCP 路径、真实 `build-debug` 命令/退出码、相关 smoke baseline、已有失败项、各任务 `Check` 结果与证据路径。

## Blockers

已找到本地 FBX/DXC/Jolt 和 FreeType provider；F 盘初始剩余约 349 GB。环境和运行检查尚未完成，不标 PASS。

## Next Step

提交 S0 公共契约和环境脚本最小参数化，初始化 ai-native-gameplay-20261204 suite；逐个 New/Check/Configure、生成隔离 target，再运行代表性基线测试、build-debug 与三个实际 MCP 连接。

## Known Follow-ups

见 README；执行中新增事项记录 owner、原因、是否阻塞、证据。非本轮阻塞项不临时扩大范围。

## Outcomes

未交付。最终填写合入 SHA、能力矩阵、真实 PASS/FAIL、剩余缺口、证据与维护者指南位置。

## Resume Protocol

从根 README、协议、本文件和当前 gate 恢复。检查 `git status --short`、`git worktree list --porcelain` 与任务 manifest；只在上一个 gate PASS 后推进。集成者读取各领域 progress 摘要/交接，不加载全部领域历史。
