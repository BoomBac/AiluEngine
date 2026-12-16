# ECS Access — Progress

## Current Milestone

M0 — Baseline & Contract Audit (`m0-baseline.md`)，NOT_STARTED。

## Progress

| 阶段 | 状态 | 证据 |
|---|---|---|
| M0 | NOT_STARTED | 待填写 A cohort manifest 与 preflight |
| M1A：Storage + Register | NOT_STARTED | 源码审查检查点（非运行时验收） |
| M1B：Consumers + Transform | NOT_STARTED | 源码审查检查点（非运行时验收） |
| M1 集成门禁 | NOT_STARTED | Debug 构建、ECS/Transform smoke、渲染验证 |
| M2 | NOT_STARTED | 最终 Release、A/B 报告 |

## Decision Log

| ID | 决策 | 状态 |
|---|---|---|
| D001 | 保留 Entity 64-bit Index/Generation 与现有 API；不引入新的 runtime ID | 初始方案 |
| D002 | 1024 项/页、u32 Dense Index、UINT32_MAX sentinel；Page 不在常规 erase 时回收 | 初始方案 |
| D003 | Disabled Signature 与 Entity Slot 对齐；u8 Alive 状态 | 初始方案 |
| D004 | 显式驱动组件的轻量 ForEach/Join；保留原过滤、遍历语义 | 初始方案 |
| D005 | Transform Dense Index plan；不缓存裸指针，不改变 Dirty/插值算法 | 初始方案 |
| D006 | 合并所有实施改动后再进行一次 Debug 集成验证；最终一次 Release 构建波次 | 用户要求：迭代速度、减少中间编译 |
| D007 | 只采集 A/B 两组正式性能；优先复用 12-12 原始 PASS baseline，无法证明可比时在实施前补测 | 用户要求：仅基线/最终数据 |

## Surprises & Discoveries

- GitHub `c42feec1` 的 `IsAlive` 只检查 Generation，GrowPool 会为 free slot 分配非零 Generation；必须验证未分配 Handle。
- `GetAliveEntityByIndex` 目前使用 Signature.any()，与空实体的生存语义不同；迁移时审查调用者。
- 历史报告存在不同统计口径（合并全部 frame vs 独立进程 P50 的中位数）；本轮统一使用独立进程统计。
- 历史 baseline 带 dirty checkout 与测试兼容改动；未核对本地构建身份前不能直接当作 A。
- 其余由执行者填写。不要将上述风险当作已修复事实。

## Validation

| 项目 | 命令/证据 | 结果 |
|---|---|---|
| A 组身份核对 | 待填写 | NOT_RUN |
| A 组性能 | 待填写 | NOT_RUN |
| M1A 不变量和调用者审查 | 待填写 | NOT_RUN |
| M1B 缓存失效/并发审查 | 待填写 | NOT_RUN |
| Debug 集成编译 | 待填写 | NOT_RUN |
| ECS + Transform 正确性 | 待填写 | NOT_RUN |
| 渲染/克隆/并发 smoke | 待填写 | NOT_RUN |
| B 组 Debug references | 待填写 | NOT_RUN |
| B 组 Release 性能 | 待填写 | NOT_RUN |
| A/B 对比与结论 | 待填写 | NOT_RUN |

## Blockers

暂无已知执行阻塞；本地 baseline、工具链、测试 target 和窗口模式尚未实际确认。

## Next Step

阅读 `m0-baseline.md`；记录本地 git SHA/dirty diff，定位 20261212 原始数据或 frozen baselines，锁定 A/B 用例与构建产物。M0 未通过之前不得修改生产 ECS 代码。

## Known Follow-ups

见 README；执行过程中只追加条目，不自动启动新的优化任务。

## Outcomes

未执行。最终填写：变更概要、A/B 结果、各项验收状态、实际编译次数、是否有可测收益、内存开销和未解决风险。禁止预填性能改善值。
