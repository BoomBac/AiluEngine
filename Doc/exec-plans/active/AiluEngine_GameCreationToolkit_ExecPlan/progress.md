# Game Creation Toolkit · Progress

## Current Milestone

**M1 — Creation SDK / CLI · READY**
M0 由用户明确 USER_SKIPPED；无待执行 M0 文件。M1 从现有工具/真实场景切入，不组织基准研究阶段。

## Progress

| Milestone | Status | Evidence / note |
|---|---|---|
| M0 | USER_SKIPPED | 2026-12-16 用户要求跳过 |
| M1 | READY | 待执行 |
| M2 | PENDING | M1 PASS 后 |
| M3 | PENDING | M2 PASS 后 |
| M4 | PENDING | M3 PASS 后 |
| M5 | PENDING | M4 PASS 后 |
| M6 | PENDING | M5 PASS 后 |
| M7 | PENDING | M6 PASS 后 |

当前没有已执行的测试、性能数字或源码变更。

## Decision Log

- D01：M0 跳过；保留后续 milestone 的小规模实际计量，不声称已优于网页。
- D02：Python 标准库薄 SDK 与 CLI 优先，复用既有 MCP / Automation；不向 Engine 引入新语言依赖。
- D03：所有持久化内容采取现有 owner 和事务/资产 revision 契约；高层编译器不直接修改权威 JSON。
- D04：Lua + Prefab + WidgetAsset 优先承载 Gameplay Kit；只按真实案例提取少量模块。
- D05：最终原创热气球经营原型作为跨域 E2E；不复刻现有商业游戏，先以基础几何和现有合法资产构建。
- D06：命名/路径是建议落点，先核对实际 checkout；复用已有正确实现，不重写。

## Surprises & Discoveries

- 原始 GameRecipe 已有 64 assets / 256 entities 限额。不能仅为生成效率解除限制。
- 现有 LuaLS、typed asset ref、脚本/Widget 热重载及真实 MCP 测试可复用。
- 既有内置游戏模板为 Gameplay Kit 提供真实抽取对象。
- 现有 Physics3D 验收存在 provider 限定；当前任务不改动默认 SDK。

## Validation

每次 milestone 实施后追加：
- source commit / checkout / binary / fixture / 环境
- command、预期与实际、PASS/FAIL/NOT_RUN/NA
- RPC 数 / 用时（若同条件可测）、冷/热条件
- 真实持久化、断言、日志、capture、Cook/Player 证据路径
- 问题、原因、修复、复测；不放宽失败 oracle

## Blockers

无已知执行 blocker；尚未在用户运行环境执行。

## Next Step

读 README、m1-creation-sdk.md、仓库 AGENTS.md 及 M1 指定入口；核实现有 client，选定最小 SDK 实现，然后直接开始 M1。

## Outcomes / Known Follow-ups

待实施；网页 A/B 后续另立任务，不阻塞本计划。每个 gate 通过后填写实际交付、局限及后续建议。

## Resume Protocol

保留本文件既有历史，追加决策、检查点和 evidence。更新 Current Milestone 时必须附上一阶段的明确 PASS。若暂停时阶段未完，保持当前阶段、记录正在处理的文件、失败命令、阻塞与下一条可执行步骤。禁止以文档生成代替测试。
