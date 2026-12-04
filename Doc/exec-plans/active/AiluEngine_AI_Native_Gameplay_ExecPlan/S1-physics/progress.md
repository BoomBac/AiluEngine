# Physics · Progress

## Current Milestone

**M1 · BLOCKED — waiting for Integration Agent approval of S1-IR-001/002/003.** S0 PASS and baseline ancestry were confirmed on 2026-12-04.
Native fit/diagnostic code and unregistered domain adapter compile; the full M1 acceptance gate has not passed. M2/M3 have not started or been loaded.

## Progress

| Gate | Scope | State | Commit / Evidence |
| --- | --- | --- | --- |
| M1 | 组件创作与配置诊断 | BLOCKED (shared approval) | domain-only review checkpoint; evidence below; integration-request.md |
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
- Generic rollback/structured error preservation requires Integration owner review (IR-002). No self-approval, no M1 PASS based on a successful build.

## Surprises & Discoveries

- Original sandbox denied wrapper/Git access to F:; explicitly authorized worktree commands succeeded. PeripheralWorkspace Check PASS; only managed presets were initially dirty.
- Existing descriptor writers cannot see other components/Transform; transaction currently has no final physics validation. Per-scalar mass/shape rejection would break valid cross-field edits.
- Plain PowerShell redirection did not capture the wrapper's inherited native subprocess output. Added task-owned RunPhysicsAuthoringChecks.ps1 to capture wrapper stdout/stderr and receipts.
- First captured serialization rerun reused runtime cwd and failed creating its already-existing fixture. Runner now uses a fresh task-artifact child working directory per CPU case; all six checks passed.
- A new descendant-validation loop used View instead of EntityView, producing Editor C2440. Fixed to EntityView; final full Debug rebuilt successfully. Failed evidence is retained, not overwritten.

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
| Domain Automation fixture | NOT_RUN — source prepared; CMake/shared glue requires IR-002/003 approval |
| Real Editor/MCP, Inspector, save/reload, visual | NOT_RUN for new M1 surfaces — registration/shared gate pending; no new session launched |

Final Debug build evidence is recorded above; this is compile/link evidence, not public method acceptance. Failed logs: m1-tests-20261204T2006439138 (fixture collision) and
m1-builddebug-20261204T2013514952 (Editor C2440); both fixed as above. Earlier visible successful outputs are not substituted for missing log transport.

## Blockers

- Integration owner: approve/resolve S1-IR-001 registration + native architecture note; IR-002 final transaction validation/rollback diagnostics; IR-003 CPU target.
- The request patches are **not applied**. Neither the domain-specific Automation oracle nor public Editor workflow is accepted until the approved shared state is actually tested.
- No resource-lock wait at this checkpoint. No Editor/GPU/Player was launched for this M1 work. Future real checks must acquire wrapper Desktop/Gpu ownership.

## Next Step

Integration reviews [integration-request.md](integration-request.md) and its exact unapplied patch hashes. Keep M1 BLOCKED until the owner supplies a decision/shared SHA.
After approval: coordinate the explicit shared-commit or approved-glue route, record hash/context; build/run Physics3DAuthoringAutomationSmoke via wrapper, extend the rollback-failure oracle
for the approved owner solution; run actual private Editor/MCP authoring/Inspector/save/reload checks under wrapper resource ownership, then existing regressions + Debug.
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
