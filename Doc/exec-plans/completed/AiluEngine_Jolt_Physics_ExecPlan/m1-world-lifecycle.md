# M1 — Runtime Ownership and Physics3DWorld

## Purpose / Entry Gate

M0 Passed；仅额外读取 M0 验收报告的依赖契约。提供不依赖 ECS 的引擎物理 World。

## Scope / Relevant Files

`Engine/{Inc,Src}/Physics/3D/`（拟新增）、EngineRuntime.h/.cpp；相关 runtime-lifecycle/threading/math 架构。
不接管现有 Scene 物理更新，不扩展资产格式。

## Implementation

1. 实现最小 runtime owner 与 World/Types；World 禁止复制，PImpl 隐藏 SDK 类型；句柄含有效性校验，不暴露原始指针。
2. Runtime 在 SceneMgr 前初始化，在所有 scene/world 与物理任务释放后注销；覆盖正常、部分初始化失败、重复关闭。
   独立测试显式创建同一 owner，不能通过 Application singleton 才能测试物理。
3. World 支持创建/销毁 body、基础形状、运动类型、质量/材质/重力和固定步 Step；一个 Collider 对应一个 Body。
   无效尺寸/质量、非有限参数和容量耗尽必须失败且不留下半注册对象。
4. 明确 origin 与质心转换、局部 center、box 全尺寸/半尺寸、capsule 圆柱高度/总高度及轴向；封装统一转换函数。
5. 建立向量、旋转转换和轴向测试，不使用 reinterpret_cast。固定 scratch/job 资源容量有显式诊断。
6. Step 完成前 join 所有 SDK 工作；World 释放后无回调。并存世界独立，SDK 全局设施只初始化一次。

## Execution Checklist

### M1.1 — 建立职责明确的文件

建议新增下列文件；命名可按源码现状微调，但不能合并成依赖 Application 的大类。

| 文件（位于 Engine/Inc 或 Src 的 Physics/3D 下） | 内容 |
| --- | --- |
| Physics3DTypes.h | motion/shape enum、BodyDesc、BodyHandle、Pose；只有引擎数据类型 |
| Physics3DRuntime.h/.cpp | Initialize/BeginShutdown/Drain/Shutdown，SDK 注册和共享设施 |
| Physics3DWorld.h/.cpp | PImpl、body 生命周期、Step、位姿和速度读写 |
| 私有转换 helper（可留在 cpp） | 向量、四元数、形状和质心转换；不新建通用数学框架 |

- BodyHandle 必须同时拒绝已删除 body 和其他 World 的 handle；可使用 world token + slot/generation。
- M1 不认识 Entity。Entity 映射留在 M2 的 System 层；World 仅接受不透明用户标识供以后回调使用。
- BodyDesc 包含 origin pose、shape/center、motion、mass、friction、restitution、gravity scale、sleep 配置。
  新 API 的 box 尺寸直接命名为 half extents；capsule 明确 radius + 圆柱半高 + axis，避免含糊的 size/height。

### M1.2 — 实现 runtime owner

- 在 EngineRuntime 增加显式拥有的 runtime 成员；创建位置早于 SceneMgr，支持 CPU-only 测试初始化。
- world 创建需要有效 runtime 引用；不允许 World 私自创建或销毁 SDK factory/types。
- BeginShutdown 阻止新 world/任务；Drain 等待已提交工作；Shutdown 要求全部 world 已释放后再注销 SDK。
- EngineRuntime 的 scenes ShutdownScenes/reset 之后才释放物理 runtime；Scene 的退休释放机制保持原样。
- 若 SDK 是进程全局注册，第二个同时初始化的 owner 明确失败；不通过隐藏引用计数偷偷共享 owner。
- shared scratch/job 设施只允许 world 顺序 Step；本阶段拒绝同一 runtime 并发 Step，避免共享 scratch 竞争。
  以后若需要并发世界，另行设计 scratch 所有权，不在本阶段扩展。

### M1.3 — World 基础接口与失败规则

| 概念接口 | 必须满足的语义 |
| --- | --- |
| CreateBody(desc) | 验证所有参数后创建；失败返回显式错误，不发布 handle |
| DestroyBody(handle) | remove + destroy；重复调用安全返回失败/无效状态 |
| Step(dt) | dt 必须有限且 >0；同步返回；不访问 Application/Scene/Renderer |
| ReadPose/ReadVelocity | 返回引擎 origin pose，不能误返回 center-of-mass pose |
| SetPose/SetVelocity | 校验 handle；设置唤醒策略；无效对象不影响其他 body |
| Shutdown | 先销毁 bodies/shapes/listener，再 world；重复调用安全 |

- 测试中可读 body 数量用于对账，不暴露 SDK 对象以便测试绕过生产接口。
- shape/motion 修改先在本阶段通过销毁重建完成，不提前实现复杂形状缓存。
- 阻止 Static 被质量驱动积分；Dynamic mass >0；Kinematic 不受重力自由落体。
- shape error、body 容量耗尽、非法参数统一返回可定位信息；不要只 assert 后继续执行。

### M1.4 — 数学转换与形状坐标

- 核对 Quaternion 成员顺序和 AngleAxis 单位；转换用命名字段，不复制内存。
- 以 origin pose + rotated local center 构造碰撞形状；由 SDK 的 shape/COM 接口负责惯性，不能沿用旧标量 inertia 求解。
- 旋转往返用旋转后基向量比较，避免把 q 与 -q 误判成不同旋转。
- capsule 默认轴与 SDK 默认轴不同时，仅在 shape 局部施加旋转，不能改变实体自身的 rotation。
- 非单位 quaternion 先按明确规则归一化；零长度/非有限 quaternion 拒绝。

### M1.5 — 无渲染生产封装测试

- 建议 `Test/Physics3DWorldSmoke.cpp`，实际调用生产 World/Runtime，不写另一份假求解器。
- 两世界各放一个物体；A 正常重力、B 零重力，运行相同步数；销毁 A，再让 B 继续运行。
- 过期 handle 测试需先删除再创建新 body，并用旧 handle 写入；跨 world 也用相同 slot 的 handle 测试。
- shape case 至少包括 offset center 和三轴 capsule；对照理论几何最低点，而非只比较 SDK 返回值自身。
- 正常及故障路径都销毁 world 后调用 runtime Shutdown；证据列出每层对象数归零结果。

## Failure Boundaries

- SDK 全局设施的真实约束与计划不符：记录具体源码依据，调整 owner 契约后再实现，不能扩展全局 singleton。
- 无法证明部分初始化或跨 world handle 安全：停在本阶段，不能把风险留给 M2 修补。

## Tests

- 经引擎 World 重复 M0 落地 oracle；球/胶囊静止高度按几何尺寸检查，容差 0.03 m。
- 非零 collider center、三个 capsule 轴、绕三轴 90° 旋转、位置/旋转往返；方向误差 <1e-5，位置误差 <1e-5 m。
- 两个 World 的重力/物体互不影响；销毁 A 后 B 可继续 Step；创建/释放 100 次。
- 无效参数和过期 body handle 不崩溃，不改变其他对象；失败初始化可安全 Shutdown。
- Debug 构建通过。

## Acceptance Criteria

- [x] ownership、销毁及错误路径有直接测试证据；公共 headers 无 Jolt 类型泄漏。
- [x] 三种形状/运动类型与转换正确，双世界隔离通过。
- [x] 生产旧场景路径尚未改变；同步更新已落地的 runtime 架构事实。

2026-11-06：Passed。生产封装 8 组/故障模式 10 组、100 次双世界生命周期及完整 build-debug 通过。
生产任务设施当前仅零 worker（锁定 SDK 线程启动异常安全限制）；scratch 超限在同步完成后返回容量诊断。
详细用例、数值、来源、容量限制与命令见 [m1-validation.md](m1-validation.md)。本次不进入 M2。

## Handoff

记录 `m1-validation.md` 与 F 盘证据、接口限制及资源容量；更新 progress 后进入 M2。
