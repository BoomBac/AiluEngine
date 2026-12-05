# Shared transaction recovery · 2026-12-05

> Current handover: original Integration chat has resumed sole coordination by explicit user instruction. Candidate609e0717 is committed; private70/463/defaultDebug evidence exists in integration-shared/transaction-recovery-20261205-01/delivery.json. Independent review and owner-specific release are pending. Domain owners have separately resumed; prior STOPPED/NOT_BUILT statements below describe earlier checkpoints. No new redundant test is implied.

## Purpose / Scope
Repair failed synchronous transaction rollback across entity deletion, Scene/asset revisions and Recipe error propagation. Complete S1 Physics M1 final review. User explicitly requested batched changes followed by necessary validation; all three domain owners remain STOPPED.

## Non-goals
No domain implementation, owner wake-up, ordinary Undo deletion policy change, S4 integration, renderer change, dependency setup, push or main-checkout modification.

## Architecture Constraints
Integration owns shared Automation/Scene/CMake and architecture. Work only in the coordinator tree and existing integration-shared private validation composition. Preserve managed presets and the two pre-existing UI graph hunks. Engine remains independent of Editor. Owner thread, Scene weak identity/full Entity generation and deferred deletion safety remain binding. Structure/render invalidation is not a saved-content revision.

## Baseline
Coordinator fddad881 plus prior resume audit documents. Private validation ea56c386 plus preserved UI graph hunks. Original Animation recipe-own-01/02 failures remain in the established artifact tree; before/after edit4→5 and asset8→18 were observed. S1 owner HEAD0f120297, no exact current-DLL/native-test binary equality.

## Target Outcome
A failed create/component/property transaction restores all actually reversible content synchronously before reporting state_restored. It restores linked Scene asset revision only after full rollback, leaves unrelated pending work intact, and preserves partial recovery/history. Recipe returns transaction diagnostics separately from asset rollback failures. Physics review records a precise gate decision without overstating integrated or binary evidence.

## Relevant Files
Editor AutomationCommand/AutomationTransaction/AutomationSceneCommands/AutomationContentService; Engine Scene.h/.cpp; Test/TransactionRecoverySmoke.cpp and CMakeLists.txt; content-authoring.md and scene-ecs.md. S1 owner M1/HANDOFF/test matrix and integration-reviews/S1-M1.md are review inputs, not edit targets.

## Milestones / Current Milestone
One repair milestone: IMPLEMENTING. Acceptance requires focused real registry/transaction tests across deletion boundaries, clean/dirty asset state, unrelated pending deletion, partial recovery and ordinary Undo; affected build-debug and targeted existing Physics transaction regression; final independent diff review and documented S1 decision. No subsequent milestone starts here.

## Progress
- [x] Read-only diagnosis and environment check.
- [x] Independent Physics domain/evidence review: prior typed failure and axis findings closed; shared recovery dependency remains.
- [ ] Batch shared source/test changes and independent static review.
- [ ] Apply exact delta to existing private composition and run necessary validation.
- [ ] Record release provenance and final review decision.

## Decision Log
Failed Execute uses a distinct Rollback hook (default Undo). Newly created entities can be synchronously discarded only at that call boundary, with original Scene/full Entity identity, leaf/base-component/no-pending guards. Ordinary Undo and later recovery use the existing deferred deletion. A failed later child prevents deleting its creation target. Asset saved revision/next revision remain untouched; Scene structure and render invalidation stay monotonic/dirty. Recipe preserves command details and uses asset_rollback_failures for the other rollback owner.

## Surprises & Discoveries
Scene._dirty drives GPU-scene refresh; restoring it as a saved-content flag would be incorrect. The private composition contains Physics final transaction validation absent from the coordinator's shared-only source history; apply deltas, never replace whole files. Physics owner has later read-only resumption documents; current user instruction to keep owners stopped overrides those historical statements.

## Validation
Not yet built or run. Existing failed native Recipe evidence is the pre-fix oracle. New tests must not short-circuit content checks after revision assertions. Current Physics source-equivalent freeze evidence is reusable, not an exact binary claim.

## Known Follow-ups / Blockers
S2 owner full public Recipe oracle remains independently failed until repaired shared code is applied and its required evidence is completed. S1 gate depends on shared recovery; review completion alone is not PASS. S3 M2 and S4 remain outside this repair.

## Outcomes
Pending implementation/validation. Three owner trees are preserved and stopped.

## Resume Protocol
Read root progress, this file and resume-audit-20261205.md; inspect coordinator/private-validation actual diff before edits. Use only the existing PeripheralWorkspace integration-shared wrapper and task artifacts under F:. Never reset/apply an entire historic shared parent or overwrite owner work.


## Independent delivery review · original coordinator resumed

609e0717 is retained as an unapproved candidate checkpoint. Review confirmed two concrete gaps and batched the minimal repair:
1. CreateEntity ordinary Undo used only persistent GUID. A failed transaction recovery could delete a same-GUID replacement with a new full Entity generation.
   Undo now checks the captured weak Scene/Scene GUID/full Entity before retaining the ordinary deferred deletion path; replacement recovery fixture added.
2. Recipe asset rollback used SaveAllUnsavedAssets merely to persist its rolled-back index. If an unrelated dirty Scene remained in the pending-save queue,
   a Recipe that created an asset and then failed would save that Scene and report state_restored despite changing saved state and disk bytes.
   Use existing SaveAssetDB(kProject) only. The new real script-creation Recipe negative checks bytes/revision/saved/dirty and verifies an explicit later save still works.
These are not test-only accommodations. Existing failed evidence is preserved. transaction-recovery-20261205-02 holds this one necessary target increment and focused execution;
no repeat of prior463/fullDebug/native/capture solely for the review. Runtime results remain pending until the receipt completes.
S2 release will contain only the eight shared production paths: the new native recovery fixture/CMake require actual S1 Physics service and must not be imported into S2.
The same production delta is validated in the private combination; S2's required real public Recipe will close its own remaining gate after approved delivery.


## Reviewed release outcome

Final83 checks/native exit0 and required Editor/fixture Debug PASS under transaction-recovery-20261205-02. Freeze verified14 stage source blobs against original
composition plus exact review delta. Existing463/defaultDebug evidence retained. No new graphics process. The test-only const AsObject compile failure remains archived;
ScriptSystem setup/teardown was added before its first actual script Recipe run. Published owner commits are S1 89d24c21 and S2 f55190cf, with exact parents/scopes
in S1-M1/S2-IR-009 reviews. Owner application and required focused closure are pending; this is not M1/S4 PASS.
