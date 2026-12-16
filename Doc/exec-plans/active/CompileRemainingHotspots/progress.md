# Progress

## Current Milestone

M2 — 已完成实现部分的集成静态审查与记录；AssetDocument / Scene streaming 迁移阻塞。

## Progress

- 已核对原始报告、已处理项及当前源码，按子系统分工实施。
- 本轮用户授权修复源码问题；沿用不编译约束。
- 已实现反射/归档、ObjectRegister、Allocator tracker、Render/UI、DX12、Lua生成裁剪与新反射源 bootstrap。
- M1 已实施部分完成静态核对后进入 M2；M2 文档、边界契约及生成文件哈希核验完成。
- AssetDocument 大拆与 streaming 小迁移未获自动审批，保留原定义，任务不标记为全部完成。

## Decision Log

- 不实施仅凭旧总耗时推导的大 CPP 机械切分或构建参数调整。
- 反射类型迁移需保留 metadata/字段，generated 只由后续正常流程更新。
- 新反射源用 build-tree forwarding CPP 解决初次缺生成源问题，不将源码树生成文件交给 clean；缺输出才启用现有 -force。
- 不通过其它写入工具绕过迁移审批拒绝。

## Surprises & Discoveries

- 仓库指定的 `Doc/exec-plans/TEMPLATE.md` 当前不存在；按 AGENTS 的必需栏目组织拆分计划。
- Scene 有 streaming 按值字段，不能仅去 AssetDocument include；原依赖已恢复。
- 类型名文本命中会误读注释/字符串及前向声明，已移除不必要新增聚合 include。

## Validation

- 1889 文件文本图，19 条已实施边界检查通过；Source/消费者、字段、失败分支与 include provider 静态审查完成。
- 232 个已有 generated 文件聚合哈希不变；新增四个输出等待正常 codegen。
- Python语法/路径搜索与 git diff --check 通过。五个 DX12 迁移方法 token 对比相同。
- 未 configure、编译、codegen、运行或采集 After；不保证模板实例化、ABI、真实生成链或运行无回归。
- 证据目录：F:/AiluEngine/TestArtifacts/CompileRemainingHotspots-20261214/。

## Blockers

AssetDocument / streaming 值类型迁移的整体和原子补丁均被自动审批拒绝，风险为反射定义删除/替代未确认以及无生成构建证据；未绕过。

## Next Step

本轮停止。后续由用户确认受阻迁移及是否允许正常 codegen/编译验证；不要再次等价重试被拒的大迁移。

## Outcomes

已实施部分及静态交付完成，剩余迁移明确阻塞；尚无实测收益。
性能记录：Doc/performance/2026/2026-12-14-cpp-remaining-hotspots.md。
