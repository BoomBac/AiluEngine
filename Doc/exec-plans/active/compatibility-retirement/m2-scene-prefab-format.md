# M2　终止旧 Scene／Prefab 格式的运行时读取

**建议切点**：Scene 以当前 writer 的 V4 结构为准；Prefab 增加独立显式的格式版本，建议首次标为 1。新 Editor、Player、Build 和 Verify 拒绝缺失、过旧或超前的版本。发布前对仍需维护的资产做一次离线升级。本阶段保留通用 asset header 和组件内部已有的独立版本规则。

## 当前为什么还能读旧文件

- [Scene／实体／层级文档](../../../../Engine/Inc/Assets/AssetDocument.h)在 Scene 缺版本时默认 V1。V2 起使用 entity GUID，V4 起支持顶层顺序。当前顶层实体以空 `parent_guid` 表示并写出 `sibling_index`；运行时 Scene 根不需要一条持久实体记录。
- [Scene loader](../../../../Engine/Src/Assets/AssetHandlers.cpp)按版本阈值选路径。V1 用 `_entity_id`、父 ID 和 first-child／next-sibling 链建层级；V2／V3 的顶层顺序由遍历次序补出。仅用阈值也会让高于当前版本的文档进入新路径。
- 当前 writer 以 component payload 的存在性表示有无组件。旧 reader 若遇到序列化的 `_has_*_component`，先信任该 bool。[Prefab 文档](../../../../Engine/Inc/Assets/PrefabAsset.h)直接嵌入相同实体格式，容器目前没有独立 schema 版本。

**仓内就有受影响的资产。** 本次检查 Git 跟踪的 4 个 `.almap`：模板 Main、WaterTest 的 empty_scene 和 Player minimal_scene 均为 V4；[WaterTest/default_scene.almap](../../../../Engine/Res/WaterTest/default_scene.almap) 未写场景版本，有 18 个实体、198 处旧组件标志，并登记在 [Engine 资产库](../../../../Engine/Res/assetdb.alasset)。将它作为真实迁移正例，与 V4 的 [empty_scene](../../../../Engine/Res/WaterTest/empty_scene.almap) 做对照。仓外工程需要另外盘点。

## 实施顺序

1. **先产出可核查的迁移副本。** 复用旧 reader 或固定版本 Editor。保留资产 GUID 和已有实体 GUID；V1 无实体 GUID 时为每个旧 ID 分配一次，持久记录「资产 GUID、旧 ID、新 GUID」映射，重复运行复用同一映射。按原链恢复父子及兄弟顺序；保留附件逆矩阵、实体与组件启用、资源引用、Prefab 局部 GUID 和 override。已无法重建的关系进入拒绝清单。
2. **锁定写出契约。** 正常 Scene writer 输出显式 V4。Prefab writer 输出容器版本、现有 root GUID、局部 row GUID／parent 与规范化的 entity payload。合并 [M1](m1-surfel.md) 已淘汰的键规则，避免第二套迁移工具。已有规范 Scene V4 优先原样通过；一次转换只修改确有格式差异的输入。
3. **在公共入口切断旧读法。** 普通 reader 先检查版本与文档形状，拒绝旧的数字实体 ID、持久化层级链表和序列化 has flags。移除这些历史 DTO 字段、V1 重建、按旧版本补顶层顺序的运行时代码。文档内部用于当前 writer 的存在标志与 ECS 运行时的层级链表各有用途，应分别核对。检查 [实体捕获](../../../../Engine/Src/Scene/EntitySerializer.cpp)、[Prefab Instantiate／Refresh](../../../../Engine/Src/Scene/PrefabSystem.cpp)、[构建资产图](../../../../Engine/Src/BuildPipeline/BuildAssetGraph.cpp)及包验证入口。
4. **处理旧调用与测试。** 将 [V1 反序列化样例](../../../../Test/Test.cpp)、[旧文件重放](../../../../Test/AssetMigrationSmoke.cpp)和[组件／Prefab 用例](../../../../Test/Physics3DSerializationSmoke.cpp)拆成迁移成功、当前格式往返、正常 loader 拒绝三类。仓外旧工程通过迁移副本重新保存、重建包；保留原件可回到旧版本继续使用。

## Acceptance Criteria

- 迁移器对 V1、V2／V3、合规 V4、无版本旧 Prefab 各有样本。核对每个实体的 GUID 映射、顶层及子级顺序、局部变换、组件集合、disabled 状态、资产依赖、Prefab 实例关系及一项可撤销的 override。再次处理同一输入不会重新分配身份。
- 当前格式在 Editor 打开、保存、重开，在 Prefab 实例化／刷新后及重新打包的 Player 中得到相同语义。缺版本、未来版本、旧标记冲突、重复 GUID、悬空 parent 与层级环均有路径／实体诊断；拒绝发生在实体发布之前，既有场景和输入文件保持完整。
- 普通 Engine／Player 不链接旧层级迁移逻辑。旧字段名称只出现在有意的拒绝检查、离线工具、负例或归档文档中。记录受维护资产数量、成功／失败数与失败处置，运行 `build-debug` 和相关 smoke 后更新 [progress.md](progress.md)。
