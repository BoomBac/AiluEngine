# M3 — Components, Persistence and Migration

## Purpose / Entry Gate

M2 Passed。把已验证的运行时配置接入现有资产体系，保持旧场景可读。

## Scope / Relevant Files

Component.h、Assets/AssetDocument.h 及对应读写、EntitySerializer.cpp、PrefabSystem.cpp、组件注册/克隆。
读 asset-system、reflection-codegen、scene-ecs；不手改 generated 文件。

## Implementation

1. 列出字段契约：motion type、mass、friction、restitution、gravity scale、shape/center、trigger、layer/mask、CCD。
   新增字段有稳定默认值及合法范围；明确初始速度与即时速度的差别。保留现有类型 identity，按需要版本化字段。
2. 检查现有 scene format version 和可选组件读写机制，选择最小可用的物理 schema 版本，不无条件升级无关资产。
3. 为旧 CRigidBody/CCollider 建立迁移表：有 Rigidbody→Dynamic，无 Rigidbody→Static；质量和形状维持可解释含义。
   核对 box 参数究竟是全尺寸还是半尺寸、capsule 高度与方向，禁止凭名字猜测。
4. 旧 `_is_trigger=true` 不代表旧求解器执行了 trigger 语义。先清点代表性资产及保存字段；
   为旧 schema 明确采用保留历史碰撞响应或保留字段意图的策略，并给出诊断及测试。
   如无法从源码/资产判定预期，提出具体迁移选择供用户决定；该条件未解决则本阶段不得通过。
5. 覆盖 save/load、entity clone、runtime clone、Prefab instantiate/apply/revert/refresh、disabled state 和缺省字段。
   GUID 保留，Body ID/速度缓存不持久化；旧资产读取不自动覆盖原文件。
6. 通过正常 codegen/build 生成反射结果；坏数据有可定位错误，不制造部分可用的错误 body。

## Execution Checklist

### M3.1 — 先完成读写路径清单

按下表逐项搜索并记录命中函数；同一结构在多个地方复制，不可只改 Scene 保存函数。

| 入口 | 检查内容 |
| --- | --- |
| `Engine/Inc/Assets/AssetDocument.h` | SceneRigidBodyComponentDocument、SceneColliderComponentDocument、可选组件 presence、scene version |
| `Engine/Src/Assets/AssetHandlers.cpp` | 场景加载时 document→component，保存时版本设置 |
| `Engine/Src/Scene/EntitySerializer.cpp` | component→document 快照、实体恢复和受支持组件表 |
| `Engine/Src/Scene/PrefabSystem.cpp` | instantiate、refresh、apply/revert 中逐字段复制 |
| `Engine/Src/Scene/Scene.cpp` | 注册、克隆、运行态重建 |
| `Engine/Src/Scene/Component.cpp` | AsBox/AsShpere/AsCapsule 的既有尺寸解释 |

- 用 `rg -n 'CRigidBody|CCollider|_has_rigidbody_component|_has_collider_component' Engine Editor` 建完整调用点清单。
- 当前 Rigidbody 文档只保存 mass；Collider 文档保存 type/trigger/center/param。旧 velocity/force/inertia 不在这份文档中。
  不把 Inspector 显示过的运行字段误认作已经持久化的初始条件。

### M3.2 — 锁定配置表与默认值

以下是新 schema 建议默认值；实施前与 M1/M2 已落地类型对齐，变更需记入 Decision Log，不能多处默认不一致。

| 字段 | 默认/范围 | 存放与用途 |
| --- | --- | --- |
| motion type | 有 Rigidbody 为 Dynamic，无为 Static | Rigidbody 持久配置 |
| mass | 1 kg，Dynamic 必须 >0 | 不用质量 0 表示 Static |
| gravity scale | 1，有限数 | Rigidbody 配置 |
| friction / restitution | 0.5 / 0；摩擦 >=0，恢复系数 [0,1] | 单 Collider 材质配置 |
| allow sleep / CCD | true / false | Rigidbody 配置 |
| layer | 0，范围 [0,31] | Collider 配置 |
| mask | 全部 32 层 | Collider 配置；M4 实现过滤 |
| trigger | 新建对象 false | Collider 配置；旧 schema 单独迁移 |
| 初始线/角速度 | 首版为零，不增加新资产字段 | 即时 velocity 仅运行状态 |

- 需要非零初速度的测试通过运行命令设置；不额外设计状态存档系统。
- layer pair matrix 首版 runtime 默认全开，由 M4 API 修改；不在本任务新增 project settings 面板或全局配置格式。
- 新建 Box 的有效半尺寸使用 (0.5,0.5,0.5)；旧资产显式存下的退化尺寸不能被默认值悄悄覆盖。
- 对非法输入，保留原文档供诊断并拒绝创建对应 body；不要在加载时无提示 clamp 然后保存。

### M3.3 — 版本化迁移规则

- 优先给两个物理 component document 添加局部 schema version：缺字段视为 legacy 0，新保存显式写 1。
  先验证当前反射反序列化对缺字段的行为；如不支持默认值，使用现有自定义 Deserialize 模式补兼容。
- schema 0→1 在统一转换 helper 中完成；Scene load、entity snapshot restore、Prefab 都调用同一规则。
  不在三个入口复制不同的默认值逻辑，不将 helper 放入 Editor。
- Box：Component.cpp 的 `_half_axis_length = _param` 已确认是半尺寸，映射 Jolt 时不再除以 2。
- Sphere：`_param.x` 是 radius。Capsule：旧 top/bottom 为 center ± axis × height/2，
  继续查 Geometry 的 Capsule 使用者确认这两点是球心端点；确认后圆柱半高=param.y/2、radius=param.x。
  axis 的 param.z 只能为 0/1/2，先验证再索引，不保留旧越界访问风险。
- Trigger 默认迁移建议：legacy 0 按旧响应行为作为 solid；schema 1 严格使用保存的 trigger。
  先验证旧查询/脚本是否曾消费 trigger；若存在依赖，写清受影响资产与备选规则再提问，不能盲目覆盖。
- migration 不修改磁盘源文件；仅用户显式保存时写新 schema。测试保存写到隔离副本。

### M3.4 — 序列化与 Prefab 实现顺序

1. 完成 source header/document 字段及迁移 helper。
2. 更新 EntitySerializer 的快照输出和恢复；验证最小 entity round-trip。
3. 更新 AssetHandlers 场景加载和保存；验证旧/新 scene fixture。
4. 更新 Prefab instantiate/refresh/apply/revert；新增字段必须参与 override 比较/应用。
5. 检查 enabled state、GUID 和 runtime clone；通过正常构建更新 generated 输出。

每一小步只运行对应的最小用例；全部完成后再跑跨路径矩阵，不等最后才发现缺字段。

### M3.5 — Fixture 与断言

- 建议 `Test/Physics3DSerializationSmoke.cpp`，生产文档 serializer/loader 作为被测对象。
- 至少六类 fixture：无物理组件；legacy box；legacy sphere/capsule；新 Dynamic 全字段；新 Trigger；非法尺寸/未知枚举。
- 使用非默认值（mass=2、friction=0.3、layer=3、mask=8）避免默认回填掩盖漏保存。
- Prefab 测试先给实例 override mass，再刷新源 prefab 的 friction，检查 override 保留且非 override 字段更新。
- clone 后分别修改两个实例和 Step，检查 Body/World 隔离及 GUID 契约，不能只比较内存地址不同。
- 比较文档字段和值及加载后的物理行为；禁止以“文件存在/JSON 可解析”作为 round-trip 通过。

## Failure Boundaries

- 新资产能加载但旧 fixture 失败、Prefab 丢字段或 trigger 策略有待决项：保持 M3，不能进入 M4。
- 生成代码出错修源 header/generator 输入，不能手工修 gen 文件让编译通过。

## Tests

- 新配置逐字段 round-trip；缺物理组件、旧版本、缺字段、非法值的 fixture。
- box/sphere/capsule 旧资产转换后几何数值与既有解释一致；trigger 策略有专门前后行为测试。
- Prefab instantiate/apply/revert/refresh、组件启停、克隆及运行场景往返；运行实例不能共享 World/Body。
- 扫描序列化输出确认无 SDK 句柄/指针；测试只写隔离 fixture。
- Debug/codegen 构建通过。

## Acceptance Criteria

- [x] 迁移表、版本与 trigger 决定明确且有测试；没有待决语义。
- [x] 新旧资产、Prefab 和 clone 路径通过；持久配置与运行状态分离。
- [x] 旧资产保留可追溯的读取路径；更新实际 scene/asset 架构说明。

## Handoff

记录 `m3-validation.md` 和迁移兼容矩阵；更新 progress 后本轮停止，下次明确继续时进入 M4。

## Execution Status — 2026-11-06

- M3.1–M3.5 Completed；M3 Passed。配置表、schema/trigger 迁移矩阵、实现和结果见 [m3-validation.md](m3-validation.md)。
- 新增六组生产序列化/Scene/Prefab/clone/非法输入 fixture 通过，World 八组、Scene 六组和有效旧资产 record/replay 回归通过。
- 完整 `cmake --build --preset build-debug` 与正常反射 codegen 通过；源资产未改写。最终来源与静态检查见报告和 F 盘证据。
- 用户已修正为每次完成整个 milestone；本轮完成 M3 后停止，不开始 M4。下一次继续从 M4.1 开始。
