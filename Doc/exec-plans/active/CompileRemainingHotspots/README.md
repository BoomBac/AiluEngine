# 原始编译报告剩余热点治理

## Purpose / Scope

在已完成 P1/P2、AssetSystem 隔离的基础上，实施原始报告仍存在的源码依赖与重复模板成本治理：反射/归档、基础对象注册、分配器、资产文档、Scene/ECS、UI/Render、Lua 绑定及 DX12 头边界。

## Non-goals / Architecture Constraints

不编译、不 configure、不运行 codegen、不采集 After；不修改第三方库或手改 generated；不调整并行度、优化级别、链接或符号参数。
保持类型 qualified name、反射字段、序列化格式、绑定 API、注册次序、运行时 ownership、同步和销毁顺序。保留工作区已有修改。

## Baseline

原始证据见 `Doc/performance/2026/2026-12-14-cpp-build-diagnosis.md`；后续 P1/P2、AssetSystem 笔记说明已实现范围。
原始秒数是历史累计 elapsed，不是当前耗时或收益预算。没有 After 数据。

## Target Outcome

降低公共接口对具体实现的传播，将类型无关实现放到正确 CPP，提供可重复静态依赖检查；明确未经编译的限制。

## Relevant Files

`Engine/Inc/Objects`、`Engine/*/Framework/Common/Allocator*`、`Engine/Inc/Assets/AssetDocument*`、`Engine/Inc/Scene`、
`Engine/Inc/{Render,UI,RHI/DX12}`、对应 CPP、`AiluHeadTool`、`Tools/BuildDiagnostics`。

## Milestones

1. [M1：实施与各模块静态核对](m1-implementation.md)。
2. [M2：集成审查与性能记录](m2-review.md)，仅在 M1 静态验收完成后进入。

## Known Follow-ups

后续用户允许时，正常 codegen / Debug 构建 / 行为验证以及同配置 After 采集；工程并行、链接策略单独实验。

## Resume Protocol

读本文件、progress.md、当前 milestone；检查当前源码与 diff，避免覆盖并行工作或已有 dirty 修改。源码为事实依据。
