# Plugin foundation

## Current implementation

M0–M6 provide `DynamicLibrary`, Plugin ABI v1, internal `PluginModule`, `PluginManager`, threaded lifecycle
tests, Editor lifecycle integration, manifest discovery/autoload and an Engine-owned registration scope.
The scope stores host records and typed Editor automation handles; menu, panel, dock and general callback
service APIs remain separate follow-up work.

## Dynamic library ownership

`Engine/Inc/Framework/Platform/DynamicLibrary.h` owns one Windows loader reference without exposing `HMODULE`.
The object is non-copyable and non-movable. `Load` rejects replacing a loaded handle and records an absolute,
lexically normalized path. Missing files report the path and Windows error. Symbol lookup returns null for
unloaded libraries and missing/invalid names. `Unload` is idempotent, and the destructor calls it.
If `FreeLibrary` fails, ownership/path are retained for diagnosis and a possible retry.

This wrapper owns only the library reference. Its caller must destroy DLL instances and release all DLL
function pointers, descriptors and callbacks before unload. Operations on the same wrapper require caller
serialization; it has no internal synchronization. Logging uses `LogMgr`, which must already be initialized
and remain alive for failure reporting.

Long-lived Engine resources must be constructed by Engine APIs before they are retained by assets, scenes or
other Engine systems. A plugin may prepare/import resource data, but must not create a plugin-local
`shared_ptr` control block for an object that can outlive the plugin; its deleter/control-block code can reside
in the plugin DLL after that DLL is unloaded. Plugin-owned temporary objects must be destroyed during
`OnUnload` before `FreeLibrary`.

Prepared Scene resource bundles which escape a plugin use the exported Engine `CreateResolvedAssetSet()` factory. The shared control block
and final destructor therefore remain in Engine when the Scene outlives the plugin. The plugin may fill value bindings before publication;
`Scene::RetainAssets` retains the exact prepared owner rather than cloning it, preserving streaming acknowledgement identity and actual consumer
demand through plugin unload. This rule applies to ownership containers as well as Mesh/Texture Objects.

## ABI v1

`Engine/Inc/Framework/Plugin/PluginApi.h` defines four fixed C exports with explicit Windows `__cdecl`:
`AiluPluginGetApiVersion`, `AiluPluginGetDescriptor`, `AiluPluginCreate`, `AiluPluginDestroy`.
The version export must be resolved and checked before descriptor or object access.
Plugin producers define `AILU_BUILD_PLUGIN` to enable exported declarations; hosts use only the function
pointer aliases and dynamic discovery, so their modules receive no plugin export directives.

The descriptor uses DLL-owned static C strings. The host copies id/name/version before unload and does not
retain the raw descriptor. `PluginContext` provides the API version and a borrowed `IPluginHost` pointer.
The v1 host interface offers logging and a main-thread query; an optional side interface supplies progress reporting. It must outlive plugin use, including `OnUnload`.
The plugin interface offers `OnLoad`, `OnUnload` and `Tick`; no exception may cross the DLL boundary.

Concrete objects are allocated and destroyed inside the plugin DLL through Create/Destroy. The host never
directly deletes them. Required order: stop Tick/new registrations, release host registrations, OnUnload, Destroy,
null instance/descriptors/export pointers, FreeLibrary.
There are no reflected plugin types or dependencies on Editor private implementation.

The exported names are C discovery symbols, but descriptors and virtual interfaces still use a C++ ABI.
v1 requires compatible compiler/toolchain, architecture, runtime configuration and structure layout.
Increment `kPluginApiVersion` for incompatible layout, virtual-interface or calling-convention changes.

## Validation

`DynamicLibrarySmoke` uses a dedicated probe DLL to check loader ownership, symbol lookup, errors, explicit
and destructor unload, and `GetModuleHandleW` absence. `PluginSmoke` loads the minimal `AiluPluginSmoke` DLL
from `Plugins/SmokePlugin` relative to its executable, checks ABI discovery/lifecycle and host-owned string
copies after unload. These runners initialize logging only; they do not initialize Editor or Graphics.
The smoke plugin owns an atomic stop flag and a worker thread. OnUnload stops and joins the worker before
Destroy; a still-joinable worker in the destructor is a contract violation. Test-only exports report worker/tick
activity and are not part of ABI v1. The standalone suite runs 100 load/Tick/worker-check/unload cycles and
checks module absence after every unload. The bad-version fixture exports version only and is rejected first.

## PluginManager ownership and threading

`PluginManager` owns a small ordered vector of internal `PluginModule` objects and a narrow host implementation.
Linear ID lookup keeps v1 simple; the owning vector is also the explicit load order, reversed during shutdown.
Modules first load, validate version/exports and copy the descriptor; duplicate IDs are rejected before Create
or OnLoad. The manager reserves its entry storage before activation. Every failed candidate is RAII-cleaned.
If OnLoad has started but returns false, cleanup still calls OnUnload before Destroy and FreeLibrary.

Create/OnLoad/Tick/OnUnload/Destroy run only on the manager's owner thread. Construct, initialize, query, use
and destroy the manager on that thread. Wrong-thread operations are rejected before reading mutable state.
Lifecycle operations and recursive Tick are rejected while the manager is already executing a plugin call;
there is no deferred lifecycle queue. Destruction on another thread or during a plugin call is a contract violation.
The host and logging runtime must outlive all plugin callbacks and destruction.

## Editor integration

EditorApp owns a PluginManager initialized after successful Application initialization. An Editor-compiled
before-update delegate calls Tick with `TimeMgr::s_delta_time`. Finalize unsubscribes that delegate, shuts
down and destroys the manager before saving Editor state, stopping other Editor services and finalizing Application.
The Engine layer has no dependency on Editor implementation. Editor scans `<AiluRoot>/Plugins` followed by
`<ProjectRoot>/Plugins`, then explicitly loads only manifests marked `autoload: true`. Player autoload is absent.

Editor supports explicit lifecycle-validation options after the project argument: `--plugin-smoke <DLL>` and
`--exit-after-frames <positive count>`. The latter posts WM_CLOSE and uses the normal application exit path.
The former manually loads a test DLL and checks activity before shutdown and module absence afterward.
`--plugin-smoke-autoload <DLL>` checks the same fixture after startup autoload, without manually loading it.
Both test modes create a host record and verify it is active before shutdown; scope release precedes OnUnload.
`Test/RunPluginEditorSmoke.ps1` runs empty and threaded cases with a timeout, preserves config/layout/session
bytes in finally, and retains independent logs. Existing non-plugin scene/resource errors and allocator warnings
are not suppressed or interpreted as plugin acceptance failures; compare the two logs when assessing regressions.

## Manifest discovery

`PluginManifest.h/.cpp` uses RapidJSON directly without reflected types or ObjectRegister/asset initialization.
`ScanPlugins(roots)` accepts ordered roots, scans only immediate child directories for `plugin.json`, sorts
candidates within each root and keeps the first duplicate ID. Missing roots are normal; malformed/unreadable
candidates produce path/reason diagnostics and do not prevent other entries from being discovered.
Scanning does not load DLLs. `DiscoveredPlugins()` returns an Engine-owned snapshot.

The strict v1 schema has exactly seven fields: id, name, version, api_version, type, library and autoload.
Strings must be nonempty without embedded NUL; api_version must be a compatible uint32; type is runtime/editor;
autoload is a boolean. Library paths must be relative and remain within the manifest directory, including
symlink resolution. The `{config}` token in a library path expands to the lowercase active CMake configuration
(for example, `debug` or `relwithdebinfo`) before path validation. There is no dependency graph, override priority
or engine-version resolution.

`LoadPlugin(String id)` loads a discovered entry. `LoadAutoloadPlugins()` tries all marked entries, preserving
successful loads while reporting failures; repeated calls skip already loaded IDs. Manual path loading is
still available. DLL API version remains authoritative; id/name/version/type must match the manifest before
Create/OnLoad. All failures retain the original rollback and unload ordering.

## Owner registration scope

`PluginRegistration.h` defines Engine-only value tokens, handles and records; ABI v1 is unchanged. Tokens
are issued by an atomic identity counter, unique process-wide for each load attempt and never recycled.
This counter owns no subsystem or registry. Handles combine owner token with a non-reused per-module counter;
stale/foreign owners cannot register or affect another owner after reload, reinitialize or across managers.

PluginManager exposes GetPluginToken, RegisterHostRecord, ReleaseRegistration, ReleaseAllRegistrations,
HasRegistration and Registrations (metadata snapshot). Registration operations require the owner thread and
an active module outside a manager call. The initial typed scope stores only Engine-owned strings and POD
metadata. There is no arbitrary cleanup function, std::function, plugin-owned closure manager or opaque
plugin destructor in cleanup records. Future service implementations must add typed Engine-owned detach
logic before exposing callback/menu/panel registration; this record scope does not reclaim arbitrary delegates.

Each PluginModule owns its registration scope. Unload first enters the unloading state and closes/releases
the scope, then calls OnUnload/Destroy and clears exports before FreeLibrary. This also runs on failed-load
RAII cleanup. Owner lookups no longer yield an active token during teardown. Tests query the registry inside
OnUnload and Destroy log observations, proving records are absent before plugin teardown, not only afterward.

## Editor automation side interface

`PluginApi.h` keeps ABI v1 unchanged and adds two additive side interfaces. Plugins discover the
plugin-facing `IPluginAutomationHost` through `dynamic_cast` from `PluginContext::_host`, matching the existing
progress side-interface pattern. `IPluginAutomationService` is the host-side forwarding surface implemented by
Editor; it never appears in `PluginContext` and exposes no EditorApp/UI pointers.

A handler receives a borrowed UTF-8 arguments JSON string and returns borrowed data/error strings. The Engine
host copies those strings immediately after the call. `PluginAutomationHandler` is `noexcept`; no exception may
cross the DLL boundary. Registration accepts method name, description, one read/write/destructive/external
permission bit, callback and opaque user data. `PluginManager::Impl` fills the current owner token and records
only the host-issued service handle in the plugin's registration scope.

`EditorPluginAutomationHost` maps the side interface onto `EditorAutomationRegistry`. It rejects duplicate method
names, maps permission bits, wraps the plugin callback in a host-owned `AutomationHandler`, and removes the
registry entry before `OnUnload`/`Destroy`/FreeLibrary. `AutomationRegistry::Revision` advances on every
register/unregister; `automation.list_methods` publishes it as `registry_revision`. Editor plugin activation runs
after Automation core/Editor services are registered and before the external pipe/session is published. The
Editor adapter outlives PluginManager shutdown.

All plugin automation callbacks execute on the Editor owner thread during `AutomationService::Tick`/console/AI
calls. Plugin unload also runs on that thread, so a callback cannot overlap FreeLibrary. A queued request whose
method disappeared returns the ordinary `action_not_found` error. MCP ToolCatalog is rebuilt on every
`tools/list`, so no dynamic Tool List notification is required for this sidecar; hosts that cache tool lists must
reconnect or refresh. The M1 demo plugin registers `agent_probe.echo`; the side interface does not expose a
schema declaration, so its method currently reports an empty input schema.

## Optional AiluAgentPlugin and Agent dock

`Plugins/AiluAgentPlugin` is an editor plugin with `autoload: false`. It registers `agent.session.begin/plan/state/
complete/reject/cancel` through the M1 automation side interface. Its state is a bounded in-memory store: at most 8
sessions, 32 steps and 32 results per session, max 1024-byte request/response fields; unload clears everything. The plugin
does not reference Editor types, hold UI objects or execute scene/asset operations itself.

The Agent dock is Editor core-owned UX (`AgentDockWindow` + `AgentDockService` + `AgentSessionClient`). The service watches
the registry for `agent.session.state`: adding the dock when the method appears, removing it when the plugin unloads. The
dock displays session/step/permission/summary, a bounded artifact list and a loaded PNG preview. `AgentSessionClient`
executes an approved plan through the same `EditorAutomationRegistry` gateway used by the built-in assistant, then reports
results with `agent.session.complete`. Destructive and external-effect steps require the explicit dock checkbox; the default
is refusal (`approval_required`). Reject/Cancel only update plugin state.

`plugin.list` is read-only; `plugin.load` and `plugin.unload` are destructive host methods keyed by discovered plugin id.
They exist for user tooling and isolation tests, not for automatic agent elevation. Unload ordering is unchanged: plugin
registration scope removal precedes `OnUnload`/`Destroy`/`FreeLibrary`; the dock removes its core window on the following
tick and keeps no plugin pointers. The live M5 runner verifies MCP session/plan state, the dock in Dark/Light, plugin
unload/reload and core automation after unload.

## Current acceptance

Standalone M0–M6 runners pass, including M3 threaded x100 and M5/M6 rejection/order/isolation tests. The live
Editor runner's `-TestManifest` option additionally creates a temporary project manifest, checks discover-only
and autoload cases and removes only its verified fixture path in finally. See the completed plugin-system
execution plan for exact evidence, commands and existing non-plugin Editor error/warning limitations.

M1 adds `PluginAutomationSmoke` (100 load/register/invoke/unload cycles, failed-OnLoad rollback, no resident
module) and `M1.PluginAutomation` live Editor batch coverage. `Test/RunPluginAutomationMcpSmoke.ps1` verifies a
live MCP `tools/list` exposes `agent_probe.echo` and `tools/call` echoes its arguments.

## Blender Live Link material conversion

Full conversion has a restricted per-channel route for a single Principled closure on matching active/render UVs without an independent atlas.
Proven constants, compatible source normals and single-image affine recipes can bypass native channel targets; unresolved channels retain Cycles.
Native alpha/coverage and base packing remain authoritative. Partial RGB-to-scalar routes without an explicit component retain the legacy native Red
behavior; the legacy direct scalar conversion uses luminance. Layered/unknown closures and incompatible atlas/UV contexts keep the original route.

`texture_processing.py` plans without pixel decoding or GUID assignment, then evaluates bounded byte-image affine operations in the node's linear
color domain and publishes ordinary RGBA8 PNGs through existing content/output proofs and ready barriers. It rejects unknown alpha interpretation,
nonlinear/multi-image expressions and unsupported image/sampling contracts. Prepared pixels are shared by source and operation, independently of
material/object identity and runtime UV parameters. Cache hits still perform the required content observations.

`material_uv_transform_v1` advertises per-slot Standard Lit UV scale/offset support. Material messages optionally carry full Engine-domain float4
`base_color_uv_transform`, `normal_uv_transform`, `roughness_uv_transform`, `metallic_uv_transform` and `emission_uv_transform`; absent fields are identity.
For Blender-domain `[sx,sy,ox,oy]`, the producer emits `[sx,sy,ox,1-sy-oy]` because mesh transport flips V. Finite POINT/TEXTURE/VECTOR mappings without
rotation are eligible; TEXTURE mapping uses its inverse convention. A peer lacking the feature retains native baking for nonidentity mappings.
Read-only Analyze uses the negotiated capability in its temporary metadata snapshot and restores the flag without invalidating persistent caches.

The existing Blender payload cache has a bounded weak index for shared UV bake outputs. Eligibility requires compatible transported UVs, no independent
atlas, proper nonsingular TRS, UV-only active dependencies and no native normal pass. Runtime reuse additionally proves source mesh, evaluated geometry,
slots/scale, full graph/image recipe and unchanged published files. It copies only payload metadata and keeps each object's existing material GUID/name;
the index owns no RNA, pixels or payload. Evicted/replaced owners miss. Worker-ready and transport failures propagate instead of triggering another bake.
Eligibility metadata is a prerequisite, not a measured cache hit or a reduction in logical material identities.

Pure Diffuse BSDF closures (including mixtures with Transparent/Emission but no reflective closure) are approximated
as Standard Lit with roughness=1 and metallic=0. Direct and native-baked exports omit roughness/metallic texture paths
for this case: Blender's Diffuse roughness controls diffuse scattering rather than GGX reflection width.
Standalone Glossy, Principled, Glass and mixtures containing Principled/Glass closures retain their existing conversion.

Diffuse + Glossy mixtures containing only these closures and Transparent/Emission helpers use separate normalized
lobe weights: diffuse pigment comes only from Diffuse closures, and GGX roughness only from Glossy closures.
Glossy mixture weight does not become metallic. Native channel graphs evaluate nested Mix/Add, node group inputs
and spatial texture weights. Zero reflection weight falls back to roughness 1; zero diffuse weight uses black
diffuse pigment. Independent reflection strength is not transported; Standard Lit remains an approximation.

The Editor plugin listens on loopback port 17777 by default. `AILU_BLENDER_LIVE_LINK_PORT` optionally selects
a process-local port (1 through 65535) for isolated diagnostics; invalid values retain the default. The headless
BMW exporter honors the same override. This does not change installed Blender preferences or protocol v1.

For an Add Shader whose primary closure is Glass/Refraction, channel baking retains that closure's color,
roughness and zero metallic value. Auxiliary Glossy pigment/metalness is not averaged into glass transmission;
coverage and emission retain their existing composition. Additional reflection layers remain an approximation.

The Blender add-on owns complex surface evaluation on Blender's main thread. `material_bake.py` creates isolated
CPU Cycles scenes and evaluated meshes; `mesh_sync.py` transmits the bake/source UVs with V converted to `1 - V`
for the engine's top-origin image sampling. Tangent handedness changes with that UV reflection.
AUTO directly exports branches accepted by the current PBR classifier; coordinate/layer approximations rejected by
that classifier take the native bake path. Both AUTO and explicit `ailu_export_mode=BAKE` use a 2048px default unless
the material has an explicit resolution override. UV-only AUTO graphs can retain source render UVs; explicit BAKE or
coordinate-sensitive graphs use independent atlas islands. Baked coordinate-sensitive graphs and modifiers keep object-specific identities.
Full Sync creates object identities first, then streams each object's material/mesh packets consecutively. The host
prepares these in a private Scene and resolves material bindings there. Four LRU mesh entries bound cache lifetime.

Full AUTO recognizes explicit UV and identity POINT/TEXTURE/VECTOR Mapping through the same coordinate helper as Analyze.
Recognition requires matching active/render UVs, no independent atlas on any slot, available FILE/GENERATED images,
and FLAT/REPEAT/Linear sampling. Instancer/object overrides, UDIM, linked/nonidentity transforms and other channel blockers
retain baking. `UsesIndependentAtlas` is shared with mesh preparation; accepted source UVs cannot be sampled against smart-project UV0.
ExportSession caches source-only material bool analyses separately from classifications keyed by active/render UV and
independent-atlas state, plus object routing/identity metadata for one immutable main-thread source snapshot.
Explicit source invalidation and outer scope exit clear these analyses; incremental
exports outside the scope remain uncached. Scalar PNG reuse keys the source image snapshot/revision, dimensions,
channel, colorspace and encoding version, and publishes only successfully saved files. It does not add a persistent cache.
Each bake channel retains independent real targets and uses at most one separate, same-resolution float dummy target
for non-output slots. `AILU_BLENDER_BAKE_SHARED_DUMMY=0` selects the original per-slot diagnostic control path.
LiveLinkSession owns a material-to-object reverse index beside its ordered sparse object slot table. Central update,
remove and clear helpers maintain both tables; MaterialUpsert visits actual users while retaining entity/mesh/slot checks.

LiveLinkSession records Scene effects at actual mutation points rather than marking every successful packet edited.
Full Sync prepares entities and resources in a private `Scene(name, false)` that is never added to SceneMgr. The active
scene continues rendering its previous state while packets arrive. A successful End reconciles the staged state in one
main-thread entity mutation scope. Existing source identities retain their engine entity GUIDs, and unrelated components
remain attached. The link root retains its authored transform and visibility. Imported Light, Camera, Environment and
Postprocess fields are merged with the target components, preserving unrelated settings. Hierarchy links are rebuilt
through Scene APIs. Geometry invalidation is published at the mutation boundary.

Disconnect, a failed packet or a scene change discards the private scene and leaves the previous active scene intact
before commit. A failure during the final commit can leave partial changes. The mutation scope publishes its effects
and requires a new Full Sync. It does not roll back ECS changes. Incremental updates continue to apply directly to the
active scene. The mutation scope is never held across packets or frames.

Sync and incremental updates register Mesh, Material and Texture resources through deferred in-memory publication.
They do not serialize asset JSON, Mesh sidecars, owned source copies or the asset index. Static merged batches also
receive deferred Mesh GUIDs and can be saved explicitly. Material versions use immutable version URIs while source
object and material identity mappings remain unchanged. Runtime semantic checks support scoped reuse without calling
the asset handler's Save path.

The Editor's Save Assets button and `blender_link.save_assets` with `safe_write` start an explicit save phase. The
owner thread saves dependencies before consumers across ticks with a 16 ms budget. A single asset may exceed that
budget. Status reports pending assets, saving, completed and total counts, and the last save error. A failed save
retains the saved prefix and permits retry of remaining assets. Save Assets before saving the scene document to make
its asset references durable. AssetEditor retains deferred provenance for explicit SaveAll after plugin unload.
Finalize does not automatically save deferred assets.

The Session's material map holds `AssetRef<Material>` consumer bindings acquired after successful asset publication,
rather than using ordinary snapshot Refs as an implicit residency guarantee. Reset/Clear releases those consumer pins.
Static mesh bindings keep both resolved material snapshots and ordered durable Asset GUIDs; missing/fallback slots keep
their prior empty-identity semantics. Ordinary Trim remains active. An exact-version snapshot can outlive Registry current
publication, so `GetAssetPath(snapshot*)` alone is not a durable provenance or persistence contract.
Channel materials/images are released after each pass. Clean file image buffers newly loaded by export are freed;
preloaded/dirty/generated user buffers are retained. Cache invalidation and shutdown release temporary meshes. Source
scene/view-layer state is restored, and incremental synchronization waits for Object Mode.
Full/incremental exports suppress their own depsgraph notifications and explicitly drain deferred view-layer
updates before restoring change tracking. Pending real edits are processed before entering suppression; no
post-export time window discards user edits. FullSync end closes one batch; later user edits are still incremental.

## Blender Link manual control and analysis window

The Editor owns `BlenderLinkWindow` under Window / Plugins / BlenderLink. It uses the existing Plugin Automation
gateway, not plugin-owned Widgets or a new UI ABI. Plugin absence/unload clears the tree and disables actions;
the window retains no plugin pointers. Visible status polling is throttled, complete analysis revisions are paged,
and the existing virtualized TreeView realizes only visible mesh/material/texture rows. Light/Dark use the same
native controls and semantic styles.

Connecting or reconnecting the Blender add-on does not export a scene. Analyze requests metadata only; Sync
explicitly invokes the existing FullSync. Only after the sender's End has drained does the add-on mark its source
synced and resume existing incremental dirty tracking. A network epoch, scene switch or load clears that authorization.
Scene replacement re-handshakes the existing connection into idle without changing the user's auto-reconnect preference.

Sync has two explicit policies, selected for the next full snapshot: Full Transfer (default) preserves the existing
material conversion, while Quick Preview publishes available material constants and primary source textures as an
approximation. Preview skips material Cycles baking, bake atlases, scalar-channel conversion and base/alpha composition;
packed/generated images may still require extraction when no usable external file exists. World lighting/background
baking remains enabled in both modes. Both modes use deferred asset registration and the same staged scene commit.
Selecting a policy alone does not change an already authorized incremental stream; successful sender export retains
its connection policy for subsequent edits, and switching requires another explicit Sync. Material-derived caches are
invalidated across policy changes; Preview uses a separate material GUID domain and original evaluated UVs. The shared
World signature does not depend on material policy, so changing policy alone does not force World rebaking.

`sync_modes_v1` is negotiated independently of `manual_control_v1`. `blender_link.sync` accepts an optional
`mode:"full"|"preview"` (omission means full), forwarded in ControlRequest. Preview is rejected before enqueue unless
the peer advertised the new feature; a legacy add-on could otherwise ignore mode and start full baking. Full remains
compatible with legacy manual clients. FullSyncBegin carries `sync_mode`; mismatched or missing Preview mode cannot
complete the corresponding UI request. Status exposes `sync_modes_supported`, `sync_mode` and
`sync_mode_state` (active/last_successful/none); only successful Engine End updates the last-successful mode.
The Blender panel offers explicit Full Sync and Quick Preview actions. Analyze always reports Full routing labels,
even while the last synchronized connection is in Preview; it restores the caller's temporary export policy.

`manual_control_v1` is an optional protocol-v1 feature. Engine-to-Blender type40 carries a UUID-correlated analyze/sync
request. Blender-to-Engine types41/42/43 carry AnalysisBegin, contiguous AnalysisChunk and AnalysisEnd; type44 carries
control progress/failure. Socket worker code owns all writes, including the bounded control outbox; the owner thread
owns analysis/control state. Old-epoch or unrelated responses cannot complete a new request. Sender export_complete
is distinct from the Engine's successfully applied matching FullSyncEnd, which alone completes the UI Sync state.

The add-on only queues controls inside poll/send; bpy work executes from its main timer, never recursively from
socket polling or worker threads. Analysis reads actual evaluated sparse slots/OBJECT overrides and prototype
instance counts without expanding every instance row. It reuses current export-routing analyses through an isolated
read-only cache scope, with no ExportSession, persistent GUID creation, pixel decoding, bake, texture export or asset writes.
Material Bake/Direct/Unknown labels describe the current exporter route, not universal shader-equivalence certification.
Source images/paths and planned outputs are explicitly distinct; planned rows do not imply files exist.

Analysis messages are limited to1MiB before allocation, total metadata64MiB,50000 mesh/prototype rows and200000
logical tree rows; individual strings and outstanding controls are bounded. Only a complete matching AnalysisEnd
publishes a snapshot. An empty completed scene is valid; initial/failed/incomplete analysis is not an empty success.
Analysis inactivity times out; a long Sync is not falsely cancelled while Blender still owns a non-preemptible bake.

The plugin registers `blender_link.status` and `blender_link.analysis` as read-only, and analyze/sync as external
effects requesting work in Blender, using the existing host's single-effect classification. Network Apply retains its normal scene/asset contract. Native button clicks grant
only that invocation's trusted policy; request JSON cannot grant permissions. Host registration scope removes the
callbacks before plugin unload, preserving ordinary action_not_found behavior for stale requests.

Analyze schema 1 adds `analyzer_schema:1` to Begin and bounded `details` records to the existing chunks; legacy
object/tree rows remain present. The Blender producer `analysis.BuildSnapshot` owns material/channel evidence,
source/prototype slot bindings, production-equivalent bake identity planning, and Full/Preview summaries. The
plugin stages and validates records and their references, then publishes the details together with the legacy tree
on a matching successful End. Failed/incomplete/disconnected snapshots cannot be queried as current data.
Generated component materials follow the production object-less approximation route. Empty external prototypes
that production skips are excluded. Source/prototype bindings and expanded instances have distinct counts;
required identities do not establish executed bakes, Cycles pass counts, cache misses, or elapsed bake time.

`blender_link.analysis_summary`, `blender_link.query_materials`, `blender_link.inspect_material`, and
`blender_link.query_material_references` are ReadOnly. Calls require the completed `analysis_revision` and explicit
`mode` (`full`/`preview`); responses include connection ownership. Material queries have stable sorting/filtering
and 1–256 rows per page. A detail record is limited to256KiB, a query response to1MiB, JSON depth to32, and detail
records to200000 within the existing64MiB snapshot budget. Old add-ons remain tree-only and return explicit
detailed-analysis-unavailable errors. Unknown reason codes remain data; invalid filters are rejected.

Only the optional diagnostic recorder in the production direct-routing helpers collects node/socket/group evidence.
Normal export retains short-circuit decisions. Source GUID assignment is separate from shared `BakeIdentityKind`
and `BakeIdentityValue` equivalence rules; read-only analysis uses session IDs and does not simulate GUID collision
repair. Actual decisions, potential channel blockers, identity dependencies, suppressed overrides, and Preview's
allowed approximations are separate reason groups. The standalone report runner invokes the same Analyze producer
and writes explicit success/failure and source/state restoration receipts without exporting scene data or baking.
Full bindings carry actual first-failure/graph codes and UV context. Material diagnostics use a shared binding context
only when all references agree; mixed contexts retain explicitly scoped source/potential evidence. Decision histograms
use binding evidence. Material edits that change independent-atlas or export override signatures resend geometry;
UV geometry edits retain material publication when transitioning back from bake to direct.

The read-only opportunity planner is separate from export execution. Restricted counterfactual proofs recognize finite scalar
Math and unclamped literal RGBA MIX endpoints. Production-compatible UV/identity Mapping uses the shared helper as the current baseline,
and is not counted again as future incremental removal. The planner reuses the
production object/atlas decision with a hypothetical material predicate, leaving default export behavior intact.
It counts surviving logical identity classes after all references, and retains current modifier/spatial/slot/scale
equivalence. Candidate rules never report a numeric removal estimate. Explicit BAKE, other channel blockers,
unknown image/UV/sampler contracts and atlas dependencies remain conservative. Individual scenarios overlap;
the explicit combined scenario is recomputed rather than summed.

`query_materials` also supports an independent `opportunity` filter. Summary queries project at most10 opportunities
for the requested mode; inspect responses include conditions and remaining blockers. `BlenderLinkWindow` uses
Overview, paged Materials and lazy Scene views through the same registry, with an analysis-mode selector separate
from the next-Sync selector. View/filter changes are ReadOnly and do not authorize external Blender work.

Optional timing joins require exact run/source/exporter/quality/mode, effective resolution and stable source identity
locators. Snapshot IDs alone cannot join runs. Existing cold/warm diagnostic labels and object-name Top10 scopes
do not establish that correlation. Verified multi-identity batches retain inclusive wall semantics without per-material
allocation; all batches are validated before returning a bounded Top10 ranking. Missing correlation is unavailable.
Full-mode incremental material-only edits coalesce for 450 ms before the main-thread Cycles bake. Each bake batch writes channel
PNGs to unique temporary paths so queued material packets cannot read a later bake's overwritten files.
Node cloning copies instance settings only; RNA registration properties and `bl_*` metadata are excluded because
their setters modify shared Blender node types. Source socket collections are snapshotted before recursive cloning.

The add-on's existing main-thread timer also owns its nonblocking TCP socket. Connect/handshake, fragmented reads,
partial writes and reconnect advance through `LinkConnection.poll()`; packet generation polls between messages
so lengthy Full Sync callbacks can still advance sends. Socket writes have a per-poll time/byte budget. Disconnect
closes the socket and discards pending packets/diagnostics. No persistent Python network thread runs alongside
Blender operators or Cycles; Blender's Python integration does not support that concurrency.

Mesh encoding uses typed arrays and Blender foreach_get rather than per-corner Python tuples/floats. One vertex per
mesh loop preserves split attributes; triangles reference these vertices instead of duplicating every corner.
Wire layout, basis conversion, bounds and material grouping remain protocol v1. Missing/failed tangent generation
uses a deterministic tangent default rather than reading uninitialized loop tangent data.

Evaluated mesh instances are imported beneath the link root using their depsgraph world transforms. Session, instancer,
source GUID and persistent instance path determine stable UUIDs. Local datablocks store their source GUID as a custom
property. Linked-library datablocks cannot store custom properties; they derive a deterministic UUID from the normalized
library file path, datablock type and name (`lib:` namespace), so entity, instance and material identities remain stable
across sessions without saving the library. The protocol-v1 handshake negotiates the
`instance_batch_v1` and `mesh_prototype_v1` capabilities. Instance-batch packets carry up to 128 object records
and reference the source object's mesh/material slots. Scene objects send their mesh with the ordinary mesh
packet. A mesh prototype outside `scene.objects` sends its material data and a prototype-only mesh packet before
its instance batches. The Engine registers and caches that mesh without creating a scene entity. Generated instances
do not resend geometry. Placement-only updates send changed instance records, source edits refresh affected
instances after the source mesh update, and removed or empty-geometry instances send deletion messages. The Engine
reuses the prototype `Render::Mesh` for each instance. Software ray-tracing triangles and BLAS
nodes are packed once per unique mesh, while entity/submesh maps retain per-instance lookups. Active scene primitives
support up to 65,536 entries with TLAS node storage for that many primitives; the legacy RenderPipeline node storage
remains 2,000.
Original objects use view-layer visibility; mesh camera visibility is approximated by entity visibility, including
camera-invisible emitter helpers. This also removes those meshes from GI/shadows; independent ray visibility and
per-instance world-coordinate material rebaking are not implemented.

When the evaluated instance cohort reaches the existing static-merge threshold, eligible prototypes retain bounded
merged batches (200,000 loop vertices, 400,000 triangles and 1,024 source instances per chunk). A prototype whose encoded
geometry alone exceeds either geometry limit follows the existing prototype/instance-batch path instead. It is not
split, simplified, omitted or encoded a second time just for this fallback. Both representations retain the same source
identities, world transforms, material tables and deletion/reconciliation state. Genuine merge failures, such as a singular
eligible transform, still abort the snapshot without End. Ordinary instancing does not inherit the static chunk size limit.

Static merged batches receive deferred Mesh GUIDs and retain ordinary source-tagged entities. Explicit Save Assets
serializes the batch meshes along with other pending assets. Saving the scene after Save Assets retains the Mesh GUIDs
needed for reopening their geometry.

Object export derives the ordinary object-relative matrix from parent-world inverse times child-world, so evaluated
bone and vertex parenting retain their current pose without importing a skeleton or vertex-parent constraint into Engine.
When that local matrix or a flattened instance world matrix contains shear, the add-on factors its linear part with SVD
into two proper rotations and a signed diagonal scale. A deterministic `__AiluAffine_` helper parent carries the first
TRS and the original object/instance carries the second. Existing protocol-v1 object records and Engine hierarchy
composition preserve the complete affine transform; meshes and source GUIDs remain shared/stable. Helpers are updated,
removed on TRS transitions/deletion, and reconciled by Full Sync. Bone/vertex-parented objects are also observed by their
world matrices so parent-pose changes can invalidate placement even when Blender's `matrix_local` stays unchanged.

Material messages optionally carry `alpha_blend`, `alpha_test`, `double_sided` and `emission_texture_factor`.
The host uses existing Standard Lit surface/cull APIs. Explicit empty texture paths remove old bindings; absent
fields retain the previous protocol-v1 behavior. Live Link continuous opacity opts into `LINEAR_ALPHA`; emission
textures opt into `EMISSION_TEXTURE_FACTOR`. Existing material assets retain their shader keyword defaults.

Native value/coordinate graphs are baked, but shader lobes remain Standard Lit approximations. Camera-ray selection
and view-dependent effects become static; world lighting and volume transport are not implemented by surface
material messages. Volume-only helpers export an invisible surface instead of an opaque checker fallback.

## Blender Live Link progress reporting

PluginManager implements an optional IPluginProgressHost side interface, discovered through RTTI from IPluginHost.
The existing ABI v1 host vtable and PluginContext layout remain unchanged; compatible C++ toolchains remain required.
EditorApp supplies a host-owned callback that copies strings into EditorProgressHandle state, retaining one handle per title.
The Engine host checks owner-thread affinity and contains callback exceptions. No Editor types or plugin closures cross the ABI.
Blender Full Sync begins one non-cancellable indeterminate task, reports apply stages and packet counts, and terminates on End,
disconnect, overflow, replacement Begin or unload. LiveLinkSession exposes the last Apply result so failed data does not report
successful completion. Begin yields the current Tick; subsequent Full Sync batches yield after approximately 32ms
between commands. Incremental updates retain the 4ms budget. The diagnostic environment option
`AILU_BLENDER_LIVE_LINK_FULL_SYNC_BUDGET_MS` accepts 4 through 64ms, sampled at plugin load.
Individual synchronous Apply calls remain non-interruptible. Incremental updates do not create progress cards. The transport
and Blender add-on protocol remain unchanged; this task is not a percentage of Blender bake or network byte completion.

`BlenderLiveLinkPlugin` owns a `LiveLinkDiagnostics` instance on Main. FullSyncBegin accepts an optional diagnostic
`run_id` and `mode` without changing protocol v1 framing or Apply order. Missing/invalid run IDs get a local GUID with
`matched_run_id=false`; `session_guid` remains the source identity. The report's `completed` status means a successful
Engine-applied FullSyncEnd with no observed Apply failure. A subsequent Tick records a separate Main maintenance boundary;
an absent boundary is null, and neither boundary implies GPU completion or completion of every deferred maintenance task.
Replacement Begin, premature disconnect, overflow and unload terminate the active diagnostic run explicitly.

`AILU_BLENDER_DIAGNOSTICS_DIR` selects `<directory>/<run_id>/engine_summary.json`; absent an override, the plugin uses
`Saved/Diagnostics/BlenderLiveLink` relative to its working directory. `AILU_BLENDER_DIAGNOSTICS=0` disables aggregation,
and `AILU_BLENDER_DIAGNOSTICS_MODE` supplies a mode when the Begin field is absent. Reports update atomically at safe
scope/message boundaries approximately every five seconds, with final writes at lifecycle transitions. The first expensive
Apply records its resource before execution; a blocking operation cannot emit periodic heartbeats while Main is occupied.
Report write failures warn and leave synchronization running. The runner supplies binary/source provenance separately.

Diagnostic scopes reuse the generic collector in `Framework/Common/Profiler.h`; Engine has no plugin dependency.
Phase times are inclusive Main-thread wall time, nested scopes overlap, and packet queue waits are cumulative rather than
an end-to-end duration. Slow items retain at most ten records; phase/counter maps retain at most 256 names each. Receive
queue highwater, coalescing and capacity waits are server-process-lifetime counters: they are not reset at applied Begin,
because that run's packets may already be queued. The queue excludes the command popped for in-flight Apply. CPU time,
unassociated worker work and GPU completion are unavailable in this collector. Exact performance/correctness acceptance
belongs to the current run's evidence, not these instrumentation contracts.

The Blender add-on disconnects on Full Sync export exceptions without sending End, so the host ends the interrupted
progress task and preserves the partial scene for a later full resync. Operator errors are reported and the timer
catches export errors without unregistering itself. Collection mesh geometry is encoded before material export;
empty evaluated meshes skip surface baking and empty meshes without UVs skip atlas projection.

LiveLinkSession shares immutable Mesh resources for exactly equal protocol geometry bodies (excluding object GUID
and revision). The session-owned cache uses sampled fingerprints only for bucket selection and compares every byte
before reuse, including bounds, vertex attributes, index buffers and material-slot mapping. Entity transforms and
material bindings remain independent; geometry updates publish a new Mesh rather than modifying a shared Mesh.
Cache entries hold weak Mesh references and at most 1 GiB of canonical payload bytes. Expired entries are pruned
on publish, delete and completed sync; scope reset/unload clears the cache. Mesh CPU derivation and GPU upload retain their
existing main-thread ownership. `AILU_BLENDER_LIVE_LINK_DISABLE_MESH_CACHE=1` selects the uncached import control for
diagnostics without changing protocol v1 or Blender preferences.

An exact cached Mesh which is still alive but fails current/durable/semantic validation is removed as that specific candidate;
lookup continues to later byte-identical candidates. Other collision entries and later valid versions are preserved. Weak liveness alone
never permits reuse of a retired Registry version.

Live Link publishes actual Mesh/Material consumer demand through the existing Scene-owned `ResolvedAssetSet` bindings, in a fixed per-entity
channel separate from other prepared component bundles. Material rebind replaces that channel with the latest exact selected bindings;
removing the Mesh component releases it. Begin/disconnect clear connection tracking, not demand of still-live Scene consumers. World texture
bindings belong to their source LinkRoot's enabled EnvironmentComponent in a separate channel and release on disable or entity destruction.
The existing multiple-environment selection rule (lowest enabled entity) is unchanged; other enabled authored components remain legitimate
Scene consumers. Durable prototype-only messages hold a temporary AssetRef while logically awaiting InstanceBatch, including incremental
updates. The first successfully published InstanceBatch transfers demand to its actual entities; End, failure and Reset release unconsumed
prototype demand. Static batches also register deferred Mesh assets and retain their consumer demand. None of these consumer demands enter
the weak resource facts or canonical geometry cache, and normal last-consumer eviction remains available.

### Scoped resource reuse

LiveLinkSession resets entity/revision/reconciliation state at each Begin. Resource facts survive only while the source GUID,
project mount epoch/roots, active Scene ObjectId, registry lifetime and converter schema match. Scene/source/project switches
and unload clear them. Disconnect releases runtime tracking and command borrows; the next Begin independently validates any
retained durable facts before reuse. The facts LRU holds at most 16,384 entries and 64 MiB of logical metadata, including keys,
current semantic descriptions and owned-source paths. It retains weak objects, no persistent AssetRef/pin or image/mesh payload.
Oversized facts are not admitted; capacity eviction changes performance, not correctness. Existing canonical Mesh bytes have
their separate 1 GiB bound; an oversized geometry body bypasses that cache, and exhaustion still clears its canonical entries.
These are finite working-set budgets, not a promise that arbitrarily large repeated scans fit or avoid capacity misses.
Deferred resources remain eligible for reuse while their registered revision, source and runtime semantics still match.
The semantic check reads the runtime material properties and bindings, texture CPU mips or Mesh streams directly. It
does not invoke an asset handler to serialize the object.

Source hashing uses a complete SHA-256 with a command-local deny-write/delete read lease. No source digest is trusted across
Apply calls merely because size/mtime match. Owned immutable sources resolve relative filenames against their asset document URI,
then normalize and verify containment in the current physical project asset root before being hashed again on a cache lookup.
Texture identity schema 2 includes the ASCII-lowercase decoder extension, full encoded-source SHA-256 and every current
import/sampler recipe field, rather than the incoming path. Equal encoded bytes from different paths can share one immutable
version within the same scope; each incoming path still obtains its own complete hash/read lease before lookup. Decoder
extensions remain conservative separate identities even when two codecs happen to accept the same bytes. Explicitly saved
source copies retain the incoming codec suffix, including World sources. Reuse also verifies actual sampler/descriptor and retained
canonical CPU mip bytes. Material identity includes canonical source JSON, ordered texture identities/revisions and current shader/
dependency revisions; runtime properties and bound object identities detect untracked mutable changes. Mesh lookup retains
complete original wire-byte equality and validates the admitted post-BVH CPU snapshot, including reordered indices and bounds.

Material and World texture documents use short version-qualified URIs derived from the full encoded-content/decoder/recipe key.
Distinct source bytes or import recipes create distinct Texture GUIDs rather than overwriting a shared
material-role document. An earlier consumer keeps its original texture dependency. Material versions also use immutable
version URIs, while source identities continue to determine the object and material mappings.
The basename carries a truncated SHA-256 only for naming, never for reuse proof; if that URI is already occupied without a valid
resource fact, a fresh suffixed version is selected instead of trusting the name or replacing the unknown document. Thus cache
eviction/restart/conflict can create another safe version, but cannot mutate another material's earlier texture. Material document
URIs retain their source identity, and published result GUIDs supply the actual texture bindings. Old versions are not garbage-collected.

Saved resources use the owner-thread durable/current identity proof. Unready, replaced, dirty, missing or
externally changed resources miss and follow the source-authoritative registration path; reuse never forces residency or skips
FullSync object reconciliation/prune rules. End records actual fact entries/bytes and canonical Mesh payload bytes; admission
budget rejections are counted separately. `AILU_BLENDER_RESOURCE_REUSE=0` selects the same-binary disabled-reuse diagnostic branch,
including no cross-Apply Texture/Material reuse. Same-sync exact Mesh sharing remains available, and Begin clears its facts in
that branch. This is a current diagnostic comparison, not an exact reproduction of every historical M3 optimization.

Native Blender graph baking groups uncached surface materials on an object by resolution, keeping one temporary
scene context per batch. Each slot retains its own image targets, including isolated targets for non-batched slots.
Duplicate slots share their material target. A batch contains at most four materials and caps estimated retained
pixel arrays at 128 MiB; a single oversized material uses the existing single-material path. Alpha, GGX roughness and
metallic are evaluated through the previous red-channel semantics and packed into a single RGB emission
bake, then written to the existing independent texture files. Color, emission, tangent-space normal and
coverage retain separate passes. Diffuse-only closures omit roughness/metallic graph evaluation and files
that the transport would discard. Resolution, Cycles samples and per-pass image/material cleanup remain
unchanged; context restoration runs before removing the temporary scene, including export exceptions. Batch
preparation populates the existing material payload cache; material packets retain their previous slot order.
When every material in a batch has provably zero emission, the emission pass is omitted. The exporter retains
the independent emission PNG and copies the color EMIT target's raster alpha into zero RGB pixels. This leaves
normal/coverage baking and pass order unchanged. Closure defaults and zero-only Mix/Add branches are
recognized conservatively; unknown, spatial or nonzero emission retains native baking. PNG diagnostics separate
pixel preparation from encode/write, and source image diagnostics record newly loaded buffers released and
scan/free costs; those costs do not isolate decoding performed inside Cycles.
For primitive closures with unlinked finite alpha/roughness/metallic defaults, the packed scalar pass can also
be omitted if every material in the batch qualifies. Scalar reconstruction is deferred until the existing
coverage pass completes, multiplying coverage RGB by the defaults. Layered or linked scalar channels retain
native baking. Exported independent scalar files, material factors and opacity classification stay unchanged;
native shader arithmetic and reconstruction can differ by one 8-bit quantization level. Alpha defaults near
the 0.02/0.98 opacity thresholds retain native baking to avoid rounding changing the classification.

FullSync owns an explicit Blender ExportSession inside dirty_tracker export suppression. It acquires the
source evaluated depsgraph once for the fixed snapshot and releases the reference on completion/failure;
incremental exports continue acquiring their current depsgraph. Object bake calls use temp_override without
switching the window scene. UV atlas Edit Mode operators retain window switching and finally restoration.
All Blender RNA and bake calls stay on the main thread. Temporary-scene reuse remains a diagnostic option,
disabled by default; repeated context/depsgraph work was more significant than scene creation itself.

On Windows with Blender's bundled Python available, FullSync starts one hidden PNG encoder process. Blender
performs the existing color conversion and copies quantized top-to-bottom RGBA8 bytes through a bounded pipe.
The worker uses only Python standard-library PNG/zlib encoding, atomic file replacement and ready markers;
it never imports bpy. Material payloads wait for their files and are drained before FullSync End. Failure
disconnects the incomplete snapshot, invalidates its bake payloads and closes/reaps the process in finally.
Native image saving remains the fallback when the automatic worker cannot start or is unavailable; incremental
exports keep native saving. The worker is scoped to the sync and owns no persistent Blender data or preferences.

Diagnostic environment controls are `AILU_BLENDER_BAKE_CONTEXT_OVERRIDE_ONLY` and
`AILU_BLENDER_BAKE_REUSE_DEPSGRAPH` (default 1), `AILU_BLENDER_BAKE_PNG_PROCESS` (default AUTO; 0/1 force
native/process), `AILU_BLENDER_BAKE_REUSE_SCENE` (default 0), and `AILU_BLENDER_BAKE_DEVICE` (default CPU;
CUDA/OPTIX diagnostic NVIDIA device selection). GPU diagnostics restore device preferences without saving
them. Only CUDA was measured in the pipeline task; it was slower and failed strict material-factor equality.
Session diagnostics separately record context restoration, source graph acquisition and atlas evaluation;
parent process CPU time excludes the independent encoder and must not be reported as total pipeline CPU work.

### Blender in-process cache proofs

The existing Blender payload cache retains at most 4,096 entries and the prepared atlas LRU retains at most four meshes.
Payload reuse across FullSync requires a new source proof for that immutable ExportSession: source scene/material identity,
conversion version, mode, resolution, known graph properties and linked groups, image content, evaluated geometry/UV/material
slots/normals and relevant object-coordinate state. Geometry snapshots include all supported numeric mesh attributes and
texspace. Graph proof traversal uses a known node whitelist, a maximum depth of 64 and 8,192 unique nodes, and memoized group digests;
unknown nodes, pointers, attributes or other unproven inputs can reuse only inside that same immutable snapshot, then rebake.
No RNA pointer or float pixel buffer is retained by a proof. Geometry and image proof memoization ends with the snapshot.

Clean external FILE images are proven from complete encoded-file SHA256 and interpretation metadata, which also identifies
their dimensions/sample format without requesting Image.is_float or decoding a pixel buffer. Clean packed images use their
packed bytes. Dirty images and GENERATED sources use their actual pixel values. A single clean,unpacked TILED image is
supported only for tile 1001 with a known ordinary source path; multiple tiles, unknown tokens and dirty/packed TILED inputs
remain unproven. This is a native bake-input proof; it does not flatten UDIMs or introduce a direct UDIM transport contract.

Every reusable payload also verifies the complete content of all referenced output files. A PNG worker publication must
reach its ready marker before it can seed an output proof; FullSync drains/seals pending outputs before End. Worker/export
failure invalidates the incomplete snapshot. Missing or modified outputs miss even when size and timestamps are unchanged.
Geometry updates clear snapshot analysis, then affected atlas/payload lookups revalidate evaluated content; unrelated completed
resources remain available. Mode changes and handler removal retain their explicit cache invalidation boundaries.

The existing packed/generated/EXR/base-alpha preparation cache also has a 4,096-entry metadata bound. Its proof includes
every source image, channel/factor/color interpretation recipe and complete output bytes. Input-content-derived filenames
retain prior owned files for already queued packets; this is not a disk-cache size bound or an automatic garbage collector.
Unpacked FILE images with unsaved pixels use an owned PNG save_copy, leaving the original disk file and dirty state intact.
Scalar-image conversion retains its separate snapshot-only cache; these proofs do not imply zero scalar conversions across
FullSync or any persistent cache across Blender restarts.

## Blender evaluated geometry and material binding

Mesh triangle material indices use the sparse material table from the same evaluated `Object.to_mesh`, including
empty positions. Explicit OBJECT-linked material overrides are applied at their corresponding indices. Evaluated
material references resolve to original datablocks before GUID assignment. Original/evaluated object material slots
alone are insufficient for Geometry Nodes and converted curves. Material publishing, object binding and bake slot
assignment consume this same table; baked geometry and textures retain the existing prepared-mesh UV ownership.

The existing Blender main-thread ExportSession owns a bounded metadata snapshot cache and clears it on exit,
including failure. Each temporary `to_mesh` is released immediately after snapshotting. Outside a session the
current depsgraph is queried without persistent metadata caching. MESH/CURVE/SURFACE/FONT/META sources can publish
evaluated geometry. Converted non-Mesh sources exposed as depsgraph self-instances publish their mesh component
through the prototype/instance path once; the original is not also submitted as duplicate geometry.

Editor automation `include_mesh_summary` exposes mesh counts, compact submesh material bindings, source GUIDs and
checker-fallback identity without vertex arrays. This is read-only diagnostic data, independent of asset serialization.
The separate opt-in `include_mesh_fingerprints` hashes the current CPU positions/normals/tangents/UV0 streams as raw little-endian bytes with SHA-256.
Each submesh also hashes a sorted multiset of complete ordered index triples: whole-triangle permutations are ignored, while winding and duplicate multiplicity remain significant.
Hashing uses one request-local provider and no persistent mesh cache. Existing bounded vertex-array and submesh/material limits remain in force;
fingerprints can inspect meshes above the vertex-array cap without returning their arrays. They do not establish GPU readback or image correctness.
Validation snapshots deduplicate by actual MeshObjectID only within one checkpoint and retain every entity binding. ObjectIDs are process-local;
fresh-process comparisons join entities by persistent GUID and compare content, never ObjectID equality across processes.

## Blender Live Link persistence and reconnect

Imported entities carry source scene and object GUIDs in their tags. Engine persistent entity GUIDs remain independent
when sources collide. Old scene documents default to unlinked. The root carries only the source scene GUID. Begin
creates a private staging Scene. A successful End matches existing active entities by source identity, reparents retained
objects and removes unseen objects of that source. Interrupted snapshots leave the active scene unchanged before commit.
Different source scenes retain separate roots. Plugin unload, disconnect and scene switches discard session tracking.

Meshes, materials and textures are registered in memory under `project://BlenderLiveLink/<source-scene-guid>/`. The
Engine creates procedural Mesh objects from transferred CPU geometry. Geometry changes publish immutable versions so
previously shared objects can diverge. Validated equal geometry can reuse a registered mesh. Texture registration
retains the source path and import settings until Save Assets copies the source into the project. Old versions are
retained and no automatic orphan deletion is performed. Blender owns imported transform, hierarchy, visibility,
geometry and material fields. The link preserves the root transform and visibility and merges imported settings into
existing components.

Blender sends a full snapshot after reconnect, source scene switch or file load, then uses dirty incremental updates.
New/duplicated objects repair GUID collisions before membership comparison. Protocol v1 is unchanged: reconnect still
transmits full geometry/material payloads; hash negotiation and offline delta replay are not implemented. Save both the
.blend file (local datablock source identities) and engine scene after completed sync; linked-library identities are
path-derived and do not require saving the library files. Run Save Assets and wait for completion before saving the
engine scene. Switching the active engine scene while connected
requires a Full Sync to establish its new baseline.

## Blender Live Link camera projection

Camera entities keep the ordinary orientation-preserving Blender-to-engine object transform and hierarchy. The
camera interprets converted local forward (0,-1,0) and up (0,0,-1); projection X is reversed to preserve Blender
screen-right rather than mirror the image. These optional Camera settings survive scene/prefab save/load.

The add-on derives actual frame extents from Camera.view_frame(scene): perspective extents at unit depth give
vertical FOV and NDC lens offsets; orthographic extents give width and offsets. This includes Sensor Fit, portrait
frames and pixel aspect. Protocol v1 CAMERA_UPSERT adds optional fov_y_degrees and projection_offset fields.
The host converts legacy fov_degrees (horizontal) to vertical when the new field is absent. Imported camera aspect
is locked against output-size changes. The dirty tracker refreshes cameras when render dimensions/pixel aspect change,
even without an object depsgraph update. Panoramic cameras, cropped render borders, DOF and general sheared rigs are not covered.
