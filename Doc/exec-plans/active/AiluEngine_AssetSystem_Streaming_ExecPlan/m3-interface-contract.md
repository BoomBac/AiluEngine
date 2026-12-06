# M3 implementation interface contract

Status: implementation contract, 2026-12-05. Validation and acceptance are recorded separately; this document makes no PASS claim.

## Purpose / Scope / Non-goals

Record the current request/prepare/integrate interfaces and file ownership for M3. Preserve M2 Catalog/Registry/authoring identity and transaction boundaries.
No residency pins, eviction, Scene Asset separation or later milestone implementation is included.

## Architecture Constraints

- `ResourceMgr` owns one concrete `AssetLoader`; Catalog remains metadata authority, Registry `_current` remains the only registered-current cache.
- Owner/main performs Catalog access, request scheduling, integration, commit and notifications. CPU worker tasks use existing `TaskGroup` / `Core::ThreadPool`.
- Workers own record/path/prepared snapshots, read/decode CPU data and post completions. They do not publish, mutate Scene/Editor, recurse into blocking Load or create GPU resources.
- Exact `Ref` dependency/result snapshots retain versions; they are not residency pins. GPU backing still follows existing RHI fence retirement.
- Request ID, flight generation, mount epoch, slot generation, requested revision and published revision remain distinct.

## Baseline / Target Outcome

M2 implementation checkpoint is `b57273c2`; M3 resumes after documentation-only HEAD `3fef2485` in `codex/asset-system-streaming`.
The intended M3 result is one usable load/publication path with real worker preparation and independent acceptance. Current implementation is not itself acceptance evidence.
Local CMake preset redirection/junctions remain environment-only. New artifacts belong under `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/`.

## Relevant Files

- `Engine/Inc/Assets/AssetLoader.h`, `Engine/Src/Assets/AssetLoader.cpp`: request coordinator, budgets, cancellation and completion handling.
- `ResourceMgr.h/.cpp`: public runtime facade, lifecycle and existing M2 commit.
- `AssetCommon.h`, `AssetHandlers.h/.cpp`: prepare inputs/results and handler-specific payload work.
- `AssetReferences.h/.cpp`: typed immutable-input dependency extraction.
- `AssetRegistry.h/.cpp`, `AssetStorage.h/.cpp`: existing version/identity state and mount/cache lifetime.
- `GpuResource.h`, GraphicsContext/DX12 submission: exact submitted creation fence and existing upload prefix protocol.
- `AssetEditor.cpp`: existing authoring transactions and owner-queued ImportAsync.

## Milestones / Current Milestone / Progress

M3 is the sole newly authorized milestone. M2 remains the accepted baseline; current M3 acceptance status and evidence live in progress.md and its validation ledger.
Later milestones remain outside authorization. Interfaces below describe landed source, with source authoritative when work continues.

## Interfaces and implementation order

| Interface | Current contract |
| --- | --- |
| `RequestLoad(guid/uri, type, options, callback)` | Owner-only nonblocking request; URI resolves metadata, then canonical owner single-flight. Returns a waiter ticket. |
| `RequestReload(guid, force_reimport, reason)` | Request a newer owner generation while retaining last-known-good current. |
| `QueryLoad(ticket)` | Return waiter state/revision/exact Object/error; request states are Queued, Loading, Ready, Failed, Cancelled. |
| `CancelLoad(ticket)` | Remove only this waiter's demand; other waiters/Required parents keep the group alive. |
| `ReleaseLoad(ticket)` | Release retained waiter result and cancel its remaining demand if still pending. |
| `Load<T>` / `LoadSubAsset` | Owner blocking compatibility entry using the same coordinator; pumps only outside integration/notification/tick. |
| `LoadAsync<T>` | Thin callback entry on the same coordinator, with automatic waiter release after owner completion delivery. |
| `SetLoadBudget` / `LoadDiagnostics` | Default concurrency 8, integrate count 8, soft time 1 ms; counts/source bytes/overruns are diagnostics, not performance proof. |

`AssetLoadOptions` supplies priority and the existing ComputeShader bootstrap defer-compile option; it does not select an independent payload variant for one GUID.
Document settings remain authoritative. `IAssetHandler::Prepare(AssetPrepareContext)` returns task-owned `AssetPreparedData`;
`IAssetHandler::Load(AssetLoadContext)` integrates on owner and returns the existing unpublished `AssetLoadResult`.
Prepare input contains exact record/document/mount/artifact data. Integrate input holds prepared data and read-only exact dependency snapshots;
`ResolveDependency<T>(guid)` replaces recursive handler Load.
`BuildEmbeddedMaterialCandidates(..., dependencies, dependencies_prepared)` explicitly separates loader and authoring behavior.
The loader passes true even for an empty dependency span; it may resolve snapshots/existing current but cannot start recursive blocking Load,
and its embedded standard Shader must already be prepared. The default false is reserved for the existing explicit owner authoring path.
Script declarations and known aliases Prefab/Widget/InputAction/Script use existing `ScriptAssetValue::IsTypeCompatible` mapping/base-type rules;
Scene PrefabInstances emit the concrete expected payload type PrefabAssetDocument, not the unsupported PrefabAsset suffix.
No new asset identity/type alias is persisted.

`ResourceMgr::ResolveLoadRecord` is the common runtime URI metadata-discovery helper. At an owner stable point, it reads/validates an existing document
and uses the existing atomic metadata-only owner/children/alias transaction; it does not call authoring, mint identity, write source bytes or save a database.
Readonly engine/editor/strict domains use the same path. Known URI lookups need no discovery; notification/shutdown rejects new unknown-URI discovery.
Nonblocking RequestLoad/LoadAsync retain Failed without retry; an explicit owner blocking Load can retry first-load failure. Reload failure retains last-known-good.

```
owner canonical request
  -> worker document discovery (+ Script source declaration analysis)
  -> owner Required closure / type / identity / cycle checks
  -> dependency leaves become ready
  -> Mesh/Texture worker payload hydration or native decode, reusing discovery bytes
  -> owner runtime integrate / GPU Apply
  -> existing CPU upload-prefix submission
  -> concrete resource IsReady / exact submitted creation-fence completion
  -> M2 owner/children CommitCandidate
  -> finish old flight, then owner publication/completion notifications
```

`ExtractAssetDocumentReferences(type_name, document_text)` and `ExtractScriptAssetReferences(source)` consume immutable bytes and return references/errors.
References retain GUID, field origin, Required/OnDemand/BuildInput kind, dependency type and optional unresolved URI/expected type.
Owner resolves aliases/children and supplies snapshots under authored/canonical identities. OnDemand remains in dependency metadata/package closure but does not preload.
Current Script source replaces stale cached runtime Header edges; build responsibilities remain. Hard Required failures and cycles carry GUID/origin diagnostics.
Missing OnDemand/build GUIDs remain metadata without blocking parent loading; Script source declarations retain their existing strict validation.
`AssetReference::_allow_unresolved=false` is transient and never persisted. Existing fallback typed edges are Sprite/Atlas Texture,
Material Shader/Texture (preserved-GUID unbound state), Mesh effective target Skeleton (remap-skipped), and Scene StaticMesh/SkeletonMesh material slots
with a nonempty mesh GUID. A nonempty authored material GUID requires a usable primary or real embedded child at integration; otherwise Scene loading fails.
Rendering supplies no automatic default, while existing empty material-slot behavior remains. Kind stays Required and valid registered targets still load/wait.
Mesh's top-level `_skeleton` takes precedence; otherwise `_import_setting._skeleton` is the effective target. Invalid geometry/weighted remap still fail.
Matching cached Header edges inherit the policy; all matching references must allow fallback, so a mixed strict edge wins.
The coordinator's derived EmbeddedMaterial.Texture edge also preserves the existing default binding when a registered source texture fails;
EmbeddedMaterial.StandardShader remains strict. Fallback diagnostics do not convert any other Required field to Optional.
Graph, Scene Mesh/Sprite assets, SpriteRenderer Material and Widget textures retain strict Required behavior; no new visual fallback is introduced.
Widget Image `_texture_guid` and ProgressBar `_background._texture_guid` / `_fill._texture_guid` are Required where native PostDeserialize binds them.
ProgressBar kNone/kColor and omitted `_type` do not request a texture; kTexture/kNineSlice/kBackdropBlur with nonempty GUID do.
The extractor walks `_children` and leaves unrelated control style brushes outside this preparation requirement.
BuildAssetGraph uses the same Widget typed extractor for package edges/origins; its existing Header collector handles header dependencies once.
Its Mesh collector also honors the same effective Skeleton precedence. Runtime missing soft edges do not suppress strict package missing-reference diagnostics.
Direct-request and transitive-flight dispatch both reject graphics-required types in CPU-only mode before worker/integration work.

Texture native decode and Mesh FBX/glTF cache-miss import run in workers; DDC/cooked hydration is also worker work. FBX uses the existing native parser mutex.
Owner still constructs runtime wrappers/Shader/Material/Scene, performs skeleton remap, stores remapped artifacts, prepares embedded bindings and calls Apply.
Unregistered external textures used by embedded materials still read/decode/create through owner `LoadExternalTexture` and belong to that Material.
These single-item costs can exceed the soft budget and are reported; no claim moves all CPU or native GPU work off owner.
Authoring `AssetEditor::ImportAsync` still copies its setting and queues synchronous Import/callback on `_sync_tasks`; runtime `LoadAsync` does real worker preparation.
Normal multithread rendering, Graphics Jobs, background execution and async native PSO compilation remain enabled through their existing paths.

## Decision Log

- No generic Future/DAG/upload scheduler or new service was added. Required scheduling uses the concrete owner's flight/dependency data.
- Mesh/Texture discovery and payload phases retain the same document bytes; expensive payload work waits for Required leaves.
- GPU-usable publication is later than CPU decode. Async tick polls; blocking Load waits only for actual submitted creation fences, never per-asset WaitForGpu.
- Commit returns deferred events so the old flight completes before listener-requested reload can create a new generation.

## Surprises & Discoveries

Material CPU draw snapshots cache `IsReady`; merely enqueueing Apply or submitting uploads can still produce a skipped first draw.
Loader therefore retains unpublished candidates until the existing resource readiness contract is satisfied.
Mount replaces DDC ownership, so outstanding worker borrows must drain before Storage changes.

## Validation / Known Follow-ups

Implementation/source review, Debug build, automation, capture transport, image analysis and native visual acceptance are separate layers.
Use the M3 validation ledger for actual results and retained failures. Current counters do not establish speedup or whole-process/GPU residency savings.
`AssetRef` is still not a RAII pin; no automatic eviction or later milestone capability is claimed.

## Outcomes / Resume Protocol

This contract records current M3 interfaces and ownership only. Read README.md, progress.md, m3-load-pipeline.md, this contract and actual diff/source on resume.
Do not infer acceptance from this document. Follow the recorded M3 validation/review/checkpoint status; once accepted, remain stopped without entering a later milestone or pushing.
