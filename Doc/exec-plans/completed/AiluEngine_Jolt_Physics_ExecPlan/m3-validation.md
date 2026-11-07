# M3 — Components, Persistence and Migration Validation

## Gate / Outcome

**M3 Passed — 2026-11-06**。M3.1–M3.5 已完成；遵循用户修正，一次完成整个里程碑，本轮停止，不开始 M4。
交付配置持久化、统一版本迁移、新旧 Scene/Prefab 路径、逐字段 override/revert、克隆状态边界及自动化证据。
事件/查询/过滤和 CCD 行为仍属于 M4；Editor UI 和最终 Editor/Player 视觉/交互验收仍属于 M5。

## Environment / Source and Binary Provenance

- Checkout `C:/Users/BoomBac/OneDrive/AiluEngine`；branch `master`；HEAD `91a3f1991758e55b95a0f2f3db2595d1f579d6f8`。
  工作树含已存在 M0–M2 及其他修改，HEAD 不代表完整实现快照；未提交或恢复用户修改。
- Debug preset：Visual Studio 18 2026 / x64 / Debug，安装 `D:/VS2026`；CMake 配置来自当前 `F:/AiluEngine/build/debug`。
- SDK：官方 Jolt v5.6.0，实际 checkout HEAD `e77f175595e64cb44218cc9d9d56fc365ad0e36a`，tracked diff exit 0。
  没有修改 `Engine/Ext`；现有零 worker 限制保持。
- 最终证据目录：`F:/AiluEngine/TestArtifacts/jolt-physics-m3-20261106-002/`。
  run 001 保留 M3.1 调用点、资产清点与初始状态；run 002 不覆盖旧证据。
- `provenance.json` 保存 19 份实现/生成/构建输入 SHA256、7 个二进制 SHA256，以及最终三个 smoke 的命令、cwd 和退出码。
  三个最终 smoke 运行前后全部二进制 SHA 相同，Engine 输出与测试目录部署 DLL 相同。
- 最终 `Engine_d.dll` SHA256：`159fee69916a38d13c11691e21b2e24a6a991e303b57a1c9e32ac0e95443fae4`。
- 最终 `Physics3DSerializationSmoke.exe` SHA256：`8a6a38b94fa0c4ce97d967e41731ccb37ac2d5fb420d3f70d24a7ab743862956`。
- 新测试、日志、项目、源/输出 fixture、临时目录均在本任务 F 盘证据目录；生产资产没有重存。

## M3.2 — Configuration Contract

| 字段 | 新建默认值 / 合法值 | Owner / 持久化 |
| --- | --- | --- |
| motion | Dynamic；支持显式 Static/Dynamic/Kinematic 字符串 | Rigidbody；没有 Rigidbody 的 Collider 是 Static |
| mass | 1 kg；Moving 0.0001..1e8，Static 0..1e8 | Rigidbody；不用质量零推断 Static |
| gravity scale | 1；有限且 -100..100 | Rigidbody |
| allow sleeping / continuous | true / false | Rigidbody；continuous 的 CCD 行为留 M4 |
| shape / center | Box / zero；center 每分量 -10000..10000 m | Collider |
| Box param | 半尺寸 (0.5,0.5,0.5)；每分量 0.0001..10000 m | Collider；不把旧显式尺寸改成默认值 |
| Sphere param | x 为 radius，0.0001..10000 m | Collider |
| Capsule param | x radius；y 圆柱段长度 0..20000 m；z 整数 0/1/2 轴 | Collider；SDK cylinder half height=y/2 |
| friction / restitution | 0.5 / 0；0..10 / 0..1 | 从 M2 临时 Rigidbody 字段迁至 Collider；与 BodyDesc 默认一致 |
| trigger | false | Collider；schema 1 true 创建 sensor，无碰撞响应 |
| layer / mask | 0 / 0xffffffff；layer 0..31、mask 为 u32 | Collider；过滤行为留 M4 |
| 线/角速度、力/力矩、legacy inertia | 不新增初始状态字段 | 不持久化；资产恢复从默认运行态开始 |

单位、有限数和硬限制与现有 World 对齐，采用已有上界而非让资产接受后端必拒绝的数值。
公共组件不含 SDK 类型；两个 component identity 字符串保持不变。

## M3.3 — Compatibility / Migration Matrix

| 输入 | Expected / Actual | 规则与诊断 |
| --- | --- | --- |
| 缺物理子对象 / legacy presence=false | 不创建对应组件 / 符合 | false 优先于残留子对象；没有默认注入物理组件 |
| 物理 schema 字段缺失 | legacy 0 / 符合 | 生产 SerializerWrapper 的 HasField 保留 initializer；缺字段实测 |
| schema 0 Rigidbody | mass 保留、Dynamic、其他新字段默认 / 符合 | 旧文档只有 mass，速度/力不冒充已保存初速度 |
| schema 0 Collider trigger=true | solid / 符合 | 旧求解器和查询/脚本无 3D trigger 消费，旧资产 10 个 true；输出实体名/GUID 迁移提示 |
| schema 1 Collider trigger=true | sensor，Dynamic 穿过 / 符合 | 严格保留 flag；切回 false 重建后恢复落地响应 |
| Box / Sphere / Capsule | 保留半尺寸 / radius / 球心段长度 / 符合 | Capsule 三轴 0/1/2 都有 600 步落点断言 |
| 新 schema 缺可选字段 | 稳定默认值 / 符合 | 不依赖反射属性注册先后推断默认值 |
| 未知 schema、motion/shape、非法尺寸/材质/layer | 拒绝整个 Scene/Prefab 输入 / 符合 | 在创建任何实体前预检，定位实体名/GUID；原文档不变 |
| 错误标量类型、负 unsigned、u32 溢出 | 拒绝文档 / 符合 | JsonArchive 报字段路径，LoadAssetDocument 报资产路径；不使用未初始化临时值或窄化回绕 |
| 显式保存已加载 legacy | 写 schema 1 / 符合 | Scene CaptureFrom；Prefab Save 同样通过 ApplyTo/CaptureFrom 归一化；不在 load 自动写盘 |

资产 schema 独立于 Scene format，保持 current Scene format 4。无待决 trigger 用户语义。
直接运行时 component 编辑仍由 Describe/World 独立验证，不用文档合法性取代运行时检查。

## M3.4 — Implemented Paths / Changed Files

- `Component.h`、`Physics3DTypes.h`：配置 owner、默认值及持久字段；BodyDesc 的 sensor flag 使用引擎 bool。
- `ScenePhysics3D.cpp` 与 `AssetDocument.h`：两个局部 schema、共用 CaptureFrom/ApplyTo 和 preflight；转换失败不部分改写目标。
- `EntitySerializer.cpp`：配置快照复用 CaptureFrom；普通 duplicate 清除速度/角速度/力/力矩，保持新 GUID/remap 机制。
- `AssetHandlers.cpp`：Scene/Prefab 先验证再创建、共用 ApplyTo，Scene 保存复用快照；Prefab 显式保存升级嵌套 schema。
  Scene loader 尊重 ResourceMgr 既有 CPU-only 模式以运行真实 loader fixture，不反射新 validation owner。
- `PrefabSystem.cpp`：Instantiate/Refresh/Revert 共用文档转换；对物理字段逐属性刷新/回退和 enabled override，避免整组件跳过。
  Apply 继续使用现有 UpdatePrefabDocument，保持 prefab-local GUID；不新增重复 Apply API。
- `Physics3DSystem.cpp`、`Physics3DWorld.cpp`：材质从 Collider 读取；sensor flag 参与配置差异和 SDK 创建。
  layer 范围在 ECS 编辑时也检查；过滤/CCD 不在此阶段宣称实现。
- `Component.cpp`：Capsule debug 转换在索引轴数组前检查 0/1/2，避免脚本非法编辑引发越界。
- `JsonArchive.cpp/.h`：文件和字符串 writer 移除四位小数截断；坏标量带路径报错，u32 溢出拒绝，窄读临时值初始化。
- `Physics3DSerializationSmoke.cpp`、`Test/CMakeLists.txt`：新增生产链路六组测试；正常 target 链更新反射生成输出。
  `Physics3DSceneSmoke.cpp` 更新材质 owner 和 ObjectRegister→Allocator 的关闭顺序。
- `AssetDocument.gen.h/.cpp` 由正常 codegen 生成，已核对 Rigidbody 6 / Collider 9 个预期属性；未手工修改生成文件。
- `physics3d.md`、`asset-system.md`、`scene-ecs.md` 同步实际架构；README 修正执行粒度为每次一个完整 milestone。

## M3.5 — Commands / Results

从 checkout 构建：

```powershell
cmake --build --preset build-debug --target Physics3DSerializationSmoke Physics3DSceneSmoke Physics3DWorldSmoke
cmake --build --preset build-debug
cmake --build --preset build-debug --target AssetMigrationSmoke
```

独立 smoke 必须从新的 F 盘任务子目录运行，避免覆盖证据；二进制位于 `F:/AiluEngine/artifacts/out/test/bin/x64/debug/`：

```powershell
Physics3DSerializationSmoke.exe all
Physics3DSceneSmoke.exe all
Physics3DWorldSmoke.exe
```

实际绝对命令、cwd、二进制 SHA 和 exit code 见 `provenance.json`；完整构建日志保留在 F 盘，正文不复制整段日志。

| 用例 | Expected | Actual / Status / Evidence |
| --- | --- | --- |
| Document/defaults | schema 缺字段=0；新字段稳定默认；无运行字段；10 次浮点保存不漂移 | PASS；final-serialization-02/smoke.log，documents 组；含最小合法尺寸 0.0001 m |
| 生产 Scene save/load/reload | 全配置非默认字段、资产/Entity GUID、entity/Collider/Rigidbody disabled 保留 | PASS；scene 组；Dynamic/Static/Kinematic 配置与实际推进均检查 |
| Loaded gravity | 首步速度误差 <0.0001 m/s；仅 enabled body | -0.114238061 m/s，2 bodies；PASS |
| Legacy Box/Sphere | 600 步落点距几何 support <0.035 m | 0.479999751 / 0.4799999 m，support 0.5；PASS |
| Legacy Capsule X/Y/Z | 同上；height/radius/axis 映射不变 | 0.249999881 / 1.22999978 / 0.249999881 m，support 0.25/1.25/0.25；PASS |
| Trigger migration | legacy true solid；schema 1 true 穿透；false 恢复落地 | legacy 正常落地；sensor 120 步 y<-10；恢复 solid y=0.479999751；PASS |
| Prefab | instantiate、save/load、Apply GUID；同组件 override + sibling refresh；所有字段 RevertAll；enabled override/revert | PASS；prefab 组，Rigidbody 5 / Collider 8 个配置字段逐一参与 |
| Clone | duplicate 新 GUID、瞬时状态零；scene clone GUID 保留、World/Body 隔离 | PASS；两个 World，原 2 bodies/副本删除后 1 body，独立 Step/配置变更 |
| Invalid input | 12 类非法数值/枚举/版本 Scene 和 Prefab 原子拒绝；5 类错误 JSON 标量/溢出；NaN 转换不部分写入 | PASS；invalid 组；没有创建部分实体/World，输入文件字节不变 |
| M3 六组最终进程退出 | 六组完成且 exit 0 | PASS；final-serialization-02；worlds/Jolt allocations/SDK errors=0 |
| M2 Scene 六组回归 | 固定步、PrePhysics、重用、模式、非法输入、2D 行为保持 | PASS；final-scene，exit 0；Play/Stop 与 Simulate/Exit 各 100 次 |
| World 八组回归 | 原有世界/容量/所有权/数值行为保持 | PASS；final-world，exit 0；双世界 100 次×600 步、120 步尾段，worst landing error=0.0200001001 m |
| 额外有效旧资产兼容 | 当前同一 EXE record/replay；HEAD 场景和旧 Prefab、URI/GUID/资源/脚本链可用 | PASS；asset-compat-03/record.log / replay.log，exit 各 0 |
| 完整 Debug / codegen | 编译和链接 exit 0 | PASS；build-debug.log / build-debug.exit.txt；Editor 已编译链接，未启动 Editor |
| 最终来源/生成字段/资产/文档/diff | 来源相符、旧源资产不变、链接有效、无新增非法格式 | PASS；final-check.log，75/75 项；M3 gate 已关闭 |

额外 AssetMigrationSmoke 复现需 `record|replay <fixtures root>`；replay 的 parent 目录放 `legacy-scene.almap`、`legacy-prefab.alprefab`。
本次旧场景逐字节导出自 HEAD 的 `Engine/Res/WaterTest/empty_scene.almap`；Prefab 是无物理组件的合成旧格式 fixture，
脚本引用已有 fixture GUID，Prefab 自身 GUID 使用不冲突的 61234567 前缀。TEMP/TMP 都指向对应 run 的 F 盘 temp。
这些是当前构建的有效输入回归，不冒充跨历史二进制的 capture/replay。

## Failures / Discoveries Preserved

1. 首轮 smoke 链接失败：测试直接调用未导出的 legacy AsCapsule。移除该直接调用，改以 production 模拟落点验证几何；
   不为测试扩张旧公共 DLL 接口。见 build-smoke-01.log，后续 build-smoke-02 exit 0。
2. scene-01 往返失败暴露 JSON 四位小数截断：0.7f→0.6999。修复两个 writer 后通过，增加 10 次保存及极小尺寸回归。
3. prefab-01/02 等业务断言完成后进程仍退出失败，不能算通过；M2 原 smoke 同样暴露此问题。
   测试缺少 ObjectRegister::Shutdown，Allocator 页已释放，静态 Type 析构访问失效 registry mutex。
   按 Application 既有关闭顺序修正测试；移除临时 native exception filter/DbgHelp 依赖后，最终真实进程 exit 0。
   prefab-04 的临时诊断即使外层 exit 0 也含 native exception，不计通过。
4. asset-compat-01 首次 replay 缺外部 fixture；补齐后又使用了旧 2026-11-03 EXE 配当前 DLL，造成 SceneEntityDocument ABI 失配。
   native 地址与源码/时间证据保留，不据此改生产实现；显式重建排除于 ALL_BUILD 的 target。
5. asset-compat-02 的自建 Prefab GUID 与原脚本用例 GUID 冲突，引发 ResourceMgr 断言；修正隔离 fixture 身份后，
   asset-compat-03 同一 EXE record/replay 均通过，未修改现有 AssetMigrationSmoke 源码。

## Limits / Final Stop

没有完整 Editor/Player 运行、GPU/capture、视觉、输入或性能验收；Debug build 不代替这些证据。
没有实现接触事件、查询、层过滤或 CCD 的业务行为；仅 sensor response 为本阶段迁移前后行为断言所需的最小接线。
父变换/缩放、零 worker 和所有已列非目标限制保持。没有待决 M3 gate；下次用户继续时才进入 M4。

## M3.1 — Historical Read / Write / Copy Inventory

以下为 M3.1 的实施前调查，不代表 M3 完成后的字段布局或缺口。原始只读证据保留在 run 001。

| 入口 / 函数 | 当前数据流与字段 | 后续接线要求 |
| --- | --- | --- |
| `Engine/Inc/Assets/AssetDocument.h:1070` `SceneRigidBodyComponentDocument` | 仅 `_mass=1`，无物理局部 schema | 后续增加持久配置，保留 identity |
| 同文件 `:1100` `SceneColliderComponentDocument` | `_type` 字符串、`_is_trigger=true`、`_center=0`、`_param=(1,1,0)` | 旧显式尺寸不可被新默认值覆盖 |
| 同文件 `:1285/:1342` `SceneEntityDocument::Serialize/Deserialize` | 保存只写存在的 component 子对象；读取兼容 legacy `_has_*` flag 和新子对象 presence；legacy flag 存在时优先，false 时不读子对象 | 不能把缺组件读成默认组件；`_disabled_components` 独立保留 |
| 同文件 `:1540` `SceneAssetDocument` | 默认 version 1；GUID version 2；scene root version 4，current=4；显式自定义读写 | 物理应优先局部版本，不为此调整无关 scene version |
| `Engine/Src/Assets/AssetHandlers.cpp:167/:192` `SaveAssetDocument/LoadAssetDocument` | 优先调用自定义 Serialize/Deserialize，否则遍历反射属性 | document→component 转换 helper 应在 Engine 层 |
| 同文件 `:1830` `SceneAssetHandler::Load`，物理块 `:2110` | Rigidbody 只复制 mass；Collider enum 名转 index，未知/空 enum 留默认 Box；直接复制 trigger/center/param；组件 enabled 从 disabled 列表恢复 | 统一配置迁移与错误诊断，未知枚举不可静默变 Box |
| 同文件 `SceneAssetHandler::Save`，`:2382/:2431` | 写 current scene version，调用 `EntitySerializer::BuildEntityDocument` 生成各实体快照后保存 | 物理新写版本由统一 capture 入口设置 |
| `Engine/Src/Scene/EntitySerializer.cpp:96/:299` `BuildEntityDocument` | mass 与 Collider 四字段快照；启停写入 disabled 列表；`:396` 支持组件表含两个 identity | 快照是 Scene/Prefab 共用输出，不是独立 restore API |
| 同文件 `:419` `SerializeSubtree` | 复用 BuildEntityDocument；生成 prefab-local GUID，记录父 GUID；不存 Entity runtime index 作为新身份 | Prefab 创建/更新通过此入口获得新字段 |
| `Engine/Src/Scene/PrefabSystem.cpp:93/:101` `CreatePrefabDocument/UpdatePrefabDocument` | Apply/保存的实际入口为 UpdatePrefabDocument；通过 SerializeSubtree 重建文档，再按 Tag 的 `_prefab_entity` 保留已有 local GUID | 没有名为 Apply 的通用 API，不凭计划概念名称造重复入口 |
| 同文件 `:156/:359` `Instantiate` | Rigidbody mass 和 Collider 四字段分别赋值，独立 enum 解析；恢复 disabled state；Scene 实例 GUID 与 prefab-local GUID 分离 | 与 Scene load 调用同一迁移规则，禁止复制分支产生不同默认 |
| 同文件 `:653/:740` `Refresh` | 先 Instantiate 临时实体，按组件 CopyComponent；该组件存在任意 property override 时跳过整组件复制；`:981` 另有缺组件补建分支再次复制旧物理字段 | 更新现有字段和新增字段都要处理，不能只改缺组件分支 |
| 同文件 `:475/:497/:622` `RecordPropertyOverride/RevertProperty/RevertAll` | override 记录 component/property 字符串；RevertProperty 只有 Tag/Transform/LocalFog/Light 分支，无物理分支；RevertAll 对记录逐项调用 | M3.4 增加物理逐属性 refresh/revert；用同组件 mass override + 源非 override 字段变化验证 |
| `Engine/Src/Assets/AssetHandlers.cpp:1760/:1783` `PrefabAssetHandler::Load/Save` | Prefab 文档复用 SceneEntityDocument；Save 更新 header/dependencies 后写文档，无 document→component 转换 | 区分文档保存和实例恢复，不漏 nested schema |
| `Editor/Src/Widgets/WorldOutline.cpp:822` `ExitTemporaryPrefabScene` | 有编辑时 UpdatePrefabDocument→MarkAssetDirty→SaveAsset | 这是现有 Prefab 编辑 Apply/保存链；本步只读，不改 UI |
| `Engine/Src/Scene/EntitySerializer.cpp:16/:48/:461/:516` `CloneEntity/CloneSubtree/CopyComponents/ResetRuntimeComponentState` | generic CopyComponent，跳过 persistent ID/hierarchy；新实体 GUID 并 remap 脚本引用；reset 仅 animator/audio，没有物理运行字段清理 | 直接复制 CRigidBody 会复制即时 velocity/force/angular/torque；后续明确清理，不把它们变成初始条件 |
| `Engine/Src/Scene/Scene.cpp:61/:78/:863/:1537` `Scene/EnablePhysics3D/SceneMgr::EnterPlayMode` | 注册两个旧 identity；运行场景通过 Scene 隐式 copy→Register copy；World 通过新 System 重建 | `Entity.cpp:47` 深克隆 managers/systems；`Physics3DSystem.cpp:149` Clone 只复制 candidates/runtime/root，无共享 World/Body |
| 同文件 `EnterSimulateMode/ExitSimulateMode` | M2 使用 Register 快照恢复，不经过资产 JSON；结束重建后端 | 不能把 Simulate 恢复快照与持久资产或普通 duplicate 混成同一状态语义 |
| `Engine/Src/Scene/Component.cpp:49/:56/:63` `AsShpere/AsBox/AsCapsule` | Sphere radius=param.x；Box half extents=param；Capsule center±axis×param.y/2，radius=param.x | `Collision.cpp:276` sphere/capsule 距离针对 top-bottom 线段后加 radius，端点是球心，圆柱半高=param.y/2 |

当前字段边界（记录现状，不提前锁定 M3.2）：

| 字段 | Component / World 当前实现 | 持久化现状 |
| --- | --- | --- |
| mass / motion | Rigidbody 1 / Dynamic；无 Rigidbody 的 Describe 默认 Static | 只有 mass 已保存 |
| friction / restitution | 目前放 Rigidbody，0.2 / 0；无 Rigidbody 使用 BodyDesc 同默认值 | 未保存；M3.2 需处理计划要求放 Collider 和 0.5 默认值的差异 |
| gravity / sleep | Rigidbody 1 / true | 未保存 |
| shape / center / trigger | Collider 字段存在；M2 Describe 未消费 trigger | 已保存旧值；新 trigger 语义仍待 M4 |
| layer / mask / CCD | 当前 3D Component/BodyDesc 无这些字段 | 未保存；M3 配置与 M4 行为需分开验收 |
| velocity / force / angular velocity / torque / inertia | Rigidbody 即时状态和 legacy inertia | 不在物理 document 中；不能以 Inspector 可编辑推断已持久化 |
| SDK handle / mapping | Physics3DSystem/World 私有运行态 | 不在 Component/document 中；clone 重新创建 |

### Complete call-site categories

完整 `rg` 输出见 `component-call-sites.txt`，不把数百条 generated metadata 复制进正文。
除上表外，直接命中包括：

- `PhysicsSystem.h/.cpp`：legacy solver 和 AddForce bridge；有 Physics3DSystem 时旧 Update 提前返回。
- `Physics/3D/Physics3DSystem.cpp`：Describe、同步/配置差异、速度/力、Stop/Teleport；不负责资产 JSON。
- `Framework/Script/ScriptEntity.cpp:75/:257`：AddComponent；3D SetVector3 支持 velocity/center/param。
  SetBool 的 `_is_trigger` 分支消费的是 Collider2DComponent，不是 CCollider；3D 脚本控制/事件仍待 M4。
- `Editor/Src/Inspector/ComponentEditorRegistration.cpp`、`ComponentInspectorFields.cpp`、两个物理 ComponentEditor：注册和字段编辑。
- `Editor/Src/Render/PickPass.cpp:387/:573`：Collider 调试线框，最终到 Component.cpp；不是 trigger 响应或资产加载。
- `Engine/Res/WaterTest/default_scene.almap` 和 generated AssetDocument metadata：资产/生成产物，只读保留。
- 间接调用点另补 `Assets/PrefabAsset.h`、`Objects/Serialize.h`、`Scene/ComponentManager.h`、`Entity.cpp`、
  `Editor/Src/Widgets/WorldOutline.cpp`、`AssetBrowserOperations.cpp`；不能只依赖直接类型名搜索判断完整链路。

### Missing fields and versions

`Objects/Serialize.h:332` 的 `SerializerWrapper<T>::Deserialize` 已在 BeginObject 前以 `HasField` 拒绝读取缺失字段；
反射属性反序列化也经过此 wrapper。源码支持局部 schema 缺字段保留 source initializer，尚待 M3.3 生产 serializer fixture 运行确认。
`AssetDocument.h` SceneAssetDocument::Deserialize 中关于“缺失标量写入未初始化值”的旧注释不符合当前 wrapper；
直接 JsonArchive 窄数值模板仍有临时变量，后续不得绕过 wrapper 推断同样兼容；本步不改通用 archive。

### Legacy asset survey and trigger evidence

扫描 Engine/Editor/Player 下 rg 默认可见的 `.almap/.alasset/.alprefab/.prefab`，以 `_entities` 识别场景/Prefab 文档。
不含 ignored/outside-checkout 用户项目和外部资产；未发现可用于实测的 Prefab/capsule 资产，后续需隔离合成 fixture。

| 文档 | scene version | 实体 / 物理实体 | 已保存物理数据 |
| --- | --- | --- | --- |
| `Engine/Res/WaterTest/default_scene.almap` | 缺字段，legacy 1 | 18 / 10 | 10 Rigidbody + 10 Collider；mass 全 1；8 Box、2 Sphere；trigger 全 true |
| `Engine/Res/WaterTest/empty_scene.almap` | 4 | 19 / 0 | 无物理组件 |
| `Player/RuntimeFixtures/minimal_scene.almap` | 4 | 0 / 0 | 无物理组件 |

旧 PhysicsSystem::ResolveCollision 不读取 `_is_trigger`，当前 M2 Describe 也未消费该字段；
Engine/Editor 源码与脚本搜索未发现旧 3D trigger 查询/事件语义，2D trigger 有独立正常消费链，不能一起迁移。
因此现有证据支持计划中的 legacy→solid 候选策略；**M3.3 尚未实施或验收**，不把本步调查当成最终迁移测试。
几何参数和 entity 名称逐项留在 inventory.json；例如 cube_19 的 Box 半高约 0.01 m 是显式资产数据，不能按新默认重置。

