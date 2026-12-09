# AiluEngine Terrain — Progress

> 唯一任务状态。执行 Agent 维护；此处初始内容不是运行验证结果。

## Current Milestone

- **M1 — Terrain Foundation**：NOT_STARTED
- 基准：`master@34fc58931e60c8319943f78ff38a4d0e016ff35b`（2026-12-03 远端读取）；本地 checkout/dirty state 待执行时确认。
- 当前文件：[m1-foundation.md](m1-foundation.md)

## Progress

| Milestone | Status | Evidence |
|---|---|---|
| M1 | NOT_STARTED | — |
| M2 | NOT_STARTED | — |
| M3 | NOT_STARTED | — |
| M4 | NOT_STARTED | — |
| M5 | NOT_STARTED | — |
| M6 | NOT_STARTED | — |

状态：NOT_STARTED / IN_PROGRESS / BLOCKED / PASS。当前阶段的实现与必要验证全部通过才可进入下一阶段。M6 的 CPU-retain 决策只有在完成测量及正确性验收后才算 PASS。

### Current work checklist

- [ ] 确认 HEAD / dirty changes / 当前 build 与 test 入口。
- [ ] 阅读当前阶段架构文档与源码入口，补全实际文件落点。
- [ ] 完成当前阶段最小 oracle 与 fixture。
- [ ] 实现当前 milestone，集中 build/debug 和相关 smoke。
- [ ] 记录证据、失败与修复；审查 diff、更新真实 architecture。
- [ ] 当前阶段 AC 全通过，才切换阶段。

## Decision Log

| Date | Decision | Reason |
|---|---|---|
| 2026-12-03 | CPU float32 height 为权威；TerrainAsset 与实例分离 | 可查询、可编辑、同源渲染/碰撞，不强制 GPU readback |
| 2026-12-03 | 连续源数据 + logical 128-cell Tile；Patch 与 Tile 分离 | 先轻量，局部更新与后续 streaming 可演进 |
| 2026-12-03 | 统一 h00—h11 cell 对角线；首版四层 UNorm8 | 与 Jolt 5.6.0 heightfield 三角形一致；材质简单可控 |
| 2026-12-03 | CPU patch selector 先实现；M6 测量后才启用 GPU | 可验证基线，降低同时调试复杂度 |
| 2026-12-03 | 碰撞首选每 Terrain 实例一个 static body，Tile shape 可复用，验证 compound 可行性 | 保持现有 full Entity → body/query/contact 契约；不是未经验证的 SDK 保证 |
| 2026-12-03 | 不另建 AI SDK，扩展已有 Automation Registry/transaction | 人工与 Agent 共享操作；降低维护成本 |
| 2026-12-03 | Authoring baked data 是唯一 runtime 权威，操作历史为可重放编辑来源 | 不在 Player replay，不产生双权威 |

若有变更，追加日期、选择、替代方案、理由、影响及需重新验证的阶段。不要覆盖历史决策。

## Surprises & Discoveries

- 设计阶段已确认旧 `GpuTerrain` 明确不调度；不是一个可直接打开的完整 Terrain 系统。
- Jolt v5.6.0 HeightFieldShape 内部会将 sample count 补齐到 block size，额外采样标记无碰撞；其压缩及 Tile 接缝需要数值与 gameplay 验证。参考 M2 链接。
- 当前 `asset.create` 非 Undo；多文件持久化不能默认宣称绝对原子。Terrain 修改事务需要显式处理候选快照、保存失败与 Undo 生命周期。
- 其余运行时问题待实现时记录；未执行不能算通过。

## Validation

| Milestone / case | Config / command | Result | Artifact / metric | Notes |
|---|---|---|---|---|
| Baseline repository read | GitHub master@34fc589 | READ_ONLY | source links in README/M2 | 未编译，未运行 |

记录模板：`日期 / HEAD / Case / 命令 / PASS|FAIL|BLOCKED / measured result / evidence path / 未验证项`。每个阶段的 AC 在本表有对应证据；不必粘贴整段日志。

## Blockers

- 当前无已确认实现 blocker；本地 Windows、DX12、Jolt、MCP、Player 测试环境尚未检查。
- 若发现 blocker，记录复现命令、根因、影响阶段、解除条件及下一步；不跳阶段。

## Next Step

1. 将执行目录放入 `Doc/exec-plans/active/`。
2. 检查本地 `git status --short`、`git rev-parse HEAD`，阅读 `AGENTS.md` 与 M1 指定文档/源码。
3. 按 M1 实现数据契约/CPU sampling oracle；确定真正资产类型、handler/serialization/package 落点后更新本文件。

## Known Follow-ups

见 README。实现过程中发现的后续项注明 `owner / trigger / reason`，不能用 follow-up 掩盖本阶段未通过的硬性 AC。

## Outcomes

尚无实现、编译、截图、碰撞、MCP 或性能结果。最终填写功能完成情况、各阶段证据、明确未支持项、GPU 是否启用及原因、文档/清理情况。
