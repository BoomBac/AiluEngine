# M4 — Gameplay API Validation

## Gate / Scope

**Passed — 2026-11-06**。仅验收 M4.1–M4.6 的关键正确性；本轮停止，不开始 M5。
交付显式 Scene facade、控制命令、三种查询、层/mask、sensor/contact 事件、Lua 最小接口及 Dynamic solid CCD。
长期接口与限制见 [physics3d.md](../../../architecture/physics3d.md)。

## Environment and Provenance

- Checkout：`C:/Users/BoomBac/OneDrive/AiluEngine`；HEAD `91a3f1991758e55b95a0f2f3db2595d1f579d6f8`。
  进入时已有 M0–M3 及其他任务 dirty changes，HEAD 不代表完整工作树；未 reset、未修改 SDK、布局或 shader。
- Windows x64，Debug，Visual Studio 18 2026 / MSBuild 18.12.2；生产 runtime 仍只允许零 SDK worker。
- Jolt 官方 v5.6.0，`e77f175595e64cb44218cc9d9d56fc365ad0e36a`；本轮核对 HEAD 和 clean status，无隐式下载。
- 证据根：`F:/AiluEngine/TestArtifacts/jolt-physics-m4-20261106-001/`。
  `head.txt`、`initial-status.txt` 保存入口状态；`source-manifest.csv` 保存最终任务相关源码 SHA256；
  `binary-manifest.csv` 保存 Engine/fixtures SHA256；`sealed-results.json` 逐例记录真实命令参数、退出码和日志位置。
- 最终 Engine_d.dll SHA256：`C63D0D9F3FA1BA8EF7BFC25643B62A66DB46A6C5BC4AF904FC7C282F5E5CB1A6`；
  Engine 输出和 smoke 目录部署副本一致。
- Gameplay EXE：`C2EE3CEFF906F6F545084149EFB7654CB443290F4C43BCF56025A85A949D67FF`；
  Script EXE：`842D064C730AC99252D0A87593921760EA04E973761B3903368469B5F0999A4E`。

## Implementation / Internal Steps

| 子步骤 | 改动与源码核对 | 结果 |
| --- | --- | --- |
| M4.1 | 新增 Physics3D 显式 Scene facade；完整 Entity 校验；一次性力/冲量、速度、唤醒、target/teleport；保留固定步唯一调度 | Passed |
| M4.2 | nearest Raycast/SphereCast、唯一排序 OverlapBox；参数错误与 miss 分离；trigger、自排除、32-bit query mask | Passed |
| M4.3 | 双方 mask + 对称 32 层矩阵；缓存失效/唤醒在下步刷新；只允许至少一方 Dynamic 的模拟 pair | Passed |
| M4.4 | SDK 值记录队列、subshape/body pair 归并、休眠 Stay、存活方 End；延迟 SceneMgr 切换；容量失败锁存与重建 | Passed |
| M4.5 | 同 feature guard/现有注册表接 Lua；弱生命周期 token 兼容 raw Play copy；实例订阅卸载；LinearCast CCD | Passed |
| M4.6 | 独立数值/计数 oracle、Lua fixture、OFF 源码编译、直接回归、完整 Debug、来源与 diff 检查 | Passed |

主要生产文件：`Physics/3D/Physics3D*`、`Framework/Script/ScriptPhysics3D.*`、`ScriptSystem.*`、
`Scene/Scene.*`、`SceneLifetimeReference.h`。只通过正常 codegen 更新 Scene 生成行号；未手改生成文件。
测试新增 `Physics3DGameplaySmoke.cpp`、`Physics3DScriptSmoke.cpp`、`Physics3DNoLuaCompile.cpp` 及对应 CMake targets。

## Commands

从 checkout 执行；所有运行 working directory 由 runner 指向证据根的独立子目录。

```powershell
cmake --build --preset build-debug --target Physics3DGameplaySmoke Physics3DScriptSmoke Physics3DNoLuaCompile Physics3DWorldSmoke Physics3DSceneSmoke Physics3DSerializationSmoke Physics3DFaultSmoke
cmake --build --preset build-debug --target Physics3DScriptSmoke Physics3DNoLuaCompile
cmake --build --preset build-debug
& F:/AiluEngine/TestArtifacts/jolt-physics-m4-20261106-001/run-sealed.ps1
```

首条最终完整 smoke target 构建见 `build-smokes-05.log`，exit 0；后续 raw-copy fixture/guard 收尾后的目标构建见
`build-sealed-verified.log`，exit 0；完整 Debug 见 `build-debug-verified.log`，exit 0。
封存运行见 `sealed-runner.log`、`sealed-results.json` 和 `*-sealed/run.log`；六个进程全部 exit 0。
`Physics3DGameplaySmoke` 也支持独立分组 `control/query/filter/events/ccd/scene-control/scene-events/scene-switch`。

## Numeric and Lifecycle Oracles

默认 `dt=1/60 s`。World 精确力学 fixture 显式零阻尼，质量 2 kg；生产/ECS 阻尼仍为 0.05/s。

| 用例 | Expected | Actual / Status | Evidence |
| --- | --- | --- | --- |
| control | impulse 2 N·s → vx=1±1e-4；force 120 N 一步同样 Δvx=1；不重放 | vx=1；cube torque 12 N·m → ωy=0.599999964（理论 0.6）；PASS | gameplay-final-sealed |
| query | box center=0/half=0.5；ray -2→+X 距离 1.5±1e-4，normal=-X | ray=1.5；radius .25 sphere cast=1.25；inside/initial overlap=0/zero normal；PASS | 同上 |
| query boundaries | mask=0、合法 miss、非法参数分离；唯一全 Entity 排序/等距 tie/self exclude | 高 generation 身份、trigger inclusion、无效方向/尺寸等均通过；PASS | 同上 |
| filter | 双向 mask 和对称矩阵；关闭旧 pair 下一步 End，开启下一步 Begin | 两次 matrix refresh、两侧单独 mask 拒绝；query mask 独立；PASS | 同上 |
| trigger | Dynamic 穿过 Static sensor，1 Begin/1 End，无接触冲量 | Begin=1、Stay=21、End=1；与无 sensor 世界速度最大误差=0；PASS | 同上 |
| sleep / deletion | 休眠仍每步 Stay；删除只向存活方一次 End | Stay=566，尾 120 步全部 Stay；delete End=1；无唤醒 teleport 清旧 pair；PASS | 同上 |
| capacity | 队列不能静默丢事件；失败后不推进，cancel 不能假恢复 | 低容量第 7 步 kCapacity；后续 kInvalidState/位姿不变；重建单 Begin；PASS | 同上 |
| CCD | 墙半厚 .05，球 radius .1、x=-1、100 m/s，一步不越过墙远侧 | off x=.665277839；on x=-.130000055；PASS，仅此固定组合 | 同上 |
| scene-control | PrePhysics 当步；PostPhysics 下一步；编辑态拒绝控制；世界作用点惯量 | vx=.999166667（保留阻尼）；下一步 impulse vx=1.99750078；力矩/读写/kinematic/teleport 通过；PASS | 同上 |
| scene-events | 禁用/删除 End、回调删除、generation 重用、双向法线；不递归 | disabled End=1、callback-delete End=1、recursive steps=0；253 次 FIFO 分配后 generation 1→2；PASS | 同上 |
| failure latch | 派发 bad_alloc 停止，模式更新不可重启，Clear 恢复且旧订阅失效 | callbacks=1、poisoned steps=0、restart=0、rebuild=1、stale subscription=0；PASS | 同上 |
| scene-switch | callback 栈中保留原 World，固定步返回后切换，无过期事件 | Begin=1、retained=1、switched=1、stale callbacks=0；PASS | 同上 |
| Lua | 实际 Lua 查询/控制/订阅；卸载后不调用，过期 Scene 控制拒绝 | Begin=1、Stay=129、End=1；卸载计数不增；过期调用 pcall=false；PASS | script-final-sealed |
| raw Play identity | raw Scene 和实际 Scene copy 均能引用，copy shutdown 不影响 source | source/copy 身份独立；Shutdown 不可复活；PASS | script-final-sealed |
| Lua OFF | 无 Lua/sol2 路径编译生产关闭分支及公共 C++ consumer | 4 份生产 .cpp + probe 编译通过；PASS（仅编译） | build-sealed-verified.log |
| World/Fault regression | 原 8/10 组、双世界 100 次、回滚/并发/容量不退化 | 两个进程 exit 0；Jolt allocations/errors=0；PASS | world-/fault-regression-sealed |
| Scene regression | 固定步/时间缩放/生命周期/2D 不退化 | 6 组，Play/Stop、Simulate/Exit 各 100 次；exit 0；PASS | scene-regression-sealed |
| Serialization regression | 旧配置/新配置、Prefab/clone、非法文档不退化 | 6 组，12 类配置+5 类坏标量，exit 0；PASS | serialization-regression-sealed |
| Debug build | Engine/Editor 及默认 target 编译链接通过 | exit 0；PASS | build-debug-verified.log |

Gameplay 最终 worlds=0、Jolt-hook allocations=0、SDK errors=0；其他物理回归保持其原始清理 oracle。

## Decisions, Failures and Corrections

- D027：保留默认 0.05 阻尼；只让精确 F=ma fixture 置零，不放宽计划的 1e-4 阈值。
- D028：事件维护有效 pair，不能直接把 Persisted 当 Stay；睡眠保留最后几何，显式 pose revision 防无唤醒 teleport 幽灵 Stay。
  World 事件溢出需要重建；System 容量/SDK/派发分配失败锁存，避免 SceneMgr 每步 SetSimulating 自动重启。
- D029：复用 RemoveObject 延迟删除；SceneMgr fixed 栈内切场景/模式请求延迟执行。派发查询使用刚完成 Step 快照，
  callback 内 pending 删除/配置编辑在下一固定步同步，避免查询重建 World 或最近命中被简单丢弃后漏掉更远实体。
- D030：Play 的 Scene 是 raw-owned copy，SharedFromThis 不能作为唯一引用方案；新增 Scene-owned 弱生命周期 token。
  token 不延长 Scene 寿命，不参与 serialization/clone 身份；Clear 释放 callback 捕获，脚本 unload 使用现有 instance subscription 清理。
- D031：无 Lua 路径使用独立 OBJECT target，不能混合启用/关闭 Lua 的 ScriptSystem ABI 做伪运行测试。
  实际 OFF 编译暴露旧 ScriptSystem 无条件 sol2 include、sol 类型 helper 和 instance-only 定义，补同一 feature guard。
- `gameplay-01-scene-events/run.log`：首次测试错误假设 16 次分配就复用槽位。源码是 FIFO/初始池 256；
  修 fixture 保留 transform-only fillers 后在第 253 次复用，未修改 Entity allocator。
- `build-smokes-02.log`：反射 parser 将 Scene.h 内单行非反射 struct 误当 namespace；类型移入独立非反射头，
  正常 codegen 后 Scene 的 namespace 恢复；不修改 generator。
- `build-smokes-03.log`：OFF 旧 guard 缺失及独立 target 缺 profiler 宏；`build-no-lua-04.log`：缺 `/bigobj`。
  分别修正生产 guard/目标编译约定，最终 OFF target 通过。所有失败日志保留，没有用最终 PASS 覆盖。

## Limits / Acceptance Boundary

- 本阶段只有源码、编译、CPU 数值、脚本和生命周期验收；没有启动完整 Editor/Player，没有 GPU/capture/图像或视觉验收。
- OFF 是实际生产源码/公共头编译通过；未另外构建、链接或运行整套 Lua-disabled Engine，不能据此声称完整 OFF 产品通过。
- CCD 只接受 Dynamic solid；Static/Kinematic/sensor continuous 请求明确拒绝。固定薄墙用例不代表任意高速组合保证。
- 查询和脚本引用仅 owner thread；零 SDK worker 限制、基础形状/无实际父变换/单位缩放限制仍保留。
- 接触点是 SDK manifold sample；initial-overlap normal=0 不保证分离方向。事件队列有容量，World caller 须定期 DrainEvents。
- 原生 Lua 编辑体验、Editor/Player 综合验收和最终收尾属于 M5，未开始。本轮不产生性能或跨平台确定性结论。

## Outcome

M4 三项 Acceptance Criteria 已满足；`progress.md` 记录当前 Passed 和唯一下一步。下一次用户明确继续后才执行 M5。
