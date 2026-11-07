# M2 — ECS, Fixed Step and Scene Lifecycle

## Purpose / Entry Gate

M1 Passed。在程序构造的隔离场景中完成真实 ECS → Jolt → Transform 闭环。

## Scope / Relevant Files

Scene.cpp、Component.h、TransformSystem.cpp、Application.cpp、PhysicsSystem、拟新增 3D System。
读 scene-ecs/runtime-lifecycle/threading。持久化迁移留给 M3，本阶段不重存用户场景。

## Implementation

1. 场景 System 持有 World 和 Entity→Body 映射；克隆只复制配置，重新创建 World。
   实体 ID 重用时不得命中过期映射，删除/禁用组件或实体时清理 body；捕捉实体结构和参数变化。
2. 同步入口覆盖只有 Collider 的静态实体，不只遍历 CRigidBody；2D/3D 同实体冲突诊断。
   沿现有组件 identity 扩展必要配置，不在此阶段引入第二套持久化身份。
3. 固定步顺序：准备 Transform/previous → 同步结构供 FixedScripts 使用 → FixedScripts/PrePhysics →
   应用新命令及 kinematic 目标 → Step → dynamic 回写 → PostPhysics → Transform 固定更新。
   脚本本步新增/删除 body 的生效时点必须确定，禁止双重创建或访问已删实体。
4. 保留现有 60 Hz/步数上限；核实 time scale 的实际入口，只应用一次，pause/单步有明确行为。
   插值仅影响渲染，不能反向覆盖物理；teleport 同步重置 previous/current。
5. Play/Simulate 才推进模拟；Stop 清除速度/命令/世界状态。核查 Simulate 对原场景的缓存恢复，
   支持期间实体增删，不能继续依赖易错的数组索引恢复；不为此重构其他场景系统。
6. 旧 3D 求解器停止处理新路径的实体；保留通用数学碰撞函数及其他调用者。
   单位缩放、根层级和有限数值限制在创建/更新时检查；不支持的对象跳过并诊断。

## Execution Checklist

### M2.1 — 确定实体身份和组件输入

- 先读 Entity.h 的 EntityGeneration/IsAlive 和 System 实体加入/移除通知，再读 Scene 构造注册 signature。
  当前 Entity 是 64 位 index+generation；映射保存完整 Entity，不截成 index，也不另造一套实体 generation。
- 新 System signature 至少覆盖 Transform + Collider，Rigidbody 可选；无 Rigidbody 的 body 为 Static。
- 增加 motion/material 等必要运行配置时保留 CRigidBody/CCollider 的 StaticTypeName；持久字段读写 M3 补齐。
- 检查现有 AddForce 调用者，先接入统一命令入口；不得留下旧求解器和新 System 同时消费 `_force`。
- 在正式替换注册前，先使程序构造的隔离 Scene 能显式使用新 System；测试通过再切换生产注册。

### M2.2 — System 同步状态机

每次 Synchronize 采用以下顺序，先求差异再应用，不在 ECS 遍历中增删 ECS 组件。

| 当前状态/变化 | 操作 |
| --- | --- |
| 已有映射但实体死亡、组件缺失或禁用 | destroy body、移除映射、丢弃旧命令 |
| 无映射且配置合法 | CreateBody 成功后发布映射及已应用配置快照 |
| shape/center/motion 改变 | 边界处重建；失败时移除旧 body 并诊断，不继续模拟错误旧配置 |
| mass/material/gravity 改变 | 用已验证 setter 更新；没有对应 setter 则统一重建 |
| Static Transform 改变 | 更新 pose，按接触规则激活受影响动态体 |
| Kinematic 目标改变 | 提交本 fixed dt 的目标，不把每帧 teleport 当运动学驱动 |
| Dynamic 正常回写 | 更新显示状态；不能在下一次同步误认为用户 teleport |

- 重建时 Dynamic→Dynamic 保留当前 pose/线角速度；切换 motion 后清除旧 force/torque，速度按新类型初始化。
- 首版允许扫描本 System 的候选实体并比较小型配置快照；不要只靠 structure revision 检测属性变化。
  不每步重建所有 body，不为避免扫描引入新的全局事件总线。
- 外部显式修改 Dynamic pose 走 teleport；若 Editor 通过既有 Transform setter 修改，记录最后回写 pose 区分外部编辑。
- 一个实体有启用的 2D 与 3D 物理时，拒绝创建 3D body 并报一次诊断，不改写 2D 配置。

### M2.3 — 精确接入固定步

- 保留 Scene::FixedUpdate 开头的 previous snapshot；在 FixedScripts 前同步结构，确保现存 body 可以接受命令。
- PrePhysics 后再同步结构/配置与目标，覆盖本步脚本的创建/删除；新实体首次命令先排队、创建成功后再执行。
- System::Update 仅执行一次 Step、消费一次本步力命令，再回写 Dynamic pose/velocity。
- 使用 TransformComponent 的 SetLocalPosition/旋转 setter 标记 dirty，不直接写 `_world_matrix`。
  根层级限制成立时 world/local 等价；检查显式 scene root 的变换，不能假定 root 永远 identity。
- 普通物理移动不调用 ResetRenderInterpolation；teleport、重建和开始/停止模拟需要调用并由 TransformSystem 刷新。
- 阅读 TimeMgr 实现和 Application::LogicLoop/UpdateScenes；画出 delta→accumulator→Step 的实际链路。
  保留现有外层调度，3D time scale 只在一个已确认的入口应用；0 时不调用 Step(0)。
  若两套物理现有时间语义冲突，记录并限定修复 3D，不顺手改 2D。

### M2.4 — 模拟模式及场景释放

- 进入 Play：runtime clone 重建空 World 后同步；退出 Play：沿 retired scene 路径释放，不提前释放 render 借用的 Scene。
- Simulate 快照按完整 Entity 保存初始 local transform；退出时只恢复仍存活且同 generation 的实体。
  已删实体不复活；期间新建实体保留当前编辑状态，但释放其 body 和临时速度；这不是全场景撤销事务。
- ExitSimulate 清空全部 3D bodies/待执行命令；下次进入按当前组件重新创建；不能只清零旧组件 velocity。
- 临时 Prefab Scene 不自行 Step；世界若因查询而创建，仍必须随 Scene 销毁。
- 区分编辑模式下查询同步与模拟推进；不让 Inspector 修改一次就触发额外模拟。

### M2.5 — 场景级测试落地

- 建议 `Test/Physics3DSceneSmoke.cpp` 使用真实 Scene/Register/System；CPU 模式无需初始化渲染器。
- 分用例运行：`lifecycle`、`entity-reuse`、`fixed-step`、`mode-restore`、`invalid-transform`；名称为拟定测试入口。
- 固定步比较用相同总模拟时间与同一输入时刻；30/60/144 Hz 调度后断言实际 fixed step 数相同再比较位置。
- Simulate 中删除中间实体、创建替代实体，退出后验证其他实体各自恢复，专门暴露旧索引缓存问题。
- 对 unsupported scale/parent 输入先验证诊断，再验证 body 数未增加、其他 body 继续运行。

## Failure Boundaries

- 不能从源码确认 time scale、pause 或单步行为时，先在本阶段补最小诊断/test，不猜测并向后推进。
- CPU smoke 通过不替代 retired scene/render 同步证据；缺该验证则当前阶段未通过。

## Tests

- 程序构造地面/方块；测试落地、运动学平台、无 Rigidbody 静态体、禁用/启用、组件移除和 Entity ID 重用。
- 同一固定步输入在 30/60/144 Hz 外层调度下、无步数截断时最终位置差 <1e-3 m；单独覆盖超限丢时行为。
- pause 不移动，单步只推进一次；time scale 0/0.5/1/2 与选定时间契约一致；teleport 不插值穿越旧路径。
- Play/Stop 和 Simulate/Exit 各 100 次；含中途增删实体、场景切换与双场景隔离；停止后无旧 body/命令。
- 有渲染线程时确认 retired scene 延迟销毁安全；若使用图像验证，应用指定 capture skill。
- Debug 构建通过；保留 2D 最小 smoke 不退化。

## Acceptance Criteria

- [x] 固定步和 Transform 控制权有数值证据，不依赖目测判断闭环。
- [x] 生命周期、实体重用、异常配置和 pause/time scale 测试通过；无双重积分。
- [x] 场景销毁顺序安全；旧资产未静默重写，迁移尚未完成的限制明确记录。

2026-11-06 Passed；源码、Debug、CPU 数值和真实 render-thread 退休证据见 [m2-validation.md](m2-validation.md)。
持久化/trigger 迁移及 Editor pause 按钮仍未完成，属于后续阶段；本轮只完成 M2。

## Handoff

已记录 `m2-validation.md` 的时序、限制、Simulate 恢复及迁移待办并更新 progress。本轮停止；下一次明确继续时再进入 M3。
