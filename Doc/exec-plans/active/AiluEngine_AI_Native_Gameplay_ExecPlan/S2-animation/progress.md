# Animation · Progress

## Current Milestone

M1 · NOT_STARTED，等待 S0-M0 PASS 和共同基线确认。

## Progress

| Gate | Scope | State | Commit / Evidence |
| --- | --- | --- | --- |
| M1 | 动画资产创作与绑定 | NOT_STARTED | — |
| M2 | Runtime Snapshot、事件与断言 | NOT_STARTED | — |
| M3 | 动画素材、预览和领域闭环 | NOT_STARTED | — |

## Decision Log

- 初始决策：领域原生 API + 现有 Automation/GameplayRunSession，不新增 AI runtime 层；共享文件由集成者独占。
- 实施后记录实际接口、选择理由、替代方案、共享契约变更、审批及 commit。

## Surprises & Discoveries

- 审查基线已有 Controller/BlendSpace/Instance、Skeleton/Sprite binding 和 ScriptAnimator，但 asset.create 未见动画 kinds。
- 尚无本地运行验证；实际 HEAD、可复用能力、测试 target 以 S0 与本任务 M1 审计为准。

## Validation

尚未执行。每阶段记录：实际命令、exit code、PASS/FAIL、run-id、证据绝对路径、是否含批准 glue（hash）、独立 oracle 及失败复现。源码/构建/自动化行为/视觉检查分开。

## Blockers

等待 S0 完成；未检查本地 SDK、环境和工作树。新增问题记录 severity、owner、证据、下一动作，不把等待资源视为通过。

## Next Step

确认 S0 PASS、共同 baseline SHA、工作树 manifest、实际 allowlist，读 M1 文件，开始 audit 与最小实现。

## Known Follow-ups

见本任务 README。记录非本轮 scope 与限制，不无批准扩张。

## Outcomes

未交付。完成后记录各 milestone commit、使用指南、测试报告、integration requests、已知限制；主会话负责集成。

## Resume Protocol

读根 README/PARALLEL_PROTOCOL/contract.md（S0 产物）→ 本任务 README → 此 progress → 当前 milestone。核对 git 状态、manifest 和上次证据；当前 gate 未 PASS 不推进。避免加载其余领域的任务历史。
