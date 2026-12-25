# Asset System Architecture

## External texture preparation

EXR metadata admission and pixel decode share OpenEXR validation. Single-part flat scanline/tiled images with 1..4 full-resolution channels
decode directly into linear RGBA32F; multichannel inputs require RGB, optional alpha defaults to 1. Single-channel inputs retain replication into
RGBA. HALF/FLOAT/UINT are converted numerically to FLOAT; deep/multipart and subsampled channels reject. Each file uses zero internal codec
worker threads because AssetLoader already owns bounded concurrency. OpenEXR is a private static build dependency; no Blender runtime is required.
Texture importer version 3 invalidates cached artifacts from the previous TinyEXR decoder.

AssetLoader owns external texture preparation tickets in its existing Impl/TaskGroup. Requests copy native path, import settings,
expected source SHA-256 and mount epoch; CPU workers acquire stable read leases, check source proof and return immutable TextureArtifact data.
The default kSha256 policy requires and verifies the caller's exact digest. Explicit kReadLease is preview-only and requires an empty digest:
it keeps the stable read lease, file identity before/after, header/shape/reservation checks and returns no claimed hash proof.
The explicit full-resolution kComputeSha256 policy acquires a new snapshot by hashing before/after decode on the worker and returns a verified digest;
it does not retroactively prove equivalence to an earlier unhashed preview. Status exposes source_hash_verified separately from the digest.
They never create GPU resources or capture Plugin objects. Admission limits running tasks to four and preview estimated workspace plus retained
artifacts to 768 MiB. Originals, including batches mixed with charged originals, retain the 256 MiB policy. A known request above its applicable
budget can run alone up to 2 GiB; its exclusive reservation prevents later small admissions until retired. Ready previews release temporary
workspace on owner collection and charge pixel/subresource capacities, the artifact object and 64 KiB overhead until release/cancel; original Ready
artifacts keep their workspace reservation. The immutable estimated peak is separate from the current reservation. Estimates do not bound codec
internals, allocator-retained free pages, common process initialization or caller-owned copies retained after Release. Unmount/shutdown cancel and
drain worker ownership before teardown.

A queued preview may be bypassed by at most four newer preview admissions before it becomes a drain barrier for later previews. Ordinary originals
remain eligible under the existing budget/concurrency rules, including when a caller retains an earlier Ready original. The barrier bounds preview
bypasses, not wall time or interference from ordinary original traffic; it never revokes Ready reservations. Cancellation/release removes the barrier.

External preparation status also carries completed-ticket steady-clock microsecond observations: owner request setup, admission wait,
pool wait, worker elapsed and completion-to-owner wait. Admission includes owner tick cadence and workspace/concurrency limits;
pool wait includes dispatch/enqueue overhead. Each worker installs a private CpuDiagnosticCollector for source decode, both source hashes,
preview decompression/resize, mip filtering and artifact packing, restoring the previous thread-local collector on exit. Immutable measurements
cross the completion queue; only the owner updates cumulative loader diagnostics and records `texture.prepare.*` into its active collector.
Worker subphases nest inside worker elapsed. Cumulative sums include collected failures/cancelled workers, survive ticket Release and overlap
between tasks; they are not an additive preview-ready wall partition. The Live Link status RPC exposes these cumulative observations.

DecodeExternalPreview creates a separate bounded image before mip generation; Live Link Preview requests a longest edge of 512 pixels.
Integer-ratio RGBA8 reductions use area averaging: typed sRGB RGB is decoded through an immutable table, accumulated in linear light and encoded once;
alpha and linear data remain numeric. Other formats/nonintegral ratios retain DirectXTex filtering. The area kernel differs from the old triangle kernel.
For integer WIC RGBA8 previews, scheduling estimates 16 bytes per source pixel, 64 per output pixel, one source-file-sized allowance and 16 MiB
fixed headroom. Other filtering/format paths and originals keep the legacy estimate; preview reservations have a 128 KiB minimum.
Measured 1024/2048/4096 square scanline HALF ZIP/DWAA EXR to 512 previews reserve 20 bytes/source pixel, 64 bytes/output pixel, one source file and
32 MiB fixed headroom. OpenEXR decodes directly into one RGBA32F image; other EXR codecs/types/shapes/sizes, tiled inputs and originals keep legacy headroom.
DecodeExternal retains full-source behavior. The Plugin creates/uploads resources on the owner thread, checks readiness and publishes
revision-checked snapshots under the same GUID for refinement. Material consumers are explicitly replaced after publication.
Refined Material copies use Engine's CreateInstance so their shared ownership control blocks remain callable after Plugin DLL unload.
Preview-only deferred assets and failed refinement block explicit saving of originals. Present progress after geometry readiness is a
scheduling signal, not proof of SceneView pixel correctness or earliest visible frame.
The Plugin retains a weak preview snapshot in pending metadata until all material consumers are replaced. Save guards match actual
Scene material texture pointers against these snapshots, including snapshots no longer current in Registry after partial publication.
Commit marking retains records referenced by these old consumers; unused superseded records do not block readiness or saving.

## Full-sync residency observation batches

AssetSystem owns owner-thread BeginResidencyObservationBatch/EndResidencyObservationBatch tokens. Nested tokens coalesce ordinary unbudgeted
TrimResidency observation; publication, dependency updates and dirty/pin protection remain immediate. Ending the last token requests one normal
scan at the next stable Tick, never from a notification callback. Force and enabled payload-budget paths keep their existing observation/eviction behavior.
Grace observations restart across a batch so demand changes cannot reuse an old unused timestamp. Unmount/shutdown clear tokens; token IDs are not
reused within the owner lifetime and stale/duplicate End calls are no-ops. The batch delays observation, not publication or GPU fence retirement.

Live Link holds a batch from accepted FullSyncBegin until End is applied, preview geometry has presented and pending preview material bindings finish.
Failure, reset, disconnect and scene/mount invalidation release the scope. Original refinement starts only after this same preview-ready condition.
The first Begin attempt in a LiveLinkSession consumes the cold opportunity; only Preview mode uses it. Cold source identities are batch ID + normalized
path + recipe, with batch-owned FILE_SHARE_READ leases, no source/snapshot-reuse SHA and no cross-batch reuse facts. Later synchronization and deltas
use strict proofs; pending material payloads carry their own policy so a post-End delta cannot be resolved under cold keys.
Deferred authoring may explicitly register an unverified external source for this transient preview. It cannot be saved until a verified original is
republished. Material textures and generated World maps acquire full proofs on the worker after preview readiness; World keeps the same asset GUID.
Ordinary Full Transfer remains strict. No on-disk asset schema or wire protocol is changed by these transient policies.

## Purpose

本文档描述 AiluEngine 当前 asset/resource 系统的所有权和接口。

本文记录当前源码的所有权与接口；构建、运行和里程碑验收证据由对应 ExecPlan 维护。

主要入口：

- `Engine/Inc/Framework/Common/AssetSystem.h`
- `Engine/Inc/Assets/AssetEditor.h`
- `Engine/Inc/Assets/AssetCommon.h`
- `Engine/Inc/Assets/AssetDatabase.h`
- `Engine/Inc/Assets/AssetStorage.h`
- `Engine/Inc/Assets/AssetReferences.h`
- `Engine/Inc/Assets/AssetRegistry.h`
- `Engine/Inc/Assets/AssetDocument.h`
- `Engine/Inc/Assets/AssetArtifact.h`
- `Engine/Inc/Assets/DerivedDataCache.h`
- `Engine/Inc/Assets/AssetHandlers.h`

## Conceptual layers

当前可以按以下概念理解：

```text
Source / Asset Document
        ↓
Importer / Handler
        ↓
Artifact / Derived Data Cache
        ↓
Runtime Object
        ↓
AssetRegistry slot / revision / handle
        ↓
Consumers
```

`AssetSystem` 横跨这些层次，当前作为 orchestration facade 存在。

`AssetSystem.h` 只暴露公共契约和类型化薄模板，具体 Database、Registry、Storage、Editor、Loader 及 ImportSetting 使用前向声明。
Handle、发布事件、加载请求、Catalog 与 Storage 值类型分别位于 `AssetHandle.h`、`AssetPublicationTypes.h`、`AssetLoadTypes.h`、
`AssetCatalogTypes.h` 和 `AssetStorageTypes.h`；原子系统头继续包含这些契约，保留原有类型与回调别名。
`AssetRef.h` 依赖 Handle/Residency，不再引入 Registry 实现。`AssetRegistryLifetime.h` 单独提供既有 read gate、owner 与 acquire epoch 合同，
Material 的 inline 版本检查使用该合同；Handle 释放与 Registry shutdown 协议不变。需要具体子系统操作、ImportSetting、Mesh/Texture 等完整定义的消费者自行包含对应头。
AssetCommon/Artifact 保留既有公共值及 handler 契约，不再通过 Facade 传递 IParser；它仍是 Engine 接口，并非独立的二进制 SDK 契约。
这些头依赖约束不赋予调用者修改 Catalog、runtime 对象或图形状态的权限。

Facade 的实例状态由一个地址稳定的 `Scope<Impl>` 持有，完整定义位于私有 `Engine/Src/Assets/AssetSystemImpl.h`。
Impl 按原顺序内嵌 Database、Registry、Storage、Editor，并持有原 `Scope<AssetLoader>`，其余私有队列、容器和状态也位于 Impl。
只有 Facade、既有 Loader/Editor 协作实现与白盒测试访问入口包含该私有头。析构先停止、排空并释放 Loader，再清理 resolver/singleton，
最后按原声明逆序销毁 Impl 状态。Handle/Ref 的字段、Registry weak lifetime 和 Resolve 路径不经过 Facade/Impl。

## Asset document

Terrain CPU snapshots and immutable native payloads use the same Catalog/Registry/loader/authoring path; see [terrain.md](terrain.md).
Layer textures remain typed OnDemand package dependencies so CPU-only terrain loading does not create graphics resources.

Asset document 是可持久化的资产描述。导入配置由 `Framework/Interface/ImportSettings.h` 定义，不需要完整 parser 或资源类。
Scene streaming 的共享值合同位于 `Scene/SceneStreamingTypes.h`；其序列化实现在 `SceneStreamingTypes.cpp`，其余文档非模板序列化实现在
`AssetDocument.cpp`。光源文档的 ApplyTo/ApplyLightTo/CaptureFrom 同样位于该 CPP，完整 Enum/StaticEnum 实现依赖不再由文档头直接传播；
字段、schema 版本与旧光源迁移顺序不变。文档头不再包含 JsonArchive/SerializeSpecializations/Type，直接使用这些设施的消费者需包含实际头。

典型内容包括：

- header / guid；
- import or editor data；
- Scene document；
- component document；
- graph document；
- probe data 等。

Document 是长期格式的一部分。

修改 document 时必须考虑：

- version；
- backward compatibility；
- migration；
- reflection/generated serialization。

## Artifact

Artifact 是 import/derived 结果。

`AssetArtifactKey` 当前包含：

```text
source hash
import setting hash
dependency hash
importer version
artifact version
```

Artifact container 具有：

```text
magic
container version
type
artifact version
sections
cache key
```

因此 importer 行为或二进制布局变化时，应考虑 importer/artifact version，而不是仅删除缓存解决。

glTF static mesh import bakes node transforms, reflects Z into engine coordinates, and reverses each TRIANGLES index triple
when the node world transform has nonnegative determinant. Negative-determinant nodes already cancel the Z reflection.
This keeps geometric winding consistent with inverse-transpose transformed normals and the renderer's default clockwise/back-cull contract.
Missing/requested normals and UV tangents are generated from the converted geometry; tangent handedness includes the reflection.
TRIANGLE_STRIP/FAN remain explicitly unsupported and skipped. Mesh importer version 6 invalidates cached pre-fix mesh geometry;
the mesh artifact layout and authoring document format are unchanged.

FBX bounds are computed after vertex deduplication from each final nonempty submesh's indices. The bounds list contains the overall AABB followed by
one AABB per compacted submesh in the same order, including material slots that only reuse vertices from other submeshes. Existing 0.01-unit bounds
padding is retained for both static and skinned imports. Importer version 6 invalidates the earlier incomplete bounds; no artifact layout change is required.

## AssetRegistry

`AssetRegistry` 当前提供 runtime stable slot/handle 语义。

核心概念：

```text
AssetHandle
AssetSlot
slot generation
revision
load/update state
dependencies
dependents
Publish
```

消费者应优先通过稳定 handle/revision 感知对象替换，而不是长期缓存任意 raw pointer 并假设资产永远不变。

`Publish` 表达“新的 runtime object 成为该资产当前版本”。Registry `_current` 是 registered assets 唯一的系统级当前版本强缓存；
消费者保留的 `Ref` 是具体版本快照。Handle 默认 Resolve 返回 const 快照；显式 mutable snapshot 仅改变读视图，不授予跨线程修改权限。
`ResolveGroup` 使用同一 lifetime/read gate 取得 owner/children 的一致快照，`CommitGroup` 在该 gate 内安装整组版本并返回待退役 Ref 与事件。
元数据登记使用 `CommitMetadata`，保留已有 current/revision，批量新增 identity、同步依赖或注销旧 child。锁内不执行用户回调或对象析构。
current ObjectId→GUID/revision 索引增量维护，不扫描重建全库；Unregister 立即使对应 generation 的旧 handle 失效。
共享 Registry lifetime 在 owner 销毁后让逃逸 handle 安全失效。旧 Ref 仍保持原对象，GPU backing 继续遵守既有 RHI fence retirement。

## AssetSystem

### CPU payload diagnostics

Runtime asset owners implement `ICpuPayloadProvider` (`Framework/Common/CpuPayload.h`) as an optional secondary capability.
AssetSystem samples only `AssetRegistry::QueryResident` entries, temporarily retains exact Objects and deduplicates shared objects before calling the provider.
Catalog asset/child counts and cooked-payload counts remain metadata counts; they are not loaded-object sizes. Object rows expose process-local ObjectId separately
from persistent GUID. Captures perform no load, serialization or GPU wait. Coverage notes distinguish known subsets from unavailable measurements; referenced
assets, allocator/Object overhead, GPU backing and driver memory are excluded. Shared Widget nodes are claimed once per capture via `CpuPayloadContext`.
Generated defaults and the non-Object default Font belong to their concrete owners and are excluded from this registered-asset collector. A lower asset payload
number after that ownership boundary changes is not by itself a process-memory reduction. See [memory allocation](memory-allocation.md).

### Catalog, Storage and payload ownership

`EngineRuntime` owns the existing `AssetSystem` instance. AssetSystem owns Catalog (`AssetDatabase`), Storage, Registry and its concrete
Engine authoring entry `AssetEditor`, plus one concrete `AssetLoader` request coordinator; it has no payload adapter or parallel global/subasset owning pool.

- Catalog is the sole authority for persistent GUID/URI/type/domain/name/source metadata, child owner/local identity, aliases, dependency completeness/edges
  and editing revisions. It also holds transient per-reference source metadata beside dependency edges; this is not serialized into asset documents
  or a second dependency index.
  URI, owner children, aliases and reverse edges are derived indices. All Catalog queries and mutations require its owner thread;
  query results are value copies and metadata queries do not materialize runtime Objects.
- Storage owns mounts/roots, DDC, manifest/cooked-payload locations. It owns no asset identity or runtime Object. Explicit init/project-mount configuration
  supplies these paths; `Storage()` exposes read-only access.
- `AssetLoader` owns in-flight requests, task-owned metadata/prepared inputs, completion queues and unpublished candidates. It does not own another current-version cache.
- `AssetLoadResult` owns an unpublished candidate Object, observed document identity/type, dependency/artifact/import-setting state and complete child candidates.
  All 22 handlers return this result. Handlers do not publish, register or write source documents during Load.
- `CommitCandidate` validates owner/children/aliases, expected slot/request/published versions and dependencies, stages only affected Catalog nodes and installs
  the Registry group. Failure retains the previous metadata/current versions. Document-only registration uses the same local staging discipline and Registry
  metadata batch, without allocating payloads. No complete Catalog copy or additional runtime owning service is introduced.

Browser/pickers enumerate Catalog records, including unloaded assets. Loading resolves a canonical owner; child loads resolve that owner's complete published
group. `GetHandle` canonicalizes on the owner thread and otherwise performs noncreating Registry lookup; `GetHandle(...).ResolveMutableSnapshot()` by GUID returns an exact version Ref.
`GetHandle(...).ResolveMutableSnapshot()` by URI reads Catalog and requires the owner. `Ref` keeps an exact version; an `AssetHandle` creates no residency demand.
`AssetRef` holds a registered identity and an explicit RAII owner-group pin. It has no unregistered weak fallback or temporary raw pointer helper;
`Resolve()` returns a const exact snapshot, while `Get()` / `ResolveMutableSnapshot()` explicitly acquire a mutable snapshot without granting mutation/thread permission.
Neither resolution nor copying an existing pin performs IO. Persistent unresolved fields retain their GUID separately from valid runtime residency.
Creator-owned procedural resources use explicit `Ref` fields, mutually exclusive with their registered source.

`AssetSystem::Acquire<T>` is owner-only, obtains a canonical owner-group pin and requests the same nonblocking M3 pipeline.
`Load<T>` waits through that pipeline and returns an owning AssetRef on success; `LoadSnapshot<T>` returns an explicit exact version for audited fixed-version consumers.
`PinAsset` only obtains registered demand, without starting IO. Alias/child identity stays on the reference while demand belongs to its Catalog owner.
Standard-heap control records contain atomic counts by Consumer, Dependency, InFlight, EditorDirty, EditSession and ExplicitKeep.
Copy/move/reset/destruction operate only on that independent record; unmount/unregister/shutdown inactivates it before slot reuse.
New pin creation requires owner affinity. Worker copies/releases never access Registry or Catalog; Handle resolution versus shutdown retains the existing drain contract.

### Asset diagnostics and automation ownership

`AssetSystem` is the sole runtime facade, owned by EngineRuntime; the former ResourceMgr/ResourceSystem aliases and header are removed.
`GetHandle<T>(GUID/URI/ObjectId)` is noncreating. Consumers retain exact snapshots explicitly; no facade API returns a borrowed raw asset pointer.
Runtime publication remains private to the coordinator/authoring paths. Consumers subscribe through facade publication listeners;
only the Test-only `AssetSystemTestAccess` friend exposes the Registry to fault-injection fixtures.

`GetAssetDiagnostics(false)` copies Catalog metadata and Registry state/residency only: no Object resolution, asset IO, pin acquisition or GPU query.
The explicit payload capture waits for pending CPU render readers, then measures only already-resident exact versions and weak retired versions.
It does not wait for GPU completion. Shared Objects/buffers are counted once; owner-group resident/evictable counts are distinct from registered identity counts.
CPU/GPU totals are covered logical payload subsets with explicit unknown counts; RHI pending-retire availability is separate from logical payload coverage.
Load observations belong to the canonical owner's Registry slot and contain no payload references. A physical loading attempt records its reason and steady-clock
latency from acceptance through queue/dependency waits and owner integration to Ready, Failed or Cancelled. While a new attempt is pending its duration is unavailable.
Ready-version reuse and additional waiters sharing a flight do not restart that clock. Child/alias diagnostics expose their canonical owner's observations;
eviction preserves them, while identity removal/reuse resets them. Authoring a preconstructed object alone does not constitute a loading attempt.

Asset DDC hits require a real lookup and successful type-specific artifact hydration; missing/unusable artifacts count as misses. Valid owner completions carry worker
observations back to Registry; Clip integration reports its owner-side lookup. Superseded completions cannot update a new generation/slot/mount. Counts accumulate
for that registered owner, including consumed lookups in failed attempts. Forced reimport, Cooked payloads, durable .almesh source and absent cache/fingerprint
perform no DDC lookup and add no count; before the first observed lookup the values remain unavailable. Shader/PSO/driver caches are separate domains.
These diagnostics do not advance publication/residency epochs or add render-path work. Payload totals are not process memory or physical GPU residency.

The Memory Insights Assets tab stores diagnostic values and a selected GUID, never permanent payload snapshots. Explicit refresh captures payloads;
filtering/selection only read those values and already-known Catalog dependencies. Retry owns a bounded ticket set that is released on completion/closure.
`asset.query` and unloaded `asset.inspect` stay metadata-only. Resident inspection may temporarily retain the exact current version for existing reflected/VFX fields.
`asset.residency.stats` reports the same measurement domains; `asset.residency.trim` uses normal pin/dirty-protected group eviction.
`asset.load` owns an ExplicitKeep pin and ticket keyed by caller/session/request. `asset.await_ready` polls without pumping or blocking the owner;
timeout cancellation requires SafeWrite permission. Explicit request/session release, five-minute TTL and Editor project shutdown release all owned requests.
Engine asset ticking continues through the existing Application path; there is no second loader, Registry or payload cache.

### Publication and consumers

Registry publication installs the entire owner/child group and reverse/object indices before notifications. AssetSystem invokes one Registry group notification,
required individual events and GUID reload listeners after commit, outside the read gate. Listener-triggered Load/reload/unregister operations defer themselves to
an owner queue. AssetEditor Create/Save/Publish/Move/Delete reject calls during notification; a caller may explicitly enqueue authoring work through
`SubmitTaskSync`. Callbacks may query the completed state and cannot reenter a commit. Observer exceptions do not roll back an already completed publication.
Catalog dependency edges remain authoritative; Registry dependency links are synchronized runtime derivatives, including external records affected by aliases.

Material owns exact Shader/Texture references used by its bindings. Registry publication epoch invalidates derived bindings without raw-this registry listeners.
Editor preview requests are keyed by GUID/published revision and retain their input snapshot only while generating/retrying a preview.

### Owner-coordinated load pipeline

Catalog 的全部查询与修改限制在构造它的 owner 线程；跨线程只能传返回的不可变副本，mutex 不会放宽该契约。
普通 runtime 中 owner 是主线程；独立 Build 使用在构建调用线程构造的局部 Catalog/Storage。
`AssetSystem` 的同步 `Load`、`LoadAsync`、`RequestLoad` 和 reload/reimport 请求使用同一个 `AssetLoader`；authoring `ImportAsync` 另见下文。
Loader 使用现有 `TaskGroup` / `Core::ThreadPool` 执行后台准备，不创建另一套线程池或公开 Future。

URI runtime 入口共用 owner-only `ResolveLoadRecord`。已知 URI 直接查 Catalog；未登记的现存文档在稳定点读取并验证 header/type，
通过 `IndexSubAssets(..., register_owner=true)` 原子安装 Catalog/Registry metadata-only owner/children/alias 批次。
该发现过程只读取现存文件并改变内存元数据，不调用 AssetEditor authoring、不生成 GUID、不写文档或数据库；只读 engine/editor/strict 域同样可用。
身份/类型/子资产冲突失败保留原元数据。通知或 shutdown 中不能执行未知 URI 的新发现。

请求先在 owner 解析 GUID/URI/alias/child，按 canonical owner GUID single-flight。`AssetLoadTicket` 的 request ID 标识等待者；
候选 generation、Registry requested revision / slot generation、published revision 和 Storage mount epoch 分别校验。
同组请求共享准备和 owner/children 提交；已 Ready 的普通请求直接返回具体版本快照。取消一个等待者不取消其他需求；
全组无等待者/父依赖时，运行中的 IO 可完成，但其过期结果不发布。reload 保留 last-known-good，更新合并为下一 generation，
同一 owner 不并行运行两个物理准备任务。首次失败保留 Failed，非阻塞 RequestLoad/LoadAsync 不自动重试；
显式 owner blocking Load 可重试该首次失败，reload 或源变更也可解除失败。reload 失败保留旧 current/revision 并记录错误。

Worker 先读取确切文档字节并提取 typed references；Script 还读取并静态分析当前源声明。owner 解析引用与 Required closure、
校验类型及身份、检测 GUID/origin 循环，等待 Required 版本就绪；OnDemand 不预加载，build-only 不要求 runtime payload。
缺失的 OnDemand/build GUID 仍保留为依赖元数据，不阻塞父对象；Script 当前源声明继续遵守既有严格身份/类型校验。
有明确既有 fallback 的 typed 边仍为 Required，已注册目标先加载并等待；允许空 snapshot 的范围为 Sprite/Atlas Texture、
Material Shader/Texture（保留 GUID 的 unbound 状态）、Mesh 有效 target Skeleton（缺失时 remap-skipped），
以及带非空 mesh GUID 的 Scene StaticMesh/SkeletonMesh material 槽位。Scene 在非空 authored material GUID 无主材质时必须找到实际 embedded child；
两者都不可得则失败，不以 null slot 或自动 default 宣称成功，原有 empty material slot 行为保留。
Mesh target 取顶层 `_skeleton` 非空优先，否则取 `_import_setting._skeleton`；invalid geometry 或 weighted remap 失败不属于 fallback。
`_allow_unresolved` 是非持久化加载 DTO 策略，同 GUID header 缓存边继承它；同目标混合要求以严格边为准。
Mesh 的 embedded texture paths 若解析到已注册 Texture，也沿用既有默认绑定 fallback 并记录诊断；embedded standard Shader 边仍严格。
Graph、Scene Mesh/Sprite asset、SpriteRenderer Material、Widget Texture 等未标记 Required 边不因此降级，也不新增视觉默认值。
Widget 的 Image `_texture_guid` 和 ProgressBar `_background` / `_fill` 的活动 brush `_texture_guid` 属于 Required：
这些原生控件在 PostDeserialize 绑定纹理。ProgressBar 只跳过 kNone/kColor（含省略类型的默认 kColor）；
kTexture、kNineSlice、kBackdropBlur 都按现有绑定行为准备。其他控件的未解析 style brush 不因同名字段而预加载。
Mesh/Texture 使用第二段 worker payload prepare，复用 discovery 的相同文档字节，在 Required 叶节点就绪后执行磁盘读取、
DDC/cooked artifact hydration 或 native decode。TextureImporter、FBX/glTF parser 在该后台阶段运行；FBX 复用现有 native parser mutex。
Worker 输入为任务持有的 record、mount roots、artifact path 和 prepared 值；不得访问 Catalog、发布 Registry、递归阻塞 Load 或修改 Scene/Editor。
CPU-only 门禁同时检查直接请求和依赖 flight dispatch；Texture/Mesh/Shader/Compute/RayTracingShader/Material 等 graphics 类型
在进入 worker prepare/integrate 前明确失败，不能由纯 CPU 父对象的 Required 边绕过。runtime 软边保留不表示 strict package 忽略缺失闭包诊断。

Owner integrate 使用 `AssetLoadContext` 中的 exact dependency snapshots，通过 `ResolveDependency<T>` 绑定依赖。
`BuildEmbeddedMaterialCandidates` 通过显式 `dependencies_prepared` 区分调用契约，不能以 dependency span 为空推测 authoring。
加载管线即使没有 dependency 条目也传 true：先查准备快照/已有 current，不递归调用阻塞 Load，embedded standard Shader 必须已准备。
显式 authoring 调用默认 false，保留原 owner blocking load 与已拥有默认 Shader 路径；两者不创建新的全局缓存。
Script 声明及已知类型别名 Prefab/Widget/InputAction/Script 使用 `ScriptAssetValue::IsTypeCompatible` 的既有映射与基类兼容规则；
Scene PrefabInstances typed 边使用实际 payload 名 `PrefabAssetDocument`；`PrefabAsset` 不是等价的已知别名，不能凭相似类型字符串推断。
Runtime wrapper/Shader/Material 构造、Mesh skeleton remap、remapped artifact 写入、embedded Material 准备及 GPU Apply 留在 owner。
Embedded 材质引用的未注册外部纹理仍由其 owner `LoadExternalTexture` 读取/解码并创建；其生成纹理由具体 Material 持有，
不注册假资产。该 native fallback 也可能超出单件软预算，不属于 registered Texture worker 准备覆盖范围。
其单件工作不可抢占；每次 tick 默认最多 8 个 integrate，软预算 1 ms；后台并发默认最多 8。
`LoadDiagnostics` 记录准备/集成/提交、过期 completion、worker payload 来源/字节及单件超预算，不代表性能改进结论。
现有多线程渲染、Graphics Jobs、后台线程池及异步 native PSO 编译路径继续使用原 ownership/同步规则；加载管线没有通过关闭这些路径获得可用性。

Texture 及 Mesh VB/IB 在 Apply 后先保持候选。现有 `FlushPendingCommands` 只完成上传前缀的 CPU recording/submission；
Loader 等这些具体资源 `IsReady()` 后，才通过 M2 `CommitCandidate` 安装 owner/children 并通知。
异步 tick 轮询已提交资源就绪；owner 同步 Load 在安全点 pump 同一管线，CPU 未完成时等 completion 条件变量，
GPU 未完成时只等待资源 `CreationFence()` 指明的实际 submitted fence，不调用逐资产 `WaitForGpu`，也不等待未提交的本帧 fence。
阻塞 pump 拒绝 integration、通知或 loader tick 重入。CPU render-reader join、上传提交与 GPU fence 完成是不同边界。

导入 Texture2D 以自身持有的 imported byte vector 和显式 mip ranges 作为唯一 CPU/upload backing，释放构造阶段的空白 mip shadow。
`GetPixelData`、CPU sampling、允许的未压缩写操作和 region 更新均访问该 backing，ReCreate 保留它；`readable=false` 不意味着异步 Apply 后立即丢弃源字节。
已排队的完整上传保留 Texture owner，backend 录制时将源字节复制到独立 UPLOAD 资源；该 native staging 随录制命令的实际 fence 完成而释放。

Mount 在替换 DDC 前 drain 后台任务；Unmount 取消 project 请求并排空 worker 后才撤除 project 元数据/Storage，保留内置域。
Shutdown 拒绝新请求、取消等待者及后续通知、drain CPU 准备并丢弃失效 completion，然后沿现有 runtime render/fence 顺序释放 Registry/Storage。
文件监视事件在 owner 消费；非 resident 源变更失效依赖完整性、错误状态及 artifact，不主动加载全工程。
M4 的 residency 与该加载管线组合：flight 持 InFlight pin；Required 规划时取得外部 owner pin，完成候选后将 pin 与 exact snapshots
安装到具体 Object 的 `AssetVersionResidency`。非 Material 对象可共享版本 bundle；Material 按实际绑定特化，所有逃逸 Ref 保持各自 Object 的依赖 ownership；同组 child 不产生 self-pin。
候选失败/取消释放其需求，retired V1 直到最后一个真实 snapshot 释放才解除依赖。OnDemand/build-only 不因此预加载或 pin。
Object 常规 copy/move 和 Material 显式克隆路径保留依赖 ownership；bundle 只在成功 commit 后安装，不在失败事务中修改已发布版本。
Material 的实际 Shader/Texture 字段持精确绑定和 binding-time pins，版本 bundle 过滤对应重复边；动态绑定前校验 canonical group 以及实际传入 snapshot 图，包含无 current ObjectId 映射的 retired 版本。版本 provenance 只在成功发布后无抛移动安装，新 Object copy/move 不复制该身份。
Authoring 使用 typed document extraction 为实际已绑定版本准备依赖，不通过 Save 隐式加载 metadata-only 引用；runtime Required 完整性仍由 M3 验证。

Worker 的 `GetHandle` 只执行 Registry 非创建查询，不解析 Catalog alias。
Shader factory 在 owner 保存准确的资产 document URI；compiler/PSO Recipe worker 消费该 immutable URI，
不调用 `AssetSystem::GetAssetPath`、访问 Catalog 或按共享 source 推测资产身份。

### Residency trim and eviction

AssetSystem owner tick observes unused Ready owner groups. Grace defaults to10 seconds and starts at the zero-demand observation;
new owner pin acquisition cancels the timer. `EvictUnused()` skips grace only. Configured CPU-owned capacity/GPU logical payload budgets can also skip grace;
zero budget disables that pressure dimension. Candidates sort by observation time then GUID. Pinned, dirty, queued/loading/reloading groups remain blocked.
With both payload budgets disabled, unchanged owner ticks skip the resident enumeration until the earliest observed unused group's grace expires.
Registry residency epochs invalidate that observation on publication/load-state changes and zero/nonzero pin transitions; copying an already demanded pin
does not invalidate it. Pin controls share a standard-heap atomic epoch that remains valid after Registry destruction and supports worker last-pin release.
Catalog mutation revisions and authoring dirty-state transactions also invalidate observation. Epochs are captured before scanning so concurrent demand changes
remain pending for the next tick, and dirty-pin bookkeeping failures keep observation invalid for retry. Configured mutable payload budgets and explicit
`EvictUnused()` retain the full per-tick pressure/collection path. This optimization changes observation work, not grace origin or eviction eligibility.
Owner observation and dirty-pin refresh borrow Catalog records only within the immediate callback-free read section; public Find still returns value copies.
The resident entry supplies the current load state/handle; pin demand is read again after dirty-pin refresh. Full payload pressure accounting runs only
when a CPU/GPU budget is currently enabled, including a budget changed by an eviction observer before the next candidate. Explicit diagnostics remain available.
Successful saves/discards release dirty demand; edit sessions have independent pins. Dirty pin bookkeeping is noexcept after commit; allocation failure is counted and Catalog IsDirty independently blocks eviction/reload/normal Unregister, so unsaved data remains protected even when reason-count tracking is incomplete. Reload rejects unsaved edits or an active edit session instead of replacing them.

Registry `EvictGroup` clears owner/children current and current-object index atomically, advances published revisions and publication epoch, and leaves Catalog,
GUID/aliases/child locators, artifact keys, dependencies and slot generations intact. `kEvicted` events reach Registry observers outside its gate;
reload-specific GUID listeners receive successful publications only. Normal `Unregister` refuses business pins; explicit Delete/unmount invalidates them.
An evicted handle remains valid and another Acquire uses the same loader. Exact Object snapshots and command/frame ownership retire naturally outside Registry locks.
Trim joins prior CPU render readers, while native backing is released only by the existing RHI queue/fence retirement, never by an eviction event.
Dependency cascades are observed on a later tick, not recursively emptied.

Residency diagnostics report current groups/demand and known CPU payload capacity/GPU logical resource sizes, with unknown CPU coverage explicit.
Weak retired-version observations count escaped concrete Objects without keeping them alive; tracking allocation failure is best-effort and counted separately.
The separate `_rhi_*` fields reuse whole-context allocator live/retiring bytes and Registry pending/retiring resource counts; they include nonassets and are not per-asset attribution. These domains differ from allocator reserved pages, process memory and physical residency; no hard budget or leak-free guarantee follows.

### Authoring filesystem transactions

Rename 委托 Move；文件和目录 Move/Delete 由 Engine 资产层验证 project 可写域、路径、冲突及相关 source references。
Move 迁移文档/适用 sidecar，原子写入需更新的序列化 source reference，更新 Catalog 并保存数据库；失败尝试恢复文档、记录和路径，
回滚不完整明确记录错误。成功保持 GUID、registry generation/revision 和 runtime snapshot，不重建已移除的 runtime pool lookup。
Delete 先将路径/适用 sidecar 改名暂存，保存排除待删除记录的数据库，成功后移除 Catalog/children/aliases、runtime owners 和 handle，
再清理暂存文件及 artifacts；清理失败记录或排队重试。删除不会改写其他资产的 authored GUID 引用来掩盖缺失依赖。
这些是进程内失败回滚事务，不承诺跨多个文件的 crash-atomic commit；验证证据由当前 ExecPlan 维护。

### Authoring entry and edit sessions

`AssetSystem::Authoring()` returns its Engine-owned `AssetEditor`; Editor UI, CLI and automation share this entry without an Editor dependency in Engine.
`AssetEditor::Reimport(Guid)` is the common explicit reimport entry. It requests the existing unified loader with `kManualReimport` and forced source import;
normal runtime reload and watcher invalidation remain AssetSystem operations. Failed reimport preserves the last published version and its exact readers.
`Create` explicitly allocates a new persistent identity for a new path; `CreateAndSave` stages durable files before publishing. `RegisterDocument` records an
existing document's declared GUID/type/child identities without loading its payload. Conflicts fail rather than manufacturing replacement identities.
Handler Save receives a const exact snapshot and returns serialized bytes/dependencies plus any concrete Mesh sidecar; AssetEditor stages document, sidecar
and database writes and restores exact prior bytes on failure. Multi-output import retains its explicit partial-output diagnostics; these operations do not
promise crash-atomic transactions across arbitrary filesystem files.

AssetEditor 按挂载域维护顶层 persisted-index proof，区分 Catalog/Create-only 记录和已同时具有 durable document/index 的身份。
proof 只保存 GUID、规范 URI、type 及 document/database 文件身份；load 和成功文件事务确认后安装，mount/reset、普通外部文件变更、
删除或回滚时保守失效。文档 Header 的 format/GUID/type 与读前后 fingerprint 必须匹配，不能仅凭文件存在或 dirty 状态确认。
文件身份查询使用 Windows volume/file ID、size 和 write time；这不是内容安全哈希，不承诺检测保留全部元数据的恶意篡改。
当 proof 可信且索引身份不变时，SaveCandidate 省去 DB 备份、序列化及替换；正文、sidecar、依赖、Residency、保存修订和发布仍正常执行。
Create-only 行即使被一次 whole-index SaveDatabase 顺带写入，也不会自动获得 durable proof。证明维护失败只使下一次保守重写，
不把已经完成的保存变为业务失败。索引尚在文件事务中时只暂存下一份 proof，成功发布后安装，失败不会留下 speculative proof。

### 延迟发布与显式保存

`AssetEditor::CreateDeferred` 为顶层 Mesh、Material 和 Texture2D 注册内存版本。它复用创建路径的 URI、类型和 revision 检查，
使用调用者提供的依赖构建 Registry residency，发布 GUID 和 snapshot，并标记编辑状态。此路径不调用 handler Save，不生成资产 JSON 或
Mesh 的 `.almesh`。包含嵌入子资产的 Mesh 不支持此路径。调用者必须提供完整依赖，尤其是 Material 的 shader 和纹理。

新 deferred owner 不进入其它资产保存时写出的索引。显式保存成功后，正文和索引按正常保存事务提交，并清除 deferred 状态。
更新已保存的 owner 时，磁盘文档在显式保存前保留旧版本。内存版本由 Registry、消费者 pin 和 dirty residency 保持，
不能将其视为已持久化。常规 Finalize 跳过 deferred Material。

对于外部源，调用者在创建时提供源路径、逻辑 source reference、导入设置和预期 SHA-256。路径与 hash 由 AssetEditor 随 deferred owner
保存，导入设置由既有设置存储复制。显式 `Save(Guid)` 使用该信息走同 GUID 的覆盖保存，复制前验证源内容；源丢失或变化时保存失败，
保留待保存状态。来源文件需要在保存前保持可读且内容一致。普通显式创建保存仍可按既有合同提供外部源。

PrepareSave 从实际文档提取 runtime required 引用，发现其它 deferred owner 时拒绝保存并提示先保存依赖。Build-only 引用不触发该限制。
Scene 检查实际组件字段，忽略可能过期的旧 header 依赖。调用者应先保存纹理，再保存材质及引用它们的资产；保存 Scene 前也须完成这些资产。
`SaveAllDirty` 不保证依赖排序，失败后可按依赖顺序重试。

`DiscardDeferred` 仅允许移除从未保存的新 owner，要求当前 revision 匹配且没有消费者或依赖 pin。调用方须先释放相关引用。
该操作在允许的渲染边界内注销内存身份，清除 deferred 来源与状态，且不写磁盘。已持久化 owner、存在子资产或版本变化时拒绝丢弃。
项目卸载和 Registry 清理同时清除 deferred 状态。

`CreateAndSaveBatch` 是同一 owner 稳定点内完成的 project authoring API，不跨 Tick 持有开放事务。初版支持顶层 Texture2D、Material 和无子资产的
procedural Mesh；依赖必须已在批次外 durable 且 published。其它类型继续使用单项入口。请求中的 import setting 同步复制，调用者持有 runtime Object。
默认最多32项/64MiB prepared bytes，配置硬上限128项/256MiB；显式 oversize-single 只允许一项并保留完整保存流程。
这个 cap 统计序列化正文、sidecar、源文件和索引准备量，不是调用者已解码纹理或总 CPU/GPU 内存上限。

单项和批量共用 PrepareCreate/PrepareSave/PersistPreparedSave/PublishPreparedSave。批次先完成文件准备和完整 pending index，再按请求顺序提交各 owner，
最后通知真实成功的组。所有更新已有可信索引时，DB journal 项只读验证原内容，不备份、序列化或重写 DB；新增身份合并为一次 whole-index 提交。
发布失败保留成功前缀，恢复后缀及必要的 prefix index；恢复或 cleanup 不完整返回明确 incomplete，并阻止后续持久化/发布，直到受控恢复成功。
prefix 事件由该次 API 收尾发送一次，显式恢复不重放；MarkModified 仍记录真实的未保存变化。

批次使用数据库旁的 `.asset-batch-journal.json`，在目标修改之前完成并验证备份及清单，记录受限 owned 路径、旧/新 SHA-256、size、存在性和索引角色。
LoadAssetDB 在读索引前恢复：新 owner 对最终 commit marker 前的批次恢复旧文件/索引；marker 后验证已提交结果并完成 cleanup。
同 owner 的失败恢复保留已发布 prefix。未知内容、缺失必要备份、目录/reparse/路径冲突使加载/恢复失败，不带病加载项目索引。
批次路径按 Windows case-insensitive key 去重；当前 owned 路径显式拒绝带 `~` 的8.3别名形式，不扩大为通用文件系统事务服务。
该契约覆盖进程中断恢复，不承诺任意断电原子性；初始清单前备份准备、原子替换内部 pending 等窗口仍可能留下 orphan，恢复不通配清理其它文件。
写入沿用现有 atomic helper 的 stream flush/close 与文件替换合同，不额外逐文件调用 FlushFileBuffers，不把 OS 已完成的写入宣称为断电持久化。
每次 batch/recovery 持有自己的 CryptoProvider 和有界文件 hash proof；首次读取完整 SHA-256，后续只在文件 volume/ID/size/write-time 不变时复用。
proof 只适用于本地固定 NTFS/ReFS，按目录/真实卷身份缓存资格；不支持或校验失败时重新完整读取。新 recovery 不继承旧 proof，仍拒绝未知字节。

`_external_source_path` 的复制由资产层拥有，保存到源命名目录内的稳定不可变 locator。文件名使用短 ASCII 前缀、SHA-256 前128bit、size 和原扩展，
但身份验证仍使用完整 SHA-256，既存目标还必须逐字节相同；碰撞失败，不覆盖未知 shared source。成功文档保存实际 source URI，调用者不假定 seed URI
就是目标文件；procedural Mesh 仍使用其正常 `.almesh` sidecar。新源属于批次恢复清单，复用源不被替换；正常成功时 source/document/sidecar 的 self-write 由现有 watcher acknowledgement 处理。
`CreateAndSave(const AssetCreateRequest&)` 共用相同 immutable source preparation/copy，随后执行原 SaveCandidate 文件事务；失败可以保留完整但未引用的源，
不覆盖或删除共享源，也不获得 full batch 的多文件进程中断恢复承诺。`CreateAndSaveSequential` 在一个同步调用内执行最多32个相同的普通单项事务，
每项仍执行 recovery、revision/source 检查、完整文件保存和即时通知；失败停止，保留真实成功前缀，未尝试后缀不改动。它不合并索引、不新增 group journal，
也不提供 group rollback/crash atomicity。仅该调用内共享懒创建的 CryptoProvider 和本地卷/目录资格；每项开始清除文件 digest proof，
因此前项通知修改源内容后，后项仍完整读取 SHA-256；不跨调用/FullSync 保留缓存。单项接口使用同一实现及独立 context。
Live Link 自然材质/World 小组默认通过此 sequential 入口保存，`AILU_BLENDER_SOURCE_GROUP=single` 选择同 binary 的独立单项对照，保留相同安全验证与顺序；
`live_link.source_group_sequential` / `live_link.source_group_individual` 记录实际分支，原 single 成功/失败计数只包含实际尝试项。
只有达到32项或显式设置 `AILU_BLENDER_ASSET_BATCH=force` 才使用完整 batch journal。force 用于独立正确性验收，不混入默认性能数据。

An edit session retains GUID, source snapshot, independent working candidate, child candidates and separate editing/published/generation versions. Supported
payloads are cloned; publication clones the working candidate again so UI working pointers stay stable and never alias published current. Atlas children are
cloned and rebound with their original GUID/local identities. GPU import-setting editors may have snapshot-only sessions and use the existing reimport path.
`Save(session)` stages durable output before committing the candidate; failure retains old current/children/files/edit state. `Save(Guid)` saves the already
published current. A failed save cannot undo edits that were successfully published earlier. Undo restores editing revision while published revision advances
on each successful replacement. Editor callbacks ignore their own session's publishing notification and use GUID/session/exact snapshots, not Asset wrappers.

### Non-asset resource owners

Generated default textures/materials, fullscreen meshes and default Font belong to `RenderDefaults`, owned by EngineRuntime. Clouds, Editor icons/billboards,
preview targets, Font atlas and procedural component resources retain their concrete feature/service/component owners. They are not registered under synthetic
URIs or inserted into a replacement runtime pool. Generated audio playback passes an owned AudioClip to `Audio::Play`; voices retain their source independently.
A procedural object that needs persistent GUID identity uses authoring Create/Save. See [runtime lifecycle](runtime-lifecycle.md) and [native SDK](native-sdk.md).

## Synchronous import result

`AssetEditor::Import()` runs on the owner thread and returns the first successfully created runtime object, or null for unsupported/missing/duplicate input,
invalid destination or importer failure. It does not distinguish all null-result causes or certify complete multi-output success. `ImportAsync` copies its
setting and queues the same synchronous authoring work/callback in AssetSystem `_sync_tasks` on the owner; it is not the worker runtime-load pipeline. Editor batch preparation yields between files,
not inside a single importer call.

## Asset domains and paths

当前可见 domain/path scheme 包括：

```text
engine://
editor://
project://
```

路径转换应通过现有 AssetSystem/path API。

`AssetSystemInitConfig` 显式指定 Engine、Editor、Project、数据库和缓存根，并控制 project/editor domain 挂载及只读状态。
不挂载 project 时，AssetSystem 不加入 project domain，`project://` URI 的 native resolver 返回失败；CPU-only、只读或无缓存根时不会创建 DDC。
`Initialize(bool)` 保留兼容语义，并从当前 ProjectManager 工程推导 project/cache 配置；独立基础宿主使用显式配置重载，不要求打开工程。
`FileManager::SetCurPath` 只更新 FileManager 内部的相对路径基准，不改变进程 CWD。
显式配置会验证 Engine 根及数据库、已启用的 Editor 根及数据库；DDC 目录创建异常返回初始化错误并包含 cache root，交给 EngineRuntime 回滚。
兼容重载保留旧的缺失数据库容忍语义，以免改变已有 metadata-only fixtures。

对于先以 base mode 启动、随后在同一进程挂载工程的场景，`AssetSystem::MountProject(const AssetSystemProjectMountConfig &)` 在保留已挂载 `engine://`、`editor://` 域的前提下追加 `kProject` 域、创建工程 DDC、加载工程 `AssetDatabase` 并清理孤立缓存；若挂载失败或工程加载回滚，`AssetSystem::UnmountProject(fallback_cache_root)` 排空 owner queue、停止目录监视、仅移除 `project://` 资产/子资产与 `AssetRegistry` 槽位、恢复回退缓存并保留内置域继续运行。

Logical URI APIs use UTF-8 `String`; `SystemPath` aliases native `Path`. Catalog derives URI-to-GUID lookup from its records; runtime current is keyed
by Registry identity rather than a second URI owning cache.

`TryNormalizeAssetUri` validates bounded UTF-8 and rejects embedded NUL, native paths and mount-root
traversal. `TryResolveAssetUri` resolves a logical URI to native `Path`; additional separators after the
scheme cannot turn its relative suffix into an absolute native path. `GetResSysPath` returns `Path` and
also decodes absolute UTF-8 source references read from asset documents. `GetAssetUri(Path)` performs
the reverse mount lookup; filesystem locations are not passed through the logical URI normalizer.

AssetSystem/AssetEditor logical URI APIs use UTF-8. Catalog/path validation rejects malformed encoding and embedded NUL. Load/Create/Move and import
settings use UTF-8 directly; native filesystem calls use `Path`. No legacy Asset constructor or runtime-ID registry remains.

AssetBrowser、ResourceBrowser、picker 和 Automation 用 `Database().Query(AssetQuery)` 返回的元数据副本过滤列表；
query 支持 domain、type 及 URI prefix，调用者按需要排除子记录。旧 `Begin/End` metadata 枚举、`ISearchFilter/GetAssets` 已删除。
精确 metadata 查询用 `Database().Find(guid/uri)`；runtime 对象通过 typed Handle/Load/显式版本快照获取。resident 遍历使用 Registry `QueryResident` 的轻量条目，
确需对象时才 Resolve；没有旧 Asset adapter 或 ResourceBegin/ResourceEnd pool 枚举。

Asset handler contexts borrow an immutable `_record` with UTF-8 URI and use native `Path` for `_system_path` and cooked payloads.
Mount roots/databases, import source/destination and external loader arguments are native `Path`.
`AssetRecord::_source_reference` is a UTF-8 source reference (URI, source filename or absolute
source path); resolve/decode it before filesystem access. Existing serialized source field names, versions and GUIDs
are unchanged. AssetSystem `GetAssetPath` and `GuidToAssetPath` return UTF-8 values; a child GUID resolves to its owner URI.

FileManager has one native `Path` API family; text read/write uses UTF-8 `String` and binary operations
retain their byte contracts. Wide-path forwarding overloads, locale-dependent wide text streams and
duplicate wide current-path caches have been removed. `PathUtils::FromUtf8/ToUtf8` provide strict
throwing forms of the existing Try conversions for internal paths; use the Try forms for recoverable
input validation. Window titles likewise use UTF-8, with UTF-16 conversion at Win32/DX12 calls.

Rename/Move update Catalog URI/source metadata without unregistering the Registry slot, retaining generation, published revision and exact current.
A URI already owned by another GUID is rejected.

不要在 subsystem 中重复拼接 engine/editor/project system paths。

## Reload model

File watcher 不应直接在 watcher callback 中任意替换 runtime state。

现有设计已经体现 queue/mark/apply 的方向：

```text
watcher detects change
→ mark/enqueue reload
→ AssetSystem Tick / synchronization point
→ load candidate
→ Publish
```

新增 hot reload 应保持这种“异步发现 + 稳定点发布”的思路。

### Explicit editing discard

`AssetEditor::DiscardChanges(session,error)` is an owner-thread authoring operation; it does not call ordinary hot reload or write the asset file.
Its private AssetLoader entry validates a writable top-level identity, live edit pin, exact session snapshot/slot/edit revision, and rejects an existing flight
or integration/notification/commit reentry. Ordinary reload continues rejecting both dirty assets and clean active edit sessions.
The existing worker prepare, dependency validation, render-reader synchronization and GPU-usable publication path loads the saved document.
A discard flight also checks editing, saved and next-revision counters before commit. Failed IO, dependency or stale-state validation retains the old snapshot,
dirty state and edit pins. Only successful fresh Registry publication advances the editing revision and marks that same revision saved before notifying consumers.
No transient dirty clearing, pin release or global reload bypass grants permission. The Editor retains its authorizing session while callbacks replace its working session.
Previously managed commands keep their ordinary revision-conflict behavior; discard does not silently erase unrelated Undo stacks or imply disk atomicity across assets.

## Revision-aware consumers

缓存 asset-derived 数据时，应记录：

```text
AssetHandle
last seen revision
derived cache
```

发现 revision 改变后再 rebuild。

避免：

```text
every frame rebuild
```

也避免：

```text
cache raw pointer forever
```

## Dependencies

Catalog 存储 dependency/dependent 元数据以及 `kUnknown/kError/kComplete` 状态；header-only/partial coverage 保持 Unknown，
不能把空列表解释为 complete。错误保留已知依赖和诊断。`GetAssetDependencies` 对 Scene/Prefab 可读取 typed document 并补全；
其他未实现 typed coverage 的类型继续返回 Unknown。Script source analysis 结果沿现有保存/加载路径提交。
`CommitAssetDependencies` 先更新 Catalog，再更新 Registry runtime links；metadata reverse edges 由 Catalog 派生。

每个已知 typed reference 的 origin 在同一 Catalog record 中按字段 occurrence 保存 GUID/URI、依赖类型和字段路径；同一目标在多个字段出现时
不合并这些来源。已注册 URI 和 alias 在提交时规范化到 Catalog canonical GUID。Origin 信息在注册、加载和 Authoring 保存路径更新；未知或错误刷新会
清除过期来源。`AssetDatabase::GetDependencies`、Automation inspect 和 Memory Insights 从 Catalog 返回 value metadata，不读取文档、不加载/固定 payload，
也不创建 GPU 资源；URI 尚未解析或字段来源不可得时如实保留 URI 或报告 unknown。
启动时仅由 AssetDatabase 索引建立、尚未经过 typed document discovery 的记录不保证已有字段来源；诊断刷新不会为填充这些空缺执行 IO。
Automation 保留单个 `origin` 字符串兼容入口，并提供 `origins` 字段列表和完整 `dependency_origins` 值列表；后者保留逐字段类型及未解析 URI。

`AssetReferences` 是 Scene/Prefab 唯一 typed field 提取实现，包括 header flags、HUD、Prefab、Mesh/Material、Script asset overrides 等，
保留每个 origin 且忽略 entity/provenance GUID。Catalog 查询和 CPU Build 都调用它；Build 对重复 GUID 的不同 origin 保留诊断证据。
Build 在显式项目 roots 下构造局部 Catalog/Storage，Register 同一记录和子资产/alias，再通过 Query/Find 求闭包；
不依赖当前打开的 AssetSystem，不持有平行 identity map，不加载 runtime Object 或调用 GPU。

`EAssetDependencyType` 的公开/反射枚举仅为 `kRuntime`（0）、`kBuild`（1）、`kBuildAndRuntime`（2）。
旧名称 `kHard`、`kSoft`、`kEditorOnly` 历史上全部映射为 0，不代表三种不同依赖策略。
`AssetDependency::Deserialize` 和快速 header reader 在读取旧文档时显式将这三个名称映射到 `kRuntime`；
正常保存只写规范名称，磁盘 document/artifact 版本保持不变。内置资产和项目模板已迁移为规范名称。
外部项目可用 `Scripts/MigrateAssetSpellings.py <project-root>` 预览，再以 `--apply --backup-dir <new-external-directory>`
离线迁移；该工具同时修正 Shader metadata 的历史拼写，仅改对应 token，保留 BOM/换行/无关字段并备份原始字节。


修改 importer、shader include、material/texture、mesh dependency 等系统时，应尽量让依赖关系显式，而不是通过“全量 reload”解决。

CPU-only build graph extraction also covers game UI assets:

- `SceneAssetDocument._game_ui_asset_guid` is a runtime-required reference from the scene to its HUD widget asset.
- Runtime preparation and the CPU-only build collector share immutable Widget JSON extraction. `Image._texture_guid` and active ProgressBar
  `_background._texture_guid` / `_fill._texture_guid` are Required, with origins such as `Root/RootCanvas/HealthBar._fill._texture_guid`.
  ProgressBar color/none/default-color brushes and unrelated style brushes do not add texture preparation/package edges from those fields.
- Per-element `UIElement._guid` is instance identity and must never be collected as an asset reference.
- Missing referenced textures produce the existing `MISSING_GUID` diagnostic with the field-origin chain.

## Sub-assets

Catalog 子记录以 GUID 和 `{owner_guid, local_id}` 定位，URI 为空；Children 和 aliases 是派生索引，Query 的 URI prefix 按 owner URI 匹配。
子记录加载与 metadata 查询分离，项目域卸载或父记录注销/删除时一并清理相应 payload 或身份。
`ExtractMeshSubAssets` / `ExtractSpriteAtlasSubAssets` 是 Catalog/Build 共用的纯 CPU 身份提取；Mesh canonical local ID、legacy slot aliases
及 source texture build inputs 在此生成，Atlas 使用文档中既有 Sprite GUID，禁止猜测身份。任何 identity 改动都需检查 owner 和 reload 稳定性。

## Authoring-created assets

### Built-in project templates

The Editor New Project page reads `Engine/Res/ProjTemplate/templates.json` through `LoadProjectTemplates` and passes the selected ID to
`CreateProjectFromTemplate`. Game templates contain persisted typed documents and source sidecars, rather than pending authoring recipes.
`Config/TemplateAssetDatabase.json` is their source-controlled registration seed. Creation validates its JSON envelope and copies it into the
new descriptor's library directory as `AssetDatabase.json` before committing the staged project. This initializes GUID lookup without importing
another project's cache; ordinary project database ownership and save behavior are unchanged. The six retained HUD samples persist the scene
widget GUID and reuse the scene-owned instance. Player resource deployment excludes the Editor's `ProjTemplate` directory.
Creation preserves and validates a template's existing project settings seed through the current settings loader; only an absent seed receives
defaults. Descriptor renaming retains the newly saved descriptor when its Windows file identity matches the source template descriptor.

普通 Editor GUI/自动化创建统一调用 `AssetSystem::Authoring().CreateAndSave`；路径/可写域/冲突检查、保存和候选发布由 Engine authoring 层组织。
`RegisterDocument` 保留现有 header GUID，纯 metadata 登记后需显式 Load 才有 runtime payload。WidgetAuthoring 只负责 body 构造、控件树验证和内容幂等，
不维护独立持久化或发布路径，也不自动添加 Build profile roots。`SaveAllUnsaved` 返回失败供调用方重试；`SaveAllDirty` 使用 Catalog edit state。
单文件写入仍通过同目录临时文件/原子替换 helper；handler 的 const Save 不直接修改已发布 Object 或源文件。

`AutomationContentService` 创建 ScriptAsset、Sprite、Material 和 Prefab 文档时同样调用通用创建保存入口。Batch mode 的 `AssetSystem::Finalize`
不会保存 asset DB，因此 authoring 路径必须显式持久化；否则新资产在重启 Editor 后只能靠路径重新发现，GUID 引用
（scene 中的 script/sprite/material）会失效。

`asset.create` 只接受 `project://`，且不覆盖已有资产。Recipe 的批量创建在失败时会 unregister 已创建 asset 并删除其
文件；脚本更新由 destructive `asset.write_script` 单独负责。详见
[content-authoring.md](content-authoring.md)。

## Script resource declarations and package closure

Script defaults are declared in Lua typed variables (`Widget("project://...")`, `InputAction("GUID")` and the existing typed asset constructors).
`AnalyzeScriptDeclarations` is shared by source import/load/save, the existing ScriptComponent Inspector, collection and static package verification.
It does not execute Lua. Inspector synchronization also uses static defaults; normal runtime prototype execution retains its lifecycle.

Runtime loading derives Script Runtime edges from worker-read source declarations and resolves them on the owner; handler Save projects source-derived edges into
`Header.Dependencies`. Previous Build responsibilities remain intact;
a source-removed runtime use of BuildAndRuntime becomes Build. Derived dependencies are committed through Catalog and Registry rather than a second ScriptAsset dependency cache. Save failure retains the previous metadata,
registry publication and document. Load/reload publish freshly derived edges rather than overwriting them with stale Header data.
Collect and Verify resolve current source URI/GUID/type against their own asset/manifest indexes, including actual subasset owner membership.
Type compatibility follows the reflected base-type chain consistently in factories, persistence, collection and verification (for example Mesh accepts SkeletonMesh).

Scene HUD and Widget texture references retain their owners. ScriptComponent property values additionally distinguish instance overrides from cached defaults:
optional `_is_override` defaults to true for old serialized values, preserving user configuration. New default caches are false; Inspector edits become true.
Only non-orphan overrides contribute Scene/Prefab edges; default references belong to ScriptAsset, so changing a source default can remove the old dependency.
This additive optional field preserves the existing Scene/Asset format numbers.

Closed is derived relative to supported declarations, not a persisted author toggle. Unsupported dynamic expressions or shadowing warn in development/warn
profiles and fail strict or release collection. There is no hand-maintained Script dependency/scope list or independent resource window.
Profile additionalAssets remain explicit supplemental roots; they cannot certify an unresolved script as closed.
Inspector properties use direct `module.field` declarations; nested resource declarations still contribute dependencies without becoming misleading top-level properties.
`BuildProfileStore` shares atomic profile editing between BuildWindow and automation, preserving other profiles and unknown fields. Serialized JSON uses
`SaveAssetTextAtomically`; JsonArchive's read tree is separate from its serialization output tree. Pure build input scripts do not require runtime closure policy.

## Shutdown

Resource/asset subsystem shutdown 时要处理：

```text
stop new async work
→ drain/cancel import/load tasks
→ stop watcher callbacks
→ release runtime resources
→ clear registry
```

当前 `ReleaseRuntimeResources` 在 owner 上移除 watcher/reload listeners 和待reload状态，清 Registry、Catalog、authoring import settings、Storage/cache及FBX source-import cache。
EngineRuntime 在此之前释放 RenderDefaults 和其他具体消费者。owner queue、watcher 与外部借用须在所属 runtime drain/shutdown 顺序中停止。

如果未来 plugin 可以注册 importer/handler，卸载 plugin 前还必须先移除其 registry callbacks/handlers 和 outstanding jobs。

## Current pressure point

长期方向可以逐步减少 AssetSystem 的“万能入口”角色，但这不是普通任务的默认重构目标。

普通任务应：

- 在正确 layer 添加最小改动；
- 不额外扩张 AssetSystem；
- 不为了追求理论纯度大范围拆分已有系统。

## Change checklist

修改资产系统时检查：

- GUID identity；
- document format；
- artifact version；
- importer version；
- DDC invalidation；
- AssetRegistry revision；
- dependencies；
- hot reload；
- sub-assets；
- Editor browser/import UI；
- runtime pointer lifetime；
- async shutdown。

## Durable procedural mesh sources

MeshAssetHandler saves a non-skeletal mesh with no external model source as a .almesh sidecar beside its .alasset document.
The sidecar uses the existing versioned MeshArtifact container and a native key with kMeshArtifactVersion; it is durable
source data, not disposable DDC. Load recognizes the .almesh source, restores CPU/derived geometry and uploads it through
the normal Mesh path. Existing FBX/glTF import and DDC paths remain unchanged. Skeleton meshes still require their existing
source pipeline. Keep the sidecar with the document when moving or distributing these assets.

## HDR environment sources

TextureImporter decodes EXR through the existing TinyEXR implementation into an RGBA32F ScratchImage before its normal
resize/mipmap/artifact path. Scene-linear World sources use `kHdr`, linear sampling and no compression, preserving values
above one across save/reload. Their EXR sidecars are durable source files beside the texture asset documents.
The 2D mip-size helper clamps each dimension to one, including the final mips of rectangular HDR textures.

## Material shader lifetime

Material retains strong references to its exact base and active Shader objects, including an active surface override.
Publishing a new Shader revision does not invalidate the versions still bound to a Material. Refresh unregisters
from the old active Shader before releasing ownership and binding the new version. Copy/move operations preserve
ownership and register the destination Material address; moved-from objects no longer remain in the Shader reference set.
Shaders without shared ownership retain the existing caller-managed lifetime contract.

## Embedded mesh material sub-assets

An imported Mesh owns its embedded material payloads. The canonical reference is
`ownerGuid:EmbeddedMaterial:<localId>`; the submesh slot is a binding position. New embedded materials receive a
random local GUID persisted in the Mesh document. Existing local IDs, including legacy `source:40` IDs, are retained
verbatim when reconciliation finds a unique match.

FBX import reads the actual Material UID from binary FBX 7.x or ASCII source records, rather than the SDK object's
process-local `GetUniqueID()`. The source UID is matching metadata, not the canonical persistent local ID.
Reconciliation tries trusted source UID, cached local ID, name plus node binding, unique name, then unique node binding.
Material parameter changes therefore do not change identity. Ambiguous matches or simultaneous unmatched old/new
materials fail before candidate publication or document writes. Version 1 rejects duplicate source material names
because associating those source records with SDK objects would otherwise require guessing.

The additive document identity version distinguishes legacy SDK IDs (version 0) from source UIDs (version 1).
Embedded manifest rows retain node binding keys and legacy slot aliases. Runtime registration and BuildGraph resolve
those aliases to the same owner-local identity, including after slot reordering. Optional MeshArtifact section 20 stores
this metadata; legacy version-3 artifacts without that section remain readable. Mesh importer version 4 invalidates old
DDC entries without changing the durable artifact format version.

`MeshAssetDocument::_materials` stores independent material asset GUIDs for extracted materials. For embedded materials,
`MeshAssetDocument::_embedded_materials` stores the local ID, slot, imported values and source texture paths. The existing
MeshArtifact material section remains the durable/import cache representation; the document manifest is the CPU-only build
closure index. BuildGraph pre-indexes `ownerGuid:EmbeddedMaterial:<localId>` as a resolver entry to the Mesh owner payload and
records embedded texture paths as build inputs.

Runtime registration uses the same owner-local identity. Previously serialized slot-based sub-asset GUIDs remain registered
as compatibility aliases, while the owner-local GUID is canonical for new references. A legacy Mesh document with empty
material slots and no embedded manifest is accepted with a Development warning and rejected under strict or Release policy;
this prevents an incomplete CPU closure from being reported as complete.

Mesh Cook uses a local copy of authored import settings, enables Mesh and clears Animation before parsing FBX. Mesh parsing still builds
the skeleton/bind pose needed by skinned geometry. Animation documents are cooked separately from serialized tracks; cooking a Mesh does
not publish raw FBX clips into the caller's global AnimationClipLibrary or clear the caller's retained clips. Authored import settings and
normal Editor import behavior remain unchanged.

## Packaged shader metadata and artifacts

Formal package production also consumes the explicit paired runtime suite described in [build-identity](build-identity.md).
Its eight-file byte/identity check runs before Cook and again after Stage, before committing a new package. The optional manifest v1
`runtimeSuiteId` identifies that suite independently from the package job `buildId`; old manifests remain readable with unknown provenance.
Runtime binary selection does not infer configuration from neighboring DLL existence. Asset closure, Cook keys and local file-format versions
remain separate from runtime-suite pairing.

`PackageVerifier` additionally validates the packaged static dependency closure. It reuses the typed document/Header reference extraction exposed
by `BuildAssetGraphCollector::CollectDocumentReferences`, without opening a source project/database or executing scripts. Runtime references must
resolve to packaged assets/sub-assets with real owners; build-only dependencies and source sidecars omitted by cooked artifacts remain distinct.
The candidate, CLI and Editor adapter use the same checks. This does not declare unknown Lua dynamic paths closed or change dependency serialization.

Build Profiles accept `shaderPolicy`: both Release and Development default to `strict`, including existing profiles that
omit the field. An explicit `compatibility` override retains runtime HLSL compilation and source staging; it is not a fully cooked release.

`Build::CookPackageShaders` is a synchronous, CPU-only build operation. It extracts the existing pass/property/keyword
info blocks and kernel/library pragmas into versioned `.ameta` metadata, then reuses DXC, reflection, root-signature
serialization and `ShaderArtifactCache` for graphics, compute and DXR library artifacts. Offline graphics/compute
constructors do not create a device, root-signature GPU object or PSO, and do not register temporary graphics Shaders
with the runtime global-keyword registry. Authored permutations are bounded to 256 per pass/kernel. Built-ins are
currently conservatively collected from Engine `Shaders/**/*.hlsl` metadata/library declarations; project Shader
sources come from the asset closure. This is not fine-grained optional-feature or variant stripping.

The existing cache validates recursive dependency fingerprints before reuse. Package keys are rekeyed to logical
`engine://` / `project://` identities and include dependency contents, target/macros/compile mode, compiler DLL contents,
metadata and artifact/Shader ABI versions. Release-mode DXIL is used even when the build tool is a Debug executable.
Export clears development dependency paths and source fingerprints, canonicalizes binding order and drops process-local
property IDs; hydration interns binding names again. Cold and warm exports have identical bytes for identical inputs.

Manifest v1 has optional `strictShaders`, `shaderAbiVersion` and `shaders` extensions. Each shader has a logical source
identity, metadata version/file and typed pass/kernel/index/variant records with artifact key, payload size and hash.
Strict manifests require a matching Shader ABI and a nonempty shader index; metadata and artifact payloads are verified
through the existing safe Data-path and file-integrity checks. Metadata also carries the complete cooked variant catalog;
the Manifest must match it exactly. Each packaged Shader document must resolve to an indexed logical source and matching
artifact type. These checks run before background asset loading, so a swallowed loader exception cannot turn a missing
key/variant into a skipped shader and a falsely successful Player boot. Strict packages omit HLSL/HLSLI and ShaderInterop headers;
source paths are also omitted from their published stage plan. Shader asset documents remain as logical asset metadata.

Manifest v1 may also carry an optional `psoRecipe` record. PackageBuilder validates the bounded CPU-only Recipe bytes,
filters strict-package records whose logical Shader/pass/variant is absent from the cooked Shader catalog, and stages the
remaining file as `Data/Project/PSO/recipes.bin` with a checksum and record count. This record references Shader
Artifacts but never contains DXIL, Root Signature objects or machine-local Driver Library bytes. Packaged Player maps
its project library root to `Data/Project`, so the existing Runtime PSO cache can consume the staged Recipe without a
new Player-specific asset queue. Missing or corrupt optional Recipes do not invalidate an otherwise valid package.

`AssetSystem::Initialize` clears any previous package context and installs the validated manifest before loading runtime
Shaders. `ShaderArtifactCache` owns this immutable package index. Graphics/compute/DXR preprocessing reads `.ameta`,
and variant hydration resolves only the indexed package artifact key. It does not validate development dependency paths
or consult the developer cache. Missing metadata, missing variants, corrupt payloads and incompatible metadata/ABI fail
explicitly; strict mode never enters source compilation, including force-compile requests. PSOs are created on the
runtime device from portable bytecode and serialized root signatures. DXR still uses DXC reflection interfaces, so
shader cooking alone does not authorize removing the DXC runtime DLL.

Player requires explicit `manifest_v1` mode and strictly validates the manifest named in `player.json` against the package's `Data` directory.
Developer-bin staging and the source benchmark fixture also use this entry. `AiluRuntimeSuite document-manifest` records document-v1 identities and
file hashes for these mutable source fixtures; source shader compilation remains enabled. This development manifest is not a cooked release package.
It lends the parsed manifest and its data root to `AssetSystem` during synchronous initialization. Runtime asset registration and
shader artifact setup consume the same validated records without reopening the JSON. Standalone hosts set
`AssetSystemInitConfig::_runtime_manifest_path`; without a borrowed parsed manifest the loader retains runtime-fast validation.
The former static `ConfigRuntimeManifest` entry is removed; Storage owns the instance manifest path and cooked locators.

Packaged Player mode does not create an ImGui layer even with an ImGui-enabled shared Engine build. Backend initialization,
presentation and texture bookkeeping check the actual ImGui context, keeping the embedded ImGui shader compilation and
Editor font dependency outside packaged Player startup.

### Optional packaged PSO recipes

PSO Recipe asset references stay logical Shader asset URIs; strict Cook validation resolves each asset document's
`_file` to the existing ShaderCook source URI before checking its pass/kernel/variant. Build/Verify check Recipe
checksum, schema and count strictly. At runtime Player/AssetSystem can discard an invalid optional Recipe while still
verifying all required asset and Shader payloads. AssetSystem passes only accepted files to the already-created PSO
manager; package cache initialization never independently scans an unvalidated file. Runtime capture does not rewrite
the Recipe payload or invalidate the package manifest.

## Physics3D component documents and numeric fidelity

Scene and Prefab physics use local component schema 0/1 rather than changing the scene format. `ScenePhysics3D.cpp` implements
shared `CaptureFrom`/`ApplyTo` conversion and preflight validation. Shared EntitySerializer preflight for Scene and Prefab instantiation rejects invalid physics
before entity creation, with entity/GUID diagnostics; legacy source files are never rewritten during load. Explicit Scene captures
and Prefab saves write schema 1. Full field/default/trigger compatibility rules are documented in [physics3d.md](physics3d.md).
`SceneAssetHandler` reads/writes SceneAssetDocument only. CPU-only document loading constructs no Scene, ECS, scripts, physics world or graphics resources;
SceneMgr explicitly prepares instance dependencies and creates an independent runtime Scene at the owner opening boundary.

JsonArchive's file and string writers retain RapidJSON's default round-trip floating precision. Four-decimal truncation is not used:
small valid collider dimensions and nondefault physical parameters must survive repeated saves. Typed scalar read failures include
the field path, and u32 narrowing rejects overflow; LoadAssetDocument catches these failures and reports the source asset path.
Absent optional fields continue to retain source initializers through SerializerWrapper's HasField guard.

Scene tag documents additionally persist the Prefab-local `_prefab_entity` GUID. This additive optional field preserves
instance row identity across Scene save/load without conflating it with the Scene entity GUID or changing scene format 4.
Older files lacking the field retain an empty GUID; no name-based membership repair or automatic source rewrite is performed.

## Hygiene consolidation (2026-12-02)

Metadata-only callers use owner-thread Catalog Find/Query; current payloads resolve through Registry handles and exact Ref snapshots.
Asset handlers and AssetSystem share the private document loader, including custom `Deserialize` and exception-to-failure behavior.
Binary artifact scalar/string primitives are shared privately within Assets; section layout, order, versions and successful bytes are unchanged.
Animation clip importer version is independent from texture importer version and remains 2, preserving existing animation cache keys.
MSDF Font metadata now reads RapidJSON directly; the obsolete TextParser/INIParser layer is removed.

## External texture decoding

`AssetSystem::LoadExternalTexture` uses `TextureImporter::DecodeExternal`, then the existing `CreateTextureFromArtifact`/`Apply` upload path.
`TextureImporter` owns source dispatch for DDS, HDR, EXR, TGA and WIC images; its TU owns the TinyEXR implementation. The old
`ITextureParser`, `TextureLoadData`, Png/HDR/DDS parser classes and their factory are removed. No Engine STB image-reader implementation remains;
the image writer is unchanged.

External decoding is deliberately separate from authored asset import policy: it does not resize to `_max_size` or apply `_compression`.
DDS typed formats and authored mip levels are retained byte-for-byte, including partial chains and floating-point LTC tables. When only a base
level exists, `_generate_mipmap` requests a complete CPU mip chain. Compressed DDS generation retains the original base blocks and compresses
new levels. Floating-point HDR/data stays linear regardless of default color import settings. Supported UNORM sRGB views follow `_is_srgb`;
LDR source channels are not gamma-converted during raw decode, and sRGB mip filtering operates in linear light. The caller's sampler settings
are applied to the resulting runtime texture.

This factory still returns `Texture2D`: cube, array, volume and 1D files are rejected explicitly rather than flattened or partially copied.
The retired cube overloads had no working callers (DDS/HDR returned null and PNG did not populate its faces). Adding those shapes requires
an explicit typed texture factory/artifact-upload contract in a later stage. Artifact schema/version and asset importer version are unchanged;
ordinary authored asset import retains its existing conversion/compression policy. Failed decode clears the output artifact.

## Animation editor publication consumers

AssetEditor subscribes to publication only for AnimationClip, AnimationControllerAsset and BlendSpaceAsset. A successful Open caches the stable handle and publication revision; publication and the following legacy reload callback share that revision check. External edits may mark an asset dirty and still require synchronous cache refresh. Other asset editors retain their existing publication policy. Repeated Open of the same GUID is idempotent. Editors retain an AssetEditSession with an exact source snapshot and separate writable working copy; external publication replaces that session, never edits Registry current in place. Close, failed Open and destruction release the two subscriptions; per-open weak guards also invalidate callbacks already copied for dispatch.

Clip PreviewMesh is a build dependency in newly saved headers. BuildAssetGraph corrects historical runtime-classified Clip preview header edges only when the document has a matching PreviewMesh build-input edge. Skeleton, SpriteFrames and other consumers keep independent runtime edges; actual runtime use still requires packaging. Collection does not rewrite historical documents.

AnimationEventDocument has a local compatibility reader for the historical `_kind: {}` encoding produced before the event enum had reflection. Only the empty object retains the former Cosmetic default; its original Gameplay identity cannot be recovered. Missing fields retain defaults, canonical `kCosmetic`/`kGameplay` strings read normally, and nonempty objects or unknown values fail document loading. The generic enum serializer and JSON archive remain unchanged; historical source files are not rewritten on read.


## Native animation trim, import and isolated preview

AnimationClipTrim uses the existing native sampler, source Skeleton/root-motion metadata and explicit output duration/loop intent.
The current artifact preserves only linear values: nonlinear multi-key tracks are rejected. Minimal original bracketing keys may
lie outside playable0..duration to preserve exact native NLerp; normalized boundary-key insertion would change the curve. Events
use [start,end), Sprite terminal hold is explicit, and source remains unchanged on failure. Normal handler/artifact/Cook paths retain
these guard keys and require their own numerical evidence.

AutomationAnimationPreviewService belongs to EditorApp. It shares the existing before-update/before-render delegates; subscriptions
are removed and GPU completion joined before owner shutdown. It creates no global preview manager or second Scene clock. Preview
sampling uses private native Controller state/evaluation, explicit typed parameters/state and no transitions/Lua/live Animator.
Three-dimensional output uses native AnimationClipPreview skinning/render targets; Sprite output uses a dedicated owned Scene/camera
submitted to the existing RenderPipeline capture path. Neither swaps the active Scene or camera.
AnimationClipPreview owns its private SkinningSystem. Each sample begins a local CPU cache generation without replacing the active
runtime skinning owner, submits/waits the native skin calculation and obtains only current-generation completed output for the exact
mesh/entity. The viewport borrows that output for existing indexed draws and clears it before mesh/cache teardown; missing output
cannot silently become a successful bind-pose sample. Sprite preview recalculates the camera matrix after final projection settings.
Scene::UpdateBounds synchronizes each skeletal component's derived bounds-vector size from its current Mesh before indexed writes.
This derived frame cache is separate from the public owning Ref/GUID binding and its exact Undo snapshot; normal mesh changes/reloads
are synchronized at the same existing frame boundary.

Requests require exact project/asset identities and source edit/published revisions, pin every used Clip/Controller/Blend/Skeleton/
Mesh/Sprite/Texture identity/revision/dirty state, and reject drift before render, completion or read. One active job,8 samples,
8Mi total pixels,8 retained completions and8MiB reads bound work. Tokens expire before cancel/release; queued callbacks own only render
values and a weak token. PNG hashes/request containment are rechecked at read. Capture transport alone is not visual acceptance.

Public animation.trim creates a fresh project asset through the normal handler. animation.import uses a fresh dedicated project
FBX directory, all animation stacks, no material import, clean existing assets and normal importer GUID bindings. Optional include_mesh
defaults false; true preflights with identical LoadExternalMesh settings and rejects any nonempty material texture reference before
normal ImportResource. It retains cache owners/source/settings hashes and returns all take/Mesh/Skeleton GUIDs for explicit selection.
The CPU parser check is separate from the actual Editor loader/cache/GPU path. Existing multi-output import does not claim atomic rollback.

Skeleton Mesh public binding uses only the typed _mesh_guid descriptor. SetPropertyCommand retains the owning Ref/GUID pair and
restores it without reloading a new object behind the same GUID; all other component fields remain intact. Remove/Undo retains
the complete CSkeletonMesh value/enabled state. Both validate original weak Scene lifetime, Scene GUID/full Entity and pending
deletion before restoring. No generic snapshot registry, material authoring API or new runtime owner is introduced.

Owning Automation Undo snapshots are scoped to the open project. Editor service shutdown first unsubscribes and joins GPU work,
then stops pending Automation requests and clears its history before resource unmount. This releases retained Mesh/material refs
while runtime services still exist, including snapshots whose weak Scene has expired; history does not survive a project handoff.


### Runtime skinning output readiness

SkinningSystem selects the existing CPU path when the active compute variant or its owned structured buffers are not ready. Native
allocation readiness and a ready recorded dispatch are distinct from GPU completion. Selected current-frame outputs have a unique
logical generation; a never-recorded attempt cannot seed same-pose reuse. CPU and GPU producers track their input identities separately.
Buffers retaining immutable CPU upload versions are replaced as GPU-write targets so later draw/readback version replay cannot overwrite
new GPU results. Source vertex streams and valid previous-position history remain owned independently. Compute bindings are command-local.
If readiness is lost after output selection, existing CPU skinning initializes that same selected backing before later Draw/BuildAS vertex
binding capture. RenderGraph callbacks mutate this cache on the application recording path; backend workers consume immutable packets.


## Scene document and instance boundary

Persistent Scene headers keep their original GUID, URI and `Scene` / `Ailu::SceneManagement::Scene` type spelling. `FindAssetType` maps those names to
SceneAssetDocument; `AssetTypeName` writes the existing full Scene name, including database and BuildGraph metadata. No second .almap file or GUID is created.
Registry current owns only the published SceneAssetDocument. Its loader retains dependency metadata/Build closure without scheduling or pinning entity payloads.
Scene documents can load in CPU-only mode; resolving a document never initializes runtime Scene state. Full runtime closure remains a package requirement.

SceneMgr::PrepareAssets queues unique eager entity/HUD/Prefab requests through the existing AssetLoader, then waits through that coordinator. It validates
all expected-type occurrences and rechecks batch canonical identity, exact version and active pins before creating entities. ResolvedAssetSet owns these
transaction snapshots/bindings and real prepared embedded-material fallbacks; it has no global lookup, cache, independent count or worker mutation authority.
Concrete Scene instances retain their successful preparation bundles, including resources referenced only by GUID. Sprite fields copy existing prepared bindings.
EntitySerializer borrows the set and performs preflight, shell creation, common component restore and hierarchy commit without IO or new pin acquisition.
Prefab instance GUID remap/override workflows remain in PrefabSystem; initial component restore is shared with eager Scene and subset instantiation.

SceneMgr saves only its explicit editing instance through BuildSceneDocument and AssetEditor::SaveSceneDocument, with expected Catalog edit and document
snapshot revisions. Saving publishes a fresh document version through the existing atomic file/commit transaction. Generic Save refuses dirty Scene documents
because Registry current may still describe the last saved file. Play/temporary instances are separate owners; document publication does not replace active ECS.
Safe explicit reopen checks dirty instance state, fully constructs its replacement before activation, and retains old render borrows until their recording join.
Eager loading remains the default. Opt-in Scene streaming uses a SceneMgr-owned SceneStreamingSystem over the same AssetSystem request/pin authority;
see [Scene entity streaming](scene-ecs.md#entity-streaming-runtime). The scheduler holds only pending group demand, validates published snapshots before
owner-thread ECS integration, and transfers ownership to actual Scene consumers. It introduces no second current cache, IO worker or forced GPU wait.
Scene Header-only Runtime dependencies remain Scene-owned; entity/Prefab references aggregated into a published Header retain their group ownership.
Scene grouping, streaming validation and bounds baking are static SceneStreamingSystem operations over SceneAssetDocument; there is no separate streaming document.

Prefab instantiation retains the prepared group through actual full-generation entity consumers in Scene's existing bundle collection. All entities in a group
share the same Ref/binding controls; this is not another demand counter/cache. Refresh prepares actual+incoming fields before mutation, restores probes by
borrowing that set, then replaces actual surviving consumers with the effective closure. Temporary probes retain no bundle. On partial Refresh failure only
the latest conservative union remains, not an accumulated history. Actual destruction releases the consumer; detached or unpacked survivors remain owners.

### Persisted Widget brush references

The shared typed extractor retains known persisted style and ProgressBar brush Texture GUID fields in package closure even when their current brush type
is Color, None or the default. These dormant fields are OptionalRuntime with their exact field origin; active texture-using brushes remain RuntimeRequired.
Optional package closure does not trigger Required loader scheduling or add dependency residency pins. This preserves authored values across later brush-type
edits without eagerly loading dormant textures. Build collection and runtime loading consume the same reference metadata with their distinct policies.

The public Automation asset.save command captures a Scene through the existing SceneMgr::SaveScene boundary, after its permission and expected Catalog edit
revision checks. It requires the matching manager-owned active authored instance in Edit mode; Play, Simulate, temporary and mismatched instances are refused.
Generic dirty Scene-document Save remains rejected, so a stale Registry document cannot replace unsaved ECS edits. Non-Scene assets retain normal authoring Save.

## VFX package reference validation

PackageVerifier independently validates nonempty typed VFX renderer references from packaged document bytes against manifest assets and resolved
subassets. Missing Material/Texture/Mesh or incompatible types fail dependency verification with source/origin and expected/actual type diagnostics.
This matches collection of explicit references without changing global OptionalRuntime semantics or requiring default empty references.
The verifier uses its packaged type table and existing type compatibility logic,not a source catalog/runtime resource fallback. VFX child graphs
retain their separate bounded closure/cycle check. Static source-free verification does not execute Lua or certify actual Player rendering.

### Cold authoring saves and portable Script sources

`AssetEditor::Save(Guid)` resolves the current snapshot first. A clean Catalog entry whose current was evicted loads through the existing owner
pipeline before the ordinary save transaction; an unsaved dirty current is retained and is never replaced by older disk contents. Unknown,
subasset, readonly and reentrant saves reject before that load. Publication callbacks are followed by a fresh Catalog/current identity check.

`ScriptAssetHandler::Save` maps a physical SourceFile through the current Storage mounts when possible, then stores the existing logical/owner-relative
sidecar representation. It preserves GUID and Lua bytes. Build declaration analysis also accepts legacy absolute sources only when both lexical and
canonical paths remain inside the same asset domain; traversal and junction/symlink escape reject. Only the local build input becomes relative.
The legacy document is not rewritten by graph collection: use the normal authoring Save to migrate its sidecar reference before source-free packaging.
This does not relax general package path checks or the strict dynamic dependency policy.

### Streaming delivery diagnostics

Streaming Editor and Automation consume the existing SceneMgr coordinator and AssetSystem diagnostics. Scene group snapshots contain values and GUIDs, with no persistent asset Ref/pin acquired for inspection. Scene-local loaded dependency counts do not represent asset-global resident bytes or native retirement. Manual scene demand does not force Evict or bypass another consumer's residency; releasing a panel or Automation request simply releases that owner's scheduler token. Build closure still scans the complete SceneAssetDocument, including unloaded groups, independent of runtime demand.

Scene default policy, named configuration groups and root exceptions are persisted in that same SceneAssetDocument. Configuration-group GUIDs identify authored policy collections, not AssetRefs or new resource owners. Multiple roots sharing a configuration group retain independent atomic bounds and demand. Metadata views report effective policy provenance without resolving assets. Enabling or rebaking Distance authoring may require existing mesh bounds through the shared capture path; invalid required bounds remain validation failures.

## Asset document compilation boundaries

`Assets/AssetDocumentHeader.h` owns the shared reflected header and header-only loading declaration. It depends on
`Assets/AssetDependency.h` and core value contracts; Object-derived `AssetHeaderProbeDocument` belongs to its separate header.
Audio, Terrain, Widget and Vfx documents include this shared header without loading scene and animation documents.

`Assets/AssetDependency.h` owns EAssetDependencyType, AssetDependency and the existing serialized document version constant.
AssetCommon re-exports that contract while retaining domain, dependency-origin and handler/load/save orchestration values.
`Assets/AssetLoadResultTypes.h` owns SubAssetLoadResult; `Assets/AssetEditSession.h` owns AssetEditSession and AssetEditPublication.
The session contract includes complete residency-pin and child-candidate values without Database, Registry or import-setting implementations.
AssetEditor re-exports the session contract. Consumers that invoke authoring APIs still include AssetEditor directly; a shared session
keeps its existing snapshot/working references, pin lifetime, member order and revision/generation semantics.

The original AssetDocument.h remains a compatibility aggregate. Reflected definitions live once in
`Assets/Documents/{Shader,Texture,Mesh,Material,Animation,Sprite,Input,Graph,Probe,Scene}Documents.h`; ShaderDocuments
also owns ScriptAssetDocument. MeshDocuments includes SkeletonJointDocument/SkeletonAssetDocument. SceneDocuments
retains complete component, physics, prefab-instance and streaming values required by its by-value schema.
PrefabAssetDocument includes SceneDocuments for its stored SceneEntityDocument; SceneDocuments only forward-declares
PrefabAssetDocument in validation signatures, so the two owning headers do not form a cycle.

Types, reflected field order, metadata, defaults, document versions and custom serializers are unchanged by this split.
AssetDocument.cpp implements the existing scene/animation custom serializers, and real cross-family handlers can use
the compatibility aggregate. New generated pairs are produced by AiluHeadTool, which also retires the aggregate's
previous definitions through its same-stem final generated include.

## Semantic catalog metadata and isolated previews

Editor Automation exposes `asset.catalog_metadata` as a bounded read-only projection of the normal Catalog and published handles.
The default query does not prepare every asset or create GPU resources. `prepare_mesh:true` explicitly invokes the existing MeshAssetHandler CPU
PrepareMesh path for one supported glTF source. Source/dependency leases and a shared GltfParser expansion preflight bound input bytes,
node depth/cycles/instances and expanded accessor elements before decoding. It does not write DDC or instantiate runtime GPU objects.
The bounded 256-entry owner cache is keyed by GUID/type/edit revision and live document/source/dependency proof; changed proof invalidates it.

Source-derived bounds are local meters and separate from the published snapshot. Placement requires `geometry_source_matches`: current source/type/edit proof and the CPU position/index hash must match the current Ready published mesh.
`snapshot_source_matches` separately requires the complete artifact key (or native artifact) proof; direct authoring imports may legitimately lack that key. Native .almesh sources use the corresponding CPU artifact proof.
Unknown metadata or source/snapshot relationships remain explicit; source changes do not silently reimport assets. Prefab member/root metadata
is available, but recursive bounds are currently unknown, so automatic layout refuses those Prefabs.

The external Toolkit maintains a disposable project `.ailu/game-creation/asset-catalog-v1.json` and an independent revisioned manual labels file.
These are derived observations and authoring suggestions, not AssetDatabase replacements. GUID/type bind annotations, and local license notice
hashes prove file identity without inferring license applicability from asset names. Missing cache can be rebuilt through normal native queries.

AutomationAssetPreviewService is Editor project-service owned. Explicit requests use existing AssetPreviewGenerator/ImageCaptureService and a
natural render hook, one active request, 60-second deadline, at most eight retained jobs and bounded PNG reads. Mesh/Material/Sprite/Texture are
supported; Prefab preview is explicitly unsupported. Source hash, published revision and source_match are distinct receipt fields. Preview requests
may cold-load the selected asset; ordinary catalog Search does not import or capture. Shutdown/cancel retains normal owner/fence cleanup.
## Static volume textures

The Editor Asset Browser accepts a single scalar VDB density grid through an optional isolated converter. The imported Texture3D document links the project-owned dense R16_FLOAT payload; runtime initialization does not require OpenVDB. The native payload retains the source affine, index bounds and axis order. See [static VDB density import](../../Scripts/VdbImport/README.md).
