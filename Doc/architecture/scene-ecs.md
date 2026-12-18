# Scene and ECS Architecture

## Purpose

本文档描述 AiluEngine 当前 Scene、Entity、ECS、hierarchy、persistent identity 和 render-facing data 的边界。

主要入口：

- `Engine/Inc/Scene/Scene.h`
- `Engine/Inc/Scene/Entity.h`
- `Engine/Inc/Scene/Components/`（领域定义）和 `Engine/Inc/Scene/Component.h`（兼容入口）
- `Engine/Inc/Scene/TransformSystem.h`
- `Engine/Inc/Scene/EntityReference.h`
- `Engine/Inc/Scene/PrefabSystem.h`

## Scene ownership

`ECS::TerrainComponent` persists terrain identity and instance configuration through the shared EntitySerializer/Prefab path.
Heights belong to TerrainAsset; translation-only instance queries and the CPU foundation contract are described in [terrain.md](terrain.md).

`Scene` 当前拥有一个 ECS `Register`，并承担 entity 生命周期。

核心职责包括：

```text
Entity create/remove
ECS component storage access
Hierarchy
Persistent entity GUID
Scene root
Dirty/edit/structure revision
Prefab instance data
Scene commands
Update integration
```

## Entity identity

必须区分：

```text
ECS::Entity
```

和：

```text
persistent Guid
```

`ECS::Entity` 是运行时 handle/id。`Scene/EntityTypes.h` 保存实体/组件 ID、常量和原有 index/generation packing helper，
不依赖 Register 或 ComponentManager。System、Register 和模板实现仍由 `Entity.h` 提供，SystemView 借用原系统数组并返回 span。
Scene 的 streaming budget/settings/group 值合同由 `Scene/SceneStreamingTypes.h` 提供，不要求包含完整 AssetDocument。

`Scene/ComponentTypes.h` 保存组件注册声明、稳定名称/FNV 标识和 `DECLARE_COMPONENT`，复用 EntityTypes 的运行时 ID 类型，
不包含默认组件。Physics2DComponents 只包含这份注册合同及自身值类型，保持现有目录。
默认组件定义位于 `Scene/Components/` 的 13 个领域头：Core、Mesh、Camera、Light、Environment、GI、Animation、Physics3D、Script、Audio、Terrain、Vfx、Sprite。
`Scene/Component.h` 只聚合这些族和 ID 合同，并保留原全局 Render 类型 using 供兼容；内部消费者直接包含实际需要的族，公共头不依赖聚合入口。
各族不相互包含。Mesh/SkeletonMesh/RenderTexture 的组件引用使用前置声明，资源实现消费者显式包含对应资源头。
Camera、PostprocessSettings 等按值成员保留完整定义；AssetDocument 的跨领域值成员和 inline 方法仍显式依赖所需族及其真实资源值合同。
组件实现及唯一运行时组件注册表仍归 Component.cpp，不因头拆分增加注册或改变首次使用分配协议。
`Scene.h` 不包含默认组件聚合；`GetAllStaticRenderable() const` 在 Scene.cpp 中返回 `Vector<StaticMeshComponent>` 副本，
保持原有按值查询语义。调用方实际消费返回的 vector 时应包含 `Scene/Components/MeshComponents.h`（旧聚合入口亦保持兼容）。

渲染提取在 `ScenePrimitive::_entity_identity` 保留完整的 64-bit ECS handle（index + generation）；
原 `_entity_id` 仍为部分 GPU/skinning 路径使用的 32-bit index，不能作为跨帧对象身份。
Surfel CPU static feature 使用 Scene 现有的 weak lifetime token 区分场景实例、克隆和地址复用；当前 reference 点集按接受顺序使用固定索引，
不维护旧 GPU placement 的 slot/generation 映射。
`Scene::LifetimeReference() const` 是逻辑 const 的弱身份访问，仍须在 owner thread 或同步的帧边界使用，不能视为并发 Scene 访问接口。

Persistent GUID 用于：

- save/load；
- stable reference；
- rebuild 后保持 identity；
- cross-system persistent lookup。

不要把 runtime entity integer 序列化为长期稳定 identity。

`Scene` 维护 GUID → Entity index，并提供 identity validation/repair。

System type IDs are allocated through one exported Engine function. A module-defined System must share that allocator with built-in
systems; an inline module-local counter can overwrite a built-in slot when an EXE registers its own PrePhysics System. These are
runtime schedule IDs, independent of persistent component names or entity generations.

## Scene root and hierarchy

Scene 具有显式 scene root。

Hierarchy API 包括：

```text
Reparent
Detach
IsDescendantOf
SetEntityEnabled
```

结构修改应通过 Scene 提供的 API，以便同步：

- hierarchy links；
- structure revision；
- edit revision；
- dirty state；
- dependent systems。

`CHierarchy` keeps a runtime-only last-child cache so appending many siblings remains O(1) after the cache is
initialized. The cache is derived from the serialized first-child/next-sibling links and is rebuilt on first append
after scene load; it is not part of the persistent scene format.

不要绕过 hierarchy API 直接改 component link，除非当前系统内部实现明确要求这样做。

## Revisions

当前至少存在：

```text
_structure_revision
_streaming_structure_revision
_edit_revision
_dirty
```

用途不同：

- structure revision：实体/组件/hierarchy 等结构级变化（包括 streaming 集成）；
- streaming structure revision & `NonStreamingStructureRevision()`：将流送驻留集成与真实用户结构编辑拆分开，`QueryStructureDelta` 在 `BeginEntityMutation`/`EndEntityMutation`/`TouchStructure` 边界记录增量变更队列供 UI 等读取方合并与局部更新；
- edit revision：用户可观察编辑变化；
- dirty：需要保存或重新处理的状态。

Document ownership and software acceleration invalidation are separate. `MarkDocumentEdited()` increments the edit
revision and marks only an explicitly owned editing instance's linked asset modified. `InvalidateGeometry()` requests
software triangle/BLAS packing and TLAS maintenance; `InvalidateTlas()` requests only TLAS maintenance. Legacy
`MarkEdited()` / `MarkDirty()` remain conservative and request geometry invalidation as well. `_dirty` is the software
packing flag, while `_has_document_edits` and saved/edit revisions describe unsaved authoring state.

Mutation scopes accumulate document, edit, structure, software geometry and TLAS effects independently. Successful
ordinary commits merge edit revision once; streaming commits preserve actual render invalidation and streaming/structure
revision without marking the editing document. `EndEntityMutation(false)` requires the caller to have restored actual
ECS state first: it discards pending effects, not entity/component changes. It is not an automatic rollback operation.

新增缓存或 read model 时，应选择正确的 revision，而不是默认每帧 rebuild。

## Update responsibilities

`Scene` 当前还包含：

```text
FixedUpdate
script updates
LateUpdate
render transform update
bounds update
camera update
acceleration structure update
GPU scene update
pending delete
scene command processing
```

这是当前实现事实，但不是“任何新 scene-related 功能都应继续加入 Scene”的理由。

## Render-facing data

`Scene` 当前还拥有部分 GPU/ray-tracing-oriented 数据，例如：

```text
scene mesh data buffer
BLAS buffer
TLAS buffer
BVH nodes
triangle offsets
```

这属于现阶段较强耦合区域。

栅格 Scene primitive 缓冲容量由 `RenderConstants::kMaxScenePrimitiveCount` 限制。软件光追 TLAS 使用独立的
`RenderConstants::kMaxSoftwareRayTracingPrimitiveCount` 输入上限；静态网格子网格边界框数超过该上限时，Scene 清空 CPU/GPU TLAS、跳过 BVH 构建并记录一次警告，该场景不提供软件光追 TLAS。

新增 renderer-only cache 前先判断它是否可以存在于：

- Renderer；
- SceneRenderData；
- SceneRayTracingProxy；
- render subsystem；

而不是默认成为 `Scene` 新成员。

`UpdateBounds()` still inspects active StaticMesh membership, mesh/submesh identities, render transform versions and
world bounds each preparation. Local geometry packing is independent of transforms and material/light/camera values.
The renderable snapshot also tracks Mesh `GeometryRevision()` so same-pointer positions/normals/UV0/indices or derived
data publication cannot retain stale software data. Changed geometry forces bounds refresh even when count/transform
versions match; transformed AABB changes alone invalidate TLAS. Inverse transform caches continue updating separately.
Mesh source owners remain responsible for `SetBounds()`; the runtime revision does not recalculate imported/skinned bounds.
This revision is runtime metadata and is not serialized or used as an asset revision. DXR and raster material extraction
remain separate consumers; software packing flags do not disable their normal updates.

`SceneRenderPreparation` preserves stable material-table indices and requests GPU capacity for the complete accumulated CPU table,
including its default entry. Each fenced `FrameResource` slot grows its material buffer geometrically from the legacy 512-entry
initial capacity, before extraction publishes bindings/recording begins. Growth creates a replacement buffer owner rather than
resizing an older native version; existing recorded/native ownership retains earlier versions through their normal completion.
The frontend upload byte limit is checked before allocation/casting, and `GPUBuffer::SetData` continues rejecting out-of-range writes.

## Global wind contract

`ECS::WindGlobalComponent` (Environment component family, `Ailu.ECS.WindGlobalComponent`) persists the scene-level wind configuration and round-trips through `SceneEntityDocument` (`_has_wind_global_component` / `_wind_global_component`), prefab refresh/revert, cloning and streaming rejection. `Scene` owns the lightweight runtime `WindFieldSnapshot` and exposes it through `Scene::GetWindFieldSnapshot()`.

The owner-thread scene update lifecycle keeps wind state without a separate manager: `Scene::Update` advances integrated advection (`cur_advection += normalized_direction * speed * dt`) and integrated gust phase (`cur_gust_phase += gust_frequency * dt`) once; `LateUpdate` refreshes component parameters without advancing twice when `Update` already ran, and `PrepareForRender` performs a zero-delta refresh. Non-positive or non-finite `dt` keeps current values while making previous/current deltas zero. With no active `WindGlobalComponent` (missing, component/entity disabled or `_enabled == false`), the snapshot clears to `_has_global_wind = false` and zero speed/deltas.

`EvaluateGlobalWind(const WindFieldSnapshot &, const Vector3f &world_pos)` is a platform-independent pure-math CPU query returning instantaneous wind velocity (base wind plus gust and light spatial perturbation) and turbulence scalar for CPU particle consumers. It uses only snapshot values and never reconstructs wind by `time * speed`.

`FoliageComponent::_wind_strength` is the only local wind field and scales the amplitude response to the scene-global wind. Foliage materials use `_HeightScale`, `_WindStrength`, `_WindFlutter` and `_WindSpatialFrequency`; the retired material/component direction and speed properties are not serialized.

## SceneMgr

`SceneMgr` 管理：

- active scene；
- runtime scene；
- temporary scene；
- play/simulate mode；
- retired runtime scene。

Scene 切换与 render thread 生命周期相关。

Physics3DSystem owns the per-Scene World and full Entity → body mapping; SceneMgr borrows its Physics3DRuntime from EngineRuntime.
CPU-only Scenes can explicitly EnablePhysics3D. Cloning creates an empty world/map/command state; component identity is unchanged.
Simulate snapshots local transforms by full Entity, so deleting/reusing an index does not restore the wrong actor. Exit restores only
surviving original entities, clears 3D bodies/commands/velocities and resets interpolation; newly created entities remain.
Scene switching first exits the prior simulation mode. Runtime and temporary retirement queues preserve all borrowed Scenes until
the existing RenderPipeline recording join; Scene::Shutdown explicitly clears physics before SDK teardown, even with external refs.
Current transform/input/time restrictions and the component-local physics persistence/migration contract are recorded in [physics3d.md](physics3d.md).

删除/替换 scene 时不能只看 main-thread ownership，还需要确认上一帧 render 已不再引用旧 scene。

## Prefab

Prefab instance information 属于 Scene 持久状态。

`SceneTagComponentDocument::_prefab_entity` persists the entity's Prefab-local GUID separately from its Scene GUID.
Scene capture/load preserve this membership together with `SceneAssetDocument::_prefab_instances`, so property overrides,
revert and apply still identify the same Prefab row after a Scene reload. A missing field defaults to an empty GUID;
legacy files remain readable, but a membership already lost by an older save cannot be reconstructed from names or Scene GUIDs.
Prefab definitions clear source instance membership when capturing their rows; their own row GUIDs remain authoritative.

Scene loading and Prefab instantiation share the document-to-component conversion for Camera, PostprocessVolume and SkeletonMesh.
Camera restores the automatic texture mip bias flag. SkeletonMesh retains the authored mesh GUID and material slot order, including
unresolved slots. Prefab refresh uses the same conversion when rebuilding missing components and preserves existing component overrides.

涉及 prefab mutation 时要同时检查：

- hierarchy；
- entity GUID；
- scene edit revision；
- serialization；
- temporary prefab scene；
- save/apply workflow。

## Serialization

Scene 的持久化表示通过 asset document 体系完成。

当前 `SceneAssetDocument` 具有显式 scene format version。

修改 Scene/Component 持久结构时：

1. 不要只修改 runtime struct；
2. 检查 document；
3. 检查 reflection/generated serialization；
4. 考虑旧版本迁移；
5. 保留 stable entity GUID。

`SceneCameraComponentDocument` persists the legacy `_fov_h` field alongside the reflected
`PhysicalCameraSettings` value. Missing physical-camera data keeps the settings defaults (`LegacyFov` and
`LegacyManual`), so older scenes preserve their projection and exposure behavior. Camera persistence uses the
`SceneCameraComponentDocument` JSON/FArchive path; old documents omit new fields and retain defaults. The reflected settings value
serializes its mode enums as their underlying byte values so scene document serialization does not depend on the
runtime enum registry having initialized first.

`SceneAssetDocument._game_ui_asset_guid` declares an optional screen-space HUD widget asset for the scene. It is
not an ECS component: the scene owns the asset reference, Play-mode scene cloning copies it, and `GameUIService`
instantiates/releases the HUD with the runtime scene. Older scenes without the field load as "no HUD".

## Current pressure point

`Scene` 当前职责很重。

新增逻辑时使用以下判断：

```text
Does this define entity/scene state?
    yes → Scene/ECS may own it

Is it only a render cache/view?
    yes → prefer rendering subsystem

Is it an editor-only representation?
    yes → prefer Editor

Is it asset/import state?
    yes → prefer asset subsystem
```

不要因为“可以从 Scene 访问到”就把数据放进 Scene。

## Change checklist

修改 Scene/ECS 时检查：

- persistent GUID；
- hierarchy；
- dirty/edit/structure revision；
- serialization；
- prefab；
- play mode clone/runtime scene；
- temporary scene；
- script references；
- render thread lifetime；
- renderer caches。

## Local fog volume persistence

`LocalFogVolumeComponent` is a reflected optional component with enabled, Box/Sphere shape, extinction density,
RGB scattering albedo and normalized-local edge fade. Entity document snapshots/load, prefab instantiate/refresh/
property revert, generic entity cloning and Inspector registration retain fields and component enabled state.
Old scene documents lacking `_local_fog_volume_component` load with the component absent.
Render-only upload, froxel resources and temporal caches belong to `VolumetricFog`, not Scene.

Prefab refresh temporarily instantiates snapshot entities. It reacquires the original `PrefabInstance` pointer
following a temporary instantiation because the instance vector can reallocate; override checks follow that pointer.

Physics3D documents capture only persistent configuration. Entity duplication resets velocity/force/torque while generating new
entity GUIDs; runtime Play clones preserve entity GUIDs and rebuild their World/body state. Prefab physics refresh and property revert
operate per field, including component enabled state, so a mass/material override does not block other configuration updates.
The component identity strings remain `Ailu.ECS.CRigidBody` and `Ailu.ECS.CCollider`.

## Retired Play scene ownership

SceneMgr owns runtime and retired Scenes with Ref. RenderPipeline invokes ReleaseRetiredRuntimeScene after joining any previous
render recording and clearing the temporary scene reference; clearing the owning retirement containers then releases Scene and component/material owners. CPU scene deletion does not imply GPU completion: existing RHI packets
and resource retirement retain native allocations until their submission fences complete.

## Independent Scene render preparation

Scene::PrepareForRender is an owner-thread boundary for an independently owned Scene. It executes zero-delta transform, post-animation and
render-data phases, refreshes render transforms/bounds/acceleration data, and flushes completed entity work. It does not run scripts, advance
the application/game clock, update Scene cameras or change Camera statics. VFX preview uses this boundary after bounded fixed-step simulation;
ordinary SceneMgr gameplay scheduling retains its existing LateUpdate order. The owner keeps completed Scene state stable through capture recording.

Automation reparent recovery uses `Scene::RestoreHierarchy` with a same-Scene command snapshot. It restores genuinely unparented entities, exact sibling insertion position, local transform and attach matrix. The owner validates parent/sibling generations and adjacency before mutation; stale insertion points fail explicitly instead of falling back to SceneRoot. Ordinary Reparent/Detach retain their existing root-fallback behavior. Restoration preserves child subtrees and authored enabled flags, recalculates inherited enablement and advances structure revision.

Scene::DiscardUnpublishedEntity is a narrow owner-thread rollback boundary for a new entity before any update/render observes it. It requires a leaf with only the four initial authoring components, no pending deletion (including ancestors), and valid hierarchy unlinking; it updates GUID/hierarchy ownership through normal Scene facilities and invalidates structure/render data. It does not process another entity's pending destruction. Its caller retains full Entity/Scene identity and may use it only during failed synchronous creation, never for ordinary Undo or a later recovery attempt.


## Scene asset and independent instances

SceneAssetDocument is the registered persistent asset; Scene is an independent ECS instance with its own GUID index, revisions, systems/worlds and GPU caches.
SceneMgr owns opened editing instances plus their document identity pins/exact immutable document snapshots. InstantiateDocument can create multiple independent
instances from one document. Hot reload publishes document data only; it cannot silently overwrite running or dirty editing state.
EntitySerializer::BuildSceneDocument captures a specified instance; InstantiateEntities preflights and restores full or subset documents from a borrowed
ResolvedAssetSet. Required parents must be in the subset or already valid in the target Scene; incomplete strict subsets fail before mutation. Eager legacy
loads retain GUID/hierarchy repair rules in memory, and legacy format normalization remains dirty for the next explicit Save All upgrade.

MarkDirty on an owned editing instance records document edits even when no edit-revision increment accompanies a property edit. Only an explicit successful
SceneMgr save acknowledges the captured instance; Play cannot save over the source document. Editing instances and Registry documents have separate lifetimes.
With streaming disabled, Play clones the current editing snapshot, including unsaved values, exact retired asset versions and procedural resources. It reuses the common component
runtime reset, retains disabled component states, creates independent GPU scene buffers/caches, and does not copy borrowed editor command pointers.
Simulate and temporary Prefab workflows keep their original owners and explicit mutation/save boundaries.

## Entity streaming runtime

SceneAssetDocument has an optional `_streaming_enabled` flag, default false, and optional root EntityStreamingSettings. Existing scenes remain eager.
SceneAssetDocument remains the sole persistent Scene document. Transient group descriptors and the pure BuildGroupIndex/ValidateDocument/BakeGroupBounds
operations live in SceneStreamingSystem.h/.cpp (with batch `BakeBoundsOptions` sharing one document entity/children index across groups); saving and CPU-only build validation use these static functions without constructing a scheduler.
SceneMgr owns one SceneStreamingSystem for its active streamed Edit/Play instance, the immutable full-document snapshot/identity pin and a weak Scene lifetime.
Engine hosts keep Edit Scenes eager by default. An opted-in Editor host opens streaming-enabled documents as partial Edit Scenes while retaining the complete document snapshot;
Save overlays loaded entity state and subtree tombstones onto that complete document. Enabled Play captures this merged editing snapshot and restores only demanded groups into an empty runtime Scene;
Player's OpenPlayerScene loads the document directly, avoiding an eager editing instance. Startup explicitly waits for initial demanded groups or fails.
Streaming Play borrows its still-owned editing source as a read-only snapshot, validates edit/structure revisions before each integration, and copies the
source's selected Mesh/Material/Sprite bindings only into actually created consumers before instancing runtime materials. This preserves exact retired
mesh selections and anonymous procedural bindings without cloning unloaded ECS or creating a second strong asset cache. A changed/expired source fails explicitly.
Player chooses the authored MainCamera as its source; other hosts explicitly set/clear one source through Streaming(). An absent source creates no distance demand.

Each top-level entity and its complete subtree is one atomic group keyed by the root's persistent GUID. A pure document index resolves unloaded members
without allocating ECS placeholders. Only safe Tag/Transform/Hierarchy/PersistentId/StaticMesh subtrees can unload. Scene defaults apply to these subtrees;
known serialized dynamic content or a meshless inherited Distance subtree stays AlwaysLoaded with a required-resident reason. Explicit unsafe streaming,
unknown components, conflicting child configuration, invalid required baked distance bounds and Prefab membership crossing groups are rejected. Capture additionally checks
actual ECS component type IDs, so a runtime-only component omitted by document serialization cannot accidentally become streamable. Save capture bakes bounds
from actual instance mesh bounds and authored hierarchy matrices; runtime uses the baked bounds without loading a mesh for distance queries.

The scheduler borrows the existing AssetSystem, prepares Required typed dependencies through RequestLoad/QueryLoad, retains request pins and checks exact
published versions before integration. It performs no IO or ECS mutation in workers. Manual tokens are independent demands; distance uses point-to-AABB
hysteresis with periodic scans. SceneMgr batches creation/destruction at BeginEntityMutation's existing render/ECS join, preserving GUIDs, hierarchy and
authored sibling order. An optional EntityLoadContext joins this outer mutation while retaining per-group rollback. Loaded consumers own prepared asset
bundles; the scheduler releases its temporary ownership. RemoveObject remains pending deletion; Unloaded is acknowledged only after every group GUID is gone.
No streaming unload forces AssetSystem eviction or GPU idle. CPU joins and existing fence retirement remain separate.

Entity count and integration time limits are soft group budgets: a first oversized group may proceed, with recorded overrun counts. Diagnostics expose
request/group state, scheduler time, actual creation/destruction time and the total subsequent Scene LateUpdate cost (not isolated per-subsystem timings).
Runtime and streamed Edit Scene hierarchy APIs reject reparenting/deleting streamed atomic members outside integration. Edit mode protects each streamed subtree so hierarchy edits cannot cross into unloaded roots; field edits remain available. Direct ECS/component mutation remains an
owner API responsibility and must not bypass this static-group contract. Editor mode retains loaded optional roots with owner request tokens and uses a runtime-only minimum one-million-unit unload radius. M7 runtime/visual acceptance is tracked in its active ExecPlan.

Streamed Edit capture merges its complete snapshot with loaded atomic subtrees and deletion tombstones. Missing live rows inside an already loaded
subtree are removed, including transactional child replacement; unloaded subtrees retain their original rows. Streaming integration advances structure/render
invalidation without creating authoring edits or acknowledging real unsaved changes. Asset-backed Edit materials retain ordinary Editor references; only
Play integration creates private runtime materials. Temporary Scene editing suspends/resumes the coordinator. Simulation requires a complete Edit Scene,
and Play cannot clone a partial instance while disabling streaming is still draining the remaining roots.

Prefab restoration bundles are associated with actual live entity handles in the existing Scene ownership collection. Refresh replaces these consumer entries;
shared group ownership survives Unpack or reparenting until every relevant actual consumer is destroyed. Temporary restore probes borrow the prepared union
without becoming Scene-lifetime demand. Failed partial Refresh may conservatively retain its latest current+incoming union until another refresh/deletion.

`Scene::RetainAssets` may associate an explicit nonempty owner channel with each live entity. Replacement and null-bundle release affect only
that entity/channel pair, preserving other component or GUID-only prepared bundles. The empty channel preserves ordinary per-entity replacement;
empty owners with an empty channel retain the existing Scene-global append behavior. Nonempty channels require explicit live consumers.
Channel strings and destination capacity are prepared before ownership replacement. Entity destruction, rollback and Scene clear release every
channel only after the associated components are destroyed. Channels are runtime ownership metadata, not serialized scene state or a new pin authority.
An unloadable plugin creates escaping prepared bundles through Engine's exported `CreateResolvedAssetSet` factory; their shared control-block
destructor must outlive the plugin. `RetainAssets` still keeps that same prepared owner and does not clone streaming preparation/acknowledgement state.

Asset preparation uses the single EngineRuntime-owned AssetSystem. Noncreating typed handles resolve exact retained versions; synchronous Load returns explicit residency demand.
Scene/Prefab bundles keep their existing owner-group pins and exact versions independently of the diagnostics UI/Agent. Metadata diagnostics and unloaded inspection never
instantiate a Scene or acquire entity dependencies. These API/diagnostic changes do not add an entity-streaming scheduler or change scene persistence.

### Streaming authoring and diagnostics

SceneAssetDocument optionally persists SceneStreamingBudget (default policy, concurrency, creation/destruction counts, integration time, scan interval and default load/unload distances), named configuration groups and root exceptions. The default policy is AlwaysLoaded and streaming remains disabled for old scenes. EntityStreamingSettings defaults to Inherit. Legacy explicit policies 0/1/2 and their explicit distances retain their meaning; Inherit uses value 3. Pure inherited settings are omitted, while explicit AlwaysLoaded and custom-distance exceptions survive serialization. Disabling streaming selects eager loading while retaining dormant settings. Root identities, membership and settings remain validated while disabled; enabling additionally validates actual streamable components and required bounds. SceneMgr transfers the captured budget to the runtime coordinator. Runtime budget overrides do not mutate the authored document and cannot change its resolved default policy.

Policy precedence is a root's explicit exception, its named configuration group, then the Scene default. A configuration group contains values and root GUIDs, without merging their atomic lifecycle or bounds; each subtree schedules independently. Children inherit their top-level root. Effective snapshots report the source, configuration group and required-resident reason. Required Mesh assets with missing/unusable bounds remain actionable validation errors; the safety fallback does not hide capture failures or actual runtime-only components omitted by serialization. No automatic spatial partition is performed.

SceneStreamingAuthoring is the shared Editor service for complete authored-state validation, settings, named groups, batch field patches and explicit bounds rebuild. Selection normalizes descendants to top-level roots and deduplicates them. Empty mutation selections are rejected. Candidate state is fully validated before mutation; a failed or unchanged operation does not dirty the Scene or add history. Batch patches preserve unspecified per-root fields. Restore Inherit clears policy and custom-distance exceptions while retaining derived bounds. Derived bounds-only rows are not genuine exceptions and do not prevent ordinary root deletion/reparenting; explicit exceptions and configured membership must be removed before incompatible hierarchy edits. Prepared document restore and scheduler integration use the existing validated entity-mutation transaction, which permits attaching/removing configured roots internally; callers of that owner API remain responsible for its validation contract.

Scene Settings is a native Dock window whose first settings section is streaming. It provides Scene defaults/budgets, centralized group membership and batch root exceptions. ObjectDetail shows a compact effective/mixed summary and opens Scene Settings. Native edits use the existing g_pCommandMgr history; Automation uses its existing command adapter over the same business functions. One operation stores one whole authored-state command, whose expected-state comparison supports consecutive Undo/Redo. A dedicated streaming authoring revision invalidates value-only views without rebuilding them for unrelated runtime updates. Capture and CPU-only Build validation reuse SceneStreamingSystem's pure group/bounds/validation functions; authoring inspection never creates an unloaded ECS placeholder. EntitySerializer rejects capturing a partial streaming runtime as a complete authoring document, in addition to SceneMgr's editing-instance Save checks.

Scene Streaming is a native Dock panel with low-frequency value-only group snapshots, manual demand tokens, retry, dependency diagnostics and a distance-source freeze. It releases its own demand on close/instance change. Group/member/dependency GUIDs, effective policy/distances, request generation and failure messages come from the coordinator; document entity count, actual ECS count and loaded dependency count remain scene-local. Asset resident/pin/retirement data comes from the existing AssetSystem diagnostics and remains global.

Actual host source and debug source override are separate. Host updates continue during freeze. Clearing the override resumes the current actual source; with neither source present, distance demand is absent. Override revision guards prevent an old panel/session from clearing a newer override. No source operation pauses AssetSystem or creates another scheduler.

The active streaming coordinator remains SceneMgr-owned. Automation runtime operations check the Scene instance ObjectId and weak lifetime, not only its persistent asset GUID. Manual load requests remain independent demand; request unload releases only the caller's token. Await-ready is a nonblocking poll and reports ready only after actual group integration. Source/build/CPU evidence and native visual/GPU acceptance remain distinct in the active ExecPlan.

### Hierarchy restoration across deferred removal

`Scene::RestoreHierarchy` restores the captured local transform and surviving sibling position. Pending-delete siblings stay in the physical chain until the normal Scene deletion safe point;
restoration ignores only those nodes when checking the original live neighbor relationship, then inserts without destroying or draining pending entities.
A moved, replaced, missing or pending original anchor/parent is still a conflict. This supports reverse Undo of a transaction that creates and reparents several entities while retaining the existing GPU/resource lifetime boundary.
