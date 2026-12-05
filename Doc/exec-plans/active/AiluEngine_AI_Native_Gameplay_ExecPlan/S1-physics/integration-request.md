# S1 Physics · Integration requests

Baseline: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`. All proposed patches below are **unapplied**; no shared file was edited.
Patches use zero context to keep review artifacts free of trailing whitespace: verify/apply with `git apply --unidiff-zero` (owner approval required before apply).
SHA256 values refer to UTF-8 LF patch bytes; normalize a future CRLF checkout to LF before verification.
Current validation_context: `domain_only_unregistered`. No approved temporary glue, no shared commit dependency beyond the S0 release.
M1 is blocked, not PASS. M2/M3 have not started. Patches are review inputs, not approved glue or domain functionality.

## Latest owner review / successor coordination (2026-12-04)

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
