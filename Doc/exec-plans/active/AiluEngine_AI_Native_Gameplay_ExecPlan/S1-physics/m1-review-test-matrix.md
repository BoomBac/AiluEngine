# S1-M1 review fixture additions · source-only checkpoint

Owner review: integration-reviews/S1-M1.md in the Integration worktree. Fixture: `Test/Physics3DAuthoringAutomationSmoke.cpp`.
Status for every added case: **NOT_BUILT / NOT_RUN**. No shared bundle SHA exists; no shared source or CMake edit was applied.
Prior six-test and Debug receipts remain evidence only for 2c913265, not for these new failure cases.

| Fixture group | Observable oracle |
| --- | --- |
| RemoveUndo | Both CRigidBody and CCollider, enabled and disabled: remove→Undo→Redo→Undo retains every value field and enabled bit; invalid-final-state transaction rollback restores them too |
| MalformedOldValue | Historical raw mass=-1 repaired to 1, then invalid shape; strict restoration fails honestly, preserves the actual mass/revision, original physics diagnostics and recovery-only history; old Redo is cleared; retry retains only pending work |
| RollbackAndRetry / failed Execute | Test-only one-shot Undo rejection around the real SetPropertyCommand; other children restore, failure index/details and this-attempt completion index survive Automation conversion; recovery-only Undo finishes and is never offered as Redo |
| RollbackAndRetry / normal transaction | Three real property children; middle child fails Undo while both later and earlier reverse children succeed, reported indices [2,0]; retry only invokes the pending middle child; Redo then fresh full Undo resets completion state correctly |
| FinalStateCases | Box→Capsule with transient Box z=0 and Capsule→Box with transient fractional axis succeed; compare final native Describe to expected shape/axis/dimensions; invalid shape/CCD-trigger/scale/parent edits restore values/revision/history; internal GUID-less root validation diagnoses its real child without mutation, followed by explicit fixture repair |
| EventsAnd2D | Direct property write/Undo/Redo emits exactly one correctly directed event each; existing 2D write/Undo remains functional; adding conflicting 3D Collider rolls back without a partial component/revision/history |
| SceneIdentityUndo | A replacement Scene with the same Scene GUID and entity GUID cannot receive another instance's Undo; restoring the original live instance permits Undo; history does not keep an otherwise-expired Scene alive or mutate its same-GUID successor |

The injected command uses the existing TransactionOperationBuilder extension and delegates all successful work to production SetPropertyCommand.
No solver/world/fake dispatch, no global fault switch and no additional shared production test API is introduced.
Physics component comparisons enumerate field values, not padding bytes or SDK ownership. These ECS structs contain configuration/transient scalar/vector values, not Jolt body handles.

Error assertions use the selected public error details: state_restored, rollback_failures [{operation_index, operation, code, message, details}],
undone_operation_indices (successful operations in this attempt, original 0-based indices) and original structured physics diagnostics.
Success/retry oracles read actual component state, per-child call counts, Scene revision and manager Undo/Redo counts; they do not inspect private command members.
Fixture cleanup clears only its own in-process test history after each independent case, including an intentionally unrecoverable historical-data case.

After the owner publishes the corrected bundle: S1 will apply only the explicit approved route, record SHA/provenance, run the new CPU target and affected VFX closure,
then the required real public/Inspector/save-reload workflow and Debug under coordinated wrapper resource ownership. This test-source checkpoint is not M1 acceptance.

SceneRoot has no PersistentId/GUID in the actual Scene constructor, and identity repair intentionally skips it. The root case therefore calls the real
ValidateEntity(root) hook with an internal value fixture and verifies the descendant diagnostic/no revision mutation; it does not fabricate a public root GUID/write API.
Public negative-scale and invalid-parent transaction rollback remain independently asserted on ordinary GUID-addressable entities.
