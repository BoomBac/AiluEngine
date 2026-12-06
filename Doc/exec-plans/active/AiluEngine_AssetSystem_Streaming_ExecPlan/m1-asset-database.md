# M1 — Asset Identity, Database & Storage

> 前置：M0 PASS。此阶段只收敛资产元数据与文件定位。旧 Runtime Object 强缓存仅允许作为 M2 的临时迁移输入，不能把它迁入新 Catalog。

## Purpose / Scope / Non-goals

建立不加载对象也可完整查询的 AssetDatabase，统一 GUID/URI、依赖元数据和子资产 locator；保留原有加载及热重载行为。本阶段不引入驻留 pin、异步新管线或 Scene Streaming。

## Baseline / Relevant Files

Asset.h、ResourceMgr.h/.cpp（LoadAssetDB、RegisterAsset、Rename/Move/Create/Delete/Save、MountProject、UnmountProject、IndexSubAssets、LoadRuntimeManifest）、AssetCommon/AssetDocument、BuildAssetGraph、AssetRegistry、Editor AssetBrowser/Inspector、AutomationContentService、PackageManifest。

## Design / Implementation

### 1. 唯一元数据目录

```cpp
struct SubAssetLocation
{
    Guid _owner_guid = Guid::EmptyGuid();
    String _local_id;
};

struct AssetRecord
{
    Guid _guid = Guid::EmptyGuid();
    String _uri;
    String _name;
    const Type *_type = nullptr;
    EAssetDomain _domain = EAssetDomain::kProject;
    String _source_reference;
    Vector<AssetDependency> _dependencies;
    std::optional<SubAssetLocation> _sub_asset;
};

class AssetDatabase final
{
public:
    std::optional<AssetRecord> Find(const Guid &guid) const;
    std::optional<AssetRecord> Find(StringView uri) const;
    Vector<AssetRecord> Query(const AssetQuery &query) const;
    bool Register(AssetRecord record);
    bool Update(AssetRecord record);
    bool Unregister(const Guid &guid);
};
```

`AssetQuery` 只支持实际需要的 domain/type/URI prefix；无查询 DSL。Find/Query 返回值或明确 owner-scope 只读 view，公共 API 不返回在 rehash/mutation 后失效的持久裸指针。内部索引可复用原容器；GUID → record、canonical URI → GUID、alias GUID → canonical GUID（已有 alias）、owner GUID → child GUIDs。子资产使用实际 owner URI + local locator；不得与顶级 URI 唯一索引冲突，不为它们虚构物理文件。类型查询按现有 type compatibility；结果按 URI/GUID 确定排序。所有修改在 owner thread；跨线程读取给 immutable task snapshot。

元数据结构不得继承 Object 或持有 Ref<Object>、Asset* 依赖。`AssetEditState` 按 GUID 存编辑 revision/saved revision/dirty 标记；M1 使用现有编辑 workflow，M4 用 edit session pin 防止脏资产驱逐。不要通过重建元数据丢失 unsaved revision。

### 2. URI / domain / storage

迁移现有 URI resolver 与 mount config 到具体 `AssetStorage` 职责（可为 AssetSystem 内部对象）。保持 `engine://`、`editor://`、`project://` UTF-8 scheme、native Path、read-only、absolute source reference 边界及合法路径检查；保留 no-project / UI-only / CPU-only / packaged strict 配置。运行时 raw ID 不再混入 Catalog（M2 迁移）。Mount epoch 只在实际 mount/unmount 变化时递增；M3 使用其校验完成事件。

`AssetStorage` 不持有 Runtime Object。它解析 logical URI 到 native Path，查询 cooked payload、DDC、manifest；不得增加一套虚拟文件系统。DDC 与发布产物严格分开；strict Player 不回退开发机 source、写项目 AssetDB。

### 3. 注册、重命名、删除契约

- 加载既有持久资产时，GUID 与 URI 不一致/冲突直接结构化报错；禁止在 load/reload 时自动 Generate 修复身份。只有明确 Create/Duplicate/import 新资产流程可生成新 GUID；旧冲突迁移必须显式、可审计且不覆盖原资产。
- Rename/Move 校验目标域和冲突，在文件操作成功后更新 URI 二级索引；GUID、slot generation、当前对象、依赖不变。失败恢复旧路径及记录；保留 `.almesh` 等 durable sidecar 的原子/回滚规则。禁止通过 unregister/re-register 实现 rename。
- 挂载从现有 AssetDB 读取轻量记录；不为每个资产创建 Object，不触发 GPU 资源加载。项目卸载只移除 project domain，不动 engine/editor；M3 之前保留已有 task drain。
- `Unregister` 元数据操作与 Runtime Registry 移除在 M2 统一协调；不删除文件。磁盘 `Delete` 在 AssetEditor authoring 流程，read-only 拒绝，引用诊断复用已有规则；不能悄悄删除依赖对象或用户文件。

### 4. 依赖信息与 SubAsset

保留 `EAssetDependencyType` 现有 build/update 语义，不将 `kRuntime` 等同于“必须驻留”。复用 `BuildAssetGraph.cpp` 中 typed reference 提取逻辑，提取成 Engine Assets 中可供 Catalog/Build 共用的 CPU-only 函数：输入 typed document，输出 `{guid, origin, dependency_type, requiredness}`，可输出 source file 输入；不建立通用反射遍历框架。M1 先迁移 Scene/Prefab 与 subasset locator，M3 完成 loader 覆盖；同一字段只有一个提取实现，Build 的 strict closure、diagnostic origin 与显式 extra assets 语义保持。

现有 header deps 不完整：初始可只载入 database 基本字段；查询依赖、加载计划或 Build 时读取 typed document、补齐并缓存元数据。依赖查询失败显式返回 unknown/error，不以空列表冒充完整。禁止在启动时为补 deps 加载所有 Mesh/Texture。更新文档/重导入后在 commit 更新 deps 与反向索引，按 GUID 去重、合并 build/runtime flags，不将实体 GUID 当资产 GUID。Build source dependencies 保持原 file locator 语义。

统一 child record：SpriteAtlas sprite、Mesh embedded materials 的稳定 local ID / canonical GUID 与 legacy alias 继续可解析；从已有 CPU manifest/document 索引，不能靠加载 owner payload 才发现身份。支持同 owner alias 多对一，诊断显示 canonical GUID；遇到旧文档缺失 embedded manifest 沿用既有明确警告/strict 拒绝，不猜测新 GUID。不在 Evict 时删除 locator。

### 5. 实现顺序与过渡

1. 创建纯 Catalog、迁移 mount/storage 逻辑，给 Catalog 写入/读出测试。
2. 将原 `_asset_db` 的身份、路径、类型、deps 查询迁到 Catalog；Editor/Build/Agent 元数据查询改用 record。旧 `Asset` 如仍需给旧 Save/Load/handler 使用，**只允许**由旧 pipeline 临时保存 payload/编辑适配，不拥有独立 GUID/URI 索引或作为元数据权威源；M2 删除这个类型/适配。禁止同时持久化两份数据库。
3. 迁移 Rename/Move/Delete/Create/Save 元数据事务与 edit state；统一 subasset locator/alias；保留现有 runtime `_sub_assets` 仅至 M2。
4. 检查 CPU-only 工具、no-project、Unicode 路径、只读 manifest 和重启后 GUID 稳定。

## Validation / Acceptance Criteria

M1 PASS (2026-12-04)：六项验收与 root 最终 diff/source/document review 均通过，证据见 m1-validation.md。

- [x] CPU-only fixture 不创建设备即可按 GUID/URI/type 查完整资产及子资产；查询 deps 不触发 GPU handler，记录 handler 计数 0。
- [x] 10,000 个 metadata record 可查、按域过滤，0 payload；无 AssetRecord 继承 Object 或强引用对象。
- [x] URI/GUID collision 拒绝且旧记录不变；Rename/Move 前后 GUID、Handle、revision 和当前对象不变；磁盘失败回滚；Unicode/path traversal/read-only 行为保持。
- [x] SpriteAtlas、embedded material canonical/legacy alias 未加载时可查；重启和 material slot reorder identity 稳定。
- [x] Build closure（至少 Scene/Prefab/HUD/embedded）与 M0 基线等价，缺失引用 origin 仍正确；strict package/no-project mount/unmount smoke 通过。
- [x] 原有正常 load/save/reload 仍通过；没有新增平行元数据索引；记录尚待 M2 移除的准确桥接名单；build-debug PASS。

## Outcomes / Next

Catalog 是唯一身份源。M2 将临时旧 payload 适配迁走，不能保留为永久兼容层。
