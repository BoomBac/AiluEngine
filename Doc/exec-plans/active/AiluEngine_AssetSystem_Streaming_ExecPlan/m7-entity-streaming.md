# M7 — Entity Streaming Runtime

> 2026-12-09：M7 USER RELEASED WITH GAPS。用户明确放行并授权 M8；原渲染/capture/GPU/固定距离路径性能门槛仍未测，不改写为 PASS。当前阶段见 progress.md / m8-streaming-delivery.md。

> 前置：M6 于 2026-12-08 由用户明确放行（USER RELEASED WITH GAPS，非全部 PASS）。禁止在此阶段修补资产系统以外的缺陷而引入第二资源管理体系。

## Purpose / Scope / Non-goals

基于 M5 场景描述与实体实例化、M4 资产驻留，实现手动请求及距离驱动的按需加载/卸载，支持实体/安全子树/Prefab 实例作为实际调度组。第一版以完整 SceneAssetDocument 内存驻留为前提，不做空间索引、磁盘 scene chunk、动态状态恢复、预测加载、分组内半实例化、渲染系统独立 streaming 分支。

## Baseline / Relevant Files

M4 AssetRef/Acquire、M5 EntitySerializer::InstantiateEntities、SceneAssetDocument、Scene/SceneMgr、SceneLifetimeReference、EntityReference、Component/PrefabSystem、Application resource/scene tick、GraphicsContext/RenderPipeline、Player/Play startup、BuildGraph typed references。GPU scene/TLAS 结构变更位置以 M0 实际审计为准。

当前分组索引、配置校验、bounds 烘焙与调度实现统一位于 `Engine/Inc/Scene/SceneStreamingSystem.h` 和 `Engine/Src/Scene/SceneStreamingSystem.cpp`。
纯文档入口为静态 `BuildGroupIndex` / `ValidateDocument` / `BakeGroupBounds`；持久数据继续复用 SceneAssetDocument，不存在独立 streaming document。

## Design / Implementation

### 1. 持久配置与 group index

复用 SceneEntityDocument，追加可选的 streaming 配置字段（缺失时 AlwaysLoaded），场景级 `_streaming_enabled = false`（旧场景行为完全一致）。新增字段走反射 codegen 与现有 scene schema 兼容规则。仅需：

```cpp
enum class EStreamingPolicy : u8 { kAlwaysLoaded, kDistance, kManual };
struct EntityStreamingSettings
{
    EStreamingPolicy _policy = EStreamingPolicy::kAlwaysLoaded;
    AABB _world_bounds; // serialized/baked world-space group bounds, with explicit validity flag
    bool _bounds_valid = false;
    f32 _load_distance = 100.0f;
    f32 _unload_distance = 130.0f;
};
```

默认距离是调试参数（引擎场景单位），不宣称实际项目比例。设置保存于 group root；其他成员继承组策略，不允许冲突策略。普通 scene root 是不加载/卸载的特殊根。分组规则固定：scene root 的每个一级普通实体及完整子树是一个 group；无后代的独立实体即单实体 group；一个 Prefab 实例必须整体位于同一 group（若身份/层级跨组，拒绝该组 streaming 配置，保持全量 eager）；不按 mesh/material 相似性分组，不创建新的 Group GUID。group ID = root entity persistent GUID，索引 `{entity GUID -> group root GUID}`，数组保存文档索引、parent/child hierarchy、依赖集合。未加载实体没有 ECS slot/placeholder；查询从 index/document 获取。

第一版仅支持明确标记的安全静态组（Tag/Transform/Hierarchy/PersistentId/StaticMesh 及审计确认完全无运行态的纯静态组件）；脚本、刚体/Collider、动画、运行时 UI、音频、相机、环境/全局光源、GI/特殊 volume、动态 gameplay 状态默认不允许自动或手动卸载，保持 AlwaysLoaded。不能通过“没有 Rigidbody”自动判定安全。若新增或未知组件无法证明 stateless，拒绝设置并返回具体组件/GUID；组内任一不安全成员使全组 AlwaysLoaded 或配置错误，不 silently 部分加载。首版不做运行时 reparent/mutate streaming 组；明确拒绝改变组结构的 runtime 操作并提示非目标，不影响普通 AlwaysLoaded 实体。

Bounds 在 Editor save/build 前用实际有效的几何 local bounds × world transform（包含子树成员）烘焙为 group AABB；不用加载 Mesh 取得 runtime distance bounds；streaming-enabled build 校验 finite、nonempty、load_distance ≥ 0、unload_distance > load_distance、有效 group membership，失败可定位 GUID。Manual 组不要求有效 AABB。运行时只读 baked bounds；编辑 Transform/mesh 变更后标脏，在保存/构建前重新计算。若不能取得真实 bounds，不虚构零包围盒，拒绝 Distance 配置。

### 2. Owner / API / State

`SceneMgr`（或其现有每 runtime Scene 的 owner）拥有 `SceneStreamingSystem`，每个 streaming runtime scene 一份状态；构造显式传入 document pin、AssetSystem、SceneLifetimeReference。不独立全局 singleton、不让 SceneAssetDocument 持有 scheduler；`SceneMgr` 在已验证的 safe point tick，关闭场景时 stop/cancel/dispose。Editor 编辑场景保持全量；Play/Player 从完整编辑快照/磁盘 document 直接建立空 Scene，仅先实例化 AlwaysLoaded 组与 scene-level HUD/global state。不能先全量实例化再删除。Player startup ready 必须包含 AlwaysLoaded 组及当前有效 source 已请求的初始必要区域，第一版 startup 允许既有明确加载等待/进度，不能误报加载成功。Play clone 使用最新编辑未保存内容。

```cpp
enum class EEntityStreamingState : u8 { kUnloaded, kQueued, kLoading, kReady, kLoaded, kUnloading, kFailed };
struct StreamingGroupEntry
{
    Guid _root_guid;
    Vector<u32> _document_indices;
    EStreamingPolicy _policy = EStreamingPolicy::kAlwaysLoaded;
    AABB _world_bounds;
    EEntityStreamingState _state = EEntityStreamingState::kUnloaded;
    u64 _request_generation = 0u;
    u32 _manual_request_count = 0u;
    bool _distance_desired = false;
    // 请求持有已去重的 Required dependency pins；Loaded 后由组件接管。
};
struct SceneStreamingBudget
{
    u32 _max_concurrent_groups = 8u;
    u32 _max_entity_creations_per_frame = 32u;
    u32 _max_entity_destructions_per_frame = 64u;
    f32 _integration_budget_ms = 1.0f;
    f32 _scan_interval_seconds = 0.2f;
};
```

AssetLoader 自己的并发/集成预算由 M3 管理，不把所有 asset jobs 算作 group jobs。Scene budget 是逻辑 ECS integration 的软时间上限 + 正常 group 计数上限；group 不可拆分，若单组超过计数/时间预算且本帧尚未处理任何组，允许处理这一个 group，记录 oversized/overrun；不得因此永远饥饿，也不得宣称严格实时上限。卸载同规则。每帧 consume completions / schedule / integration / destroy；距离全量扫描按 0.2 s 运行，可用 fixture 手动 tick；不建 spatial hash/BVH。`AlwaysLoaded` 不接受卸载请求；手动加载可为 Distance 组增加独立需求，不覆盖其他请求。请求由 session/token owner 持有，重复 release 不下溢；`Manual` 只看 manual_count；Distance desired = distance_desired || manual_count > 0；AlwaysLoaded 恒 true。取消释放其 demand，不强制卸载其他用户仍需要的对象。

```cpp
// API sketch; retain these semantics, avoid synonyms.
class SceneStreamingSystem final
{
public:
    StreamingRequest RequestLoad(const Guid &entity_guid);
    void ReleaseRequest(StreamingRequest request);
    void SetSourcePosition(const Vector3f &position);
    void ClearSource();
    void Tick(f32 delta_time);
    StreamingGroupSnapshot Query(const Guid &entity_guid) const;
    SceneStreamingStats GetStats() const;
};
```

首版仅一个有效 streaming source（Player character/camera 或显式 override，由 SceneMgr/调用者提供，禁止内部隐式找 arbitrary camera）；无 source 时 Distance demand 为 false，不能把 world origin 当成有效源，manual/AlwaysLoaded 正常。对 AABB 使用 point-to-AABB shortest distance squared；`distance <= load_distance` 置 true、`distance >= unload_distance` 置 false、中间保持原值。手动需求/AlwaysLoaded 优先，其后距离由近到远、GUID tie-break；避免重复排序无关所有实体。未加载 group priority 不是视觉可见性/遮挡判定。

### 3. Load 流程（全组原子）

```
Unloaded -> Queued -> Loading -> Ready -> Loaded
                      |          |
                      +-------> Failed (explicit retry)
Queued/Loading/Ready -- demand lost --> Unloaded (invalidate generation, release pins)
Loaded -> Unloading -> Unloaded (actual destruction complete)
```

1. 请求到来/距离进入，group desired=true，Unloaded→Queued，记录 request generation。重复请求只改变 demand；从 M1/M5 typed document extractor 获得组 Required direct deps，canonical GUID 去重。不要直接遍历 BuildGraph 全闭包或把 OnDemand 一并加载；间接依赖由 AssetSystem 负责。
2. Loading：在 group 预算内逐组 Acquire Required pins，AssetSystem 合并实际 owner tasks；group 不起 IO worker，不维护全局 resource refcount。保持 pins 直到 Ready/取消/失败。M3 依赖图/CPU-GPU ready 为唯一权威。等待 status 由 owner tick query 或 completion queue 更新，不 callback mutate Scene；携带 weak scene lifetime、group/request generation。失败保存错误/依赖链，不每帧重试；新的显式请求/Retry 可以重试，距离离开后再次进入允许新 generation。
3. Ready：只有所有 Required 资源可用、scene epoch/generation/demand 仍有效才进入预算队列。以 `EntityLoadContext` 调用 M5 `InstantiateEntities`；在 owner safe point 一次提交整组，保留原 GUID、local hierarchy、sibling order、Prefab membership、enable flags。实际 ECS handle 重新分配，禁止复用 stale handle；`EntityReference::Resolve` 返回已存在实体，未加载时 invalid，不隐式 load。
4. Loaded：组件/真实 owner 持有必要 AssetRef；释放临时 group pending pins。不要让 Scheduler 永久重复持有所有依赖；若某组仅由 group 持有某必要资源，则必须在 M5 确认其实际 owner 并转移，不能静默释放。Registered group index 继续保留，正常 render/physics/system 无 streaming flag 分支。

### 4. Unload / Cancel / Reentry

- 当 demand=false 且 Loaded，先安排 Unloading。在 ECS jobs join、前一帧 render reader 已退出或确认为独立快照的安全点调用现有 `RemoveObject(root)`；它是 pending recursive delete，不等于立即销毁。等待 `DeletePendingEntities` 完成，确认 root 与所有组 GUID 均不在 active index，才标 Unloaded。组件析构释放 pins，资源 eviction 由 M4 自行处理；不调用 `AssetSystem::Evict` 强制卸载共享资源。
- 删除前 demand 恢复可取消尚未发出的 remove；已经提交 pending delete 不尝试取消旧 ECS 销毁，等待完成后以新 generation Queued。保证无重复 GUID、无状态误判。父子始终同组，不允许父销毁但子仍标 Loaded。
- Queued/Loading/Ready 取消：增加 generation，丢弃待实例化结果并释放本组 pins；AssetSystem 决定共享 task 是否仍有其他需求。迟到 completion 不访问已销毁 Scene、不复活 group、不改变新 generation。
- 场景切换、退出 Play、project unmount、shutdown：stop tick→invalidate scene epoch→释放请求/pending pins→Scene 正常 teardown/retired queue→已有 CPU render join→对象/GPU retirement。不得捕获裸 Scene* 在 worker 回调；不得额外全局 WaitForGPU 或修改 frame pipeline。

### 5. 更新点与性能约束

在 M0 已确认的 Application/SceneMgr 更新顺序中，在 asset owner integration 之后且 ECS/renderer 安全点调度实体变更，优先复用 Scene BeginUpdate/EndUpdate 与现有 mutation queue；不能仅凭函数名判定安全。若当前帧旧 render 正在读 Scene，延迟到既有 join，而不是建立新屏障强制所有帧串行。每帧批次结构变更合并一次 scene structure revision 通知和 GPU Scene/TLAS dirty invalidation；现有 acceleration structure 需等实际更新后使用。测量 streaming tick、component creation/destruction、deferred scene updates（Transform、Bounds、GPU Scene、TLAS）、frame spikes；不能只计 scheduler 自己的 CPU 耗时。对于不需的 path tracing/TLAS 仍保持原 feature opt-in，不能关闭它掩盖 regression。

## Validation / Acceptance Criteria

- [ ] streaming disabled/旧无字段场景：正常全量加载；Editor 编辑模式完整，Play/Player 启用时只创建 AlwaysLoaded 与当前请求组，没有先全量 clone；SceneDocument 查询未加载实体仍可用。
- [ ] 手动加载独立组、重复请求/释放、资源失败/retry；未加载 GUID Resolve invalid，重新加载同 GUID 新 handle；组内 hierarchy/local transform/sibling/Prefab membership 正确。
- [ ] 距离 AABB 与滞回：进入/边界/中间保持/离开、无 source、跳跃快速往返；Manual/Distance 叠加保持共享需求；非法 bounds、动态组件和冲突配置明确拒绝。
- [ ] 共享 Mesh/Material 的两个组：卸载一个不影响另一个，全部卸载后 M4 grace/trim 能真实回收；独享资源可驱逐；取消 loading/ready 不创建 stale 实体；scene switch 和 pending-delete reentry 无 UAF/重复 GUID。
- [ ] 2k 实体 fixture：固定相机路径，active ECS 数仅等于已加载组之和 + always-loaded；group 并发/正常计数预算不超限，单 oversized 有记录且最终加载/卸载；每批结构变更合并，所有更新成本可观测；无 worker ECS mutation / hidden synchronous load。
- [ ] 真实渲染 capture：加载/离开/返回视觉与全量场景对应对象一致，GPU debug-layer 无新增错误；CPU/GPU retirement drain 后无泄漏；build-debug PASS。

## Outcomes / Next

M7 核心实现和必要 CPU 回归已完成：M7 261 项检查与三个相关既有回归通过；实际 2048 ECS 实体/40 实体 oversized 组、共享资源驱逐和 Play 旧版本/匿名资源绑定均有证据。
详细构建、失败记录及最终身份见 [m7-validation.md](m7-validation.md)。本轮无前台测试，无真实 capture/GPU/固定距离路径性能验收；M7 保持 IN PROGRESS，不进入 M8。
