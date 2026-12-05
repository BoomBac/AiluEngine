# S2 Animation M3 maintainer guide

## Scope and current evidence

Current gate: M3 NOT_PASS. Approved independent shared provenance and the actual source/binary contexts are in progress.md and task receipts.
Own baseline wrapper build and Trim86/Preview140 CPU checks passed. Native sampled rendering fix1c9ab51c also compiled/linked successfully.
Actual05 validates Sprite42.041% area, five distinct3D walking PNGs and independent pose/manifest/hash/read checks, then crashes in Scene bounds
following successful public Mesh Recipe. Original05 FAIL is retained; abnormal process/session cleanup and runtime restoration have separate receipts.
Integration430d9c86 supplies derived skeletal bounds synchronization; exact-x application and fresh affected bounds regression are pending validation.
Repair/replay, normal cold reload and actual saved-project Cook still need completion. All acceptance processes run in the background.
Do not interpret CPU metadata-only Mesh binding as handler/GPU loading, or partial capture correctness as the final M3 gate.

## Public entrypoints

All methods use the existing registry/permission system. No arbitrary output path or external absolute FBX path is accepted.

| Method | Inputs and behavior |
| --- | --- |
| `animation.import` | SafeWrite/Edit; exact `project_guid`, dedicated fresh `project://*.fbx`, optional `include_mesh=false`. Imports all animation takes and Skeleton through the existing importer. |
| `animation.trim` | SafeWrite/Edit; `source_guid`, exact edit/published expected revisions, `start_seconds`, `end_seconds`, fresh `target_uri`, explicit `loop`, optional `event_rule=keep_window|drop`. Saves a new Clip. |
| `animation.preview` | SafeWrite/Any; exact `project_guid`, `asset_guid`, expected revisions, `times`, `units=s|normalized`; optional explicit Controller `state`, typed `parameters`, `blend_position`, `loop=false`, matching `skeleton_guid`/`mesh_guid`, `resolution`. Returns an asynchronous request. |
| `animation.preview_status` | Exact project/request identity; reports status, dependencies, actual sample values and completed PNG metadata. |
| `animation.preview_read` | Exact project/request and `sample_index`; optional `max_bytes`. Returns only completed verified PNG bytes. C# MCP exposes them as image content. |
| `animation.preview_cancel` | Exact project/request identity; invalidates work and retires resources without waiting for a GPU fence in RPC. |

Controller preview requires a selected state; it does not run transitions or gameplay. Parameter types are explicit float/int/bool/trigger;
int values must be exact signed32 integers, including valid-1 and rejecting unsigned overflow. Direct Clip and BlendSpace use existing evaluators.
`loop=false` preserves the100% endpoint; callers must choose wrap explicitly. Preview is read-only with respect to source assets and active runtime.

## Owner, lifetime and threading

`AutomationAnimationPreviewService` is an Editor-owned Scope, with Tick/BeforeRender/Shutdown integration supplied by Integration IR011.
Registry callbacks borrow the service for that owner lifetime. Shutdown closes the service before registry/graphics teardown.
Each request pins owning source/used Clip/Controller/BlendSpace/Skeleton/Mesh/Sprite/Texture references, object identities, edit and published revisions,
and dirty state. Project root/GUID and every dependency are checked again before preparing, submitting, completing or returning a result.
A dependency edit/publication or project change invalidates the request; an old image cannot be read as fresh evidence.

Only the Editor owner thread prepares requests and mutates its isolated preview data. Native render callbacks copy request values and use weak token checks;
no callback captures the service or a raw Job pointer. The token expires before cancellation/release. The existing ImageCapture service drains readbacks.
Completed requests retain plain metadata, not the scene/mesh clone/camera/target/dependency owning refs. `resources_released` is reported explicitly.
One active/retiring job prevents overlapping ownership. Up to8 result receipts are retained; eviction does not delete evidence files.

The native Clip preview reuses AnimationClipPreview, SkeletonAnimationBinding, CPU skinning and AssetPreviewViewport3D.
The actual04 render fix is source-prepared, NOT_BUILT: advance only the private CPU cache generation, retrieve its exact completed VB,
and use existing DrawIndexed with original indices/material. Clear the borrowed override before cache/mesh destruction.
BeginCpuFrame never changes the global runtime skinning owner; absent output refuses a successful sampled capture.
Actual04 Sprite area FAIL also requires final camera matrix recalculation; 3D static PNG FAIL remains separate from passed pose/transport.
Sprite preview owns a separate Scene/Camera and uses the existing Sprite render feature and capture submission.
Neither path swaps SceneMgr's active Scene, calls the user Scene Update, runs unknown Lua, or advances its Animator/event clock.

## Asset and data flow

Import: authorized source hash + fixed settings -> ordinary FBX parse/cache -> ordinary ResourceMgr import -> all real output GUIDs and takes.
`include_mesh=true` adds Mesh to animation|Skeleton with materials/textures disabled, all stacks, is_copy=false.
The same normal LoadExternalMesh preflight must yield empty texture metadata in every material slot; refs are retained through import to reuse its cache.
A nonempty external texture path rejects before embedded-material loading. Source hash is checked before/preflight/after import.
The dedicated source directory must be fresh, and registered assets must be saved/clean because the existing importer ends in SaveAllUnsaved.
This is scoped animation import, with an explicit optional matching Mesh; it does not change global importer/material semantics.
An incomplete multi-output import reports actual discovered outputs and never claims atomic rollback.

Trim: immutable source -> validated pure candidate -> existing handler document/artifact -> explicit fresh saved asset.
Linear channels retain original bracketing guard keys shifted by the start time. Guard times may lie outside playback duration;
removing them or replacing NLerp boundaries changes the actual native interpolation. Nonlinear multi-key channels are explicitly unsupported.
Sprite/event policy is[start,end), with the terminal Sprite holding the last in-range frame. RootMotion settings and Skeleton identity are preserved.
Existing persisted dependency extraction and typed Animation payload Cook are used; no second format or sampler is introduced.

Public `Ailu.ECS.CSkeletonMesh._mesh_guid` accepts only a real typed SkeletonMesh identity or an explicit empty string clearing both Ref and GUID.
Ready published candidates must match the current Asset object exactly. Otherwise ordinary typed Load is used, then current type/published identity is rechecked.
No component change occurs before a candidate is valid; materials/bounds/motion remain intact. Integration owns typed SetProperty/Remove Undo snapshots,
including exact retained Ref restoration, complete component/enabled state and actual Scene/full Entity identity guards.

## Bounds, errors and evidence

At most8 samples, resolution32..1024 per axis,8M total pixels,128 dependencies,256 pose joints,8MiB read and60s capture timeout.
No RPC waits synchronously for GPU readback. Errors distinguish invalid_argument, stale source revisions, preview_project_mismatch, preview_stale,
preview_busy, preview_not_found, capture_not_ready and actual capture failures. Cancellation is not a completed image set.
PNG metadata includes request/sample time, units, actual native pose/frame/weights/parameters, camera/resolution, image session/render frame, path/hash/bytes.
The native ImageCapture manifest supplies its own capture index and engine frame; these frame identifiers are recorded separately.
A transport-completed receipt does not establish numerical correctness, image content, visual quality or the M3 gate.

## Validation and recovery pointers

`m3-preview.md` holds acceptance; `progress.md` holds exact failures and current status; `integration-request.md` holds IR011 shared boundaries.
Source/static freezes: task `m3/source-20261205-01`. Fresh validation drivers and AST/hash freezes: `m3/local-20261205-01`.
The actual workflow starts from the official empty project, explicitly selects a named imported take and matching Mesh, authors real assets/Recipe/Lua,
previews source/trimmed2D/3D plus Controller/BlendSpace, demonstrates a bad transition failure and repairs it, then reopens in a new process.
Independent Python linear/NLerp/Sprite-key and pixel-color oracles check five predeclared fractions; contact sheets combine only verified native PNGs.
Actual source PNGs, capture manifests and C# raw calls remain preserved. Visual review is separate. The same native adapter can collect/Cook the actual saved project.
Use only approved exact shared commit provenance and the task wrapper/build-debug/resource locks. Do not reuse an old binary as new-source validation,
repeat unaffected M1/M2 suites, erase old failures, or weaken assertions to obtain a PASS.
