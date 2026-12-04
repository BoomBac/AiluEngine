# M2 implementation interface and ownership agreement

Status: PAUSED / UNVALIDATED WIP. M1 passed at 7a6e663c. User requested stop and handoff.
This is an interface agreement, not proof of implementation. AssetEditor.cpp and several agreed session/Save APIs do not exist; see handoff-2026-12-05.md.
Do not resume or read/start M3 without user instruction.

## Ownership and thread contract

- ResourceMgr remains the existing system name during this stage. Catalog is the only metadata authority; Registry current is the only system-level payload cache.
- Registry stores Ref<Object> internally because Material/Shader and the pre-M5 Runtime Scene have existing mutable business contracts. Handle Resolve returns const snapshots; explicit mutable-snapshot access does not grant mutation permission on another thread. This implements M2's recommended const read view without a global const_cast.
- A single standard-allocated Registry lifetime/read gate protects group reads/commits and safely invalidates escaped handles. Current-object identity indices are non-owning and updated incrementally.
- Material's existing unconditional publication invalidation can use the same Registry lifetime publication epoch; no raw-this callbacks or cross-thread destructor unsubscribe. Existing exact Shader Refs remain; the texture binding map itself holds actual consumer Refs.
- RenderDefaults is a small typed runtime-owned object, not a singleton or string pool. The existing bootstrap sequence moves there after metadata initialization and before Gizmo/UI/Scene consumers. Cloud and Editor objects stay with their actual feature/service owners.

## Handler contract

- Exactly22 current handlers return AssetLoadResult; no Asset adapter, registration, publication, events or source-file writes.
- Load context borrows its immutable AssetRecord and Storage for this owner-synchronous M2 operation. Its ResourceMgr pointer is only for permitted synchronous dependency loads. Canonical owner GUID recursion detects cycles.
- Result owns candidate object, observed document GUID/type, name/source reference, artifact/dependency state, import setting and complete child candidates. It does not own another metadata record/index.
- Save context borrows record/Storage/Catalog/Registry and holds a concrete-version const snapshot plus optional prepared child candidates. Save returns document bytes, dependencies/source reference, an optional concrete Mesh durable sidecar and error. Existing JsonArchive serialization is reused.
- Only explicit authoring Create/Add-child/import allocates new GUIDs. Atlas load/save never repairs identity by generating one. A Save's prepared child span identifies unpublished authoring children without pre-registering them.

## Commit and authoring

- ResourceMgr's single private CommitCandidate validates identities/types/child completeness/aliases/dependencies and expected versions before changing current state. Catalog changes precede the Registry group transaction with no callbacks or IO interleaved; owner-only Catalog access prevents foreign metadata observation.
- Registry atomically installs/removes all owner/child current snapshots under one read gate, returns retired Refs/events, and does not notify inside commit. Root sends one group notification followed by required single events after complete state is visible; listener-triggered mutations are deferred.
- Ailu::AssetEditor is the concrete Engine authoring entry owned by the system. Existing Create/Save/Import/Move/Delete/edit-state implementations migrate directly; no old Asset pointer facade is retained as a compatibility layer.
- Editor windows/Undo retain GUID, explicit edit session/working candidate and exact snapshots. Fresh version publication keeps earlier Ref snapshots intact. GPU import-setting editors and the still-mutable Runtime Scene preserve their existing domain-specific mutation contracts.
- Durable Mesh sidecar/document writes are staged by authoring and rolled back to exact original bytes on failure. No general transaction framework is introduced.

## Concurrent file ownership

- Root: ResourceMgr header/source, Engine AssetEditor, Catalog integration, legacy adapter deletion, remaining consumers and test integration.
- m0_ownership: AssetRegistry/AssetRef, Material ownership/publication epoch, Registry/registration tests.
- m1_storage: AssetCommon/AssetHandlers, shared document helper and the single dependency-state enum relocation.
- m0_handlers: RenderDefaults/EngineRuntime, actual non-asset feature/Editor owners, direct owned Audio playback, AnimationClipLibrary removal.

No intermediate build starts until the bulk migration is coherent. Current milestone acceptance remains m2-single-registry.md.
