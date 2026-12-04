# S1 Physics · Integration requests

Baseline: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`. All proposed patches below are **unapplied**; no shared file was edited.
Patches use zero context to keep review artifacts free of trailing whitespace: verify/apply with `git apply --unidiff-zero` (owner approval required before apply).
SHA256 values refer to UTF-8 LF patch bytes; normalize a future CRLF checkout to LF before verification.
Current validation_context: `approved_shared_commit` (574d29e13df3e07282905cd2e4ef70b5a4517fb3 applied); historical proposal context below is retained. No approved temporary glue; the exact approved shared dependency is recorded above.
M1 is VALIDATING with public placement/transport gates pending, not PASS. M2/M3 have not started. Patches are review inputs, not approved glue or domain functionality.

## Approved owner application (2026-12-04)

S1-IR-001/002/003 are APPROVED together by the corrected shared-bundle decision in Integration review commit `1f70df42`.
Shared-only commit: `574d29e13df3e07282905cd2e4ef70b5a4517fb3`; parent `4acea6c2cc8c353ec46a3a961aecafc97f397eb5`.
Application: own-worktree `git cherry-pick --ff`, resulting HEAD exactly the shared SHA; Check PASS. All 14 shared files match the approved delta.
No historical draft patch or temporary glue was applied. Provenance: `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-physics/m1-approved-shared-20261204T215811/provenance.json`.
Integration's private 463-check/VFX/regression evidence is scoped to its validation context. S1 owner acceptance is now VALIDATING, not M1 PASS.
The earlier conditional/NEEDS_CHANGE decision text and proposal hashes below are chronology only and do not override the corrected bundle approval.

## Historical owner review / successor coordination (2026-12-04)

Authoritative owner review: `F:/AiluEngine/Worktrees/ai-native-gameplay-integration/Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/integration-reviews/S1-M1.md`.
Integration successor chat: `01a24117-c99d-7863-9dda-89df4b0fa64b` (human original task confirmed Integration ownership).
001 is conditionally APPROVED with a hard dependency on corrected 002; 002/003 are NEEDS_CHANGE. **No standalone application authorization or shared bundle SHA exists.**
The successor owns the actual shared restoration/details/registration/CMake changes. Existing proposed patches below remain historical review inputs, unapplied.
S1 has not edited shared source or applied any temporary glue. Full compilation is deferred pending the shared bundle and resource coordination.

Selected error/history contract, confirmed by the owner (implementation not yet delivered):

- Append default `_details` to EditorCommandResult; preserve original failure code/message/details through Automation conversion.
- Error details expose state_restored, rollback_failures items (operation_index/operation/code/message/details), and undone_operation_indices (0-based original transaction indices,
  only successful Undo operations in this attempt). Reverse Undo attempts continue past failure; retries skip already-completed children.
- A failed Execute with residual changes retains a recovery-only Undo entry and clears stale Redo. Successful recovery discards that entry without offering Redo.
  A normally successful transaction's partial Undo, once retried successfully, may Redo normally.
- Historical malformed mass is not replayed by weakening strict public writers: report honest partial failure, actual values/revision and recovery-only history.
  Remove3D instead stores the complete value plus enabled state (components contain no Jolt ownership handles).
- Transactions bind original Scene weak lifetime, instance and GUID. A same-GUID replacement must not receive another instance's Undo.

Additional confirmed IR-002 hierarchy correction (after the first real candidate run failed at 168 checks): Integration also owns
`Engine/Inc/Scene/Scene.h`, `Engine/Src/Scene/Scene.cpp`, `Editor/Inc/Automation/AutomationSceneCommands.h` and `Editor/Src/Automation/AutomationSceneCommands.cpp`.
The selected owning-layer RestoreHierarchy operation must distinguish truly unparented from SceneRoot, restore the exact sibling insertion slot, preserve the target child subtree,
local Transform and attachment matrix, and return failure before Unlink when the old parent/previous/next anchor is missing or the slot no longer matches.
ReparentEntityCommand must save the original value state and propagate restoration failure/details. This is a correction to the existing coordinated IR-002 bundle,
not a new S1 shared-source patch or permission to apply the original candidate. Exact shared signature/SHA remain the owner's responsibility.
S1 tests use existing Scene/command APIs only; the old-parent/anchor loss uses real RemoveObject + FixedUpdate deletion safe points, without new production fault APIs.

S1 fixture additions implement observable oracles for these decisions using existing TransactionOperationBuilder and a test-only IEditorCommand wrapper of the real SetPropertyCommand.
No new production fault interface is requested. See [m1-review-test-matrix.md](m1-review-test-matrix.md). All new fixture cases remain NOT_BUILT / NOT_RUN until the owner provides the approved bundle.

## S1-IR-001 · Editor registration

- Status: **CONDITIONALLY APPROVED — no standalone application authorization**. Owner S1-M1 review requires corrected IR-002 in the coordinated shared bundle.
- Target / owner: `Editor/Src/Launcher/EditorAppProjectHandoff.cpp`, `Doc/architecture/physics3d.md` / Integration.
  The architecture addition documents only the implemented native APIs, not public Automation availability or M1 PASS.
- Evidence: the existing Vfx register call is the same owning init path; no Physics registration exists at S0. Engine/Editor use existing recursive source globs;
  the new domain header/CPP compile without any global CMake source-list edit. Please approve that domain-source inclusion as part of this request.
- Minimal diff: [S1-IR-001-registration.patch](S1-IR-001-registration.patch), SHA256 `8cf14e5d5efa2d5cd28c2f5a8bfd1db31acba9123a912a08ebf6969a0fb79484`.
  Add one include and `AutomationPhysicsService::Register` after WriteService registration, plus the native API architecture note. No domain stub or second registry.
- Interface: registers CRigidBody/CCollider descriptors and physics.inspect / physics.validate / physics.fit_collider / physics.apply_collider_fit.
  Preview/inspect/validate are read-only; apply is safe-write and invokes the existing editor.apply_transaction gateway. M1 is explicitly Edit-only.
- Lifetime/threading: same main-thread registration/registry lifetime as current services; no singleton, observer or captured Scene pointer.
  Calls copy bounded values. Applied fitting verifies explicit scene GUID + expected revision and re-reads mesh/ECS data in the same handler call.
- Serialization: no schema, persistent component, asset handler, Lua or generated code changes. Existing local values and component identity are preserved.
- Tests: require IR-003 CPU oracle, then actual task-private Editor/MCP authoring, Undo/Redo, save/reload and Inspector checks. Current Debug compilation is not that acceptance.
- Rollback: remove the two registration lines; final validation diff must be reverted with this request if registration is removed.
- Approval / shared SHA or approved patch hash: **none**.
- Local validation receipts: Editor links with the domain sources, but no public registration or runtime authoring PASS is claimed.
- Integration resolution: pending. Prefer one approved shared commit for IR-001/002/003; no local glue has been applied.

## S1-IR-002 · Final physics validation at the existing transaction boundary

- Status: **NEEDS_CHANGE — shared corrections owned by Integration**, blocks M1 generic authoring acceptance.
- Target / owner: `Editor/Src/Automation/AutomationWriteService.cpp`, `Editor/Src/Automation/AutomationTransaction.cpp`,
  `Editor/Inc/Automation/AutomationTransaction.h` / Integration.
- Evidence: generic scalar writers have only `(void*, value)` and cannot see other components/Transform. TransactionCommand currently executes all scalar operations
  and changes the edit revision, without validating the final physics configuration. Rejecting mass=0 at each scalar write would incorrectly reject a
  Dynamic→Static transaction that sets mass=0 first. `_param` depends on the final shape/axis/scale. Existing transaction preview only summarizes operation names.
- Minimal candidate diff: [S1-IR-002-validation.patch](S1-IR-002-validation.patch), SHA256 `5044e8355599dc96a200c6e1b20cd697f27cbf4e97862cd8f0113b265435470b`.
  Route only physics-affecting primitive property/component edits and reparent through a one-operation existing TransactionCommand; validate after all operations,
  before final revision publication. Forward the single child's property-change event so direct-property notifications survive. Other domain primitive paths stay as they are.
- Domain hooks are implemented (not stubs) in AutomationPhysicsService: AffectsPhysics, ValidateEntity, ValidateTransaction. They validate document-local fields,
  call the native Scene/World validation path for enabled bodies, inspect affected descendants after parent/root edits, and allocate no World/body.
  Disabled configurations retain authoring support; valid Rigidbody-without-Collider remains an incomplete authoring state with no body promised.
- API/lifetime/threading: no new public runtime owner, callback registry, thread or context-wide suppression flag. Existing transaction owns Undo and rollback.
  Validation is synchronous and read-only on the Editor main thread. Final-state validation preserves cross-field edits; no Physics Step occurs in this call.
- Serialization: unchanged. Domain descriptor writes reject wrong types/nonfinite values without changing the component. Runtime velocities/forces are not editable/persisted fields.
- **Owner decision before approval:** existing TransactionCommand rollback ignores child Undo failures and its EditorCommandResult drops structured AutomationError details.
  The attached minimal candidate deliberately does not silently widen those shared contracts. Integration must preserve/report rollback failures if a previously malformed
  field cannot be restored by its normal writer, and retain the structured diagnostic details as appropriate. Do not approve this candidate as full M1 acceptance without
  addressing/testing that case. Likewise generic editor.preview_transaction is still a summary; domain fit preview performs real working-copy validation.
- Tests: direct Dynamic mass=0 rejected with original values/revision/history intact; a transaction mass=0 then motion=Static succeeds; invalid final shape/scale/CCD
  rolls back; valid Box↔Capsule cross-field edits succeed; invalid parent/root edit rejected; property event counts and 2D authoring behavior retained.
  Test fixture source is ready in `Test/Physics3DAuthoringAutomationSmoke.cpp`; IR-003 enables it. Extend the fixture for the selected rollback-failure reporting solution.
- Rollback: remove this candidate shared diff and IR-001 registration together, keep S1 native-only fit/diagnostics; no persistent format migration needed.
- Approval / approved SHA or patch hash: **none**. Local glue: **none**. Integration resolution: pending.

## S1-IR-003 · CPU Automation acceptance target

- Status: **NEEDS_CHANGE — shared source closure and failure oracles required**.
- Target / owner: `Test/CMakeLists.txt` / Integration. The owner must include AutomationPhysicsService.cpp in the existing VFX authoring source closure,
  inherited by VfxRuntimeAutomationSmoke, and coordinate the simultaneous Animation dependency. S1 does not edit that global list.
- Minimal diff: [S1-IR-003-test-target.patch](S1-IR-003-test-target.patch), SHA256 `fe099a9e6e93d176ce5eb09fb328c4a7830d3d4ca60abf4609c9eeb5c0db3926`.
  Add EXCLUDE_FROM_ALL Physics3DAuthoringAutomationSmoke, compile the real domain adapter and existing shared command/descriptor/Inspector code;
  link through ailu_configure_test_target and copy Engine DLL as other smoke targets do. No SDK/provider/build preset changes.
- Test source: `Test/Physics3DAuthoringAutomationSmoke.cpp`. Uses its own CPU Scene/mesh/registry and the real transaction/Undo owner, not a mock dispatcher.
  It tests preview/no mutations, fit apply/Undo/Redo, permission gate, stale/wrong Scene identity, idempotence, malformed inputs, missing mesh batch atomicity,
  unsynchronized availability, scalar writer safety and the IR-002 final-state oracle. It is intentionally **not built or run** without the approved target/glue.
- Commands (own worktree wrapper, only after approval): Build -targets Physics3DAuthoringAutomationSmoke; Invoke -resource Cpu -command_path
  `<manifest.binaries>/out/test/bin/x64/debug/Physics3DAuthoringAutomationSmoke.exe`, with a unique working directory beneath manifest.tests and captured stdout/stderr.
  Then existing six-test runner and full Build. Real Editor/GPU checks additionally require wrapper Desktop/Gpu ownership.
- Lifetime/threading/serialization: CPU test target only. No production behavior except explicitly selected shared code from IR-002; no new dependency or format.
- Rollback: remove target/source registrations, keep or remove domain test source independently. No runtime migration.
- Approval / approved SHA or patch hash: **none**. validation_context remains domain_only_unregistered. Integration resolution: pending.

## S1-IR-004 · Direct automated Mesh placement for public M1 acceptance

- Status: APPROVED IN PRINCIPLE by Integration successor; exact schema/shared SHA pending. The user explicitly replaced native-UI fixture placement with direct automation and prohibited computer-use (2026-12-04).
  The earlier PlaceActor UI fixture boundary is superseded; no computer-use or UI drag action has occurred.
- Baseline: applied approved shared commit 574d29e13df3e07282905cd2e4ef70b5a4517fb3. Existing methods include scene.create_entity/add_component,
  but no Mesh/primitive placement or selection method, no StaticMesh descriptor writer, and recipe has no Mesh/prefab instantiation surface.
  Native paths do exist: Scene::AddObject(Ref<Mesh>, materials), ResourceMgr::GetRef/Load<Mesh>, GetEmbeddedMaterial, Selection::SetSelection.
- Target files / Integration owner: Editor/Inc/Automation/AutomationSceneService.h, Editor/Src/Automation/AutomationSceneService.cpp,
  Editor/Inc/Automation/AutomationSceneCommands.h, Editor/Src/Automation/AutomationSceneCommands.cpp; AutomationTransaction.cpp only if the existing builder is extended.
  Engine Scene changes are not requested unless the owner determines a minimal overload is necessary. No new general registry/framework or primitive path table.
- Proposed public API: scene.place_mesh (safe_write, authored Edit mode only). Require scene_guid, expected_scene_revision and exactly one registered Mesh GUID/URI;
  optional name/position/rotation/scale; select_created=true selects via the existing native Selection owner so Inspector/Gizmo can be verified by engine window capture.
  Only finite positive scale and valid pose; reject wrong/missing/not-ready asset, stale scene identity/revision, runtime modes and unknown inputs before mutation.
  Reuse real ResourceMgr load/type/readiness, Scene/ECS creation and embedded-material/checker defaults from the existing native drop path.
- Minimal dispatch shape (implementation belongs to Integration, not an approved patch): register scene.place_mesh in the existing Scene service,
  execute a PlaceMeshCommand through EditorCommandManager, and return the real created entity GUID/Scene revision/mesh identity.
  PlaceMeshCommand owns restorable value/asset references, validates on the main thread, supports Undo/Redo with stable persistent identity,
  and uses the existing Scene lifetime/identity guard. Scene writes must not expose partially configured entities on failure.
- Ownership/lifetime/threading: Editor main thread only; no background mutation or borrowed pointers escape. Asset ownership uses existing Ref/registry lifetime;
  no SDK handles, online imports, dependency setup or global cache. Selection is ordinary native Editor state, not a fake overlay/delegate invocation.
- Serialization: standard StaticMeshComponent mesh/material references persist through existing Scene save/load/Prefab handlers; no asset bytes/index/GUID are hand-written.
- Tests: read-only asset.query finds builtin Cube Mesh; public placement creates exactly one real loaded Mesh-bearing entity; inspect returns actual local bounds;
  wrong type/stale revision/invalid transform cause no entity/revision/history changes; Undo/Redo preserve Mesh and entity identity; scene.save/open preserves it.
  Public physics.fit/apply then validates actual Mesh bounds and native Inspector/Gizmo using render.capture_window. No computer-use.
- Rollback: revert only the new shared registration/command if rejected; keep completed Physics authoring code and existing approved bundle. No persistent format migration.
- Approval / exact shared SHA: none. S1 will not edit the shared files or silently use an internal fixture builder as public authoring evidence.

## S1-IR-005 · Preserve structured native errors through the public MCP bridge

- Status: APPROVED IN PRINCIPLE by Integration successor chat 01a24117-c99d-7863-9dda-89df4b0fa64b (2026-12-04); exact shared SHA pending.
- Real path / owner: `Tools/AiluMcpServer/McpServer.cs`, `HandleToolsCall` failure branch and existing `ToolError` helper / Integration.
- Evidence: native EditorCommandResult/AutomationError details pass the 463-check domain fixture on approved shared 574d29e.
  Actual public `scene.set_property` mass=0 failure in `m1-live-20261204T1414184163/mcp-015-tools_call.json` returns only isError and one text.
  HandleToolsCall currently reads code/message/request_id and discards response.error.details. The real public bridge therefore loses diagnostics,
  state_restored, rollback_failures and undone_operation_indices even when the native handler supplied them.
- Minimal diff requested: preserve legacy isError=true and the exact existing first text (including request_id suffix); add a machine-readable original
  error object (code/message/details) and request_id to the MCP result, using supported additive MCP structured content. Deep-copy JSON nodes if needed
  to respect System.Text.Json.Nodes parent ownership. Keep bridge-generated transport errors compatible; do not invent native details.
- Interface/data flow: only error projection from existing native Editor JSON response to standard tools/call result. No method registration,
  permissions, operation schema, command manager, solver or persistence changes. Success/image payload behavior stays the existing path.
- Lifetime/threading: value-owned JSON for one synchronous MCP response; no retained Scene/asset/Editor pointers, callbacks or background mutation.
- Serialization: additive transport response only; no scene/asset/generated format change. Legacy first text clients retain their existing behavior.
- Tests: existing bridge/security tests, native structured-failure fixture and real public failed physics write through the task-private MCP.
  Assert isError/legacy first text preserved, original code/message/details/request_id present and structured diagnostics match native values.
  Include rollback-failure details where a safe existing fixture supplies them; no new production fault injection API.
  Rebuild the own MCP via the existing PeripheralWorkspace offline PrepareMcp path after exact approved SHA, then cold private Editor/MCP verification.
- Rollback: revert the additive projection, rebuild own MCP; no stored-data migration or Scene restoration required.
- Exact shared SHA / temporary glue: none; S1 does not edit shared Tools source and will apply only Integration's explicit approved commit.


### IR004 selected schema (Integration successor, 2026-12-04)

The owner selected existing WriteService/SceneCommands registration/source closure (not a new general Mesh facade).
Required scene_guid + expected_scene_revision; exactly one mesh_guid/mesh_path resolving an already registered exact Ailu.Render.Mesh.
Optional name, finite position[3], unit xyzw rotation[4], finite positive scale[3], select_created default true; unknown fields reject.
Return source=authored, scene_guid, entity_guid, mesh_guid, scene_revision, selected. Resolve all submeshes/bounds/materials before mutation.
One normal Automation history entry; original Scene weak lifetime/instance binding. Undo queues only its own RemoveObject deletion;
immediate Redo before that existing safe point returns retryable not_ready without flushing other pending entities. Later Redo retains entity GUID.
S1 accepts this explicit timing and will poll actual entity disappearance/Redo readiness with a 10-second bound; no direct Scene flush is requested.
Source-only public acceptance: Test/PhysicsAuthoringPlacementChecks.py, invoked by the own MCP client --placement-checks.
Its actual asset.query supplies all Mesh identities; it independently uses returned real vertices as fit geometry oracle.
Status: NOT_RUN until the approved exact shared SHA is delivered/applied/built. No shared file has been changed by S1.


## IR004/005 exact application · 2026-12-04

APPROVED-for-owner-validation shared-only SHA 704075d6033899f112c816cc3fab79499342f6e5, parent 91ca507c;
S1 exact git cherry-pick --ff and own Check PASS. Seven shared paths only, no Animation/UI dependency or temporary glue.
Provenance: m1-approved-placement-20261204T1507283016/provenance.json; Integration receipt:
integration-shared/m1-placement-20261204-01/physics-placement-delivery.json.
This supersedes historical pending-SHA lines. Own BuildPublic PASS at m1-buildpublic-20261204T2309293595/results.json.
Actual Editor-MCP error schema: structuredContent:{error:{code,message,details},request_id}, exact legacy first text/isError retained.
Remaining public/visual/cold gates plus new domain typed-failure/axis findings are not M1 PASS.


## S1-IR-006 · Actual bound Mesh identity in public inspection

- Status: PROPOSED after actual public 704075d6 session m1-live-20261204T1511438844.
- Owner/real path: Editor/Src/Automation/AutomationSceneService.cpp, HandleInspectEntity mesh_data.mesh_guid projection / Integration.
- Evidence: receipt22 scene.place_mesh succeeds for real asset.query Cube GUID d137d2a7-0d2b-40bc-9c76-6d2708923869;
  receipt23 actual selected entity 450f8e3e-b0ab-4392-840b-6b85dc17cd54, count5, revision10.
  receipt24 include_mesh_data returns the actual 24 vertices/12 triangles/material and positive-scale world matrix, but mesh_guid="".
  Current projection reads StaticMeshComponent::_mesh_guid, which is empty although _p_mesh is loaded. The public fixture failed this specific identity assertion;
  no public identity PASS or complete placement-suite PASS is claimed. Own MCP still exited0 normally; Editor remains live.
- Minimal requested diff: return the persistent identity of the actual bound loaded Mesh through existing asset/registry ownership;
  do not treat an unpopulated transient cached GUID as the sole truth. Integration chooses the correct source/fallback after auditing asset binding.
  Do not introduce a second identity registry or hand-write asset bytes/GUIDs. If creation binding itself needs correction, explain exact owning-layer change.
- Interface/lifetime/threading: synchronous existing read-only inspection, value GUID only, no retained Mesh/Scene pointers or mutation.
- Serialization: a read projection fix needs no persisted schema change; actual save/cold-reload Mesh binding still independently required.
- Test: same live entity inspection must return the asset.query/placement Mesh GUID; retain real vertices/materials and verify normal save/cold-reload binding.
  Existing empty/unbound cases must not falsely claim a registered asset. No new fixture API/framework.
- Rollback: revert only the additive/fallback projection after review; no stored-data migration. Await exact approved shared SHA, do not edit shared source locally.


IR006 resolution: APPROVED-for-owner-validation source bc07fff01ca9df94d943bae6d57d1d45f5385b67, only AutomationSceneService.cpp.
Owner cherry-pick -x result 2e2dbb2c; m1-approved-ir006-20261204T1526283169/provenance.json. No separate build/restart was run.
Actual saved Mesh GUID is correct in m1-live-20261204T1511438844; current live readback FAIL is retained until the combined next binary check.

## S1-IR-007 · Architecture note for current-configuration typed creation observation

- Status: PROPOSED / documentation only. Integration owns Doc/architecture/physics3d.md.
- Minimal update after domain review: document Physics3DSystem::ReadCreationFailure as owner-thread, read-only typed last creation-pipeline observation
  guarded by full live Entity/Register/current canonical configuration, with Stop/Clear/rebind/Clone lifetime semantics; no implicit sync or string inference.
  Public physics.inspect uses creation_failed/body_creation_failed + physics_error, preserving configured/authored/applied/not_ready distinctions.
- No shared production code requested; no schema/serialization/thread/ownership change beyond the owned nonpersistent diagnostic cache.
- Source and minimum real capacity/repair/identity/axis test are in the domain changes; behavior remains NOT_RUN until own batched Debug/focused check.
- Rollback: remove the note if the domain correction is not accepted. Exact documentation SHA/approval pending; S1 does not edit shared architecture.
