# M1 — Integrated ECS Fast Path Implementation

> 前置：M0 PASSED。M1A、M1B 是同一 Milestone 的两个源码工作检查点，完成后仅做一次集成正确性构建。不得在中间采性能数据。

## Purpose / Scope

实现 Sparse Index、Entity Slot 元数据、组件查询与 Transform 快速路径。完整设计见 `m1a-storage-register.md`、`m1b-consumers-transform.md`；执行时只加载当前检查点的细节，不需要每次重读所有代码示例。

## Non-goals / Architecture Constraints

遵循 README。保持场景、渲染输出及 Transform 算法。不得顺手实施 Persistent Render Scene；不得依赖 `GetComponent` 内的隐式写入或 per-lookup lock/atomic 来维护并发一致性。

## Execution Sequence

### M1A — Storage / Register（源码检查点）

1. 实现 `SparseIndex` 及 ComponentManager 全部相关接口迁移。
2. 修复 Register Alive 状态，迁移 Disabled Signature；审查生命周期/Clone/type-erased 路径。
3. 添加必要的 correctness case，检查代码、签名、调用点与不变量，更新 progress。**不编译，不运行 Benchmark。**

### M1B — Hot Consumers / Transform（源码检查点）

1. 实现最小 Join API，迁移约定的少数热路径。
2. 实现 Transform Dense Index Update Plan 及缓存失效约束，补齐正确性用例。
3. 审查可变 View、结构写入、并行读取、Clone 及完整 diff。两个检查点全部源码一致后，进入 M1 集成验证。

## Integrated Correctness Gate — 唯一常规中间编译门禁

复用现有 Debug 构建目录、CMake 选项及依赖，不 clean build。先核实本地 CMake target 名称，优先把需要的 Engine、Editor/RhiValidation、ECS/Scene/Transform correctness target 合并为一个 `cmake --build --preset build-debug --target ...` 调用。若现有测试入口能够运行新增断言，直接复用；否则只新增一个紧凑测试目标，不另建测试框架。根据 M2 所需 Debug reference 准备 Debug Editor 与 fixture 工具；这些产物在 M2 继续复用。若项目本地已有强制的更广构建验证规则，遵守其要求并记录理由。

测试仅限以下三组，所有断言均应覆盖真正的生产路径，而非在测试里重写一份模拟 ECS。

### T1 — ECS 生命周期与 Storage（一个聚合 smoke）

| 子项 | 最小验证 |
|---|---|
| Entity 生命周期 | Free slot、有效空实体、销毁、重复销毁、index 复用、stale generation；`GetAliveEntityByIndex` 正确；batch/deferred 路径 |
| Sparse | Page 边界与未分配 Page；命中、miss、旧 Handle、非法 index；Remove 中间/末尾元素、Move 双方向、Clone |
| CRUD 一致性 | Dense↔Sparse 双向映射、signature/manager 一致；typed/type-erased Get/Copy/Remove、缺失组件、duplicate Create 不破坏状态 |
| Enable | enabled/disabled、remove/re-add、destroy/reuse、Copy 源/目标、Clone/move；状态不串实体 |
| Join | 和原循环对比顺序、交集、引用修改、const、空集合/缺失 manager、disabled 行为 |
| Storage 生命周期 | 结构版本变化、容量增长后索引仍正确、Clone/assign 不共用 Page；内存统计覆盖页和新增数组 |

只需一个固定种子的短序列（含跨页、删除与重用）加必要的确定性断言。测试中使用旧式简单 map 或已知期望值做 oracle 可以，生产代码不保留旧后端。不要加入几百万次随机操作、全项目 fuzz 或长期 leak soak。

### T2 — Transform Update Plan（一个聚合 smoke）

使用真实 Register/TransformSystem 更新，验证：

- flat 与多层 hierarchy；translation、rotation、scale、parent dirty 传播，静态无变化时 world version 不被错误推进。
- Create/Add、Remove/Destroy、重用、MoveToFirst/Last、Reparent、同数量 membership 替换、Clone/copy/move/Play Scene 切换后的计划重建；根/缺失 parent 处理。
- fixed update 与普通 update 的上一状态、interpolation reset、render world matrix 语义保持原样。数值断言采用项目既有容差，矩阵/位置/版本按正确期望对照；不以只看最终图像替代。

优先在 T1 同一可执行文件中完成；若现有测试覆盖上述内容，补缺即可，不重复写测试。

### T3 — Scene / Renderer 集成（有限真实场景）

- 运行现有与 scene clone/serialization/prefab 或 streaming 直接相关的 smoke 之一（根据本地 target 选择最能覆盖生命周期的测试）；必要缺口在聚合 smoke 中补齐，不跑全部 Scene/Editor 测试。
- 一个真实可见 Mesh 小场景，使用当前默认生产并发配置（async / Graphics Jobs），覆盖至少若干帧、移动父节点、删除并添加实体、disable/enable，以及 Editor/Play Scene 克隆切换（支持的现有 automation 或人工检查）。断言无非法 handle、错误 AABB/可见性/绘制、竞态相关崩溃或图像异常；不采性能。
- 正式 `render.cpu.*` 的对应 Debug golden 在 M2 开始时用同一 Debug 产物采集（各 case 一次，遵循现有 runner），不在 M1 为每个性能 case 重复运行正式 Release。若已有相同 revision、相同 fixture/shader、满足 runner 的 Debug reference，可复用。

若运行环境不支持必要 GPU/窗口/生产并发 smoke，优先使用项目已有 headless/background 兼容方式，但不能将串行 smoke 声称为并发验证。关键门禁不能执行则 BLOCKED，保留证据。编译失败先集中处理相关报错，禁止为省时间跳过运行时正确性。

## Acceptance Criteria / Validation

- [ ] M1A、M1B 不变量及关键调用点已检查，生产代码无旧 Hash LUT 双写与无关重构。
- [ ] 集成 Debug 构建成功，T1/T2/T3 均有真实 PASS 证据；仅源码审核不能通过。
- [ ] 正常组件访问为只读，Sparse Page 仅在合法结构变更时分配；旧 Handle 无法误读新组件。
- [ ] 结构变更、Clone/Registry 替换、Hierarchy 变化之后 Transform Plan 不使用过期索引；Enable、缺失组件、顺序和数值语义正确。
- [ ] Scene/Renderer 的实体数量、可见性和绘制行为没有因减少查询被改变；未引入新同步边界。
- [ ] progress 记录实际构建调用及验证日志；无中间性能采样。M1 PASSED 后进入 M2。

## Outcomes / Resume Protocol

恢复时读取 `progress.md` 的 M1A/M1B 状态，只继续当前检查点。两个源码检查点通过后，直接使用已完成的修改构建，不重复实现。若 Debug gate 失败，修复并再次执行必要受影响测试，保留前一次失败日志。
