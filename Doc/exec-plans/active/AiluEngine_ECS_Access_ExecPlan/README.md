# AiluEngine — ECS 数据访问优化 ExecPlan

> 入口文件。目标是用一次集中实现、一次集成正确性编译、一次最终 Release 对比，降低 ECS 热路径访问成本。不要把任务扩展为 ECS 全面重写或 Persistent Render Scene。

## Purpose

2026-12-12 性能摸底发现大规模场景的 CPU 时间随 Primitive 数量超线性增长。16K Prepare 的独立诊断中 Hash 相关自耗约 32.8%（全进程 CPU 样本比例，不是帧时间占比，也不全部属于 ECS）。目前 Entity 已经具备 Index + Generation，组件已连续存储，但 Entity→Dense Index 和组件禁用状态仍依赖哈希表，TransformSystem 每帧仍通过 Entity 多次定位组件。

本任务解决「同样的 N 个实体，如何用更低的访问成本处理」；为后续 Persistent Render Scene 奠定基础，不改变每帧处理实体数量的算法。

## Scope

- 保留 64-bit Entity Handle、ComponentTypeId、Register、组件类型和既有 System/Scene 接口语义；修正空闲 Slot 被 `IsAlive` 错认的问题。
- 将 `ComponentManager<T>` 的 Hash LUT 迁移为 1024 项/页的 Paged Sparse Index；保留 Dense Components、Dense Entities 与 Swap-and-Pop。
- 将 Register 的 Disabled Component Signature 改为按 EntityIndex 索引的连续数组；与现有实体元数据生命周期一致。
- 提供轻量双组件 Join/ForEach（以及直接缓存 manager 的等价热路径）；迁移有限的热点消费者。
- 将 TransformSystem 的拓扑遍历缓存升级为 Dense Index Update Plan，保留原先 Transform 计算和插值语义。
- 仅采集改造前、改造后两批正式性能数据。所有中间步骤只做必要源码审查及最终集成正确性测试。

## Non-goals

不引入 Archetype、Chunk ECS、EnTT/Flecs、通用 Query Compiler、反射重写、ECS 并行调度、JobSystem 重写、Component SoA 全面拆分。保留 `System::_entities` 的 `std::set` 和确定性；不优化 Editor 树结构或资产 GUID 映射。

不实现 Dirty Subtree、Render Transform/AABB 增量更新、Persistent CPU/GPU Render Scene、Draw Submission 排序、TLAS 重构、GPU Driven、Standalone Upload Arena。不修改固定步策略、场景更新频率、渲染配置或可见性规则来获取性能收益。

不运行全量 `cpu.suite`、`gpu.suite`、完整 `render.cpu.*`、全部 E2E 或长时间压力测试。不开新性能平台，不逐阶段做 profiling，不承诺某一固定 FPS 或整帧降幅。

## Architecture Constraints

1. **单一映射**：ComponentManager 只有一份 Sparse→Dense 映射；删除原 Hash LUT，不保留双写的旧后端。Runtime EntityIndex 已存在，不再分配另一套 ID。
2. **正确性优先**：Sparse 查询必须比较完整 Entity（包含 Generation）；空闲/未创建/已销毁的 Slot 不得通过 `IsAlive`。Public typed/type-erased API、签名、回调、Hierarchy、Clone 语义一致。
3. **Dense Index 不稳定**：结构变化后索引可能改变；不持久缓存 Component 裸指针。只有在正确的版本与 Storage 生命周期边界内才可复用索引。
4. **保持原并发协议**：结构写入仍只在既有合法边界；并行渲染读取期间禁止移动/扩容/删除相关 Storage。查找为只读，不插入 Sparse Page，不加锁、不引入 per-lookup atomic；不为此扩大同步范围。
5. **语义不变**：正常迭代顺序、Enabled/Hierarchy Enabled、缺失组件处理、上一帧矩阵、父子变换、Scene/Prefab/Streaming/脚本/自动化兼容。不能把 enabled 过滤偷偷塞进 Join。
6. **简洁**：采用项目既有容器/分配器与内存统计约定；不增加通用框架或不必要的兼容层。变量小写下划线，成员 `_` 前缀，静态变量 `s` 前缀，常量 `kCamelCase`，类型和函数 PascalCase，160 列格式化。
7. **用户工作区安全**：不 reset/stash/覆盖已有改动，不覆盖旧基准。必要测试兼容修复单独记录，未经授权不改 oracle、阈值或 workload。只改与任务直接相关的文件。

## Baseline

源码审阅依据：GitHub `BoomBac/AiluEngine` commit `c42feec12e4701e83caa6df60b78e74e6163aa84`。本地可能已有更新，M0 以实际 checkout 为准。

历史数据来源：`AiluEngine_Baseline_AgentHandoff_20261212.zip` 中 `AGENT_HANDOFF.md`、`summary.json`、`render_cpu_report/`、`raw_metrics/`。原报告记录该 SHA 另有未提交工作区改动与 Test 兼容修复。硬件 R9 7950X + RTX 5070；Release /O2。配套 `AiluEngine_FrozenBaselines_72x_20261212.zip` 在交接清单中提到，但不包含于该交接包；本地能否找到需核对。

历史结果用于定位问题，不等于已确认的本次 A 组。M0 按测量契约核对来源、测试配置与原始 PASS cohort；无法证明可比就实施前补测对应 case。具体选择与数值见 `m0-baseline.md`。

## Target Outcome

- 常规 `GetComponent`、`GetIndex`、`GetComponentPtr`、`IsComponentEnabled` 不进行哈希查找，且正常查询不分配内存、不写入共享数据。
- Dense 遍历和跨组件 Join 结果与旧实现一致；缺失/过期 Entity 不可访问其他实体的组件。
- Transform 热循环中不再查找自身/父节点 Transform 和 CHierarchy；拓扑计划在需要时安全重建。
- 通过有限的 ECS 生命周期测试、Transform 行为测试及渲染集成 smoke；正式 Release 性能报告对比同口径的 A/B。
- 大场景 CPU Main Work、Frontend 或 Transform 成本至少有可复核的改善信号；不设置臆测的硬性加速倍率。若无收益或有明显回归，报告实际结果并列为待决问题，不扩大本轮范围。

## Relevant Files

| 文件 | 职责/操作 |
|---|---|
| `Engine/Inc/Scene/Entity.h`, `Entity.inl`, `Engine/Src/Scene/Entity.cpp` | Entity Slot、Register、typed/type-erased 查询、生命周期、Clone |
| `Engine/Inc/Scene/ComponentManager.h` | Dense storage、Sparse Index、结构版本、内存统计 |
| `Engine/Inc/Scene/SparseIndex.h`（建议新增） | 小型私有/内部工具；不扩成公共容器框架 |
| `Engine/Inc/Scene/TransformSystem.h`, `Engine/Src/Scene/TransformSystem.cpp` | Dense Index Update Plan |
| `Engine/Src/Scene/Scene.cpp` | `UpdateBounds`、高频跨组件访问；只改访问路径 |
| `Engine/Src/Render/SceneRenderPreparation.cpp` | `BuildScenePrimitives` / GI 收集等访问路径；保持算法 |
| `Engine/Inc/Scene/Component.h`, `EntityReference*`, `EntitySerializer*` | 审查 Entity、Hierarchy、组件复制与序列化契约，按需改 |
| `Test/CpuWorkloadBenchmark.cpp`, `Test/BenchmarkCases.json`, `Test/E2eBenchmarkCases.json` | 现有性能用例 |
| `Test/PerformanceTesting.md`, `Test/BenchmarkUsage.md`, `Test/RunBenchmark.py`, `Test/CompareBenchmark.py`, `Test/RenderCpuBenchmarkReport.py` | 现有测试工作流及可比性契约 |
| `Test/SceneStreamingSmoke.cpp`, `Test/SceneAssetSeparationSmoke.cpp` 等 | 仅择与本轮直接相关的 smoke；实际 target 以 CMake 为准 |

## Milestones / Milestone Overview

| Milestone | 内容 | 编译/测试策略 | 通过门禁 |
|---|---|---|---|
| M0 | 确认基线、锁定 case、依赖与契约审计 | 优先使用已存在构建与正式 baseline；仅缺失时补测 A | 基线就绪、范围明确 |
| M1 | 一次集中实现 ECS 核心 + Register + Join + Transform 热路径 | M1A/M1B 只做源码检查；M1 全部完成后一次 Debug 增量构建及必要 correctness | ECS/Transform 核心及集成 smoke 全部通过 |
| M2 | 最终 Release 性能与报告 | 仅一次最终 benchmark 构建波次，运行选定 B 组 | 可比数据完整、正确性通过、结论明确 |

M1 的 A/B 是工作检查点，不是独立 Milestone；避免人为制造中间运行时验收和多次头文件触发的大规模重编译。M1 整体必须经过真正的编译及运行时验收，不能只靠源码审查标记 PASSED。

## 全局规则：迭代速度与编译预算

- **正常路径最多两轮新构建**：M1 的 Debug 集成验证（一次增量构建调用，可包含若干必要 target）和 M2 的 Release benchmark 构建（一次调用构建必要 target）。M0 若已有证据/产物可比则零编译；否则只补 A 组所必需的配置。编译报错、测试失败修复后的重编译不受人为次数上限约束，但先集中修复再构建。
- 禁止每改一个头文件或每完成一个子步骤就编译。先做全局调用点检索、设计不变量审查、收敛所有迁移，然后进入集成门禁。不要清理整个 build/cache；优先增量构建，使用现有 preset、依赖和正确编译选项。
- Debug 只做 correctness，不收集/汇总阶段性能；M2 若需对应 Debug golden，复用 M1 已构建的产物，不重新编译。M1 必须覆盖现有生产并发模式的基本读写边界；正式 renderer.cpu 仍按原串行契约。
- 正式测试只有 A（修改前）和 B（最终代码）两个 cohort；每个 case 在一组内遵循 runner 的重复进程和采样规格。不要逐检查点跑 Benchmark，不跑 A/B/A 常规第三轮；比较噪声较大则标记 INCONCLUSIVE。修复确实失败/无效的采样时，补做同组失败 case，保留失败证据。
- 发现其他优化候选仅记录在 Known Follow-ups，不立即实施。若关键 gate 无法执行，标记 BLOCKED，不伪造 PASS，不进入下个里程碑。

## Current Milestone / Progress

以 `progress.md` 为唯一动态进度入口，初始 M0 NOT_STARTED。所有状态、门禁、证据、决策、异常和下一步均更新该文件，不在 README 重复维护。

## Decision Log

初始设计决策及变更记录位于 `progress.md`。默认选择 Paged Sparse Index（1024 × u32）、连续 Disabled Mask、明确 Alive 状态、显式驱动组件的 ForEach、基于 Storage Revision 的 Transform Plan。

## Surprises & Discoveries / Validation

源码审阅发现 `IsAlive` 不能区分 free slot；`GetAliveEntityByIndex` 用非空 Signature 作为代理，可能忽略已创建空实体。还需审查 mutable View 的结构修改、Generic Copy/Move、Hierarchy 变化以及缓存失效。M0/M1 记录实际发现，按各 Milestone 的 Acceptance Criteria 验收。

## Known Follow-ups

- Persistent Render Scene：Dirty ChangeSet、Render Transform/AABB 增量维护、Persistent Primitive/GPU data。
- Scene pending-delete ancestor 查询、Hierarchy 拓扑重建的 hash/set 成本、System membership 结构优化：只有 profile 证明必要时再做。
- JobSystem 粒度、混合状态排序、Standalone Upload 生命周期：完全独立任务。
- 如果本轮结果仍显示较大的固定步或场景派生数据成本，将其定位为后续计划，而非追加 ECS scope。

## Outcomes

最终输出 `TestArtifacts/EcsAccess_<timestamp>/` 下的 baseline 与 final 的原始报告引用、`comparison.md`、`comparison.json`（可复用 runner 输出）、必要 correctness 日志和完整变更清单。无需制作 HTML 或新 Dashboard；`progress.md` 填写最终结果与遗留风险。

## Resume Protocol

1. 开始/恢复时只读本文件、`progress.md`、当前 Milestone 文档（M1 只读当前 A/B 工作检查点对应文件）。确认实际 git diff、证据路径、上次门禁状态。
2. 以 `progress.md` 中 Next Step 继续；不得因上下文压缩重跑已经有效的 baseline、重复编译或重做已通过检查点。
3. 每完成一个逻辑工作检查点，简短更新 progress。只在 Milestone 独立门禁 PASS 后进入下个 Milestone。
4. 停止于 BLOCKED/FAIL 时保留原始日志、尚未解决的风险和精确恢复步骤。不要默默缩减验收。
