# S4 feature requests

## Nonblocking existing data-export gaps

### Existing evidence / gap

`BuildAssetGraph.cpp::GraphJson` v1 exports graphHash/profile/nodes/references, but no originating project identity, explicit roots or complete dynamic Lua closure. DerivedDataCache exposes GetArtifactPath and mutating removal APIs; it has no immutable authoritative live-key export. The standalone tool therefore cannot prove report/project matching, complete unusedness, source-sidecar exclusivity or orphan cache status.

### Minimal reproduction

Produce any build graph v1, then inspect its top-level fields: roots/project identity are absent. Supply it explicitly to Asset Doctor: coverage_gaps state this limitation and unused candidates cannot authorize deletion. Scan Library/Artifacts without a live-key index: orphan_cache_candidates remains null.

### Suggested smallest future interfaces

Optional immutable producer export fields for project GUID, project file identity, root GUIDs and graph-generation provenance; a separately versioned read-only DDC live-key snapshot if an owning subsystem can authoritatively supply one. Keep existing consumers backward compatible. Do not add a singleton/service or change GUID, artifact, dependency or serialization semantics to satisfy the tool.

### Ownership / lifetime / threading / approval

Owning Asset/Build maintainer must decide producer support and approval; no implementation is authorized or included here. Snapshot ownership stays with caller, no borrowed runtime pointers, filesystem JSON consumption stays offline. No worker accesses live Scene/ECS or GPU state. Current fallback is explicit coverage gaps and unavailable values; these gaps do not block the defined offline CLI gates. Any future delete/repair workflow requires a separate scope and authoritative oracle.


## M5 blocker: safe live workspace project switch / no-project panel host

The current workspace ToolbarProject menu only exposes Project Settings (`Editor/Src/Widgets/EditorLayer.cpp` around 2161). Existing automation exposes scene.open, not project open/close. EditorApp's HandleLauncherOpen/RunStage*/RollbackProjectStages are private launcher/startup orchestration. Public ProjectManager::OpenProject/CloseProject only replaces the descriptor; it does not safely perform the mounted assets/Scene/runtime/Editor service handoff. Calling those directly in the real workspace would bypass current ownership and is not an authorized test substitute.

Needed minimal support: maintainer-owned existing lifecycle entry or isolated native UI host capable of real project unmount/rebind/close through the established stages, with explicit safe project roots and a readback identity. EditorApp owns orchestration, ResourceMgr owns mount/unmount, UI mutations stay on main thread, pending panel task output is canceled/drained/discarded before applying a new identity. No new singleton/worker framework is requested.

Current panel detects CurrentProjectPath changes and drops old process/future results; native in-place switch and no-project host behavior remain BLOCKED by this missing entry. Separate-process second-project startup or a foreign-report rejection is useful evidence but does not count as an in-place switch PASS. This required M5 item is not waived, and no core API/registry/menu project operation is added by S4.
