# Jolt Physics — Progress

## Current Milestone

M5 — Passed（2026-11-07，2026-11-06 开始执行）。M5.1–M5.6 及关键正确性、双主题原生、Prefab、实际Editor/Player、限定视觉/连续帧验收完成。
M0–M5 全部 Passed，本计划完成并归档；不开始其他任务。最终记录：[m5-validation.md](m5-validation.md)。

2026-11-07 后续：用户另行授权基础形状正数缩放；独立单阶段计划已通过，详见
[Physics3D Scale follow-up](../AiluEngine_Physics3D_Scale_ExecPlan.md)。这替代首版 unit-scale 限制，不改变本计划历史验收范围。

2026-11-07 后续：Simulate 工具栏入口/退出与 Stop 不再清空 selection（同一 Scene/entity），保持选中物体的碰撞 Gizmo；
Play 场景副本切换继续清空选择。完整 Debug 通过；Light/Dark 原生 Simulate/Pause/Step/Exit/Stop 与 Play 选择隔离均通过，
两套主题窗口截图已实际查看，均可见 Capsule 碰撞线框和操作轴；隔离 Editor exit 0。证据：
`F:/AiluEngine/TestArtifacts/simulate-gizmo-20261107-001/validation.md`。长期事实已同步 physics3d.md，不改变历史 M5 的证据范围。

## Progress

| 阶段 | 状态 | 实现 / 证据 |
| --- | --- | --- |
| 计划整理 | Completed | 源码基线调查、任务规模判定、分阶段文档；仅文档工作 |
| M0 | Passed | M0.1–M0.4；[验收报告](m0-validation.md)，F 盘 `jolt-physics-m0-20261106-001`；独立 smoke / 完整 Debug / 显式 Player 构建均通过 |
| M1 | Passed | M1.1–M1.5；[验收报告](m1-validation.md)，F 盘 `jolt-physics-m1-20261106-001`；生产 8 组/故障 10 组、双世界 100 次、完整 Debug 均通过 |
| M2 | Passed | M2.1–M2.5；[验收报告](m2-validation.md)，F 盘 `jolt-physics-m2-20261106-001`；场景 6 组、模式各 100 次、真实 render 退休 20 次、World 8 组、完整 Debug 和 18 项核对通过 |
| M3 | Passed | M3.1–M3.5；[验收与迁移矩阵](m3-validation.md)，F 盘 run 001 调查 / run 002 最终证据；六组配置/资产矩阵、World/Scene 回归、旧资产 record/replay、完整 Debug 通过 |
| M4 | Passed | M4.1–M4.6；[验收报告](m4-validation.md)，F 盘 run 001；Gameplay 八组、Lua、OFF 源码编译、World/Fault/Scene/资产回归和完整 Debug 通过 |
| M5 | Passed | 原生字段两主题各24项、Prefab Light12/Dark15项及17身份核对；Editor/Player/CPU600步trace差0；96连续帧、模式/marker、正式打包/自然退出、最终Debug通过；[报告](m5-validation.md) |

## Decision Log

- D037–D039 / 2026-11-06：生产 Player OpenScene 后必须自行 EnterPlayMode，validation runner 安装前断言已有模式，防测试掩盖普通启动不模拟。
  Player 自持 pipeline 在 Application teardown 之前释放，必须先停止recording并等GPU；按调用链补齐，与长期ownership文档保持一致。
  无效body红叉改用已存在的screen Gizmo，不被mesh深度遮住；核实投影矩阵top/bottom签名后采用bottom-left Y，并重抓最终图。
  最终Editor/Player/Engine证据分版本绑定，不合并不同EXE为一次运行；通过后整体移入completed。

- D033–D036 / 2026-11-06：M5 保留既有 selected/Pick debug 路径，读取 applied config+World pose；编辑态首帧注入并同步，不推进Step。
  正式 PackageBuilder 补 Jolt LICENSE 白名单。隔离 fixture 的 MainCamera tag 缺失导致首轮 Player 数值通过但纯天空；只修 fixture，保留视觉FAIL。
  实际 Prefab native准备揭示 Scene 保存丢失 local member GUID，补 SceneTagComponentDocument 可选字段、capture/load、definition清除及两轮真实重载回归；
  旧资产缺失身份保持empty，不按名字猜映射。Inspector 新增必要 Apply 复用现有资产snapshot命令，按钮独立行避免挤压对象名。
  既有Menu popup原生hover/click在本次实例均未生效，最终新Step/Simulate/Exit使用直接Toolbar，不扩改通用Menu；Pause仅3D。运行Editor的诊断链会持有canonical Engine PDB，后续link严格等实例自然退出。

- D032 / 2026-11-06：M5 复用已有 MultiComponentEditor / InspectorPropertyCommand 的 GUID 重取与多选操作组；
  旧单选物理 editor 不再扩展 raw component pointer 路径。原生 Pause 是 disabled/no-op，组件增删没有撤销；本阶段补必要物理入口。
  现有长期文档为 physics3d.md，沿用该路径，不另建计划中概念命名 physics-3d.md。

- D027–D031 / 2026-11-06：M4 保留默认阻尼，精确力学 fixture 显式置零；SDK 值队列/有效 pair 支持睡眠 Stay，
  pose revision 清除无唤醒 teleport 旧接触；容量/SDK/派发分配失败锁存，只允许 Clear 重建恢复。
  SceneMgr fixed 栈内模式/切场景延迟执行；回调内查询读取刚完成 Step 的快照。
  Play raw-owned copy 使用独立 SceneLifetimeReference 弱身份；脚本订阅沿用实例 unload 清理，Clear 释放捕获。
  实际 OFF 生产源码编译补齐旧 ScriptSystem guard；仅声称 OFF 编译，不声称整套 OFF Engine 链接/运行。详见 M4 报告。

- D025 / 2026-11-06：新 Prefab fixture 和原 Scene smoke 暴露测试未遵守 Application 的 ObjectRegister→Allocator 关闭顺序。
  只修 smoke 初始化/关闭链，移除临时 native 异常处理；以真实退出码判定，退出失败的业务 PASS 不算测试通过。
- D026 / 2026-11-06：错误 JSON 标量类型及 u32 schema/mask 溢出必须拒绝，不能从未初始化临时值或窄化回绕产生配置。
  JsonArchive 初始化读取临时值、带字段路径抛出错误；LoadAssetDocument 捕获并报告资产路径。缺字段 HasField 兼容保持。

- D024 / 2026-11-06：真实 Scene round-trip 暴露 JsonArchive 四位小数截断：0.7f 写成 0.6999，导致配置漂移。
  修复文件和字符串两个 writer 的精度上限设置，保留 RapidJSON 默认 round-trip 精度；不重存已有资产。
  修复前失败见 M3 run 002/scene-01，原始日志保留。

- D023 / 2026-11-06：用户修正执行粒度为一次完整 milestone；内部子步骤顺序不变，本轮完成 M3 后停止。
  材质迁至 Collider，默认 0.5/0；局部 schema 缺失=0、新 capture=1；legacy trigger 保留历史 solid 响应。
  文档非法字段在创建任何实体前拒绝 Scene/Prefab 加载并定位实体；源文件不自动改写。
  新 schema trigger 使用 SDK sensor 响应以验证迁移；事件、过滤和 CCD 行为留 M4。

- D022 / 2026-11-06：M3.1 清点只记录当前事实，不提前锁定 M3.2 默认/归属或声称迁移通过。
  Prefab Apply 实际复用 UpdatePrefabDocument；Refresh 的整组件 override 跳过与缺少物理 Revert 分支需在 M3.4 补齐，
  不另建重复 API。缺字段通用 wrapper 已有 HasField 保护，旧 Scene 注释不作为实现事实。见 M3 报告。

- D020–D021 / 2026-11-06：真实 PrePhysics fixture 暴露 EXE/DLL 各自 inline System ID 计数器碰撞，改为 Engine 导出的单一分配入口；
  本机不支持 ID3D12InfoQueue1，GPU 测试复用既有保存队列的 polling capture 并严格 Finish，不跳过诊断。见 M2 报告。

- D014–D019 / 2026-11-06：M2 保留外层调度、唯一 3D time scale 入口；显式 3D pause/单步；本步脚本增删在 Step 前应用；
  完整 Entity Simulate 快照与安全退休队列；组件 identity 保持、持久化/trigger 迁移留 M3。依据和边界见 M2 执行记录。

- D010–D013 / 2026-11-06：M1 仅开放零 worker（锁定 SDK thread-start 异常安全缺陷）；scratch 溢出带统计 fallback 并在同步完成后诊断；
  显式关闭拒绝存活 worlds，误序析构保留原 owner 状态兜底；故障注入仅 standalone 测试 target。详细依据见 M1 验收记录。

- D008 / 2026-11-06：M0 固定官方 v5.6.0 / `e77f175595e64cb44218cc9d9d56fc365ad0e36a`，本地 Packages SDK，无构建隐式下载。
  SDK 使用 function 局部配置、静态库、动态 CRT、单精度、SSE2、C++20、异常/RTTI 开启；关闭 GPU compute、SDK profiler/debug renderer 与 object stream。
- D009 / 2026-11-06：SDK 的 dependent option 仍会写通用 CRT cache，接入显式保存/恢复原值，不存在时删除新增项。
  不调整引擎全局 flags；Jolt target 单独明确 /MD[d]。实际 Jolt 使用局部 /fp:fast，Engine/smoke 保留默认浮点模型。

- D001 / 2026-11-06：用户选择 Jolt；采用大型任务拆分结构，只读当前 milestone。
- D002：初期 CPU、单后端、同步 fixed-step；SDK 内部并行与引擎 ECS 写入分离。
- D003：全局 SDK 生命周期归 EngineRuntime；世界归每场景 System，实例不跨 Scene 克隆共享。
- D004：基础形状先行；单位缩放与无实际父变换限制显式诊断，复杂形状延后。
- D005：旧 trigger 行为存在歧义；M3 要求版本化迁移决定和证据，不直接照搬默认字段。
- D006：旧系统身份及通用碰撞工具不盲删；新系统接管后禁止双重积分。
- D007 / 2026-11-06：按轻量模型执行需求细化 M0–M5 为顺序子步骤，补充文件职责、参数/事件契约、fixture 与停止条件；仍不开始实现。

## Surprises & Discoveries

- M4：精确 F=ma 用例与默认 0.05/s 阻尼有差异，保留生产基线并对 fixture 显式零阻尼。
  Entity allocator 是 FIFO（初始 256 槽），第 253 次才复用被删 index；修测试而非 allocator。
  Play Scene 不是 shared_ptr owner，默认 copy 不能共享脚本生命周期身份；已由弱 token 区分 source/copy。
  AiluHeadTool 对 Scene.h 内单行非反射 struct 解析有误，移到独立头并正常 codegen；未改 generator。
  真实 OFF 编译暴露旧 sol include/helper/instance definitions 缺 guard；已修复并保留失败日志。

- M3.1：当前 friction/restitution 在 Rigidbody（friction 0.2），计划要求在 Collider（0.5），需在 M3.2 统一。
  实体复制没有物理即时字段 reset；Prefab 的任意同组件 override 会跳过整组件复制，且 RevertProperty 无物理分支。
  仅找到旧场景 10 个物理实体（8 Box、2 Sphere，trigger 全 true），未找到 Prefab/capsule 资产样本；后续使用隔离 fixture。

- `Doc/exec-plans/TEMPLATE.md` 不存在，搜索 Doc 未发现对应模板；按用户栏目要求组织。
- 固定步已有 60 Hz / 4 步上限，不需要引入第二个 accumulator。
- 旧 3D 支持 Simulate 分支，2D 当前仅 Play 时 Step，两者不能机械照抄。
- 计划编写时工作树有其他任务修改，含 Scene.cpp、Test/CMakeLists.txt、CMakePresets.json；M0 实施起点已是干净树，未恢复历史修改。
- 进一步源码核对：Entity 为 index+generation 的 u64；Box `_param` 是 half extents。
  旧 Rigidbody document 仅保存 mass，Collider document 保存 type/trigger/center/param；旧 Inspector 直接编辑的速度/力不是已持久化初始条件。

## Validation

M5 最终：正常codegen；`build-debug-sealed.log`、显式Player目标、最终OFF编译均exit0。
最终Engine BFCABABF…；最终Serialization六组（含Prefab两轮真实重载）、Scene七组、Inspector六组exit0。
双主题字段各24/24、各234条原生输入；Prefab Light12/12、Dark15/15、身份17/17，Save→关闭→重启、Apply/Revert/UndoRedo均通过。
直接Toolbar原生Play/Pause/Step（42→43且稳定）/Stop、Simulate/Exit通过；两主题1280×720无重叠并实际操作通过。
GizmoPass静止8帧、下落96帧均frame gap=0；ROI质心静止峰峰0px、净位移161.1199px、最大相邻回退0.69393px，原图/对照已审查。
实际Editor与最终正式包Player各600步/19体；与CPU全trace最大差0，尾120步五箱峰峰/末速均0；数值run自然exit0且SDK allocation/errors0。
最终Player普通无runner启动→原生WM_CLOSE自然exit0，无残留；pipeline释放前join/等待GPU。源Scene输入SHA EABAFF50…始终保留在包内。
此前M0–M4八进程回归、GPU20次退休通过；该GPU轮绑定B01730BE…，不与后续BFCABABF…新Prefab/产品pair冒称同一binary。
原始失败、所有实际命令/哈希/数值门槛/限定视觉与Known Follow-ups见[m5-validation.md](m5-validation.md)。
全树diff-check的原dirty shader三处尾空格保持原样，限定检查exit0；入口layout/config/material/shader/RenderPipeline哈希核对通过。

M4：最终 sealed Gameplay 八组、Lua fixture、World 八组、Fault 十组、Scene 六组、Serialization 六组均 exit 0。
mass=2、零阻尼 impulse/force 的 vx=1；ray=1.5 m、sphere cast=1.25 m；trigger Begin/Stay/End=1/21/1、速度误差=0；
休眠尾 120 步 Stay 全部存在。薄墙球 CCD off x=0.665277839、on x=-0.130000055；只验固定组合。
低容量事件第 7 步显式失败，之后零推进；System 失败锁存/拒绝重启/Clear 恢复、回调删除/切场景、Entity 重用与 raw-copy 引用均通过。
Lua Begin/Stay/End=1/129/1，卸载和过期 Scene 不再调用。无 Lua/sol2 路径编译四份生产源码和公共 consumer 通过；
这不是整套 OFF Engine 链接/运行验收。完整 build-debug exit 0；正常 codegen、部署 DLL SHA、限定 diff/来源审计通过。
全部原始失败和最终证据位于 F 盘 `jolt-physics-m4-20261106-001`；命令、门槛、源码/二进制 SHA 与范围见 [报告](m4-validation.md)。
本轮没有 Editor/Player runtime、GPU/capture 或视觉验收；M5 未开始。

M3：最终生产序列化六组、Scene 六组、World 八组均 exit 0；双世界 100 次，Play/Stop、Simulate/Exit 各 100 次保持通过。
局部 schema 缺字段、新旧配置、三形状/三轴 capsule、trigger solid/sensor 切换、逐字段 Prefab、GUID/启停/克隆隔离、
12 类非法配置和 5 类 JSON 坏标量/溢出均通过；10 次浮点保存无漂移。完整 build-debug exit 0，codegen 字段核对通过。
AssetMigrationSmoke 显式重建后，同一 EXE 额外 record/replay exit 各 0；旧源资产 SHA 未变。
75/75 项最终来源/生成字段/旧资产/文档/格式审计通过。最终源码/SDK/二进制 SHA、运行命令/退出码、数值门槛、失败原始日志及限制见 [m3-validation.md](m3-validation.md)。
本阶段没有 Editor/Player、GPU 或视觉运行验收；事件/过滤/CCD 行为留 M4。

M3.1：源码调用点、版本/presence、Prefab/clone 与 trigger 消费路径清点完成；只读解析 3 份资产，0 parse error，
26 条调用点/边界文件哈希记录（含别名与资产命中）及三份资产 SHA 未变；49/49 项静态/文档检查通过。详细矩阵见 [m3-validation.md](m3-validation.md)；本步只有文档变更，未构建或运行。

M2：真实 Scene/Register/System 的六组 CPU 测试通过；600 步落点 y=0.479999721 m，运动学平台带动 Dynamic。
30/60/144 Hz 均为 120 步、x=5.24934769 m；pause/单步、time scale 0/0.5/1/2、teleport/插值、PrePhysics 本步增删和一次性力通过。
Play/Stop、Simulate/Exit 各 100 次，完整 Entity 恢复及重用、双场景隔离、配置诊断、2D 最小回归通过；World 原八组和双世界 100 次保持通过。
独立真实 DX12 render-worker fixture：默认生产 Scene，runtime/temporary 退休各 10 次，借用期间 world/body 存活且停止推进、join 后释放；
D3D12 ERROR/CORRUPTION=0，Jolt errors=0，关闭后 worlds/Jolt-hook allocations=0。GPU 测试不绘制图像，不代表视觉验收。
完整 `cmake --build --preset build-debug` 和最终 smoke target 构建 exit 0；18 项来源/SDK/组件/持久化/数值/部署核对通过。
证据目录、实际命令、源码/二进制 SHA、修复前失败日志及限制见 [m2-validation.md](m2-validation.md)。

M1：生产封装 8/8 组、同生产源码故障模式 10/10 组通过，100 次双世界（各 600 步、尾部 120 步）、A 销毁后 B 继续。
姿态方向误差 `6.14390601e-08`、位置误差 `0` m；几何最低点最大误差 `0.0200011134` m（门槛 0.03 m）。
三种形状/运动类型、offset center、三轴 capsule/90°旋转、摩擦/恢复、睡眠与速度、无效参数、跨世界/过期 handle、容量、
三处初始化回滚和受控 Step/Drain 并发均通过；清理后 worlds/bodies/Jolt-hook allocations/SDK errors 为 0。
`cmake --build --preset build-debug` exit 0；12 项源码/SDK/故障宏隔离/最终 Engine_d.dll 来源检查通过。
仅零 SDK worker；未运行完整 Application/Editor/Player、未做 ECS/资产/GPU/视觉验收。详细证据、SHA 和限制见 M1 报告。

M0 源码/配置检查通过；23 项 ABI/隔离/依赖诊断检查通过。`JoltSdkSmoke` 直接链接 SDK，100 次完整 2-worker 生命周期、
另 1 次零 worker、body 创建后异常清理全部通过：每例 600 步，尾部 120 步 y=0.479999751 m、末速度=0，JPH 活跃分配块=0、SDK errors=0。
最终独立 smoke 二进制哈希与实际运行版本一致；`cmake --build --preset build-debug` exit 0。
Player 为 EXCLUDE_FROM_ALL，另外显式 `--target Player` 构建 exit 0。许可证部署哈希一致。
报告记录 SHA、工具链、实际命令、各例 expected/actual、退出码及 M1 SDK 生命周期契约。
未启动 Editor/Player，也没有 capture/GPU/视觉/ECS/资产验收；这些不是 M0 的通过范围。

## Blockers

无未解决的 M0–M5 gate 阻塞。首版保留零worker/基础形状/单位缩放与层级限制；单位缩放限制已由上述独立 follow-up 放宽，
其余边界保持；历史丢失的Prefab local身份不按名字猜恢复。
通用Menu popup输入问题与独立all-body debug toggle为已明确的后续范围，新物理Toolbar可独立使用；不承诺性能/跨平台/任意CCD。

## Next Step

本计划全部完成，目录已归档到completed。当前停止，不执行新的里程碑；新能力或Known Follow-ups需要单独任务。
证据根：`F:/AiluEngine/TestArtifacts/jolt-physics-m5-20261106-001/`。

## Outcomes

M0 已交付固定依赖、私有构建链路、许可证及无渲染 SDK smoke；现有生产场景语义未变。
M1 已交付 EngineRuntime 显式 owner、独立 World、基础模拟/转换/错误路径与自动化证据，已同步 architecture。
M2 已交付 Scene-owned Physics3DSystem、固定步/Transform 控制权、配置差异同步、模式恢复和安全退休；默认注册已切换，全部阶段验收通过。
M3 已交付统一配置持久化与版本迁移、Prefab 逐字段覆盖/回退、克隆运行态分离及生产链路自动化证据；已同步 architecture。
M4 已交付 Scene facade、一次性控制、查询/过滤、稳定接触事件、最小 Lua 及受限 CCD；关键正确性与直接回归通过，已同步 architecture。
M5 已交付完整最小原生编辑、配置事务/Prefab持久化、真实collision debug、普通Player gameplay/安全关闭及分层交付验收。
M0–M5全部通过，长期事实已同步architecture，全部证据及未支持范围已记录；本目录整体归档。
