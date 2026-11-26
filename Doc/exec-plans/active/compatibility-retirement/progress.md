# 执行状态

## Current Milestone

**M0 待执行。** 2026-11-26 已完成源码盘点和方案整理。M1–M5 均未开始。当前文档交付不代表兼容契约已改变。

## Progress

| 既有工作 | 当前结论 | 可复查证据或缺口 |
| --- | --- | --- |
| Prefab 恢复、GUIPass、AHT 双哈希、StableSort | 第一批已实现，Debug 构建和 7 组序列化回归通过；AHT 三种增量场景通过 | `F:/AiluEngine/TestArtifacts/PrefabRestoreCleanup_20261126_q1wy2f/` 下的 `build-debug.log`、`serialization/serialization.log`、`aht-verified/` |
| Camera 共有属性的单／多选写入及 Undo/Redo | 已接入同一属性命令；后续构建包含 Editor | 原批次没有运行新增的 `camera_inspector_undo` 组。须在 M0 记录专项退出码与输出 |
| Player 的 manifest 重复解析 | 启动时严格读取一次，ResourceMgr 同步借用已验证结果；独立宿主可走原路径 | 新增 cooked smoke 的禁止重读用例未在该批次运行。M0 同时核对真实 Player 入口 |
| JobSystem 所有权、旧资源查询 API | 第三批完成，最终 Debug 构建通过，独立池、接管、栈／保护页各一万次、Profiler、资源查询、离屏启动通过 | `F:/AiluEngine/TestArtifacts/JobOwnershipAndAssetSearch_20261126_fn8i4s/` 下的 `build-debug-final.log`、`handoff-final/smoke.log`、`smoke-results.json` |
| 更早的 RenderObject、VisibilityObject、ViewEntity、FramePacket 路径 | 当前架构和源码都已移除 | [现行渲染架构](../../../architecture/rendering.md) |

## Decision Log

- 建议把兼容支持终止在明确的发行／资产版本。受维护的内容在硬切前迁移；旧包和派生缓存优先重建。外部输入无法迁移时报告具体文件、旧版本和处置路径。
- 旧格式解释逻辑可留在一次性、离线运行的迁移工具或固定版本的旧 Editor。正常 Editor、Player 和 runtime 都只承载新契约。格式字段的识别必须先于实体创建和 GPU 资源分配。
- RHI 分两步验收。先消除旧资源描述与隐式尺寸／mip 约定，再处理格式持久化和旧枚举。这样出现图像差异时可以定位到创建或格式转换阶段。

## Surprises & Discoveries

- 有一份并行的 [CPU Surfel 放置计划](../cpu-surfel-placement-execplan.md)。执行 M1 前需按字段确定 Debug／CPU 放置的新消费者；以实际源码和当前工作树为准。
- 当前 Scene writer 为 V4；4 个 Git 跟踪的 `.almap` 中有 1 个未写版本，仍在 Engine 资产库登记。M2 已列出该文件和实体／旧标志数量。旧数据问题还涉及 Prefab 内嵌的实体文档。
- DX12 `Exp` 的八个源／头文件目前只有注释和空行；Engine 用 CMake glob 收集 `Src` 和 `Inc`。删除的是源码残留，不能据此推算运行时性能收益。

## Validation

本次仅核查源码、既有测试入口及上述历史日志。新的验收结果按阶段写在此表，给出提交／工作树状态、命令、退出码和任务专属证据路径。

| 阶段 | 状态 | 需补的证据 |
| --- | --- | --- |
| M0 | 待执行 | Camera 命令、Player 启动与 manifest、输入资产清单 |
| M1 | 未开始 | Surfel 字段与命令清单、正反例、Debug 结果 |
| M2 | 未开始 | 迁移副本、语义对照、旧输入拒绝与失败无副作用 |
| M3 | 未开始 | 纹理描述／子资源对照、GPU readback、代表帧 |
| M4 | 未开始 | 格式持久化映射、重建记录、GPU 验证 |
| M5 | 未开始 | 调用审计、后台任务关停、渲染调度与工具检查 |

## Blockers

规划无阻塞。执行前需在 M0 登记本仓以外仍维护的工程、资产与插件；其规模和兼容需求尚未核实。涉及的样本或硬件缺失时，把对应验收项标为待验证。

## Next Step

按 [M0](m0-baseline.md)补齐第二批专项回归并记录样本范围。M0 通过后执行 [M1](m1-surfel.md)。

## Outcomes

已交付按阶段拆分的退役方案和验收口径。本次未修改产品代码、原始资产或既有测试预期。
