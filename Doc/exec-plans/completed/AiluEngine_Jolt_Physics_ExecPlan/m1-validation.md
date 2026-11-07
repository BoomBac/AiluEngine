# M1 — Validation

## Gate

Passed（2026-11-06）；M1.1–M1.5 完成，三个 Acceptance Criteria 全部满足。本轮停止在 M1，M2 未开始。

## Provenance

- Checkout `C:/Users/liusongchen_e/OneDrive/AiluEngine`，branch `master`，HEAD `91a3f1991758e55b95a0f2f3db2595d1f579d6f8`。
- 入场已有 M0 未提交修改：m0-dependency/progress、Engine/Test CMake、M0 report、SDK 接入/许可证/SDK smoke；均保留。
  HEAD 不代表完整实现快照。M1 修改将在证据中单独列出文件/哈希。
- SDK 保持官方 v5.6.0 / `e77f175595e64cb44218cc9d9d56fc365ad0e36a`，位置与配置继承 M0。
- Cache `CMAKE_HOME_DIRECTORY` 指向当前 checkout；Debug build `F:/AiluEngine/build/debug`，产物 `F:/AiluEngine/artifacts`。
- Windows x64，CMake 4.2.0，Visual Studio 18 2026，MSVC toolset `14.50.35717`，Debug /MDd；SDK 构建配置保持 M0 的 C++20/单精度/SSE2。
- 证据目录 `F:/AiluEngine/TestArtifacts/jolt-physics-m1-20261106-001/`；不覆盖 M0 证据。

## Execution record

| 编号 | 修改文件 / 已运行检查 | 当前结果 / 剩余项 |
| --- | --- | --- |
| M1.1 | 新增 Physics3DTypes/Runtime/World 公共 headers；核对现有 2D 和 math 类型 | 公共接口无 Jolt/Entity/Application 类型；不可复制、world+slot+generation、origin/center/axis 定义完成；运行待 M1.5 |
| M1.2 | Runtime.cpp/private helper、EngineRuntime.h/.cpp；核对 SDK RegisterTypes/Memory/JobSystemThreadPool 与 Scene shutdown 顺序 | 显式 owner、初始化回滚、重复关闭/拒绝存活 world、共享同步边界完成；worker 调整见 D010；运行待 M1.5 |
| M1.3 | World.cpp；核对 BodyInterface 和 shape settings 的失败规则 | 基础形状/motion、质量/材料/重力、创建删除、位姿/速度及容量错误实现完成；不改 Scene 路径；运行待 M1.5 |
| M1.4 | 私有转换和 shape wrapper；核对 Quaternion/Body origin/COM/RotatedTranslatedShape/CapsuleShape | 逐字段转换、double 归一化、local center/capsule 轴完成；源码检查通过，数值 oracle 待 M1.5 |
| M1.5 | Physics3DWorldSmoke.cpp、Test/CMakeLists.txt；正常 Engine DLL 路径及 standalone fault 路径；完整 Debug、来源校验与 diff 审查 | 正常 8 组、故障 10 组通过，所有 world/body/Jolt-hook 分配计数清零；完整 build-debug exit 0；12 项证据/来源检查通过 |

M1.1–M1.4 的运行待验事项均由 M1.5 的生产接口测试覆盖，结果见下表，无未完成子步骤。

## Decisions / discovered SDK constraints

- D010：锁定 SDK `JobSystemThreadPool::StartThreads` 使用带参构造时，中途 std::thread 启动异常可能使 joinable thread 析构 terminate；
  改成默认构造+Init 后，首线程创建失败仍有 `mHeads` 未释放边界（StopThreads 对空线程数组直接 return）。
  M1 因此只开放 SDK 支持的零 worker 模式，明确拒绝非零配置；先默认构造 jobs 再 Init(...,0)。不修改第三方源码、不另建任务适配器。
  M0 两 worker SDK smoke 仍有效，但不能代表线程启动失败路径安全。开放内部并行留待单独修复/验证。
- D011：SDK 固定 scratch 直接 abort，Update 也不支持从 worker 分配异常中安全展开。采用固定初始 buffer + 带统计 malloc fallback，
  同步完成后返回 kCapacity；SDK contact/pair overflow 同样返回 flags。两者均可能已经推进世界，不能自动按相同 dt 重试。
- D012：正常显式 Shutdown 必须等 world 全部释放。析构误序时 world 仅保留原 owner 的内部状态以防 SDK 先注销，
  禁止新提交，最后 world 释放后清理；第二个 owner 仍被拒绝。不把此兜底当作推荐 ownership 模式。
- D013：失败/并发测试仅 standalone target 开启 AILU_PHYSICS3D_TEST_FAULTS；同一生产 cpp 的三个初始化 checkpoint 与 Step gate，
  公共 API 不增加故障控制，生产 Engine 不包含这些检查点。

## Acceptance / commands / limitations

日志及汇总位于本报告 Provenance 的 F 盘目录。

| 用例 | Expected | Actual | Status / evidence |
| --- | --- | --- | --- |
| 公共边界 / 来源 | 无 SDK/Entity/Application 泄漏，无内存布局强转；固定 SDK、当前 checkout | 12 项检查全部通过，SDK 工作树无修改，正常/故障 target 均编译本 checkout 的生产 cpp，Engine 无故障注入定义 | PASS / `verification.json`、`verification-final.log` |
| Pose/旋转往返 | 非零 center，三个轴 90°、q/-q、非单位及极大有限 quaternion；方向和位置误差各 <1e-5 | 最大方向误差 `6.14390601e-08`，最大位置误差 `0` m | PASS / `world-smoke-final.log` pose |
| 三种形状几何落地 | 600 步、末 120 步理论最低点误差 <=0.03 m，末段速 <0.05 m/s | 11 个 fixture（球/offset 球/box/三轴旋转 box/三轴 capsule/零圆柱 capsule等）全通过；最大最低点误差 `0.0200011134` m，末段速均为 0，全部休眠 | PASS / 同日志 landing |
| Motion/重力/速度/休眠 | Static 不积分；Dynamic 重力与 scale 生效；Kinematic 不自由落体；速度读写、唤醒策略和禁止休眠有效 | 1 秒 Static y=3、Dynamic y=-1.89691722、零重力 y=3、反向重力 y=7.8969183、Kinematic x=12.9999847/y=3；速度读回/睡眠各断言通过 | PASS / 同日志 motion、测试 `MotionAndSleep` |
| 材料数值对照 | restitution=0.9 反弹峰 >1 m、0 恢复峰 <0.56 m；零摩擦末 vx>2，高摩擦 <0.1 | 反弹峰 `1.67451429` / `0.487581849` m，末 vx `2.71260858` / `0` m/s | PASS / 同日志 material |
| 双世界隔离与重复生命周期 | 100 次，每次两世界各 600 步；销毁 A 后 B 再走 20 步；最终各层对象数归零 | 落地最大误差 `0.0200001001` m，零重力误差 `0`；每轮 worlds=0、bodies_a=b=0、Jolt allocations=0、SDK errors=0 | PASS / 同日志 CYCLE 0..99；故障 executable 也独立重复 100 次 |
| 句柄/非法参数/容量 | 同槽删除重建后拒绝旧句柄；另一 World 同槽也拒绝；参数失败不发布 handle，不影响其他对象 | 17 类非法 body，零/负/NaN/Inf dt、非法 pose/velocity/world/runtime、第二 owner/reinitialize、body capacity=1 全通过；容量可回收复用 | PASS / 同日志 handles_invalid_parameters_capacity |
| Shutdown 与误序析构 | BeginShutdown 后拒绝新提交；活 world 时拒绝 SDK 注销；重复关闭安全；owner 先毁仍不悬空 | 正常、重复、SDK owner 先毁、另 owner 在留存 world 活着时被拒绝、最后 world 释放后可重新初始化均通过；最终计数归零 | PASS / 同日志 shutdown_retained_state |
| 初始化部分失败 | 注册后、scratch 后、jobs 后注入异常；每例清理、重复 Shutdown、重新初始化/Step 成功 | stages 1/2/3 均 rollback=PASS/recovery=PASS，worlds=0、Jolt allocations=0、errors=0 | PASS / `fault-smoke.log` FAULT |
| 同步/并发 gate | 挂住 A.Step 时同/跨 World Step 返回 kBusy；Drain 不提前返回 | 确定性 checkpoint/CV 门通过；Drain 在 100 ms 观察窗口内未完成，放行 Step 后完成；之后 B.Step 成功 | PASS / 同日志 concurrent_step_drain |
| scratch 容量 | 超出初始固定 buffer 时显式诊断，Step 同步完成且可清理 | 16-byte buffer 触发 8 次 fallback，返回 kCapacity、SDK flags=0，origin y=`2.99728012`（由 3 m 已推进），清理归零 | PASS / 两日志 scratch_overflow |
| 完整 Debug 编译链接 | 当前默认 build-debug target 成功 | Engine/Editor 与默认 tests 编译链接 exit 0；无新增编译警告；未启动 Editor | PASS / `build-debug.log` |
| 最终二进制 | 当前 Engine 与测试加载目录 DLL SHA 一致；记录实际运行的两个 exe | Engine_d.dll 两位置 SHA 一致，smoke 最终运行 exit 0 | PASS / `verification.json` |

`Physics3DWorldSmoke` 最终 8/8 组、`Physics3DFaultSmoke` 10/10 组通过，二者最终 `sdk_allocations=0 sdk_errors=0`。
默认 SDK penetration slop 保持 0.02 m，未为通过测试调整阈值。所有几何最低点由测试自己的标量旋转/支撑高度公式求出，
没有通过 SDK bounds 或内部 shape 值自证。

实际命令（工作目录为本 checkout，输出写入 F 盘本次目录）：

```powershell
cmake --preset debug
cmake --build --preset build-debug --target Physics3DWorldSmoke Physics3DFaultSmoke
cmake --build --preset build-debug --target Physics3DFaultSmoke
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/Physics3DWorldSmoke.exe
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/Physics3DFaultSmoke.exe
cmake --build --preset build-debug
& F:/AiluEngine/artifacts/out/test/bin/x64/debug/Physics3DWorldSmoke.exe
python F:/AiluEngine/TestArtifacts/jolt-physics-m1-20261106-001/verify-m1.py
git diff --check
```

配置、最终两份 smoke、最终 fault target build、完整 Debug、最终来源检查及 diff 检查退出码均为 0。
首次两 target build 因 `Math::Vector3f` 命名空间及 inline EngineRuntime 默认构造触发不完整类型而失败（Engine）；
修复为限定类型名及 cpp 定义构造后，第二次 build 的 Engine/正常 smoke 成功，fault target 因块内 extern checkpoint 的链接命名空间失败。
统一在私有 header 的 Ailu namespace 声明 checkpoint 后，fault 增量构建与运行通过。原始失败日志保留为
`build-smokes.log` / `build-smokes-2.log`，最终为 `build-fault-final.log` / `build-debug.log`。
来源汇总首次误用无 Debug 后缀的 DLL 名，脚本已更正为实际 `Engine_d.dll`，路径错误日志单独保留；不影响 smoke 运行结果。

最终运行二进制 SHA256：

- Engine_d.dll：`11CF0C75891F2E96BD5ABFEE8EA1D6E455AF2B3890A54F25FC451C1310E50D74`。
- Physics3DWorldSmoke.exe：`B95989864C23FCC50FD8F73E8B0B5F238BE8DE114ACBF970ED99C16E7C55E67C`。
- Physics3DFaultSmoke.exe：`7447A8B04E99900E92A4554311E6974D14AFE693EE31E0E0776F4957355C5214`。

`verification.json` 同时保存生产/测试源码、CMake 接入/生成项目和 Cache 的 SHA256；原始 worktree 快照是在 M1 实现后、
编译前采集，不把其文件名 `worktree-initial.txt` 解释为入场状态；`pre-existing-m0-diff.txt` 也含当时 Test/CMake 的 M1 增量。
入场 M0 dirty 清单以上文 Provenance 为准。源码 diff 审查确认未修改 Scene/旧求解器/2D/资产或生成反射代码。

## Limits / handoff

- 生产封装当前为零 SDK worker；跨世界并发 Step 被拒绝。非零 worker 受 D010 的 SDK 异常安全边界限制。
- 这里只验证 SDK-hook 活跃分配归零，不宣称 CRT/OS 所有内存无泄漏；hard OOM、原生 abort 和真正 OS 线程创建失败未测试。
- CPU-only 测试直接创建与 EngineRuntime 相同的 Physics3DRuntime owner；EngineRuntime 的宿主初始化/关闭顺序为源码及编译证据，
  未启动完整 Application/Editor/Player。Player 本轮未显式构建（默认排除）；M0 的 Player build 不是 M1 新二进制运行证据。
- 没有 Scene/ECS、Play/Simulate、资产、脚本、GPU/capture/视觉或性能验收；旧生产场景仍走原实现。这些不能由 M1 smoke 替代。
- 当前接口/数值/容量限制与已落地 ownership 见 `Doc/architecture/physics3d.md`。
- 最近完成 M1.5；本轮停下。后续新指令从 M2 的 README/progress/当前 milestone 恢复，不提前创建 System/ECS 接入代码。
