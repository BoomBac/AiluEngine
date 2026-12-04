# S1-M1 review fixture and public acceptance matrix

Owner review: integration-reviews/S1-M1.md in the Integration worktree. Fixture: `Test/Physics3DAuthoringAutomationSmoke.cpp`.
Latest owner run: **463 checks PASS** on applied approved shared 574d29e13df3e07282905cd2e4ef70b5a4517fb3;
`m1-ownertests-20261204T2203324336/results.json`, with own BuildOwner and default build-debug PASS.
The following failed-candidate chronology is superseded by this successful run. Prior expanded fixture was executed against an unreleased Integration candidate:
its first three recovery/removal groups passed, then the overall fixture failed at 168 checks on invalid-parent hierarchy/revision restoration.
That failed candidate had no released SHA; the corrected bundle is now applied exactly, with no temporary glue.
Prior six-test and Debug receipts remain evidence only for 2c913265, not for these new failure cases.

| Fixture group | Observable oracle |
| --- | --- |
| RemoveUndo | Both CRigidBody and CCollider, enabled and disabled: remove→Undo→Redo→Undo retains every value field and enabled bit; invalid-final-state transaction rollback restores them too |
| MalformedOldValue | Historical raw mass=-1 repaired to 1, then invalid shape; strict restoration fails honestly, preserves the actual mass/revision, original physics diagnostics and recovery-only history; old Redo is cleared; retry retains only pending work |
| RollbackAndRetry / failed Execute | Test-only one-shot Undo rejection around the real SetPropertyCommand; other children restore, failure index/details and this-attempt completion index survive Automation conversion; recovery-only Undo finishes and is never offered as Redo |
| RollbackAndRetry / normal transaction | Three real property children; middle child fails Undo while both later and earlier reverse children succeed, reported indices [2,0]; retry only invokes the pending middle child; Redo then fresh full Undo resets completion state correctly |
| FinalStateCases | Box→Capsule with transient Box z=0 and Capsule→Box with transient fractional axis succeed; compare final native Describe to expected shape/axis/dimensions; invalid shape/CCD-trigger/scale/parent edits restore values/revision/history; internal GUID-less root validation diagnoses its real child without mutation, followed by explicit fixture repair |
| HierarchyRollback | Unparented and SceneRoot-middle-child physics targets with nondefault position/rotation/positive scale and finite attachment cache: invalid public reparent restores exact parent/sibling slot, own child subtree, local values/attach matrix, parent child-order/count, revision and Undo/Redo history |
| MissingHierarchyAnchors | Ordinary reparent succeeds; real Scene.RemoveObject + FixedUpdate deletes old parent/previous/next sibling. Undo and retry must fail before structural mutation, retain current hierarchy/local/cache/revision and retryable history, expose state_restored:false, operation failure and empty this-attempt completed indices; no guessed root/append/reused identity |
| EventsAnd2D | Direct property write/Undo/Redo emits exactly one correctly directed event each; existing 2D write/Undo remains functional; adding conflicting 3D Collider rolls back without a partial component/revision/history |
| SceneIdentityUndo | A replacement Scene with the same Scene GUID and entity GUID cannot receive another instance's Undo; restoring the original live instance permits Undo; history does not keep an otherwise-expired Scene alive or mutate its same-GUID successor |

The injected command uses the existing TransactionOperationBuilder extension and delegates all successful work to production SetPropertyCommand.
No solver/world/fake dispatch, no global fault switch and no additional shared production test API is introduced.
Physics component comparisons enumerate field values, not padding bytes or SDK ownership. These ECS structs contain configuration/transient scalar/vector values, not Jolt body handles.

Error assertions use the selected public error details: state_restored, rollback_failures [{operation_index, operation, code, message, details}],
undone_operation_indices (successful operations in this attempt, original 0-based indices) and original structured physics diagnostics.
Success/retry oracles read actual component state, per-child call counts, Scene revision and manager Undo/Redo counts; they do not inspect private command members.
Fixture cleanup clears only its own in-process test history after each independent case, including an intentionally unrecoverable historical-data case.

Approved bundle provenance, own CPU target/VFX closure and default Debug are recorded in progress.md. Public/Inspector/cold reload acceptance remains required;
the CPU fixture does not establish the complete M1 gate.

SceneRoot has no PersistentId/GUID in the actual Scene constructor, and identity repair intentionally skips it. The root case therefore calls the real
ValidateEntity(root) hook with an internal value fixture and verifies the descendant diagnostic/no revision mutation; it does not fabricate a public root GUID/write API.
Public negative-scale and invalid-parent transaction rollback remain independently asserted on ordinary GUID-addressable entities.

The attachment-cache sentinel is a finite affine inverse-translation matrix written only during fixture setup because CHierarchy exposes no setter.
All tested reparent, Undo, deletion and safe-point actions use existing production APIs. No SDK handles, external asset bytes, private command members or new runtime fault hooks are touched.
Integration confirmed that missing/moved anchors are preflighted before Unlink, so these negative Undo cases require no mutation/revision change during the failed attempt.


## Minimal verification plan · user update 2026-12-04

This policy supersedes blanket rerun sequences in historical checkpoints. Batch related changes before one necessary compilation;
static checks and the smallest defect-focused regression come first. Use only the own wrapper/build-debug and existing resource locks.

| Trigger | Necessary next check / evidence reuse |
| --- | --- |
| Own docs/Python acceptance changes only | Parse/160-column/diff checks; no C++ build, CPU suite, Editor or capture solely for these changes |
| Approved IR004 C++ placement/command delta | Inspect actual changed call/dependency paths; batch the final source/tests, build affected Editor/minimal smoke targets incrementally once; exercise real public placement/Undo/Redo/fit in the required own session |
| Approved IR005 MCP error projection | Offline own PrepareMcp when source/binary changed; one public failed physics write verifies unchanged legacy text plus structured code/message/details/request_id |
| Existing native transaction/VFX/source closure changed | Run only the corresponding minimal affected smoke; otherwise retain the 574d29e 463-check/nine-execution receipts |
| Pending cold reload and Inspector/Gizmo gate | Combine outstanding checks in the same required private session; capture only missing states; one later cold process reopen verifies newly saved fit data |
| Failure or new unresolved risk | Record the concrete reason, fix related source/tests together, then repeat only the failed/affected check; broaden solely when evidence requires it |

The existing successful full build-debug is retained for its actual configuration. A new affected C++ target still needs Debug compile/link proof;
no redundant full build is scheduled merely to follow an old checklist. Existing public four-actor creation/save results remain valid;
read the saved actors during required cold reload rather than recreating and repeating their full workflow.
Mandatory M1 acceptance and final Integration review remain gated; pending placement/structured errors/visual/cold reload are not marked PASS.

## Public acceptance · actual native MCP, no computer-use

Evidence: `m1-live-20261204T1414184163`, approved shared commit context, own private Editor/session/project only.
`public-authoring-oracle.json` independently checks captured actual responses and standard saved Main.almap values.

| Public case | Actual result |
| --- | --- |
| Empty scene + 23-operation preview | PASS; receipt6 still 0 entities/revision1 (generic preview summarizes, not semantic validation) |
| Create floor/Dynamic box/Kinematic platform/Static trigger | PASS; receipts11-14, 4 real GUIDs, 4 native bodies, correct authored/applied values |
| Dynamic mass0 scalar failure | PASS rejection and unchanged revision2/body count; receipts15-16; structured MCP error details missing, IR005 pending |
| mass0 then Static final-state transaction | PASS; receipt21 actual Static mass0/revision3 |
| Undo / Redo / Undo | PASS; receipts25/29/32 actual Dynamic2 / Static0 / Dynamic2 |
| Public save and independent disk values | PASS; receipt34 and disk oracle compare all authored collider/rigidbody values, positions, identities and enabled state |
| Normal own MCP/Editor teardown | PASS; exit0, no forced termination, matching retained session archived, wrapper Desktop lock released |
| Cold process reload | PENDING; same-path Scene.open is cached and is not treated as reload proof |
| Direct Mesh placement + fit/apply/Undo/Inspector/Gizmo | PENDING IR004 exact shared SHA; user prohibited computer-use/native UI fixture setup |
| Structured public failure transport | PENDING IR005 exact shared SHA; native structured details pass CPU, bridge currently discards them |

No simulation step, M2/M3 or full M1 PASS is claimed. Mesh identity is queried from the real registered asset database, never hand-written into assets.


Public placement source prepared: `Test/PhysicsAuthoringPlacementChecks.py`, invoked by the task-private MCP client `--placement-checks`.
It checks invalid placement no mutation, real registered Mesh/vertex/material readback, actual entity disappearance on Undo and stable-identity Redo,
all three local fit previews against independently read vertex corners, preview revision/configuration invariants, nonuniform Box applied scale exactly once,
idempotence/stale rejection, fit Undo/Redo and public save. It leaves native capture and cold reload as explicit pending report fields.
This new source is NOT_RUN pending approved IR004/005 delivery. Python parsing/160-column checks only; no new compilation or Editor launch.


## Latest public continuation and focused review batch

- m1-live-20261204T1511438844/public-continuation-oracle.json records actual cold four-actor load, public placement deletion/Redo,
  three shape preview corner enclosure/no mutation, proposal->authored->applied scale once, real structured MCP failure, noop/stale, fit Undo/Redo/save PASS.
- Actual serialized Mesh GUID matches real Cube asset. Public inspection GUID empty is a retained IR006 FAIL; approved read-only fix is applied source-only.
- Native Gizmo visual and native Mesh/Transform/Material Inspector PASS; physics numeric controls remain PENDING (existing editor.chrome actual controls planned).
- Newly required focused review-fixes mode (NOT_RUN): real 1025-vs-1024 native capacity; unsynchronized vs creation_failed; strict current description,
  registry/full generation identity, disabled/invalid/deleted states, slot repair success, Clone/Stop/Clear; raw JSON u64-max axis rejection and signed -1 acceptance.
- No blanket 463/nine-CPU/fullDebug/PrepareMcp/capture rerun. Compile affected Editor + one existing fixture target once after the full batch; then only review-fixes.
