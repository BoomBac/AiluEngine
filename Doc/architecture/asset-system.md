# Asset System Architecture

## Purpose

本文档描述 AiluEngine 当前 asset/resource 系统中几个容易混淆的层次。

主要入口：

- `Engine/Inc/Framework/Common/ResourceMgr.h`
- `Engine/Inc/Assets/Asset.h`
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

`ResourceMgr` 横跨这些层次，当前作为 orchestration facade 存在。

`ResourceMgr.h` 对 Scene、Font、SkeletonAsset 和 DerivedDataCache 等实现类型使用前向声明；需要完整类型或文件操作的调用端自行包含对应头。
ImportSetting 的公开默认参数仍通过 `IParser.h` 暴露，后者依旧带入 Mesh/Texture 定义，因此该头尚不是完全轻量或 SDK-free 的资产接口。
头依赖收敛不改变 ResourceMgr 的成员布局、注册/发布所有权或初始化/销毁顺序。

## Asset document

Asset document 是可持久化的资产描述。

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

`Publish` 表达“新的 runtime object 成为该资产当前版本”。

## ResourceMgr

### CPU payload diagnostics

Runtime asset owners implement `ICpuPayloadProvider` (`Framework/Common/CpuPayload.h`) as an optional secondary capability, preserving their reflected base.
All current registered handler types support it. ResourceMgr deduplicates held Objects, queries this capability once per owner and emits generic per-type/object
used/capacity/availability values; no asset-specific sizing dispatch or category-specific CPU DTO fields remain. New asset types enter telemetry and native
type/object views by implementing the capability. Queries follow the owner's existing thread/lock contract and do not load or serialize assets to estimate bytes.
Referenced assets and GPU/pool backing are excluded; known subsets carry coverage notes and unsupported data remains unavailable. Shared Widget tree nodes are
claimed once in a capture-local CpuPayloadContext. The non-Object default Font is captured through its existing ResourceMgr owner key.
Object rows also expose their typed runtime `_object_id` directly from `Object::ID()`, without parsing the display identity string.
The non-Object Font row keeps invalid ObjectId (0). This identity is process-local and is independent of persistent asset GUIDs.
Mesh material strings and standard metadata containers remain Payload-only; their bytes are not evidence of allocator Owner coverage.
See [memory allocation](memory-allocation.md) for exact domains and exclusions. Asset/document/artifact wire formats are unchanged.

### Persistent registration and internal cache

`RegisterAsset` installs a metadata row, its owning loaded-object cache entry and registry snapshot in one operation. Callers do not separately register a pool object.
Replacing an existing GUID/URI retains the `Asset*` and its Editor modification revisions, while copying object/domain/artifact/source metadata. URI/GUID conflicts
are rejected or assigned the existing documented fresh-GUID behavior; `override=false` never replaces a registered entry. A null object represents unloaded metadata.
`UnRegisterAsset` removes that row's cache and handle together. Shared objects may have multiple persistent aliases; reverse lookup selects a live owner, and removing
one alias retains other aliases and their handles. `CreateAsset` uses this registration path for both new and overwritten objects. `MoveAsset` changes the URI/cache
key under the owner lock without republishing the snapshot. Registration itself does not save a document or index.
`UnmountProject` removes project aliases while retaining nonproject cache entries still owned by live assets, then reselects reverse owners. Removed asset,
subasset and cache references are retained until the owner lock is released before final destruction.

Cache and snapshot commits are serialized by the asset mutation lock. Registry publication can defer an `AssetPublishedEvent`; ResourceMgr dispatches it after
unlocking so observers can query/register assets. All captured observers run; direct `AssetRegistry::Publish` still propagates the first observer exception after
dispatch. For a committed persistent registration, ResourceMgr logs observer failures and retains the coherent commit. Runtime registration retains its existing
failure/rollback contract. Header and ScriptResourceDependencies remain the authoritative registry dependency graph; the legacy `Asset::_dependencies` display
metadata does not implicitly replace that graph. Reload updates cache/artifact metadata before dispatching its event.

The old public `RegisterResource` / `UnRegisterResource` APIs are removed. ResourceMgr's private `CacheResource` supports existing loader/bootstrap workers and
ResourceMgr-owned builtins, including GridPlane; it is not another public registration entry. Render-owned Wireframe Shader caches and Cloud textures retain their
own Refs. Font atlas pages retain texture Refs through their Font owner. Editor Billboard identities use `runtime://editor/billboard/*`, and Gizmo/Pick passes retain
owning material references through recording/execution. No Engine-to-Editor C++ dependency or new global cache is introduced.

### Transient runtime resources

`RegisterRuntimeResource("runtime://<name>", shared_object, optional_guid)` is the owning-thread entry for generated objects.
It returns `RuntimeResourceResult` with success, GUID and a diagnostic code/message. It installs the GUID/ID and reverse-object
lookups, transient pool entry and AssetRegistry publication together. ID, GUID and already-registered-object conflicts fail
without replacement; publication failure removes the candidate lookup/pool/registry entries so the same identity can retry.
These records are separate from `_asset_db`, documents, pending saves, DDC and project mounts. They are never serialized.
The runtime URI is an identity, not a filesystem mount or a durable asset reference; do not save its GUID in authoring documents.

`Get`/`GetRef`/`Load` by GUID, and lookup/load by exact runtime ID, resolve the object. `GetAssetGuid` and `GetAssetPath` expose
its identity; `GetAsset` returns null because there is no asset document row. Typed GUID lookup rejects incompatible types.
`ReleaseRuntimeResource(guid)` removes registration and immediately invalidates old handles. Reusing the ID/GUID publishes
a new handle generation; old handles remain invalid. External shared references and already-created audio voices retain
their own lifetime. Stop voices before deleting their source files; release registration does not implicitly stop playback.
Runtime shutdown releases all remaining transient objects and clears the registry. Mutation follows ResourceMgr's owning
thread contract; an active Application rejects worker-thread registration/release. Transient GUID, exact ID and object-ID
indices share a mutex; owning `GetRef`/`Load` results copy a shared reference under that lock and can safely overlap release.
Persistent URI loads do not scan or enter the transient pool. Transient changes do not mutate the existing persistent pool.
The legacy `ResourceBegin`/`ResourceEnd` and `TotalNum` enumeration still describes that persistent/legacy pool; transient
objects are accessed by their explicit identity and are not inserted into browser-style resource iterators.
As with existing asset identities, reference-returning `GetAssetGuid`/`GetAssetPath`/`GuidToAssetPath` and raw `Get` results
belong to the owning thread and must not be retained across registration changes/release. Publication callbacks run outside
the asset/runtime locks. No global owner is added.

For a generated AudioClip, set `_runtime_path` to an existing WAV/audio source and register the clip through this entry,
then pass the returned GUID to `Audio::Play` with `_is_3d=true` and a position. The source file belongs to the caller; the
registration itself performs no filesystem writes. Persistent audio with an Asset identity needs only `RegisterAsset` with its loaded object;
metadata-only audio has no playable object and returns an invalid voice. The old pool-only/two-step registration entry points are no longer public.

Native consumption and lifetime examples are documented in [native-sdk.md](native-sdk.md).

`ResourceMgr` 当前承担较多职责，包括：

- asset mount/domain/path；
- asset database；
- create/delete/rename/move/save；
- import/reimport；
- reload；
- file watcher integration；
- sub-assets；
- async/sync tasks；
- runtime resource lookup/loading；
- access to AssetRegistry。

这是当前事实，不代表新增资产逻辑都应该继续加入 `ResourceMgr`。

新增功能优先问：

```text
Is this path/mount orchestration?
Is this importer/handler logic?
Is this registry state?
Is this DDC/artifact logic?
Is this editor-only workflow?
```

再选择位置。

## Synchronous import result

`ResourceMgr::ImportResource()` runs synchronously and returns the first runtime object for which asset creation succeeded.
A null result means no registered output (including unsupported/missing input, an invalid destination, duplicate input, or importer failure).
This API does not distinguish those null-result causes or expose partial sub-asset failure details. Editor batch progress uses this
result for file-level success/failure; it does not infer success merely from returning normally. Single-file import may still stall the
main thread; Editor queue preparation/yielding only gives drawing opportunities between files.

## Asset domains and paths

当前可见 domain/path scheme 包括：

```text
engine://
editor://
project://
```

路径转换应通过现有 ResourceMgr/path API。

`ResourceMgrInitConfig` 显式指定 Engine、Editor、Project、数据库和缓存根，并控制 project/editor domain 挂载及只读状态。
不挂载 project 时，ResourceMgr 不加入 project domain，`project://` URI 的 native resolver 返回失败；无缓存根时不会创建 DDC。
`Initialize(bool)` 保留兼容语义，并从当前 ProjectManager 工程推导 project/cache 配置；独立基础宿主使用显式配置重载，不要求打开工程。
`FileManager::SetCurPath` 只更新 FileManager 内部的相对路径基准，不改变进程 CWD。
显式配置会验证 Engine 根及数据库、已启用的 Editor 根及数据库；DDC 目录创建异常返回初始化错误并包含 cache root，交给 EngineRuntime 回滚。
兼容重载保留旧的缺失数据库容忍语义，以免改变已有 metadata-only fixtures。

对于先以 base mode 启动、随后在同一进程挂载工程的场景，`ResourceMgr::MountProject(const ResourceMgrProjectMountConfig &)` 在保留已挂载 `engine://`、`editor://` 域的前提下追加 `kProject` 域、创建工程 DDC、加载工程 `AssetDatabase` 并清理孤立缓存；若挂载失败或工程加载回滚，`ResourceMgr::UnmountProject(fallback_cache_root)` 等待 `_task_group`、停止目录监视、仅移除 `project://` 资产/子资产/runtime resource 与 `AssetRegistry` 槽位、恢复回退缓存并保留内置域继续运行。

`AssetPath` aliases UTF-8 `String`; `SystemPath` aliases native `Path`. ResourceMgr's URI-to-GUID
lookup table and runtime resource pool use UTF-8 keys. Runtime pool keys also include raw runtime IDs;
encoding those IDs does not add a URI scheme or otherwise change their identity.

`TryNormalizeAssetUri` validates bounded UTF-8 and rejects embedded NUL, native paths and mount-root
traversal. `TryResolveAssetUri` resolves a logical URI to native `Path`; additional separators after the
scheme cannot turn its relative suffix into an absolute native path. `GetResSysPath` returns `Path` and
also decodes absolute UTF-8 source references read from asset documents. `GetAssetUri(Path)` performs
the reverse mount lookup; filesystem locations are not passed through the logical URI normalizer.

Asset and ResourceMgr logical URI APIs use UTF-8 only. Asset constructors accept `StringView` and reject
malformed encoding/NUL; there are no wide constructors or `AssetPathWide` adapter. Load/Get/Create/Move,
resource pool IDs and import settings use UTF-8 directly. Raw runtime IDs retain their
identity; asset registration uses the explicit runtime domain for such IDs. Runtime pool insertion
validates encoding; lookup does not repeatedly encode an already UTF-8 key.

AssetBrowser and ResourceBrowser apply their own directory, type, name and path predicates while iterating the asset database.
Native clients migrating from `ISearchFilter` / `ResourceMgr::GetAssets` can use `GetAsset(uri)` for an exact URI lookup,
or iterate `Begin()` to `End()` on the owning thread for a filtered scan, including through a const `ResourceMgr`.
The former directory predicate matched the immediate parent, the path predicate compared full asset paths, and the filename predicate matched prefixes of the filename stem.
Clients that linked the removed method must rebuild after migrating.

Asset handler contexts use UTF-8 `_asset_path` and native `Path` for `_system_path` and cooked payloads.
Mount roots/databases, import source/destination and external loader arguments are native `Path`.
Asset `_external_asset_path` is a UTF-8 serialized source reference (URI, source filename or absolute
source path); resolve/decode it before filesystem access. Serialized field names, versions and GUIDs
are unchanged. ResourceMgr `GetAssetPath` and `GuidToAssetPath` return references to stored UTF-8
URIs (or a stable empty string), never converted temporaries.

FileManager has one native `Path` API family; text read/write uses UTF-8 `String` and binary operations
retain their byte contracts. Wide-path forwarding overloads, locale-dependent wide text streams and
duplicate wide current-path caches have been removed. `PathUtils::FromUtf8/ToUtf8` provide strict
throwing forms of the existing Try conversions for internal paths; use the Try forms for recoverable
input validation. Window titles likewise use UTF-8, with UTF-16 conversion at Win32/DX12 calls.

UTF-8 GetAsset first recognizes an exact registered key, including established legacy runtime keys;
only an unregistered input goes through strict URI normalization. Strict parsing must not make a
previously registered GUID's own canonical key unresolvable.

Rename/move update URI and pool indices without unregistering the AssetRegistry slot. A path change
therefore retains the runtime snapshot, generation, revision and dependency links. RegisterAsset
rejects a URI already owned by another GUID rather than silently overwriting its lookup entry.

不要在 subsystem 中重复拼接 engine/editor/project system paths。

## Reload model

File watcher 不应直接在 watcher callback 中任意替换 runtime state。

现有设计已经体现 queue/mark/apply 的方向：

```text
watcher detects change
→ mark/enqueue reload
→ ResourceMgr Tick / synchronization point
→ load candidate
→ Publish
```

新增 hot reload 应保持这种“异步发现 + 稳定点发布”的思路。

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

`AssetRegistry` 存储 dependency/dependent 信息。

`EAssetDependencyType` 的公开/反射枚举仅为 `kRuntime`（0）、`kBuild`（1）、`kBuildAndRuntime`（2）。
旧名称 `kHard`、`kSoft`、`kEditorOnly` 历史上全部映射为 0，不代表三种不同依赖策略。
`AssetDependency::Deserialize` 和快速 header reader 在读取旧文档时显式将这三个名称映射到 `kRuntime`；
正常保存只写规范名称，磁盘 document/artifact 版本保持不变。内置资产和项目模板已迁移为规范名称。
外部项目可用 `Scripts/MigrateAssetSpellings.py <project-root>` 预览，再以 `--apply --backup-dir <new-external-directory>`
离线迁移；该工具同时修正 Shader metadata 的历史拼写，仅改对应 token，保留 BOM/换行/无关字段并备份原始字节。


修改 importer、shader include、material/texture、mesh dependency 等系统时，应尽量让依赖关系显式，而不是通过“全量 reload”解决。

CPU-only build graph extraction also covers game UI assets:

- `SceneAssetDocument._game_ui_asset_guid` is a runtime-required reference from the scene to its HUD widget asset.
- `WidgetAsset` trees are walked as self-describing JSON. `Image._texture_guid` (and any future serialized
  brush `_texture_guid`) becomes a runtime reference with an origin such as
  `Root/RootCanvas/HealthBar._texture_guid`.
- Per-element `UIElement._guid` is instance identity and must never be collected as an asset reference.
- Missing referenced textures produce the existing `MISSING_GUID` diagnostic with the field-origin chain.

## Sub-assets

ResourceMgr 支持 sub-asset register/unregister。

任何 sub-asset identity 改动都需要检查 owner asset GUID 和 reload 后 identity 稳定性。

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

普通 Editor GUI/自动化资产创建统一使用 `ResourceMgr::CreateAndSaveAsset`，项目路径/可写/设备名/别名与冲突检查、候选保存、索引提交和发布由资产层组织。
`RegisterAssetDocument` 原地登记既有文档并保留 header GUID，路径/类型/GUID 冲突在发布前拒绝；不会通过冲突自动生成另一份身份。
WidgetAuthoring 仅保留 Widget body 构造、控件树验证与内容幂等策略，调用相同通用入口；没有自己的持久化或发布路径，也不自动添加 profile 根。
低层 `CreateAsset` 保留内存注册/延迟保存兼容语义；普通创作入口不再依赖它来模拟持久化成功。

handler 共用的 `SaveAssetDocument` 和项目索引 `SaveAssetDB` 经 `SaveAssetArchiveAtomically` 完整写入同目录临时文件，成功后替换目标。
handler context 仍指向真实文档路径，避免改变 Mesh identity 或相对 sidecar 的解析。单文件失败保留旧字节，revision/依赖仅在成功保存后更新。
`SaveAllUnsavedAssets` 返回 bool，失败保留队列供重试；`UnRegisterAsset` 同时移除 pending 指针和资源/子资产索引。
单输出图片/音频导入在 metadata 就绪后复用候选提交；多输出 Mesh 等仍按原批次补齐交叉引用，再走共同保存接口并传播失败。
这些保证不等于文档、索引、来源 sidecar、派生 artifact 或既有多输出覆盖之间的全事务。

`AutomationContentService` 创建 ScriptAsset、Sprite、Material 和 Prefab 文档时同样调用通用创建保存入口。Batch mode 的 `ResourceMgr::Finalize`
不会保存 asset DB，因此 authoring 路径必须显式持久化；否则新资产在重启 Editor 后只能靠路径重新发现，GUID 引用
（scene 中的 script/sprite/material）会失效。

`asset.create` 只接受 `project://`，且不覆盖已有资产。Recipe 的批量创建在失败时会 unregister 已创建 asset 并删除其
文件；脚本更新由 destructive `asset.write_script` 单独负责。详见
[content-authoring.md](content-authoring.md)。

## Script resource declarations and package closure

Script defaults are declared in Lua typed variables (`Widget("project://...")`, `InputAction("GUID")` and the existing typed asset constructors).
`AnalyzeScriptDeclarations` is shared by source import/load/save, the existing ScriptComponent Inspector, collection and static package verification.
It does not execute Lua. Inspector synchronization also uses static defaults; normal runtime prototype execution retains its lifecycle.

The Script handler derives Runtime edges from source and projects them into `Header.Dependencies`. Previous Build responsibilities remain intact;
a source-removed runtime use of BuildAndRuntime becomes Build. The runtime dependency cache has no authoring setter. Save failure retains the previous cache,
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

如果未来 plugin 可以注册 importer/handler，卸载 plugin 前还必须先移除其 registry callbacks/handlers 和 outstanding jobs。

## Current pressure point

长期方向可以逐步减少 ResourceMgr 的“万能入口”角色，但这不是普通任务的默认重构目标。

普通任务应：

- 在正确 layer 添加最小改动；
- 不额外扩张 ResourceMgr；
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

`ResourceMgr::Initialize` clears any previous package context and installs the validated manifest before loading runtime
Shaders. `ShaderArtifactCache` owns this immutable package index. Graphics/compute/DXR preprocessing reads `.ameta`,
and variant hydration resolves only the indexed package artifact key. It does not validate development dependency paths
or consult the developer cache. Missing metadata, missing variants, corrupt payloads and incompatible metadata/ABI fail
explicitly; strict mode never enters source compilation, including force-compile requests. PSOs are created on the
runtime device from portable bytecode and serialized root signatures. DXR still uses DXC reflection interfaces, so
shader cooking alone does not authorize removing the DXC runtime DLL.

Player requires explicit `manifest_v1` mode and strictly validates the manifest named in `player.json` against the package's `Data` directory.
Developer-bin staging and the source benchmark fixture also use this entry. `AiluRuntimeSuite document-manifest` records document-v1 identities and
file hashes for these mutable source fixtures; source shader compilation remains enabled. This development manifest is not a cooked release package.
It lends the parsed manifest and its data root to `ResourceMgr` during synchronous initialization. Runtime asset registration and
shader artifact setup consume the same validated records without reopening the JSON. Path-based `ConfigRuntimeManifest`
remains available for standalone hosts and retains its runtime-fast read and validation behavior.

Packaged Player mode does not create an ImGui layer even with an ImGui-enabled shared Engine build. Backend initialization,
presentation and texture bookkeeping check the actual ImGui context, keeping the embedded ImGui shader compilation and
Editor font dependency outside packaged Player startup.

### Optional packaged PSO recipes

PSO Recipe asset references stay logical Shader asset URIs; strict Cook validation resolves each asset document's
`_file` to the existing ShaderCook source URI before checking its pass/kernel/variant. Build/Verify check Recipe
checksum, schema and count strictly. At runtime Player/ResourceMgr can discard an invalid optional Recipe while still
verifying all required asset and Shader payloads. ResourceMgr passes only accepted files to the already-created PSO
manager; package cache initialization never independently scans an unvalidated file. Runtime capture does not rewrite
the Recipe payload or invalidate the package manifest.

## Physics3D component documents and numeric fidelity

Scene and Prefab physics use local component schema 0/1 rather than changing the scene format. `ScenePhysics3D.cpp` implements
shared `CaptureFrom`/`ApplyTo` conversion and preflight validation. SceneAssetHandler and Prefab instantiation reject invalid physics
before entity creation, with entity/GUID diagnostics; legacy source files are never rewritten during load. Explicit Scene captures
and Prefab saves write schema 1. Full field/default/trigger compatibility rules are documented in [physics3d.md](physics3d.md).
`SceneAssetHandler` respects ResourceMgr's existing CPU-only mode when constructing Scene, allowing the production loader to be used
without renderer/GPU resources; ordinary Editor/Player construction still requests render resources.

JsonArchive's file and string writers retain RapidJSON's default round-trip floating precision. Four-decimal truncation is not used:
small valid collider dimensions and nondefault physical parameters must survive repeated saves. Typed scalar read failures include
the field path, and u32 narrowing rejects overflow; LoadAssetDocument catches these failures and reports the source asset path.
Absent optional fields continue to retain source initializers through SerializerWrapper's HasField guard.

Scene tag documents additionally persist the Prefab-local `_prefab_entity` GUID. This additive optional field preserves
instance row identity across Scene save/load without conflating it with the Scene entity GUID or changing scene format 4.
Older files lacking the field retain an empty GUID; no name-based membership repair or automatic source rewrite is performed.

## Hygiene consolidation (2026-12-02)

`ResourceMgr::GetAsset(const Guid&)` looks up the existing asset map directly. It returns a borrowed pointer on the owning thread,
with the same lifetime as URI lookup, and does not include transient runtime registrations without an asset document.
Asset handlers and ResourceMgr share the private document loader, including custom `Deserialize` and exception-to-failure behavior.
Binary artifact scalar/string primitives are shared privately within Assets; section layout, order, versions and successful bytes are unchanged.
Animation clip importer version is independent from texture importer version and remains 2, preserving existing animation cache keys.
MSDF Font metadata now reads RapidJSON directly; the obsolete TextParser/INIParser layer is removed.

## External texture decoding

`ResourceMgr::LoadExternalTexture` uses `TextureImporter::DecodeExternal`, then the existing `CreateTextureFromArtifact`/`Apply` upload path.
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

AssetEditor subscribes to publication only for AnimationClip, AnimationControllerAsset and BlendSpaceAsset. A successful Open caches the stable handle and publication revision; publication and the following legacy reload callback share that revision check. External edits may mark an asset dirty and still require synchronous cache refresh. Other asset editors retain their existing publication policy. Repeated Open of the same Asset is idempotent. Close, failed Open and destruction release the two subscriptions; per-open weak guards also invalidate callbacks already copied for dispatch.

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
