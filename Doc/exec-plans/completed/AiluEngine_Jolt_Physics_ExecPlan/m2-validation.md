# M2 — Validation

## Gate

Passed（2026-11-06）。M2.1–M2.5 完成：隔离 Scene 测试通过后切换生产注册，完整 Debug 构建、最终场景/World 回归和真实
render-thread retirement 测试均通过。三项 Acceptance Criteria 已满足。本轮停在 M2；M3–M5 均未开始。

## Provenance

- Checkout `C:/Users/liusongchen_e/OneDrive/AiluEngine`，branch `master`，HEAD `91a3f1991758e55b95a0f2f3db2595d1f579d6f8`。
  这是未提交工作树；HEAD 不代表本轮完整源码。`verification.json` 保存本轮关键源码和测试二进制 SHA256，`source-snapshot/` 保存对应源码。
  M0/M1 的既有未提交实现全部保留。
- SDK 继承 M1：Jolt 5.6.0 / `e77f175595e64cb44218cc9d9d56fc365ad0e36a`，单精度/SSE2/静态 /MDd，零 SDK workers。
- 使用现有 `debug` configure / `build-debug`，build root `F:/AiluEngine/build/debug`；证据专属目录
  `F:/AiluEngine/TestArtifacts/jolt-physics-m2-20261106-001/`，未覆盖 M0/M1 证据。
- 工作期间观察到额外的 `Engine/Res/Shaders/hlsl/sky_atmosphere.hlsl` 和 `Editor/dock_layout.json` 改动；本轮未编辑或还原这些文件。
  shader 文件已有尾部空白问题。
  全局 diff 检查与本次任务文件检查分别记录，不把该改动算作物理实现。

## Execution record

| 编号 | 修改文件 / 已执行源码检查 | 结果 / 剩余项 |
| --- | --- | --- |
| M2.1 | Entity/Register 通知、Scene signature、CRigidBody/Collider 输入及旧 AddForce 调用者；新增 Physics3DSystem.h/.cpp，扩展 CRigidBody runtime 配置 | 完整 Entity 映射、Transform+Collider 候选、Rigidbody 可选、稳定组件 identity；显式 EnablePhysics3D 的 `cpu-5` 六组通过后，才切换生产 Scene 注册；最终 GPU fixture 验证默认注册 |
| M2.2 | Physics3DSystem 差异同步及 World 最小 MoveKinematic/AddForce 扩展 | 结构/启用/配置变化、命令失效、无效 Transform/2D 冲突、Dynamic 编辑、kinematic 目标、Static 支撑移动/删除唤醒均有数值断言；Passed |
| M2.3 | Scene.FixedUpdate、旧 PhysicsSystem 兼容命令入口 | previous → 结构同步 → FixedScripts/PrePhysics → deferred deletes → 再同步/目标/力 → Step → Dynamic 回写 → PostPhysics → TransformFixed；PrePhysics 本步增删/力及插值实测通过；FixedScripts 顺序经源码检查 |
| M2.4 | EngineRuntime/SceneMgr owner 注入、Scene Shutdown、mode restore、retired vectors、RenderPipeline 同步释放边界 | clone 不复制 world/handle；Simulate 完整 Entity 快照；CPU 各 100 次模式循环及 GPU 20 次真实退休通过 |
| M2.5 | Physics3DSceneSmoke.cpp / Physics3DRetirementSmoke.cpp / Test CMake | 完整 Debug、最终 CPU 六组、World 八组、GPU runtime/temporary 各 10 次及 18 项证据核对全部通过；无剩余 M2 gate 问题 |

## Decisions and actual timing

- D020：真实 PrePhysics fixture 暴露现有 `AllocateSystemTypeId` 的 inline 函数局部计数器在 EXE/DLL 各有一份，
  模块自定义 System 可能覆盖 TransformSystem 槽位。只将已有分配器移入 Entity.cpp 的 Engine 导出入口，不引入新 owner，
  不改组件 identity 或 Entity generation；保留实际异常栈用于回归。
- D021：GPU 预检发现本机不支持 ID3D12InfoQueue1 回调接口。复用现有 D3DDebugMessageCapture 的 queue preservation 和
  callback/poll 自动选择；必须成功 Finish、验证队列未被清空或丢弃消息，才能给出 D3D error=0 的结论，不跳过诊断。

- D014：`TimeMgr::Tick` 与 Application accumulator 均未缩放 delta。Application 保持 60 Hz、每帧最多 4 步、超限 fmod 丢时，
  3D System 唯一 Step 入口使用 `fixed_dt * TimeMgr::s_time_scale`，零缩放不 Step；不修改 2D 的时间语义。
- D015：已有 Editor Pause 按钮未接线；M2 增加 SceneMgr 的 3D pause/single-step 运行时 API，不修改 UI。
  暂停仍同步结构/静态编辑但不消费本步力或推进 kinematic；单步额度一次消费，忽略 time scale 按原始 fixed_dt 推进一步。
- D016：`Scene.RemoveObject` 原来只在 LateUpdate 删除。本阶段在 FixedScripts/PrePhysics 后安全边界应用排队删除，
  本步新增 body 接受排队力，删除目标在本次 Step 前消失；不在 ECS 遍历中增删组件。
- D017：Simulate 初始 local Transform 按完整 Entity 保存，并记录起始 Scene；退出只恢复同 generation 的存活实体，
  新实体保留编辑状态、已删实体不复活，清 3D world/命令/速度并重置插值。Scene 切换先结束旧模式。
- D018：Stop 的 runtime Scene 可能仍被 render worker 借用，先停止推进并清命令/速度，再随 retired Scene 于真实 render join 后释放 World。
  退休容器改为 vector，连续退休不会覆盖尚被借用的 Scene；serialized render 也在下一帧安全边界释放 temporary retirement。
- D019：M2 仅增加现有 CRigidBody 的运行配置，保持 StaticTypeName。持久化仍只保存旧字段，M3 负责版本化。
  CCollider trigger 仍沿旧 3D 的 solid 行为；M2 不猜测旧 `_is_trigger=true` 的迁移语义，也不自动重存资产。
  旧 capsule `_param.y` 按现有 AsCapsule 的两球心间距解释，新 World cylinder_half_height=y/2；box `_param` 为 half extents。

## Acceptance / limits

### Actual delta → Step chain

```text
TimeMgr::Tick raw delta
  → Application accumulator (unscaled, fixed_dt=1/60 s, at most 4 steps/frame, excess fmod truncation)
  → SceneMgr::FixedUpdate(fixed_dt), mode/pause/single-step forwarded
  → Scene::FixedUpdate: resolve Transform edits + previous snapshot
      → Synchronize existing bodies
      → FixedScripts → PrePhysics → FlushDestroy/DeletePendingEntities
      → Physics3DSystem: second Synchronize → kinematic targets/force → synchronous Step → readback
      → PostPhysics → TransformSystem::UpdateFixed
  → render alpha interpolates render-only state
```

通常 `Step dt = fixed_dt * time_scale`，零不 Step；暂停不消费 force，单步仅消费一个额度，按 raw fixed_dt 推进。
非法或过小的 scaled dt 在推进和消费力前诊断，修复后恢复。普通移动保留 previous/current；外部 teleport 重置历史。

### Commands and exit codes

以下均从本 checkout 执行。最终测试在完整 Debug 构建后重新链接，使用同一份实际 Engine DLL。
CPU/World 运行前将 cwd 切换到对应 F 盘证据目录，避免 LogMgr 写入 checkout。

```powershell
cmake --preset debug
cmake --build --preset build-debug --target Physics3DSceneSmoke Physics3DRetirementSmoke Physics3DWorldSmoke
# 隔离 CPU 六组通过后才切换默认生产注册
cmake --build --preset build-debug
cmake --build --preset build-debug --target Physics3DSceneSmoke Physics3DRetirementSmoke Physics3DWorldSmoke

# cwd = F:/AiluEngine/TestArtifacts/jolt-physics-m2-20261106-001/cpu-final
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/Physics3DSceneSmoke.exe all
# cwd = 本轮证据根目录
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/Physics3DWorldSmoke.exe
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/Physics3DRetirementSmoke.exe F:/AiluEngine/TestArtifacts/jolt-physics-m2-20261106-001/gpu-final 10
python F:/AiluEngine/TestArtifacts/jolt-physics-m2-20261106-001/verify-m2.py
```

configure、修复后的增量构建、隔离 `cpu-5`、完整 build-debug、最终 smoke target 构建、最终三种测试、最终证据核对均 exit 0。
GPU fixture 要求新的输出目录；复现时更换任务目录，不能覆盖现有 `gpu-final`。
最终日志为 `configure-debug.log`、`build-debug.log`、`build-final-smokes.log`、`cpu-final/scene-smoke.log`、
`world-regression-final.log`、`gpu-final-console.log`、`gpu-final/summary.txt` 和 `verification-final.log`。

### Expected / actual / evidence

下表证据路径均相对于本轮 F 盘证据根目录。

| 用例 | Expected | Actual / status | Evidence |
| --- | --- | --- | --- |
| 地面落体、运动学平台 | 600 步落地误差 <0.03 m；平台确实带动 Dynamic | 落点 y=0.479999721 m；rider y=2.48758268 m；Passed | `cpu-final/scene-smoke.log` lifecycle，测试源码断言 |
| 差异同步 | 无 Rigidbody 为 Static；禁用、移除组件/实体、shape/material 重建正确；motion 切换清 transient | 同运动类型保速、motion 切换清速度/命令、Static 支撑移动/删除唤醒等断言全部通过 | 同上 lifecycle |
| Entity 重用 | 相同 index、不同 generation 不继承旧 body/命令 | index=2，generation 1→2；Passed | 同上 entity-reuse |
| 外层调度一致性 | 30/60/144 Hz 均 120 步，位置差 <1e-3 m | 三者 x=5.24934769 m，差 0；截断用例只走 4 步、余量 <1/60 s；Passed | 同上 fixed-step |
| 时间与暂停 | scale 0 不 Step；0.5/1/2 仅缩放一次；暂停和单步额度正确 | scale 0: x=0/steps=0；其余各 60 步，x=2.96218276/5.84997034/11.4095201 m；暂停/零缩放单步和力延迟断言通过 | 同上 fixed-step |
| 控制权/脚本边界 | Dynamic 回写、teleport 历史重置；本步 PrePhysics 新增/删除/力有效且只消费一次 | 真实自定义 PrePhysics System、普通移动/插值不反馈、legacy/API force/实际 COM torque、缺组件 teleport 拒绝均通过 | 同上 fixed-step；`cpu-debug-2/cdb.log` 保留修复前碰撞栈 |
| 边界输入 | 非有限/超限配置拒绝；SDK 自己的合法回写不被误拒绝 | 初始/外部 velocity 各拒绝 4 组；非单位 quaternion 拒绝；SDK angular 47.1238899 rad/s、kinematic 1199.99988 m/s 回写/重建通过；极小 dt 拒绝后可恢复 | 同上 fixed-step/invalid-transform |
| 模式与恢复 | Play/Stop、Simulate/Exit 各 100 次；增删实体按完整 Entity 恢复，Scene switch/双场景独立 | 各 100 次，stop 后 bodies=0；旧实体不复活、新实体不误恢复、外部 Scene ref Shutdown 清理均通过 | 同上 mode-restore |
| 不支持配置 | scale/parent/root/2D 冲突诊断，不增 body、不影响合法实体 | 去重诊断 5 条、非 identity root 单独验证；修复后恢复创建；Passed | 同上 invalid-transform |
| 2D 最小回归 | Box2D 落体并正确回写/删除 | 60 步 y=5.07957888 m，Transform 一致；Passed | 同上 physics2d |
| World 生产回归 | 原八组及双世界 100 次全部保持通过 | 8/8；100 次各 600 步，SDK allocations/errors=0；Passed | `world-regression-final.log` |
| 真实 render retirement | worker 借用 Scene 时 World 仍活着且停止推进；join 后释放 | 生产 Scene 的 runtime clone 10 次；temporary 10 次（首次生产 Scene，后续 CPU-only 替代）；每次 worlds 1→retained 1→join 后 0、body=1、步骤计数不变，retire < callback read < Render return | `gpu-final/retirement.csv`，20 行全部核对 |
| DX12/SDK 诊断 | 捕获诊断完整结束，无 ERROR/CORRUPTION，SDK 清理完整 | `info_queue_poll`，preservation/Finish 成功；D3D12 errors=0、Jolt errors=0、worlds=0、shutdown 后 Jolt-hook allocations=0；Passed | `gpu-final/summary.txt`、`gpu-final-console.log`、测试源码 Finish 断言 |
| 构建/来源/隔离 | 完整 Debug 通过、最终 DLL 同源、SDK 未修改、无资产重写/生产故障注入 | build-debug exit 0；18/18 核对通过；test/editor 部署 DLL 与 Engine DLL SHA256 相同 | `build-debug.log`、`verification.json`、`verification-final.log` |

实际 Engine DLL：`F:/AiluEngine/artifacts/out/engine/lib/x64/Debug/Engine_d.dll`，SHA256
`4D6FBF459684C55B98B08F05D329F17621AB5C9DFA9DD325E1B3A1AE29A831C9`。
单项 source/binary SHA、尺寸、最终退出码汇总见 `verification.json`；任务 diff/空白/链接检查见 `final-review.json`。

### Failures resolved before gate

- 首次 AiluHeadTool 把单行嵌套 namespace forward declaration 误判为后续 Scene namespace：改源 header 为多行 block 后正常生成；
  不手工修改生成文件。最终 generated 变更仅为源行号对应的 macro 更新。
- 增量 Engine 链接 LNK1201：旧 PDB 约 2.17 GB；保留到本轮证据根 `Engine_d-before-link-recovery.pdb` 后重新链接成功，
  无全局编译 flag 变更。记录见 `build-smokes-2.log`、`pdb-recovery.json`。
- CPU fixture 补齐既有 ResourceMgr facade（不加载资源），并修复 D020 的真实跨模块 System ID 碰撞；
  原异常栈和失败日志保留，未用测试绕过 PrePhysics。插值断言补齐创建帧的真实 render-history 完成边界。
- 微小 scaled dt 的全局诊断曾被 dead-entity 清理误删；修正全局诊断键保护及成功 Step 后清理，最终恢复用例通过。
- GPU fixture 原先要求 Queue1，不适用本机；按 D021 接入既有可靠 polling fallback，仍要求完整保存/Finish 和零错误。
- 首轮证据脚本将每个双世界循环的 CYCLE 和 ZERO 两种记录相加而误判数量；改成分别断言两者各 100 条，最终 18 项全通过。

### Limits and handoff

- 只接受零 SDK workers；初期单位缩放、根层级及有限输入限制仍适用。没有性能收益或跨平台确定性结论。
- motion/material/gravity/sleep 为当前运行配置；持久化/旧资产/Prefab 迁移尚未实现，旧组件 identity 和 serializer 保留，
  本轮不重存资产。trigger 保持旧 solid 行为，不能当作事件/传感器验收。M3/M4 各自处理相应契约。
- pause/single-step 仅 runtime API；未接 Editor 按钮。FixedScripts 的调用顺序已核对，动态行为通过真实 PrePhysics System 验证；
  未实际运行 Lua FixedScripts 或完整 Editor/Player 交互。Player 未在 M2 单独重编译。
- GPU fixture 使用真实 DX12 worker、Scene 和生产 Render wait/release，清空 camera 避免绘制；这是生命周期验收，
  不包含图像、视觉、完整场景绘制或支持 DXR 的验收。本机 GTX 1050 / DXR Tier 0。
- 零 allocation 仅指 Jolt-hook 活跃块，不能解读为全 Engine/CRT 无泄漏；未处理测试关闭时现有通用 allocator/reflection 诊断。
- CPU 六组、Debug 构建、World 回归、GPU retirement 和源码核对是分别保存的验证层级。M2 gate 不依赖目测或图像 transport。
  已同步 physics3d/scene-ecs/runtime-lifecycle/threading 长期文档；下一轮先读取 README、progress 和 M3 文件，本轮停止。
