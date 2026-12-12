# Progress — Blender Live Link Performance

## Current Milestone
M0 — Diagnostics & Baseline / NOT STARTED。

## Progress
- [x] 形成源代码审查与多里程碑实施契约；未实施源码变更。
- [ ] M0 诊断和基准
- [ ] M1 无效工作消除
- [ ] M2 场景失效收敛
- [ ] M3 资产持久化
- [ ] M4 跨同步复用与最终对比

## Decision Log
| Date | Decision | Rationale / evidence |
|---|---|---|
| 2026-12-12 | 保持默认保真与协议；先测量后改动 | 历史降质与 GPU Bake 存在副作用；无 The Shed 实测 |
| 2026-12-12 | M1 Blender/材质索引，M2 单独处理 Scene | 失效与渲染边界需要独立 gate |
| 2026-12-12 | 资产保存需通用安全批量接口，禁止延后至 End 的裸索引写入 | SaveCandidate 包含文件恢复、依赖、发布等契约 |
| 2026-12-12 | M4 首先限定同工程同源会话，重启缓存不是必做 | 控制缓存身份、驻留与持久化风险 |

## Surprises & Discoveries
- 当前 zip 仅包含 Engine/Editor，插件和测试参考之前 GitHub master；实施时必须复核本地工作区。
- SaveDatabase 已优化内循环，仍逐资产备份、写入整库；CommitCandidate 已局部化。
- Blender 已有 bake payload 和 PNG 缓存；必须测出真实失效原因才扩大跨会话缓存。
- Scene MarkDirty 同时影响文档、TLAS、软件 GPU Scene；Begin/EndEntityMutation 不自动回滚已发生的 ECS 修改。

## Validation
| Gate | Status | Evidence |
|---|---|---|
| M0 | NOT STARTED | 无实测 |
| M1 | NOT STARTED | — |
| M2 | NOT STARTED | — |
| M3 | NOT STARTED | — |
| M4 | NOT STARTED | — |

每次执行追加：日期 / HEAD / 命令 / 输入与二进制 hash / 报告路径 / PASS-FAIL-INCONCLUSIVE-BLOCKED / 原因。保留真实失败记录。

## Blockers
- The Shed 本地 `.blend` 路径、外部依赖、真实 Blender/Editor 运行环境待实施 Agent 解析或由用户提供；当前没有本次同步日志。
- 需核对本地 Plugins/Tools/Test/Doc 与计划引用是否一致。不得凭历史报告声明已验证。

## Next Step
1. 核对 git status、HEAD、架构文档、当前安装 Add-on 与可执行文件。
2. 阅读 `m0-diagnostics-baseline.md`，梳理现有 runner 和日志，先实施小 fixture 诊断关联与报告验证。
3. 在隔离工程运行实际 The Shed baseline、独立 receiver/replay；填写耗时/次数/内存及主瓶颈，再进入 M1。

## Outcomes
尚无代码改动或运行时验收。最终填写各阶段实际收益、数据质量、未完成项和交付位置。
