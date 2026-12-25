# M5 — Optional Advanced Features

> 状态：Pending（**非首版 mandatory**，仅在有明确业务需求时单独启动）。

## Candidate Scope

- **GPU Event Buffer & Delayed Child Events**：有界 GPU 事件队列/readback（携带 source tick、node/particle serial、binding、world origin），由 CPU owner 负责 child 图/预算/环检测与生命周期；显式定义延迟/丢弃/暂停推进策略，不声称与 CPU next-step 等价，禁止每事件强制 GPU wait。
- **GPU Seek / Prewarm / Checkpoint**：从可验证 checkpoint 或有界重模拟恢复；明确 seed、参数提交、Trigger replay plan 和 child 事件重放语义与精度范围。
- **更多 Renderer / Trail**：GPU 粒子 Trail 或新输出类型。
- **Data Interfaces / 图形化编译**：通用 GPU data interface 与可选 GraphEditor 节点图编译（先有独立设计文档）。

## Gate

每项采纳前须先有独立设计文档定义 delay/error/replay/capacity，并以可回滚候选方式隔离验收。
