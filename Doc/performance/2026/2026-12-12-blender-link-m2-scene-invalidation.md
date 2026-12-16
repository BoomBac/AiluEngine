# Blender Link M2：让文档编辑与软件光追数据失效各司其职

日期：2026-12-12。状态：实现及有界集成验收完成；没有稳定端到端加速结论，原完整场景与既有DXR能力边界保持未验收。

## 问题和成本来源

Scene 原来的 `MarkEdited()` 同时增加 edit revision、标记编辑资产，并经 `MarkDirty()` 设置软件 geometry packing 与 TLAS dirty。Live Link 在每个成功包之后统一调用它，因此 Material、Light、Camera、World、控制包和无变化消息都可能要求重建局部三角形、软件 BLAS/ranges 与 TLAS。

这些派生数据的实际输入并不相同。`UpdateGpuScene()` 使用静态 Mesh 的局部 triangle/BVH 数据以及 entity/submesh 映射；`RebuildBVHTree()` 使用世界空间 submesh bounds。材质参数、纹理、灯光和相机仍有各自的发布、提取和上传路径，但不参与上述软件 geometry packing。

M0 的失败窗口测得 230 次软件 GPU Scene 重建 / 10.043s、230 次 BVH 重建 / 1.662s。它是不可忽略的附带工作，却小于纹理 decode/mip/持久化的主成本；这些 inclusive 时间不能相加。M1 的两对象真实来源样本维护仅毫秒量级。因此 M2 先修失效语义，不引入缺乏证据的 Tick 实体批处理，也不将局部重建次数下降称为解决整景同步瓶颈。

## 失效机制如何拆分

新增 `MarkDocumentEdited()` 只记录可观察编辑及 owned editing instance 的文档脏状态；`InvalidateGeometry()` 要求软件 packing 与 TLAS 更新，`InvalidateTlas()` 只影响 TLAS。旧 `MarkEdited()` / `MarkDirty()` 继续保守地失效几何，未证明的外部调用者没有被批量迁移。

已知 metadata 创建、名称变化和 reparent 保留结构 revision/delta，但不凭“结构变化”直接推断局部三角形变化。`SetEntityEnabled()` 记录文档变化，下一次正常 `UpdateBounds()` 检测实际 active set。带 Mesh 的创建/删除和未知结构修改仍保守失效；Bounds 检测每次照常执行，没有关闭更新来减少计数。

LiveLinkSession 删除成功尾部的统一 dirty，由具体修改点记录变化。已有 stale/same mesh revision、字段相等的 Light/Camera/World/settings 和无实际修改的控制包不再增加文档/软件失效。MaterialUpsert 仍执行既有 clone/save/资源替换，因此保守地记作文档编辑；本阶段没有添加材料 payload cache、文件 hash cache、跨同步复用或延后资产保存。失败之前已经发生的实际发布/字段修改仍留下 dirty，不能用最终 success=false 抹掉部分效果。

## Mutation 保持什么保证

现有 `BeginEntityMutation` 的 owner/safe-boundary 规则不变。scope 内分别累计 document dirty、document edited、structure、software geometry 和 TLAS 标记；提交时结构和普通编辑合并一次 revision，render invalidation 按并集保留。streaming integration 仍增加结构/streaming revision，保留实际 render 失效，但不污染编辑文档。

`EndEntityMutation(false)` 只丢弃这些累计标记并恢复旧 revision/dirty，不自动撤销 ECS。调用方必须先恢复实际状态；真实修改已生效的失败路径应提交其效果再要求 resync。本阶段没有在 Tick 级新增 mutation，也没有跨帧持有它。

## 缩小失效之前必须补上的同指针缺口

原 Mesh 没有 geometry revision。Scene 只比较 entity、Mesh pointer、submesh 数、render transform version 和 bounds 数；同一个 Mesh 指针重建数据后可能全部相等。部分 setter 也没有清除 derived-ready。如果直接去掉所有保守 dirty，会让这条既有依赖暴露为 stale 软件数据。

新增 Mesh 运行时 `GeometryRevision()`，由 positions/normals/UV0/indices 修改、bounds 更新、Clear、derived-data 发布推进。影响 TriangleData 的 setter 同时清 ready，既有 Apply 会重新构建；空顶点的派生构建明确发布 valid-zero，避免保留旧三角形。Scene 的 renderable snapshot 记录该 revision，变化时重打包并强制刷新 bounds，即使 pointer、数量和 transform version 都相同。

normal/UV0 虽不改变 AABB，也进入 TriangleData，所以必须更新 packing。Tangents/colors/UV1 不参与当前软件 TriangleData，不因此扩大失效。Mesh bounds 仍由 owner 调用 `SetBounds()`，不自动覆盖 importer 或动画的预设 bounds；revision 只是保证已发布的新 bounds 被读取，不替调用方计算它。

revision 不序列化，不充当 Asset revision，也不改变 GPU resource/fence lifetime。新 revision 增加一个 u64 和每个 active renderable 的比较；代价是少量元数据和显式失效纪律，收益是避免重复构建、分配和上传整个软件几何缓冲。

## 正确性边界与未采取的方案

Transform 继续更新 render transform、world-to-local 和 bounds；仅世界 AABB 变化要求 TLAS，局部几何无需重排。active set、mesh pointer、submesh/range 或 geometry revision 变化仍失效两类数据。未迁移的旧 MarkEdited/MarkDirty/MarkStructureChanged 路径保持保守。

栅格材质分类、材质上传和 DXR SceneRayTracingProxy 是其他消费者，仍正常运行。本次没有证明或改变既有 DXR alpha/any-hit 能力；不能根据软件 packing 不重建推断所有加速结构都无需材质更新。同指针源几何发布仍需完成相应 GPU upload，不能把 CPU revision 当作 GPU 已完成证据。

CPU Scene(false) 没有 TLAS buffer，不能稳定 TLAS，也不能承载真实 GPU packing 验收。CPU smoke 限定文档、mutation、源 Mesh 数据及零派生三角形的实际 maintenance dispatch；真正 TLAS/有几何 packing 由 Editor 原生用例核验。没有为测试增加假计数、反射写入口或新全局管理器。

## 原生验收暴露的 snapshot / consumer 身份区别

共享网格 setup 的首次原生验证失败，初始绑定正常，随后 `source_guid` 变空。独立 raw wire 证明源 GUID/slot 和几何 payload 没变，进一步实际 inspection 发现它仍是 MarkerRed/Green、非 checker、factor 正确；`asset.inspect` 则显示资产 unloaded、resident=false、pin count=0，publication revision 已推进。这里空来源身份由 `GetAssetPath(material*)` 查询当前注册映射而来，不直接等于视觉材质丢失。

根因是 Session 的普通 `Ref<Material>` 只拥有一个精确快照，并不表达资产 consumer demand。Trim 可以合法卸载 Registry 的当前发布，旧 Ref 仍能活着，但不再是可通过当前对象索引逆查的资产。插件又清空组件的 durable `_material_guids`，使后续保存依赖这种易失的逆查，构成需要修复的持久身份缺口。

最小修复是在既有成功 CreateAndSave 后，用公开 `BindAssetReference(saved GUID)` 建立 `AssetRef<Material>` consumer，由原 Session map 持有并在 Reset/Clear 释放。绑定 mesh/material 时同时写对应 snapshot 和稀疏有序 durable Asset GUID；来源 GUID 与 Asset GUID 不混用，缺失槽仍用既有 fallback。它表达真实正在使用的消费者，没有新增全局 keep、无限缓存、LoadSnapshot 重读、关闭 Trim 或改变资产保存事务。原先持有的快照已经占用实际资源；这里修正的是 ownership/驻留核算与持久引用，而不是为了性能隐藏维护。

失败 native01/02 与增强 actual/asset 诊断保留。修复后 native04 的独立槽身份、factor、纹理/World文件和22步更新全部通过；native03暴露observer对Light/Camera/Parent请求mesh summary的工具错误，修正请求选择后通过，没有放宽任何断言。

## 验证与效果

证据根目录：`F:/AiluEngine/TestArtifacts/blp2/`。修改前保存 Scene/Mesh/Session 源码和 Engine DLL/hash。`b/scene_0/summary.json`、`a/scene_0/summary.json` 是前后同流 replay：M1 The Shed 双对象原始 socket 流及相同 distinct texture paths、原 World/Camera/2048、真实 End 和完整持久化。这个输入是明确有界子集，原始完整 The Shed 和 M0 失败大前缀不因本测试成为 PASS。

只读 `editor.get_state` 增加现有 Scene 的软件 packing rebuild count 和 unsaved 状态，供真实帧推进前后的观测；这些字段不驱动产品行为。编译、CPU、End/transport、像素、视觉和稳定性能各自记录，数据未建立时不填零或推测收益。

整合 Engine/Plugin/Editor 构建已通过；新CPU测试首次因CCamera命名歧义失败，明确ECS::CCamera后仅窄编测试。实际CPU结果：SceneInvalidation139项、SceneAssetSeparation156项、SceneStreaming351项、EditorSceneStreaming36项均通过。新测试明确GPU/TLAS NOT_TESTED，不能扩大为原生重建验收。

`n/20261212-211406-8c2c34f5/summary.json` 为最终native04。复用现有controller和同一peer，初始155项独立source/wire/Engine绑定通过；22步/66个counter断言通过。material factor、texture replacement、Light、Camera、rename、World各自changed/restored的TLAS和packing增量均0，文档edit递增；两次shared transform只有TLAS各+1、packing0；几何与visibility仍正常重建；keep-world reparent保留structure delta而不重建；metadata noop及stale mesh revision的edit/TLAS/packing增量全部0。

`m2_capture_assertions.json` 独立验证baseline和factor两组三帧连续/finite GBuffer：原红色ROI由1降至0.53725493（PNG显示编码），右侧绿色控制ROI保持[0,1,0]。实际CPU材质factor另已确认0.25，不把显示编码值当线性factor。已保留原生capture，不能据此声称Light/World所有最终光照或DXR alpha视觉认证。

`replay-ab.json` 的40项独立检查通过：相同录制SHA、全部源纹理hash/路径、source→wire→实际Engine的152 triangles/324 loop vertices/两材质/factor、相机配置、帧连续与像素。前后实测如下：

| 指标（inclusive） | before | M2 |
| --- | ---: | ---: |
| Engine report窗口 | 1.281 s | 1.363 s |
| Apply / 12 messages | 1.014 s | 1.045 s |
| 软件geometry packing | 5次 / 5.384 ms | 1次 / 1.094 ms |
| BVH/TLAS rebuild | 5次 / 1.328 ms | 1次 / 1.026 ms |
| 累计triangle打包字节 | 29,184 B | 14,592 B |
| 累计BLAS打包字节 | 6,528 B | 3,264 B |
| SaveCandidate / 13次 | 94.625 ms | 83.023 ms |
| SaveDatabase / 13次 | 22.264 ms | 25.262 ms |
| TrimResidency / 5次 | 11.205 ms | 8.852 ms |
| 1s采样Editor private peak | 4,188,913,664 B | 4,161,212,416 B |

两臂texture cache miss均7、decoded bytes均162,179,756、decoded pixels均29,622,272、文件写均28次/91,726B、累计DB entry写入均104。软件packing次数与累计上传工作降低；完整持久化/实际Trim未被省略。单次Apply反而略高，不能声称端到端加速；采样峰值差别也不是稳定内存收益。

三帧GBuffer字节一致；FinalBlit A/B最大差2/255，等于旧臂A/A噪声，按旧A/A+2e-6通过，非字节一致。原相机请求/曝光/投影/AA/尺寸一致，actual position/VP的最大差4.768e-7，明确在float32舍入界2e-6内。PSAPI峰值是采样下界，GPU预算 unavailable，窗口与帧数不相同，不相加或外推总耗时。

额外复用已构建的 `LightTransportSceneAdapterSmoke` 通过实际Scene的CPU射线hit、transform/normal/material快照回归；StandardSurfaceScene的13项CPU alpha-test/纹理snapshot/transport hit回归通过。后者首次因旧fixture绑定stack Texture违反当前owned-snapshot契约失败，仅将fixture改为MakeRef后窄编通过，生产Material guard未改。它们不是production GPU AS/path-traced image或DXR alpha的证明；这些未测项保持明确边界。

## 可迁移经验

“需要保存”与“某份派生缓存失效”是不同的事实。先列出缓存实际依赖，再迁移可以证明的调用点；保留未知调用者的保守入口。收窄通用脏标记之前，尤其要寻找 pointer 相等却内容变化的路径，否则减少重复工作会同时移除旧代码偶然提供的正确性兜底。明确发布 revision 与 owner 的边界，比到处添加 skip 更容易验证。

## 源码索引

- `Engine/Inc/Scene/Scene.h`、`Engine/Src/Scene/Scene.cpp`：文档标记、失效、Mutation 合并、UpdateBounds、UpdateAccelerationStructures、UpdateGpuScene。
- `Engine/Inc/Render/Mesh.h`、`Engine/Src/Render/Mesh.cpp`：GeometryRevision、source setters、Build/SetDerivedData、Clear。
- `Plugins/BlenderLiveLink/Inc/LiveLinkSession.h`、`Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp`：Apply、UpsertObject/Material/Light/Camera/World/Settings、PublishMesh。
- `Editor/Src/Automation/AutomationSceneService.cpp`：只读实际 Scene 状态。
- `Test/SceneInvalidationSmoke.cpp`、`Test/BlenderLinkValidation/m2_scene_invalidation_*`：独立 CPU/原生行为 oracle；已有 SceneAssetSeparation/SceneStreaming smoke 提供持久化与 streaming 契约回归。
