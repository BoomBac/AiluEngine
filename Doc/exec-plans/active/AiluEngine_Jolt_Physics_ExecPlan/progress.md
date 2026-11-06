# Jolt Physics — Progress

## Current Milestone

M0 — NotStarted。当前仅完成拆分计划，没有任何实现或运行验收通过记录。
实施入口：[m0-dependency.md](m0-dependency.md)。

## Progress

| 阶段 | 状态 | 实现 / 证据 |
| --- | --- | --- |
| 计划整理 | Completed | 源码基线调查、任务规模判定、分阶段文档；仅文档工作 |
| M0 | NotStarted | 无 |
| M1 | NotStarted | 无 |
| M2 | NotStarted | 无 |
| M3 | NotStarted | 无 |
| M4 | NotStarted | 无 |
| M5 | NotStarted | 无 |

## Decision Log

- D001 / 2026-11-06：用户选择 Jolt；采用大型任务拆分结构，只读当前 milestone。
- D002：初期 CPU、单后端、同步 fixed-step；SDK 内部并行与引擎 ECS 写入分离。
- D003：全局 SDK 生命周期归 EngineRuntime；世界归每场景 System，实例不跨 Scene 克隆共享。
- D004：基础形状先行；单位缩放与无实际父变换限制显式诊断，复杂形状延后。
- D005：旧 trigger 行为存在歧义；M3 要求版本化迁移决定和证据，不直接照搬默认字段。
- D006：旧系统身份及通用碰撞工具不盲删；新系统接管后禁止双重积分。
- D007 / 2026-11-06：按轻量模型执行需求细化 M0–M5 为顺序子步骤，补充文件职责、参数/事件契约、fixture 与停止条件；仍不开始实现。

## Surprises & Discoveries

- `Doc/exec-plans/TEMPLATE.md` 不存在，搜索 Doc 未发现对应模板；按用户栏目要求组织。
- 固定步已有 60 Hz / 4 步上限，不需要引入第二个 accumulator。
- 旧 3D 支持 Simulate 分支，2D 当前仅 Play 时 Step，两者不能机械照抄。
- 工作树已有其他任务修改，含 Scene.cpp、Test/CMakeLists.txt、CMakePresets.json；实施前必须保留并区分。
- 进一步源码核对：Entity 为 index+generation 的 u64；Box `_param` 是 half extents。
  旧 Rigidbody document 仅保存 mass，Collider document 保存 type/trigger/center/param；旧 Inspector 直接编辑的速度/力不是已持久化初始条件。

## Validation

计划阶段：已检查 Application、Scene、旧 PhysicsSystem、2D System/World 声明、组件、Runtime owner 及销毁入口。
未构建、未运行 Jolt、未完成图像验收。各阶段证据尚为空。
文档检查：8 个 Markdown 文件；六份 milestone 已增加 Execution Checklist 和 Failure Boundaries，继续独立加载。
本任务仅新增本计划目录，没有修改生产代码或既有 dirty 文件。

后续每阶段记录：命令、commit + dirty delta、SDK revision、工具链、二进制来源、证据目录、结果、失败与处置。
分别记录源码检查 / Debug 构建 / 自动测试 / capture transport / 数值图像 / 实际视觉结果。

## Blockers

当前无阻碍计划交付的问题。实施待确认项归 M0：SDK 精确 revision、获取方式、编译选项及任务设施限制。
缺少执行证据表示 NotStarted，不是通过或已完成。

## Next Step

开始 M0.1：核实当前源码、dirty delta、debug preset/CMakeCache 和 SDK 配置表；再依次完成 M0.2–M0.4，通过前不得开始 M1。

## Outcomes

已交付拆分 ExecPlan；Jolt 生产接入尚未开始。最终结果待 M0–M5 全部通过后填写，不提前归档。
