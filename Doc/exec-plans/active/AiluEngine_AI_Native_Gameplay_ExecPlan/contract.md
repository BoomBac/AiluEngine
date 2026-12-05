# S0 Common Contract · AI Native Gameplay

## Baseline / Scope

Source baseline: `974fa4a2fed7ed33bf9318813ef369d72138f5bf`. Coordinator branch: `codex/ai-native-gameplay-integration`.
The main checkout has unrelated dirty changes; none form part of this baseline. The suite manifest pins the subsequent S0 contract commit.
This contract freezes extension boundaries, not unimplemented capabilities. S0 adds no domain stubs, runtime registry or AI subsystem.
Runtime receipts and the final release SHA belong in `progress.md`; a source audit alone is not a gate PASS.

## Existing / Extend / New

| Surface | Verified baseline / decision |
| --- | --- |
| `asset.create` | Existing kinds: `script`, `sprite`, `material`, `prefab`, `texture`, `input_action`, `widget`, `vfx`. Reuse WidgetAuthoring; do not recreate Widget creation. |
| Animation assets | Extend `asset.create` with `animation_clip`, `animation_controller`, `blend_space` in S2; no recipe parser expansion. |
| Recipe | Existing assets kinds are script/sprite/material. First create other assets, then use existing `asset_refs`; `$id` only resolves in recipe scope. |
| Scene authoring | Existing `scene.add_component`, `scene.set_property`, `editor.preview_transaction`, `editor.apply_transaction`; prefer existing reflection/setters and domain validation. |
| Observation | Existing `asset.inspect`, `editor.observe`, `gameplay.status/snapshot/assert`; extend with domain adapters, no second run harness. |
| Domain methods | Physics/Animation/UI services register their own typed methods using the existing registry. Exact domain payloads belong to each current milestone; cross-domain changes require an integration request. |

## Authoring / Permission / Identity

- Asset writes accept explicit legal `project://` paths. Resolve GUID/URI through ResourceMgr and check the actual asset type. Reject traversal, non-finite numbers,
  unknown editable fields, invalid enums and ambiguous names. No raw pointers, SDK handles, private indices or writable derived hashes.
- Existing `asset.create` is safe-write, non-Undo, and never overwrites differing content. Widget supports `widget` (body `_design_size` / `_root`) or
  `register_existing=true` (mutually exclusive with body/source); preserve existing GUID. Default duplicate creation reuses matching content.
- `asset.write_script` is destructive-write; its current `expected_hash` is optional (a provided mismatch returns `asset_conflict`). New workflows supply it;
  preserve existing validation, rollback and asset revision behavior. Existing `asset.save` requires `expected_revision` and GUID/path identity, is destructive-write,
  and reports `asset_revision_conflict` / `asset_save_failed`. Reuse the existing VFX edit/published revision preconditions when both snapshots are involved.
  `asset.inspect` exposes read-only revision. New domain patch methods must require `expected_revision` (integer, same inspected asset revision), reject stale revisions,
  opened dirty editor copies and wrong types, validate a working copy before saving, preserve asset/element IDs and report `rollback_failures` when applicable.
- Preview/validate is read-only: no save, active Scene mutation, Undo push or live instance mutation. Apply rechecks revision and authorization.
  Scene mutation uses EditorCommandManager transactions. Domain asset patch is destructive-write unless it actually supports the existing Undo owner.
- Existing AutomationResult/error codes remain authoritative; use stable domain diagnostic `code`, `severity`, `message`, `target`, optional
  `property_path`, `expected`, `actual`, `suggestion`. Do not advertise a new error code as already implemented. Domain availability reasons are
  `unsupported` / `not_ready`; validation, identity, revision conflict, capacity and truncation remain distinct outcomes.
- Validate references/defaults in domain edit APIs and metadata, then persist through the existing ResourceMgr/AssetRegistry/asset handler path.
  No second save/publish system; no silent zero defaults. Full entity GUID, Widget generation + element GUID and asset GUID retain existing meanings.

## Snapshot v1 (opt-in extension)

Automation protocol remains `kAutomationSchemaVersion=2`; `automation.list_methods` returns `schema_version`, `registry_revision`, `methods`.
Domain payload v1 below is a separate version. Registry compatibility permits unknown top-level fields/null/scalar-array shapes;
new domain handlers must perform their own strict field/item/finite-value checks. Do not change unrelated old method compatibility.
Permissions: observation/assert/preview/validate read-only; creation/scene transactions/gameplay controls safe-write; capture external-effect.
Default host policy is read-only. Existing stable errors include `invalid_argument`, `invalid_type`, `invalid_guid`, `path_not_allowed`, `asset_not_found`,
`asset_exists`, `asset_conflict`, `asset_reference_missing`, `scene_revision_conflict`, `permission_denied`, `gameplay_not_running`, `gameplay_busy`,
`content_write_failed`, `internal_error`. Domain availability is not automatically a new global error constant.

Baseline `gameplay.snapshot` arguments: `max_entities`, `entity_guids`, `max_events`; existing response fields `status`, `state_hash`,
`events_truncated`, `entities`, `events` are unchanged. `status` owns `run_id`, `run_instance`, `scene_guid`, `scene_revision`, `step_index`. `run_instance` is a fresh opaque GUID string per Start; caller run_id remains unchanged.

Integration will add optional `domains: ["physics", "animation", "ui"]` and `max_items` (default 64, range 1..128 per requested domain).
Omitting `domains` preserves the old response. With domains, add only `schema_version: 1` and `domains`:

```json
{"schema_version":1,"domains":{"ui":{"available":false,"reason":"not_ready","diagnostics":[],"truncated":false}}}
```

Available domains supply `available:true`, their typed payload, `diagnostics`, `truncated`. No cursor/pagination in v1; selectors are bounded GUID/Widget handle
whitelists and caller-requested domains. A truncated or not-ready result cannot prove absence. Retain IDs/hashes as strings, not JSON doubles.
Payload collection names are `physics.bodies`, `animation.animators`, `ui.widgets`. Physics/Animation reuse `entity_guids`; UI accepts optional
`widget_handles: [{"index":0,"generation":1}]` (both u32; full live handle required), at most 128 selectors. Omission selects up to `max_items` active-run objects;
an empty whitelist selects none. Reject duplicate/unknown domains and malformed handles rather than broadening the selection. UI widget entries each include authoritative `layout_revision` and
`frame_index` from that Widget's last completed layout; do not synthesize a domain-wide revision/frame by taking minima or maxima across instances.
Layout assertions/capture receipts identify the selected Widget handle/generation and its exact tokens. Returned widget/element identities include generation and authored element GUID.
The authoritative run/scene/step identity stays in `status`; do not invent duplicate top-level clocks. New domain assertions and physics.query must require run_instance in addition to their run/scene/step/revision fields.
Assertions must reject mismatched/stale identities,
missing or truncated data, and require finite numeric comparators/tolerances with units. Extend existing typed assertions; no expression interpreter.

- Owner: Editor main thread. Snapshots are bounded value copies; no borrowed ECS/SDK/UI pointers escape to asynchronous consumers.
- GameplayRunSession Tick: increment step -> ApplyInputs -> Input.Update -> Scene.FixedUpdate -> Scene.Update -> Scene.LateUpdate, at most 16 steps per Tick.
  Seed is recorded metadata/hash input, not a proven global PRNG/determinism control.
- New domain snapshot/query/assert and UI interactions reject IsStepInProgress as not_ready. Tick/Start reject recursive/manual-step restart;
  RuntimeScene remains usable by internal recording callbacks. Legacy no-domains behavior remains unchanged.
- Physics3D Step joins its work; contact DispatchEvents runs at the end of the physics phase on its owner thread. Snapshot after synchronization.
- Animation Update clears its frame event queue, consumes parameters and evaluates; Scene.Update then dispatches animation events.
  LateUpdate/EndUpdate joins required jobs through WaitForSystems. Copy events before the next Animation Update; never return the borrowed queue.
- GameUIService.Tick handles viewport/ownership/input routing; actual layout completes in UIRenderer.Prepare through Widget.PreUpdate / UIElement.Update /
  MeasureAndArrange. A gameplay step does not prove layout readiness. S3 must expose completed layout/frame revision and copy after that boundary;
  unavailable layout returns `not_ready`. RPC handlers must not call Scene/render advancement to manufacture readiness.
- Domain inspect outside a run must label the source (`authored`, `runtime`, `preview`) and its scene/asset/layout revision. Harness aggregation uses only its active run scene.

## Event compatibility / lifecycle

Existing event fields: `type`, `step`, `entity_guid`, `other_entity_guid`, `position` (vec3), `normal` (vec2), `payload` (string).
New events may add `domain`, `sequence`, `dimension` and `normal3`; never change the old normal or payload type.
`step` is the recording step (`run_start` = 0); Tick increments before inputs. `sequence` is monotonic within the run and identifies the emission order,
including dropped events. Its public wire representation is a canonical decimal string, matching the Physics/Animation contract and
keeping lossless order across all three domains; native counters and UI after_sequence inputs remain unsigned integers. New domain
payloads use explicitly versioned typed fields, without reinterpreting the legacy string payload.
Use additive `data` (object) and `schema_version:1` for new typed domain event data; old `payload` remains a string.

Existing queue retains the earliest 128 events and drops new entries when full; `events_truncated` exposes loss. Snapshot reads do not consume events.
Keep those old semantics and make new domain overflow visible. No always-on recording/stringification without an observer.
Start installs Lua sink before EnterPlayMode and subscribes 2D contacts on the runtime scene. Stop/Fail/destructor clears sink, unsubscribes, exits Play and
restores automatic updates/input polling. S1 may add an explicit all-contact observer to the existing Physics3DSystem subscription/token owner for run tracing;
ordinary per-entity script subscriptions keep their current semantics. This approved IR008 extension covers bodies created inside fixed-script/PrePhysics before the same
step's contact dispatch, without another registry or a whole-Scene scan per step. Observer dispatch is one canonical full-Entity pair value; teardown/epoch/overflow remain explicit.
The extension is pending implementation/validation; see integration-reviews/S1-M2.md.
Animation/UI observers follow the same run lifecycle. Queued controls must return target step/receipt/applied step; UI interaction uses real input routing.
UI recording is explicitly opted in with `gameplay.start observe_domains:["ui"]`; omission preserves the legacy queue budget and does not subscribe a UI observer.
`gameplay.snapshot domains.ui` reads state only and never enables/backfills event history. UI event assertions on an unobserved run report not_ready.
UI assertions use run_id/scene_guid/step_index and scene_revision; exact widget tokens apply to layout-dependent facts. Capture-selected widget handles associate
actual after-render values and completed capture receipts; request-time layout frames are not the captured frame.

## Shared ownership / approved glue

`PARALLEL_PROTOCOL.md` allowlists remain binding. Integration exclusively owns AutomationRegistry/ReadModel/Content/Write/Gameplay/Asset/Reflection services,
GameplayRunSession, Component, Scene, serializers/prefabs, global script/Inspector/asset registrations, AssetDocument/BuildAssetGraph, global CMake,
public scripts/architecture and root progress. Domain services/algorithms/tests/current-domain documents belong to S1/S2/S3; generated outputs follow their owning headers.
Domain-specific new asset handlers are allowed; their global registration and CMake additions require integration requests. Engine/Ext, Render/RHI and other worktrees are read-only.

Use the existing AutomationVfxService pattern, without a new registry:

```cpp
static void Register(EditorAutomationRegistry &registry); // AutomationPhysicsService / AutomationAnimationService / AutomationUIService
static AutomationResult Create(EditorAutomationContext &context, const AutomationObject &arguments); // Animation service only
static AutomationResult Snapshot(EditorAutomationContext &context, const AutomationObject &arguments); // each domain service
```

Domain Register may add descriptors via existing ComponentDescriptorRegistry::Get().Register; it must not replace another domain's descriptors.
Current defaults cover Transform/Tag/Light/CCamera/SpriteRenderer/Script/RigidBody2D/Collider2D/PostprocessVolume/PersistentId; no explicit 3D/Animator descriptor.
Reflection fallback exists, but does not prove domain semantic validation or safe authoring.
ContentService calls AnimationService.Create for the three explicit animation kinds; Widget creation stays on its existing path.
GameplayService calls Snapshot only for requested domains and combines value results with its run identity; Engine APIs never reference Automation types.
Engine session changes (trace lifetime/event types/assertion joins) require a minimal integration request before local glue is applied.
No functions above are S0 stubs or runtime promises: implementations and their native APIs belong to the relevant domain milestone.
Submit exact registration/CMake/trace diffs as `Sx-IR-nnn`; no blanket shared-file edit permission. Integration chooses either a shared commit or a hashed temporary
validation patch per request. Approved temporary glue must stay out of the domain commits; record `validation_context=approved_glue`.

## Validation / environment contract

- Use existing PeripheralWorkspace actions and resource locks. Suite: `F:\AiluEngine\Parallel\ai-native-gameplay-20261204`;
  tasks: `native-physics`, `native-animation`, `native-ui`. SDK snapshot is shared read-only; all source/index/generated/build/bin/project/runtime/MCP writable state is task-private.
- CMake bridge/user presets are managed local files, never commit them. Build only through `cmake --build --preset build-debug` (wrapper supports target lists).
  Per-task minimal isolation targets: `AiluHeadTool`, `ailu_reflection_codegen`, `RhiDeviceCapsSmoke`; check real cache/executable/generated-tool locations.
- Representative baseline targets: `Test` (`--animation-tests`, `--automation-security-tests`), `AutomationSessionSmoke <new-output>`,
  `Physics3DGameplaySmoke all`, `WidgetAuthoringSmoke <new-output> <template-root>`, `AssetPersistenceSmoke <new-output> <template-root>`,
  `GameUIRuntimeSmoke <output>`; run graphics tests with Desktop/Gpu locks. One representative default build-debug plus actual per-task Editor/MCP connections.
- MCP smoke: initialize, tools/list, live automation.list_methods/schema, project identity, create/save/read/step/assert/stop on a disposable project;
  explicitly match project/session/PID/pipe. Editor retains its last session record after exit; the S0 runner archives/removes only its own record after normal exit and full identity checks. No global MCP config. Keep logs/test/cache/captures under the task artifact root on F:.
- Baseline failures block the affected gate until resolved or explicitly scoped by the maintainer. Compilation, connection, numeric checks and visual acceptance are separate evidence levels.
  S0 does not claim domain visual acceptance, Cook/Player E2E or global production-feature coverage; S4 owns final integration/E2E.

## Resume Protocol

Read root progress and suite/task manifests; confirm baseline ancestry and actual HEAD, current gate, previous receipts and task allowlist.
S1/S2/S3 remain NOT_STARTED until S0 is explicitly recorded PASS with the actual evidence. Final prompts/paths are in `agent-start.md` after validation.
