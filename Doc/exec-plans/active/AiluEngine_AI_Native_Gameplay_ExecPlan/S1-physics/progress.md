# Physics · Progress

## Current Milestone

**M1 · VALIDATING — approved shared bundle applied.** Integration approved S1-IR-001/002/003 together via
`574d29e13df3e07282905cd2e4ef70b5a4517fb3` (parent `4acea6c2cc8c353ec46a3a961aecafc97f397eb5`), reviewed in approval commit `1f70df42`.
S1 applied exactly this one commit with `git cherry-pick --ff`; Check PASS. No old draft or temporary glue was applied.
M1 is not PASS; owner CPU/default Debug and public four-actor/disk-save checks PASS. Direct Mesh placement, structured MCP errors, Inspector/Gizmo and cold reload remain pending. M2/M3 remain NOT_STARTED.

## Progress

| Gate | Scope | State | Commit / Evidence |
| --- | --- | --- | --- |
| M1 | 组件创作与配置诊断 | VALIDATING (approved shared commit) | domain-only review checkpoint; evidence below; integration-request.md |
| M2 | 运行观测、查询与固定步验收 | NOT_STARTED | M1 not PASS |
| M3 | Character Controller 与碰撞层闭环 | NOT_STARTED | M1/M2 not PASS |

Worktree: F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-physics.
Branch: codex/ai-peripheral/ai-native-gameplay-20261204/native-physics. Started at shared release 8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2.
Both ef80579663a948b9a581e9a509fd10f51fcb86af and 005b88504ad15d6edbeefbc6662e7ec2f20b614a are ancestors. No baseline rollback.

## Decision Log

- Reuse World/System/Scene and document-local validation. Added native read-only Describe/FitCollider and extracted existing World numerical validation, not a second solver/rules table.
- Fit remains local metres, without premultiplying scale. Capsule is conservative in local space; nonuniform scaled enclosure is explicitly not guaranteed by the existing engine semantics.
- Added only S1 allowlisted sources/tests/documents. Domain adapter uses existing descriptors, permission gateway and EditorCommandManager transactions.
- Shared registration, generic transaction final validation, CMake target registration and public architecture update are proposed only in IR patches. No shared source was edited.
- validation_context=approved_shared_commit. approved_glue=none; shared_dependency=574d29e13df3e07282905cd2e4ef70b5a4517fb3. Patches are unapplied review documents with SHA256 in integration-request.md.
- Integration successor 01a24117-c99d-7863-9dda-89df4b0fa64b owns shared fixes and exact bundle publication. The authoritative review is
  `F:/AiluEngine/Worktrees/ai-native-gameplay-integration/Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/integration-reviews/S1-M1.md`.
  001 code shape is approved only with corrected 002; 002/003 need changes. No executable shared SHA or glue authorization exists.
- Owner selected honest partial rollback for malformed old values, recovery-only history after failed Execute, per-attempt undone_operation_indices,
  skip-completed retry, full 3D removal value/enabled restoration, and Scene instance/GUID/weak-lifetime binding. Details are recorded in integration-request.md.
- Added review failure/oracle cases only in the S1 fixture; no new production test hook is needed. New full compilation is deferred at owner request.
  No self-approval, no M1 PASS based on prior successful builds.

## Surprises & Discoveries

- Original sandbox denied wrapper/Git access to F:; explicitly authorized worktree commands succeeded. PeripheralWorkspace Check PASS; only managed presets were initially dirty.
- Existing descriptor writers cannot see other components/Transform; transaction currently has no final physics validation. Per-scalar mass/shape rejection would break valid cross-field edits.
- Plain PowerShell redirection did not capture the wrapper's inherited native subprocess output. Added task-owned RunPhysicsAuthoringChecks.ps1 to capture wrapper stdout/stderr and receipts.
- First captured serialization rerun reused runtime cwd and failed creating its already-existing fixture. Runner now uses a fresh task-artifact child working directory per CPU case; all six checks passed.
- A new descendant-validation loop used View instead of EntityView, producing Editor C2440. Fixed to EntityView; final full Debug rebuilt successfully. Failed evidence is retained, not overwritten.
- Integration reported first shared target build reached LNK2001: MultiComponentEditor.obj needs the standalone `g_pCommandMgr` symbol.
  Added the same `Common/Undo.h` + null CommandManager host definition as existing VfxAuthoringSmoke. The fixture never creates/builds an Inspector editor;
  all tested mutations still use production EditorCommandManager. This is a source-only link fix, not a reported link/behavior PASS; no local compilation was started.
- Read the owner-designated real candidate log `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/m1-shared-20261204-01/physics-authoring.log`:
  three initial groups (nondefault/disabled removal, malformed-old-value partial recovery, injected rollback/partial Undo/retry) PASS, then fixture FAIL at 168 checks:
  invalid-parent Undo failed to restore hierarchy/revision. This is unreleased Integration-candidate evidence, not domain/integrated/M1 PASS.
- Shared source audit confirms ReparentEntityCommand::Undo ignored Scene::Reparent failure and mapped truly unparented state to SceneRoot. Integration owns the Scene/command correction;
  the successor reports a source-only RestoreHierarchy preflight/precise restoration implementation, not a validated bundle. S1 added hierarchy failure oracles only.
- Root-negative review case: SceneRoot has no PersistentId/GUID, and identity repair skips it. The fixture validates the real root/descendant native hook after an explicit internal setup,
  then restores its setup value; it does not invent public root authoring identity. Ordinary entity scale/parent transaction rollback is tested separately.

## Validation policy · user update 2026-12-04

- Batch related source/test changes before compiling. Start with static checks and the smallest regression that can expose the current defect.
  Builds remain own PeripheralWorkspace wrapper + build-debug only; resource locks and Integration ownership are unchanged.
- Reuse the recorded 574d29e 463-check fixture, nine CPU executions, default Debug and public authoring/save evidence where the new delta does not affect them.
  Do not automatically repeat BuildOwner/OwnerTests, full build-debug, Editor startup or captures. Add a check only for a changed path, failure or named unresolved risk.
- For pending IR004/005, first inspect the approved actual diff and update the affected-check list. Batch both shared changes and own test fixes before one necessary
  incremental build-debug invocation for the affected Editor/smoke targets; use offline PrepareMcp only when the MCP source/binary needs updating.
  Re-run native Physics transaction smoke only if shared placement/command changes affect its linked code or recovery semantics; VFX/other regressions need a concrete affected dependency.
- The next required owned Editor session combines cold reload of the saved four actors, direct public Mesh placement/fit/Undo/Redo/idempotence,
  structured error transport and the outstanding Inspector/Gizmo captures. Reuse that session; restart only for the still-unverified cold disk persistence requirement
  or a new binary/lifecycle failure. Never count a cached Scene.open as disk reload.
- Keep source/build/CPU/public/visual/cold-reload evidence distinct and state NOT_RUN/PENDING honestly. M1 still requires every mandatory item and final review;
  M2/M3 do not begin early. All outputs remain under manifest.tests, no computer-use, no other task process termination.

## Validation

Approved-shared-commit owner validation (574d29e13df3e07282905cd2e4ef70b5a4517fb3): BuildOwner 8 targets exit0, `m1-buildowner-20261204T2158118384/results.json`;
OwnerTests 9 executions exit0, including Physics authoring **463 checks PASS**, VFX authoring/runtime, native World/Scene/serialization, existing security and session;
`m1-ownertests-20261204T2203324336/results.json`. Own default complete build-debug exit0, `m1-builddebug-20261204T2204162051/results.json`.
These new receipts supersede the source-only/failed-candidate state for those CPU checks. Real public/Inspector/save-reload/render acceptance remains pending.
User correction: no computer-use, direct automated placement only. The prior native PlaceActor setup approval is superseded.
No computer-use/drag action occurred. IR-004 requests a minimal shared scene.place_mesh command reusing existing native placement/Selection; S1 does not edit shared source.
The first live launcher attempt failed before Editor start because dot-sourced Peripheral.Common's Git function shadowed git; fixed to git.exe. No Editor PID/session was created in that failed attempt.

Historical receipt chronology:

Evidence root: F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-native-gameplay-20261204\native-physics.
All checks use the own-worktree wrapper. Builds internally use only build-debug; no online setup, dependency mutation, other task process termination or shared MCP session.

| Check | Actual result / evidence |
| --- | --- |
| PeripheralWorkspace Check | PASS, exit0; suite/task/release manifests match worktree/branch/HEAD; managed presets remain excluded |
| Native source/diff | staged git diff --check / added-line 160-column / allowlist/generated exclusion / three canonical patch SHA256 checks PASS; shared patch git apply --check --unidiff-zero PASS (no apply) |
| Minimal target build | 5 targets PASS, exit0; `m1-buildminimal-20261204T2021387822/results.json`; initial empty ordinary redirected logs are not used as evidence |
| Physics3DSceneSmoke authoring | PASS, exit0, 1 group; independent local corner oracle + native applied geometry, no preview World/mutation, structured diagnostics |
| Physics3DWorldSmoke | PASS, exit0, 8 cases; SDK allocations/errors=0 |
| Physics3DSceneSmoke all | PASS, exit0, 9 groups including new authoring and existing 2D regression; worlds/allocations/errors=0 |
| Physics3DSerializationSmoke all | PASS, exit0, 7 groups; existing Scene/legacy/Prefab/Clone/invalid-document coverage |
| Test --automation-security-tests | PASS, exit0; all existing security/command groups have zero failed checks |
| AutomationSessionSmoke | PASS, exit0; fresh session fixture |
| Six captured CPU checks | `m1-tests-20261204T2023035043/results.json`, per-case nonempty stdout/stderr logs and unique fixture cwd |
| Full wrapper Build | PASS, exit0; `m1-builddebug-20261204T2023299543/results.json`, actual Editor compiled/linked with the final domain service |
| Integration candidate first fixture execution | 3 groups PASS, overall FAIL at 168 checks on invalid-parent hierarchy/revision restoration; designated log above, no released shared SHA |
| Domain Automation fixture | Expanded review cases NOT_BUILT / NOT_RUN; pending corrected shared bundle/CMake target. Static-only receipt: `m1-review-source-20261204T210316/source-validation.json` |
| Real Editor/MCP, Inspector, save/reload, visual | NOT_RUN for new M1 surfaces — registration/shared gate pending; no new session launched |

All prior build/run receipts above describe checkpoint `2c913265ddbee99e00b2aee71440259a262ac85a`.
The b905dc56 follow-up adds test source and review documents only. Integration's first target link attempt then failed on the missing standalone Inspector host symbol;
that symbol is now supplied in the test source. The expanded fixture still has no successful link/run receipt; behavior remains NOT_RUN pending owner rebuild/shared delivery.
Static checks only: clang-format parsing/160-column check and git diff --check; no new compile/test/Editor process is claimed.
Final Debug build evidence above is prior compile/link evidence, not public method acceptance. Failed logs: m1-tests-20261204T2006439138 (fixture collision) and
m1-builddebug-20261204T2013514952 (Editor C2440); both fixed as above. Earlier visible successful outputs are not substituted for missing log transport.

## Blockers

- IR004/005 are APPROVED-for-owner-validation and applied by exact shared-only SHA 704075d6033899f112c816cc3fab79499342f6e5.
  Provenance: m1-approved-placement-20261204T1507283016/provenance.json; no temporary glue or shared-delivery blocker.
- Additional M1 review issues: typed current-configuration CreateBody failure observation (capacity vs unsynchronized), and Fit axis u64-max overflow rejection.
  Audit/fix both in own domain after the current public session, then one batched minimum build/regression. Neither is deferred to M2.
  The user prohibited computer-use. No UI control/drag occurred, and the earlier PlaceActor fixture route is superseded.
- Remaining M1 gate: actual public Mesh fit/apply/Undo/idempotence, real native Inspector/Gizmo evidence and cold process save/reload, then final Integration review.
- Own CPU tests and default Debug PASS on approved 574d29e; no CPU/default build remains outstanding for that configuration.
- No resource lock is held. Own Editor PID35824 exited normally with exit0, session_archived=true; private MCP clients also exited0 without force.
  Integration was notified of Desktop release. Source changes are limited to own test/docs since the exact approved shared bundle.

## Next Step

Current source HEAD 2e2dbb2c contains approved IR006 source bc07fff01ca9df94d943bae6d57d1d45f5385b67 by cherry-pick -x;
provenance m1-approved-ir006-20261204T1526283169/provenance.json. No temporary glue. Source-only approval, no readback PASS yet.
Own typed creation-failure and axis fixes plus focused review-fixes fixture are prepared/static-checked; wait for S2 to release its actual CPU window,
then one own wrapper build-debug invocation for Physics3DAuthoringAutomationSmoke + Editor, followed only by the new review-fixes CPU mode.
MCP DLL is unchanged since the already passed IR005 preparation/public check, so no redundant PrepareMcp.

The required next cold private Editor session verifies saved Mesh/fit values and IR006 actual inspect GUID. Reuse existing editor.chrome to observe
real native Inspector control values; no computer-use or generic UI facade. Existing native Gizmo capture and all unchanged public workflow checks are retained.
Do not enter M2 until mandatory M1 findings and final Integration review are PASS.

Completed live run m1-live-20261204T1511438844: old four-actor cold read PASS; public place/actual deletion/stable-GUID Redo, three-shape local preview enclosure,
Box proposal-to-authored/applied scale once, true Editor-MCP structured failure, idempotence/stale rejection, fit Undo/Redo and disk save PASS.
See public-continuation-oracle.json. Live inspect Mesh GUID empty is a retained known FAIL (IR006), while actual saved Mesh GUID is correct.
Native native-inspector-gizmo-dark/session_1/window_0000.png shows correct green collision wire and real Mesh/Transform/Material Inspector;
physics numeric controls are below the visible material region and remain unaccepted pending native control observation.
Own MCP and Editor PID54604 exited normally with exit0; session archived and Desktop lock released; camera restored, theme unchanged.
Saved fitted Scene SHA256: 87b6414a73381784a7a11da3fa785bb90e5d5cfdf3d673bf3d2b6af0c8c8618f.
Scene.open cache hits are never counted as cold persistence proof.

## Known Follow-ups

M1 remaining acceptance above is mandatory, not removed from scope. Mesh/Sprite authoring limitations, runtime body creation failures, nonuniform capsule enclosure limits and
legacy compatibility remain explicit. M3 controller/layer work and all other domains remain unstarted. See m1-audit.md for actual source semantics.

## Outcomes

M1 review checkpoints implement native local fit/structured validation and registered Automation through the exact approved shared bundle.
Own 463-check domain fixture, affected regressions/default Debug and initial public authoring/save checks PASS. IR004/005 and the remaining real checks above prevent M1 release.
Not full S1 or M1 delivery, no integrated PASS. No merge/push, no user main-tree/other-worktree edits, no SDK/presets/log/cache/approved-glue content in the source commit.

## Resume Protocol

Read own AGENTS → root README/PARALLEL_PROTOCOL/contract/progress → S1 README/this progress/m1-authoring/m1-audit/integration-request.
Verify actual git status/HEAD and the suite/task/release manifests; preserve the managed CMakePresets bridge/CMakeUserPresets files without staging.
Do not infer approval from elapsed time. Confirm the Integration decision and exact shared SHA/patch; otherwise remain at M1. Reuse captured receipts above, not empty initial redirected logs.


Latest source-only preparation: `Test/PhysicsAuthoringPlacementChecks.py` implements the selected IR004 public workflow and independent vertex-corner oracle;
`PhysicsAuthoringMcpClient.py --placement-checks` runs it using the same own standard MCP transport and retains every native response.
Placement deletion/Redo readiness is observed with bounded retries, without flushing another entity or using computer-use.
New placement checks remain NOT_RUN pending exact shared SHA. Python/PowerShell parsing, 160-column and diff checks do not replace that behavior gate.


Latest approved shared dependency: 704075d6033899f112c816cc3fab79499342f6e5 (parent 91ca507c), exactly seven Integration-owned paths.
Application was git cherry-pick --ff; own Check PASS and no glue. Integration-context native Mesh57/affected CPU4/MCP conversion13 are retained separately.
Own affected Editor incremental build-debug and offline MCP preparation PASS; no repeated 463/nine CPU/default full Debug.
Two new review issues remain M1 PENDING: distinguish genuine current-config CreateBody failures using typed state, and reject u64-max axis before signed conversion.
Existing public acceptance remains valid. Complete this ready public session first, then fix both domain issues and compile/test once.


Current review source: System stores typed creation-pipeline failure with full Entity, identity-only Register pointer and canonical creation description.
ReadCreationFailure verifies live/current eligibility, pending deletion, current exact description and absent body; it never syncs or infers state from strings.
Sync prunes stale entries; success/owner rebinding/Stop/Clear clear them; Clone does not carry failures. Public availability=creation_failed with
body_creation_failed + physics_error classification distinguishes a real native failure from not_ready. No persisted fields, handles or threads were added.
Axis integer range is checked as a numeric value before signed conversion, preserving signed -1 while rejecting raw JSON u64-max.
Focused review-fixes fixture uses real default capacity + one (1025), native deletion/pool generation reuse and real Registry/JSON parsing; NOT_RUN until batch build.
The public vertex oracle was corrected to check enclosure independently, then proposal->authored/applied scale; imported conservative bounds need not be tight vertex bounds.
