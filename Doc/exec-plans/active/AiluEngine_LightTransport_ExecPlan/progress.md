# Progress — Cross-Backend Light Transport

## Current Milestone

M0 — Baseline，未开始。第一步确认实际 checkout、GPU feature flags、build/package 规则、已有测试和 CPU Placement 的当前实现状态。

## Progress

| Milestone | 状态 | 验收证据 |
|---|---|---|
| M0 | Pending | — |
| M1 | Pending | — |
| M2 | Pending | — |
| M3 | Pending | — |
| M4 | Pending | — |
| M5 | Pending | — |
| M6 | Pending | — |
| M7 | Pending | — |

## Decision Log

| ID | 决策 | 原因 / 约束 |
|---|---|---|
| D01 | 光传输共享源码，场景访问和 traversal 分开 | 同一算法三端执行，适配各自内存和指令模型 |
| D02 | CPU 首版单层静态 world-space BVH | 降低参考实现复杂度，复用 BVHBuilder |
| D03 | M4 为 Surfel 参考填充 checkpoint | 不阻塞当前 GI 研究 |
| D04 | CPU 不属于 RHI；场景使用不可变快照 | 无 GPU 独立测试，资源生命周期明确 |
| D05 | 单次间接定义为接收点之后恰好一次其他表面散射 | 避免与 Deferred 直接光重复；区别现有 max_depth 语义 |
| D06 | 不改变已有 GPU feature；高级 CPU 能力分期 | 保持可用 baseline；显式 profile，不静默降级 |
| D07 | 不改变 Placement 和 Reconstruction | 固定点集隔离变量，消费已有接口 |

以上是计划决策，实施中变更须记录证据与影响。

## Surprises & Discoveries

- 静态调查发现 `TracePath` 在深度终止时仍处理终止光源/环境/自发光，不能直接用 `max_depth=1` 等价 pure indirect。
- 既有 `SurfelDebugSource` 已可接收 CPU 点集；容量、当前真实积分/放置接入状态待 M0 核实。
- `SceneRayTracingProxy` 保留 CPU 光源 cache，但自身含 GPU 资源，需隔离提取而非被纯算法依赖。
- C++/HLSL 共享代码与 shader 打包尚未进行编译实验。

## Validation

| 日期/阶段 | 命令与环境 | 结果 | 证据路径/备注 |
|---|---|---|---|
| 初始 | GitHub 静态源码调查 | Not Run（未编译） | `34fc58931e60c8319943f78ff38a4d0e016ff35b` |

M0 填写实际 baseline commit、GPU/CPU build 命令、shader variant 编译、参考场景与采样设置、数值比较阈值和日志位置。后续记录所有测试而非只记录成功项。

## Blockers

- 尚未验证本地源码是否领先于基线、CPU 纹理可访问性、DXR 实际运行条件、Placement 并行任务状态。以上为待调查事项，不是假定已发生故障。
- 若 M0 的 DXR 或其他必需验证环境缺失，记录具体缺失并按 README 门禁处理。

## Next Step

执行 `m0-baseline.md`：冻结 GPU 基准、建立能力与依赖清单，确认最小双语言编译验证路径。

## Outcomes

- M4 Checkpoint：Pending。
- 最终三端一致性：Pending。
- 当前无源码改动、无测试通过声明。
