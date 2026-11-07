# Jolt Physics 3D Integration ExecPlan

## Purpose

以 Jolt Physics 接替现有简化 3D 求解器，建立可用于 Editor 和 Player 的刚体、碰撞与查询链路。
本目录保留执行计划与验收记录。计划创建于 2026-11-06，2026-11-07 完成 M5 后 M0–M5 全部 Passed 并归档；
最终状态见 [progress.md](progress.md)，最终限定验收见 [m5-validation.md](m5-validation.md)。

## Task Size Assessment

判定为大型任务：跨构建依赖、runtime 生命周期、ECS/Transform、资产/Prefab、脚本、Editor，需多个独立验收阶段。
执行单个阶段只需要部分信息，因此拆为 README、progress 和六份 milestone；不要求执行者每次读取全部阶段。
仓库要求的 `Doc/exec-plans/TEMPLATE.md` 当前不存在；按用户指定的完整栏目组织，不补写全仓库模板。

## Scope

- 固定版本 Jolt 的 CPU 物理集成；第一交付平台为当前 Windows x64 Editor/Player。
- 每场景独立世界；Box/Sphere/Capsule；Static/Dynamic/Kinematic；摩擦、恢复系数、重力、休眠。
- 固定步同步、显式 teleport、力/冲量、基础查询、碰撞过滤、Trigger/Contact、可选 CCD。
- 场景与 Prefab 持久化、旧组件迁移、Play/Stop/Simulate 生命周期、最小原生编辑体验。

## Non-goals

- 多物理后端框架、插件热卸载、GPU 物理、自写求解器扩展。
- Mesh/Convex cooking、地形碰撞、角色控制器、关节、车辆、ragdoll、布料和软体。
- 网络回滚或跨平台确定性承诺；其他平台编译/运行验收；全引擎线程或 Transform 重构。
- 为此任务修改 2D 物理语义，或无证据删除通用 Collision 数学工具。

## Architecture Constraints

1. SDK 类型只存在于实现边界；组件和公共接口使用引擎类型。最小封装，不先构造多后端接口层。
2. 拟由 EngineRuntime 持有 Physics3D runtime 服务，管理 SDK 全局注册及共享任务设施；初始化早于 SceneMgr。
   每个 Scene 的 Physics3DSystem 持有独立 Physics3DWorld；Body、Shape 引用及实体映射由 World 管理。
   M0 核实 SDK 全局状态约束；禁止多个 runtime 重复注册/注销，禁止偷偷引入新的全局 owner。
3. 关闭顺序：停止提交 → join 物理任务/清空回调 → 销毁所有场景世界（含 retired/temporary）→ SDK 注销 → 销毁依赖设施。
   失败初始化也必须可清理。不得绕过现有 render-thread 场景退休同步点。
4. 继续使用 Application 的固定步调度；模拟对调用线程同步完成。SDK 内部 worker 不可直接访问 ECS、脚本或 UI。
   初期使用受控的 SDK 任务设施，不把接入引擎 JobSystem 适配器列为前置条件；避免无界线程池。
5. Dynamic 位姿由物理驱动，Kinematic 通过目标位姿驱动，Static 在创建或编辑时同步；显式 teleport 重置插值历史。
   转换不得假设向量/四元数内存布局相同。长度按米、质量按千克、时间按秒解释，验证现有旋转角度单位。
6. 首版刚体允许场景根下实体，禁止带实际父变换的刚体和非单位缩放；拒绝时报告实体及原因，不静默近似。
   Collider 局部 center 必须支持；无 Rigidbody 的 Collider 是静态体；同一实体不可同时由 2D/3D 物理驱动。
7. 资产仅保存配置和显式初始条件；不保存 SDK Body ID、指针或即时模拟缓存。克隆重建世界，不复制句柄。
8. 保留旧组件 identity 及旧文档读取路径，具体字段映射在 M3 定版；M2 未完成迁移前不自动转换或重存用户资产。
   新后端接管实体时旧求解器不得再次模拟该实体。

## Baseline

2026-11-06 源码检查：checkout `C:/Users/liusongchen_e/OneDrive/AiluEngine`，branch `master`，
HEAD `49e7139483ac46ed33c111154eeb537bf0cff502`；工作树有现有修改，HEAD 不是完整工作树快照。

- Application：60 Hz 固定步，每帧最多 4 步，积压超限截断，LateUpdate 接收 render alpha。
- Scene::FixedUpdate：更新 Transform 并保存 previous 状态；2D 同步；FixedScripts；PrePhysics/Physics/PostPhysics；UpdateFixed。
- 旧 PhysicsSystem 在 Physics phase 中使用自写积分/响应；Play 或 Simulate 时运行，内部再次应用 time scale。
- CRigidBody/CCollider 已被注册、序列化、克隆及 Prefab 使用；CCollider 默认 `_is_trigger=true`，旧求解路径未据此区分响应。
- 2D 使用 Box2D，Physics2DSystem 持有 World；其 Update 仅在 Play 时 Step，不能假定可直接复制为 3D Simulate 契约。
- ExitSimulateMode 当前恢复 Transform 缓存并清零旧刚体速度；新后端需要同时恢复/重建自身状态。
- 本次没有 SDK checkout、依赖构建、运行或性能验证。模板缺失不构成实施阻塞。

## Target Outcome

在可重复的测试场景中完成刚体落地、堆叠、运动学驱动、查询与触发；配置可保存/加载并通过 Prefab 保留。
Play/Stop/Simulate、实体删除和场景切换无残留世界或过期回调；Editor/Player 使用相同运行时行为。
所有阶段证据通过后才宣告完成；功能子集、缩放/层级限制和未支持功能写入长期文档。

## Relevant Files

以下路径相对仓库根；新文件为建议职责划分，实施时可保持现有名字并记录决定。

| 范围 | 入口 |
| --- | --- |
| 架构 | `Doc/architecture/index.md`、`runtime-lifecycle.md`、`scene-ecs.md`、`threading.md` |
| 构建 | `Engine/CMakeLists.txt`、`Test/CMakeLists.txt`、`Scripts/cmake/`、`CMakePresets.json` |
| Runtime | `Engine/Inc/Framework/Common/EngineRuntime.h`、`Engine/Src/Framework/Common/EngineRuntime.cpp`、`Application.cpp` |
| 3D 物理 | `Engine/Inc/Physics/PhysicsSystem.h`、`Engine/Src/Physics/PhysicsSystem.cpp`；拟新增 `Engine/{Inc,Src}/Physics/3D/` |
| 2D 参考 | `Engine/{Inc,Src}/Physics/2D/Physics2DSystem.*`、`Physics2DWorld.*` |
| Scene | `Engine/Inc/Scene/Component.h`、`Engine/Src/Scene/Scene.cpp`、`TransformSystem.cpp`、`EntitySerializer.cpp`、`PrefabSystem.cpp` |
| 资产 | `Engine/Inc/Assets/AssetDocument.h`；对应文档读写入口在 M3 精确定位 |
| 脚本 | `Engine/Src/Framework/Script/ScriptPhysics2D.cpp` 作为接口组织参考 |
| Editor | `Editor/Src/Inspector/ComponentEditors/RigidBodyComponentEditor.cpp`、`ColliderComponentEditor.cpp`、`ComponentEditorRegistration.cpp` |

## Milestones / Milestone Overview

| 阶段 | 独立交付与验收边界 | 文档 |
| --- | --- | --- |
| M0 | 固定依赖、配置兼容、无渲染 SDK smoke | [m0](m0-dependency.md) |
| M1 | Runtime owner、独立 World、转换与基础模拟 | [m1](m1-world-lifecycle.md) |
| M2 | ECS 固定步同步和 Play/Simulate 生命周期 | [m2](m2-scene-sync.md) |
| M3 | 组件配置、版本迁移、序列化与 Prefab | [m3](m3-assets-migration.md) |
| M4 | 查询、控制、过滤、事件、脚本和 CCD | [m4](m4-gameplay-api.md) |
| M5 | 原生编辑体验、Editor/Player 验收和收尾 | [m5](m5-editor-closure.md) |

## Global Rules

- 每份 milestone 的 Execution Checklist 按编号顺序执行；按用户 2026-11-06 修正，一次完成整个当前 milestone 及所需测试，
  在 progress 记录内部步骤进度；阶段验收后停止，不自动开始下一 milestone。
  新文件、target 和概念接口均是拟定设计，执行前检查是否已有等价实现；不把文档中的概念 API 当作现有符号。
- 轻量模型遇到源码与计划冲突，先列出具体符号/实际行为和最小调整，再更新 Decision Log；不能跳过检查或凭空补 API。
  只有涉及无法从现有授权和源码确定的用户语义时才提问；普通实现细节按已写明契约推进。
- 每个子步骤保存“修改文件、已运行用例、结果、剩余问题”；子步骤完成不等于 milestone Passed。
  验收报告至少含环境/源码与 SDK provenance、命令、用例表（expected/actual/status/evidence）、限制及最终 gate 结论。
- 严格顺序执行；状态使用 NotStarted / InProgress / Blocked / Failed / Passed。当前阶段全部 Acceptance Criteria 满足并记录证据才可 Passed。
- 每阶段完成实现、相关验证、更新 progress、检查 diff 后再进入下一阶段；缺少硬件、运行或视觉证据不能当作通过。
- 先最小充分测试，再 `cmake --build --preset build-debug`；禁止 build-develop，不自动扩展到其他构建配置。
- 证据放 `F:/AiluEngine/TestArtifacts/jolt-physics-mX-<date>-<run>/`，记录复现命令、源码/二进制来源、退出码与数值结果；不覆盖旧证据。
- 本次文档编写只验证结构、链接和 diff，不需要构建。未来 configure 命令按实际 debug preset 核实后记录。
- 尊重已有 dirty changes；不手改生成反射文件；新增反射通过源 header 和正常 codegen 更新。
- Editor UI 修改前读 ui-design-system/ui-layout；图像和时序验证使用仓库 render-frame-validation skill，并遵循 editor-theme-visual-validation。
- 运行时架构实际落地后再更新 architecture；未来设计不能冒充当前实现。

## Known Follow-ups

复杂碰撞形状及 cooking、父层级/缩放支持、角色/关节/车辆、JobSystem 适配、跨平台与性能规模测试均留待后续单独计划。
首版数值验收不等于跨平台确定性或性能收益；当前 plan 不承诺百万刚体或任何固定帧率。

## Resume Protocol

1. 读仓库 AGENTS.md → 本 README → [progress.md](progress.md) → Current Milestone 对应文件。
2. 仅按当前阶段所需读取 architecture 和源码；除明确依赖的验收报告，不加载其他 milestone 全文。
3. 核实 checkout、git diff、依赖版本和证据来源；先处理当前阶段失败/阻塞，再继续剩余项。
4. 每次交接更新 progress 的状态、证据、未完成项和唯一下一步；不靠聊天保存状态。
5. 全部通过后写 Outcomes，更新 architecture 并将本目录整体移至 completed，保持内部相对链接。

## Outcomes

M0–M5 全部 Passed；交付范围和未支持能力以 architecture/physics3d.md 及各阶段验收边界为准。
Editor/Player 最终产品、双主题原生事务/Prefab、固定步数值与限定连续帧验收均有独立证据；没有性能或跨平台承诺。
归档后不自动继续Known Follow-ups，不把历史执行记录替代当前源码与architecture。
