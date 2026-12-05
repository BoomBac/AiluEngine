# Physics · Progress

## Current Milestone

**M1 · BLOCKED — waiting for the corrected coordinated shared bundle.** S1-IR-001 is conditional APPROVED (no standalone application);
S1-IR-002/003 are NEEDS_CHANGE per Integration review. S0 PASS and baseline ancestry were confirmed on 2026-12-04.
Native fit/diagnostic code and unregistered domain adapter compile; the full M1 acceptance gate has not passed. M2/M3 have not started or been loaded.

## Progress

| Gate | Scope | State | Commit / Evidence |
| --- | --- | --- | --- |
| M1 | 组件创作与配置诊断 | BLOCKED (corrected shared bundle) | domain-only review checkpoint; evidence below; integration-request.md |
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
- validation_context=domain_only_unregistered. approved_glue=none; shared_new_dependencies=none. Patches are unapplied review documents with SHA256 in integration-request.md.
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

## Validation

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

- Integration owner: deliver one corrected shared bundle SHA covering conditional IR-001, IR-002 restoration/details/history/Scene identity and IR-003 test/VFX source closure.
  001 must not be applied alone. The successor explicitly requested deferring new full compilation pending that bundle and resource coordination.
- The request patches are **not applied**. Neither the domain-specific Automation oracle nor public Editor workflow is accepted until the approved shared state is actually tested.
- No resource-lock wait at this checkpoint. No Editor/GPU/Player was launched for this M1 work. Future real checks must acquire wrapper Desktop/Gpu ownership.

## Next Step

Expanded fixture now also covers precise hierarchy restoration and missing restoration anchors; see [m1-review-test-matrix.md](m1-review-test-matrix.md).
Integration is implementing the correction; original proposal patches are not application approval. Keep M1 BLOCKED until the owner supplies the exact shared SHA and resource slot.
After approval: coordinate the explicit shared-commit or approved-glue route, record hash/context; build/run Physics3DAuthoringAutomationSmoke via wrapper, verify the expanded review oracles against the published owner solution; run actual private Editor/MCP authoring/Inspector/save/reload checks under wrapper resource ownership, then existing regressions + Debug.
Only all required M1 checks PASS permits the milestone commit/release and loading m2-observation.md. Do not implement M2/M3 while awaiting approval.

## Known Follow-ups

M1 remaining acceptance above is mandatory, not removed from scope. Mesh/Sprite authoring limitations, runtime body creation failures, nonuniform capsule enclosure limits and
legacy compatibility remain explicit. M3 controller/layer work and all other domains remain unstarted. See m1-audit.md for actual source semantics.

## Outcomes

A separate review-checkpoint commit records this blocked state; it is not a milestone release. Native local fit/structured validation and an unregistered Automation adapter; native tests/Debug evidence; three shared integration requests plus a pending CPU fixture.
Not full S1 or M1 delivery, no integrated PASS. No merge/push, no user main-tree/other-worktree edits, no SDK/presets/log/cache/approved-glue content in the source commit.

## Resume Protocol

Read own AGENTS → root README/PARALLEL_PROTOCOL/contract/progress → S1 README/this progress/m1-authoring/m1-audit/integration-request.
Verify actual git status/HEAD and the suite/task/release manifests; preserve the managed CMakePresets bridge/CMakeUserPresets files without staging.
Do not infer approval from elapsed time. Confirm the Integration decision and exact shared SHA/patch; otherwise remain at M1. Reuse captured receipts above, not empty initial redirected logs.
