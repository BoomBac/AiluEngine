# M4 — Control, Queries, Filtering and Events

## Purpose / Entry Gate

M3 Passed。提供最小可用游戏接口，避免业务代码依赖 Jolt。

## Scope / Relevant Files

Physics/3D World/Types、System、Framework/Script 相关绑定；参考 ScriptPhysics2D，但不更改 2D 语义。
不包含角色控制器、关节或复杂形状。

## Implementation

1. 引擎接口：AddForce/AddImpulse/AddTorque、速度读写、kinematic target、teleport、唤醒；明确单位和命令生效步。
2. 最小查询：nearest Raycast、OverlapBox、SphereCast；返回 Entity 和几何信息，不返回 SDK 指针。
   明确 ray 距离/方向、初始重叠、trigger inclusion、自排除和过滤规则，结果按稳定契约排序。
3. 对称碰撞层矩阵、查询 mask、sensor/solid 分离；明确 static/kinematic/sensor 组合是否产生事件。
4. SDK callback 只记录线程安全事件数据；Step join 后在场景更新线程派发 Begin/Stay/End。
   以 body pair 去重，规范双向法线；明确删除、禁用、场景销毁时 End/取消规则。
   回调中删除实体/切场景采取延迟命令，派发前检查有效性，禁止递归模拟和迭代器失效。
5. CCD 作为按 body 配置的可选能力，使用锁定版本支持的模式；不承诺所有高速组合都无穿透。
6. 若启用现有脚本系统，绑定以上最小接口和事件；脚本禁用构建仍可用 C++ 接口，不能形成强制 Lua 依赖。

## Execution Checklist

### M4.1 — C++ facade 与命令时序

- 建议新增 `Physics/3D/Physics3D.h/.cpp` facade，显式传 Scene 或其 World 引用；不创建 Physics3D::Get 全局 owner。
- facade 校验完整 Entity 存活及物理映射，World 仍只处理 M1 BodyHandle；失败用 bool/result 表达，不崩溃或写默认实体。
- AddForce 为 N，AddImpulse 为 N·s，AddTorque 为 N·m；角速度为 rad/s。带位置的力使用世界坐标作用点。
- FixedScripts/PrePhysics 之前或期间的命令在当前 Step 前执行；PostPhysics/事件回调中的命令最早下一固定步执行。
  Force 每次提交只消费一 fixed step，持续力需每步提交；Impulse 不乘 dt，禁止重放。
- 编辑模式允许查询和配置，不积累会在下次 Play 爆发的 force/impulse；对非模拟态控制命令返回明确失败。
- setter 对 Dynamic 的控制和 Kinematic target 分开；Static 不接受动态力，失败不能隐式变 Dynamic。

### M4.2 — 查询数据契约

| 查询 | 输入 | 输出及边界 |
| --- | --- | --- |
| Raycast | origin、direction、max distance、filter | 最近 Entity、distance、world point/normal；方向内部归一化 |
| OverlapBox | center、rotation、half extents、filter | 唯一 Entity 集合，按完整 Entity 排序 |
| SphereCast | center、radius、direction、max distance、filter | 最近命中；输出 distance 和明确的初始重叠标记 |

- filter 包含 32-bit layer mask、include triggers（默认 false）、可选排除 Entity；mask=0 返回空。
- 非有限参数、零方向、负距离/半尺寸返回参数错误；合法但没命中与参数错误不能混为一谈。
- nearest hit 等距离时按 Entity 做 tie-break；normal 的定义写清为命中表面朝外，不能沿用事件法线方向。
- ray 起点在 shape 内、sphere 初始重叠的细节必须针对锁定 Jolt 版本写 fixture。
  首版 SphereCast 对初始重叠报告 distance=0 和标记，normal 不作为稳定分离方向保证；未提供时返回零并注明。
- owner-thread 查询在 Step 完成的世界上执行；本阶段不承诺异步并发查询。

### M4.3 — 过滤层和传感器

- pair 是否碰撞 = 双方 mask 互相接受且对称 layer matrix 允许，再应用 SDK motion/broadphase 筛选。
- matrix 更新同时写 [a,b] 与 [b,a]；更新后的 pair 在下一 fixed step 刷新，不无限保留旧 contact。
- 首版支持 Dynamic 对 Static/Dynamic/Kinematic 的 solid 接触和 trigger 检测。
  Static–Static、Static–Kinematic、Kinematic–Kinematic 若 SDK 默认不检测，明确列为不产生事件；不伪造回调补齐。
- sensor 产生事件但不产生接触冲量；无 Rigidbody 的静态 sensor 必须能被 Dynamic 触发。
- 同一套 filter helper 同时服务 pair 和查询的公共部分，但查询 mask 不默认等于模拟 pair mask。

### M4.4 — 事件归并与安全派发

- 最小事件保存 world epoch、完整双方 Entity、pair key、事件类型和需要的接触数值，不保存 component/raw body 指针。
- SDK listeners 使用 mutex 保护的小型队列即可；先保证正确，不预先实现 lock-free 队列。
- SDK may sleep：不能仅把每次 OnContactPersisted 直接翻译成 Stay。维护本 world 的有效 pair 集合，
  Add/Remove 更新集合，每个模拟步对有效且存活 pair 生成最多一次 Stay；Begin 当步不再额外 Stay。
- 多接触点/subshape 归并成 body pair，事件顺序按 pair key 稳定排序；normal 定义为 A→B，给 B 时取反。
- 删除/禁用：在安全边界对存活一方发一次 End，已删除一方不调用脚本；两个都无效则丢弃。
  整个 Scene 停止/销毁时直接取消全部事件，不在 teardown 执行用户脚本。
- 派发前后都检查 world epoch/Entity；回调要求的场景切换或实体删除排入既有安全队列，派发栈内不销毁 World。
- 检查队列容量/分配失败策略，错误显式上报；不能静默丢事件后继续声称计数一致。

### M4.5 — 脚本与 CCD

- 读取 ScriptPhysics2D.h/.cpp 及其实际注册调用者，按同一 feature guard 新增 ScriptPhysics3D；不猜测绑定入口。
- 脚本持有 EntityReference/现有安全实体引用，避免闭包长期持有 Scene 裸指针；脚本 unload 后不得派发。
- 只绑定本阶段列出的 API；关闭 Lua 的构建不能 include Lua/sol2 header 到公共 Physics 类型。
- CCD 从 M3 配置映射 SDK 模式；若模式不支持某运动类型则诊断，不当作成功启用。

### M4.6 — 固定数值用例

- 零重力、mass=2 kg：施加 impulse (2,0,0) 后 vx=1±1e-4 m/s；force (120,0,0) 持续一 1/60 s 步同样 Δvx=1。
- box 半尺寸 0.5、中心 (0,0,0)，ray 从 (-2,0,0) 沿 +X：distance=1.5±1e-4，normal=(-1,0,0)。
- Trigger：Dynamic 穿过静态 sensor，一次 Begin、零或多次 Stay、一次 End；sensor 不改变其无重力速度。
- CCD：半厚 0.05 m 墙、radius=0.1 m 球、速度 100 m/s、dt=1/60；初始位置保证无重叠。
  使用无反弹设置，断言球未越过墙远侧；记录 CCD off 对照，但不要求 off 必然失败。
- 建议 `Test/Physics3DGameplaySmoke.cpp` 分别输出 control/query/filter/events/ccd 结果；脚本单独 fixture。

## Failure Boundaries

- SDK 不提供稳定几何信息时收窄并注明公共契约，禁止编造法线/接触点。
- 删除回调、休眠 Stay、脚本关闭配置任一失败都不能算“主要接口可用”而进入 M5。

## Tests

- 已知距离/法线的 raycast、sphere cast 和 overlap；空结果、初始重叠、disabled、layer 和 trigger 过滤矩阵。
- 力/冲量响应按质量检查；重复 fixed step 命令无多发/漏发，kinematic/teleport 遵守 M2 契约。
- Begin/Stay/End 数量与顺序、实体删除/重用、回调内删除和切场景；连续事件不重复、不悬空。
- 薄墙高速球测试：固定速度/尺寸/步长，CCD 开启后不穿墙；记录关闭后的对照，不泛化成普遍保证。
- C++ smoke 必须通过；脚本启用 fixture 验证最小调用/事件，脚本禁用路径通过；Debug 构建通过。

## Acceptance Criteria

- [x] 查询、过滤、控制、事件和 CCD 各有独立数值/计数 oracle。
- [x] 无 worker 直接写 ECS/脚本；删除与场景生命周期无过期事件。
- [x] 公共接口与脚本契约可读，功能限制明确；没有 SDK 类型外泄。

## Handoff

M4 于 2026-11-06 Passed；证据、失败修正与验收边界见 [m4-validation.md](m4-validation.md)。
更新 progress 后停止；下一次用户明确继续时才进入 M5。
