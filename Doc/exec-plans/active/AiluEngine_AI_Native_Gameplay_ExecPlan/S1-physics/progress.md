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

- IR004 direct automated Mesh placement and IR005 MCP structured errors are approved in principle by Integration; exact shared SHA/schema pending.
  The user prohibited computer-use. No UI control/drag occurred, and the earlier PlaceActor fixture route is superseded.
- Remaining M1 gate: actual public Mesh fit/apply/Undo/idempotence, real native Inspector/Gizmo evidence and cold process save/reload, then final Integration review.
- Own CPU tests and default Debug PASS on approved 574d29e; no CPU/default build remains outstanding for that configuration.
- No resource lock is held. Own Editor PID35824 exited normally with exit0, session_archived=true; private MCP clients also exited0 without force.
  Integration was notified of Desktop release. Source changes are limited to own test/docs since the exact approved shared bundle.

## Next Step

Await Integration's exact coordinated IR004/005 schema/SHA. Apply only that approved commit with provenance; coordinate the next CPU build window,
inspect actual affected paths, then run only the required minimal regression/incremental build-debug and offline PrepareMcp for the batched delta.
Reuse unaffected successful evidence under the validation policy above. Start the next required private Editor through the wrapper Desktop lock.
Use the already saved Main Scene for actual cold disk reload, then direct public Mesh placement/fit/apply and native window capture. No computer-use.

Completed public run: `m1-live-20261204T1414184163`; all standard request/response traces retained. Scene GUID
`cc69e703-7525-431c-9161-ca340d875a5e`; public receipt34 saved Main.almap normally, not by writing asset bytes.
`public-authoring-oracle.json` verifies preview no mutation, four native bodies, invalid mass rejection, final-state transaction,
Undo/Redo/Undo, all serialized authored field values and normal own lifecycle. Final runtime revision6, Dynamic mass2, no simulation steps.
Saved scene SHA256: `a85eae5f5ed0eaed64c064c265c332f6e09c596d294b2f558b1cf0c8a8822c32`.
SceneMgr::OpenScene caches scenes; same-path reopen is not a cold reload PASS. No camera/theme changes were made in this run.

Do not enter M2 until every required M1 item passes and the final review gate is released.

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
