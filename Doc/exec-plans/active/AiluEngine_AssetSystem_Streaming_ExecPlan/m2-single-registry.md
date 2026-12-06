# M2 — Single Runtime Registry & Publication Transaction

> 前置：M1 PASS。此阶段完成所有权收敛；同步加载必须可用。M3 再处理真正异步调度。

## Purpose / Scope / Non-goals

删除重复对象缓存、统一当前版本访问与发布事务，移除全量资源 LUT 重建；非资产对象回归实际 owner。暂不自动 eviction，不做 shader/mesh/texture 数据布局重构。

## Baseline / Relevant Files

M0 持有者矩阵、M1 Catalog。Asset.h、AssetCommon.h（IAssetHandler）、AssetHandlers.cpp、ResourceMgr.cpp（RegisterAsset、RegisterResource、ReloadAsset、LoadSubAsset、RebuildResourceLookups）、AssetRegistry.cpp、AssetRef、所有 M0 识别的 consumer、FileWatcher、Memory Debug。

## Design / Implementation

### 1. 单一 current cache 和 slot

保持现有 slot/Handle 类型与 generation。`AssetSlot::_current` 是唯一系统级当前版本缓存，建议沿用 `Ref<const Object>` 作为读快照约束；编辑路径通过明确 edit session 得到允许编辑的对象，不使用全局 const_cast 规避生命周期。可变 Material 等现有业务契约需要审计，不宣称所有 Resource 不可变。Slot 至少保存 `_guid,_current,_artifact_key,_revision,_requested_revision,_slot_generation,_state,_last_error`。M4 再加 pin。

Handle 对应 canonical GUID + slot index/generation；不存在的 GUID 可以由 SoftAssetRef 表达，但不自动伪造 Catalog 资产；查询未知 GUID 返回 invalid/missing。Unregister 在同一临界区使旧 generation 失效（不得等到 slot 重用才失效），清理索引、dependent、current 后才允许 reuse。Registry 停止后 Handle 不得访问悬空 registry；owner drain 保证无并发销毁，使用一个系统级 lifetime guard 让遗留 Resolve 返回空；M4 明确晚析构。

`AssetRegistry` 保留锁保护线程安全读；变更 owner-only。不得在 `_mutex` / slot mutex / db mutex 中调用用户回调、执行 handler 或释放最后一个可能触发其他系统的 Ref。把旧引用移到局部 retirement batch，锁外释放；GPU native retirement 继续现有路径。事件携带 `{guid, old_revision, new_revision, reason, state}`；事件调用者是 owner，不在锁内。

### 2. Handler candidate 接口（替换旧 Scope<Asset>）

```cpp
struct SubAssetLoadResult
{
    Guid _guid;
    String _local_id;
    Ref<Object> _object;
};

struct AssetLoadResult
{
    Ref<Object> _object;
    AssetArtifactKey _artifact_key;
    Vector<AssetDependency> _dependencies;
    Vector<SubAssetLoadResult> _sub_assets;
    String _error;
};
```

`IAssetHandler::Load(const AssetLoadContext&) -> AssetLoadResult`（M3 在此之上拆 Prepare/Integrate）；Save context 使用 `AssetRecord` + 已持有 `Ref` snapshot + storage，而非 `Asset*->_p_obj`。Handle metadata 和 artifact key 分离。现有类型专属 loader 复用，不逐类型重写算法。禁止 handler 直接 RegisterResource/Asset/Publish、改当前 cache、发事件；子资产候选放 result，临时 generated data 只由候选持有。导入源/sidecar 的必要写入留在明确 authoring 路径；runtime candidate 不悄悄修改源文件。M2 允许 owner-only 同步依赖加载，重入检测并拒绝循环；M3 移除递归 public Load。

### 3. 唯一 commit 事务

所有初次加载、reload、Create/Import 已有对象、程序化 durable asset publish 使用唯一 `CommitCandidate`：

1. 校验 metadata identity、expected type、generation、完整 owner group 子资产列表、alias/URI collision、依赖元数据、ready 条件；任何失败不修改当前数据。
2. owner thread 在固定 lock order 下准备所有 Catalog/Registry 更新及增量索引变更，commit owner/child slots、deps/reverse edges、artifact、revision；外部读者不能在事务中观察 owner/child 不一致（同一 registry transaction read gate；需跨多项一致读的使用者取 group snapshot）。
3. 将旧 snapshot 移出锁；然后发一次 group event/batch 及必要的单资产事件（不得产生重复发布通知）。监听者此时查询 URI、owner、child、deps、current 必须看到同一提交状态。失败不推进 published revision，不通知 success。Listener 触发下一加载/修改只能入队，不允许重入 commit；允许查询状态。
4. 刷新与 revision 相关的 Material shader/texture、descriptor/PSO、Editor preview 等，保留 exact old refs 直到不再使用；不要让旧 pointer 指向新对象或原地破坏旧版本。

不创建 transaction framework；一个明确私有函数即可。M2 同步请求也走此事务。过渡异步调用如果未迁完，只允许投递 owner queue，由 owner 调用同步管线并在 owner 回调；禁止旧 worker 直接 mutate。M3 将真正 prepare 移到 worker。

### 4. 增量查询与反向索引

删除 `_global_resources`、`_lut_global_resources`、`_lut_global_resources_by_type`、`_sub_assets`、旧 `_object_to_asset`/`_sub_asset_guids` 强缓存和全量 RebuildResourceLookups。必要的 object ID → `{canonical GUID, revision}` 非 owning index 只针对 current，commit/evict/unregister 增量变更；旧 snapshot 若需 identity 从自身稳定 tag/明确上下文获得，不将 stale object ID 错映射为 current。M0 确认无消费需求的索引直接删除。

元数据遍历 `AssetDatabase::Query`；resident 枚举 `AssetRegistry::QueryResident` 返回轻量条目（handle、state、revision、stats），确需对象才 Resolve snapshot；Editor 资源选择器查询 catalog（不因资产未加载而隐藏），FileWatcher 查询 shader metadata/source reverse dependency，必要时只 reload resident；Debug 不永久持有对象。逐个注册不得扫描所有资产。类型索引若需要，按类型插删；无实际频繁需求则明确按需 query 扫描，不能在加载热路径全量扫描。

### 5. 非资产资源 owner 迁移

按 M0 清单逐项迁移：默认白/黑纹理及基础 Mesh/Material 由现有内置资源 owner 持有（没有合适 owner 才添加一个小 `RenderDefaults`，由现有 runtime 初始化/销毁，不新 singleton）；CloudTex 由 VolumetricClouds 持有；Editor billboard/font/icon 由对应 Editor 服务持有；临时资源仍归 RG；程序化对象归创建的组件/系统。真正需要持久化的 procedural mesh/probe 走 authoring Create/Commit，不使用假 URI。

禁止建立 `RuntimeResourceRegistry` 作为新 owning pool。Debug 浏览器若需非资产资源仅记录弱引用/现有 memory tracker id，按快照读取，失效可过滤。注册调试名称不改变对象生命周期。关闭/切换 project 时 builtin 资源不误释放，Editor shutdown 顺序保持。

### 6. 迁移顺序

1. Registry 测试、generation、统一 commit、handler result（先测试 Mesh/Texture/Material/子资产，再迁全类型）。
2. 旧 `Asset` 的 Save/Editor/Build 调用改为 record + snapshot；删除 `Asset::_p_obj` 及旧 metadata adapter。
3. 按 owner 清单迁所有 `RegisterResource`；普通加载/查询均由 Catalog → Handle → Resolve；将依赖路径改为相同 commit。
4. 删除旧 owning pool 和全量 rebuild，保留 M3/M4 所需极少 API 迁移壳（转发到 Registry，非缓存；明确名单）。不能以新旧容器同时保持强引用作为“迁移完成”。

## Validation / Acceptance Criteria

- [x] 搜索确认无 `_p_obj` 长期资产持有、`_global_resources`、`_sub_assets` 独立强缓存、`RebuildResourceLookups`，所有旧 runtime raw ID owner 已迁移。
- [x] 新旧版本测试：V1 snapshot 持有期间发布 V2，Handle Resolve V2、旧 snapshot V1 仍合法；失败 candidate 不污染 V1/metadata/child，事件在完整 commit 后只触发一次。回调中查询无死锁。
- [x] Unregister 立即使旧 handle 无效；slot reuse 不会复活它；Rename 保持 generation；owner/child/alias 的发布和失败一致。
- [x] N=1k/10k 注册/移除的索引操作计数为线性规模，不调用全量重建；不以总耗时绝对值声称 O(N) CPU（容器本身可能 logN）。
- [x] Mesh/Texture/Shader/Material/Scene/Prefab/SpriteAtlas、各 Handler smoke、Editor default resources、FileWatcher、GPU/渲染 smoke、Player package 基线通过；没有新增常驻 owner；build-debug PASS。

## Outcomes / Next

M2 结束时只有 Registry 管理 registered current；暂时不自动驱逐，M3 统一异步、M4 加 pin。遗留的薄转发接口须在 M6 清零。


M2 PASS (2026-12-05): validation, root review and limits are recorded in m2-validation.md. STOP; M3 remains user-held.
