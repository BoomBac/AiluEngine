# M1 shared repair and validation

> **历史实施日志。当前停止状态、最新交付与未解决项以 [HANDOFF-20261205.md](HANDOFF-20261205.md) 和 progress.md 为准。下文各 Current/Next/NOT_RUN 属于其记录时点，不能据此重复执行或恢复旧候选。**

## Purpose / Scope / Non-goals
Unblock S1/S2 M1 with shared commits; review S3 exact temporary glue and required tests. Do not accept domain WIP or start S4.

## Architecture Constraints
Integration owns shared code. Domain owners alone edit their worktrees. Use PeripheralWorkspace integration-shared, build-debug, private F: artifacts and wrapper locks.
No public writer relaxation, copied SDK ownership, blanket AssetEditor publication refresh, SDK changes or shared presets commits.

## Baseline / Relevant Files (historical handoff snapshot)
Integration 8abe11a52d81c1e33583d52bc7247137d0dda6e9, clean. S1 2c913265; S2 069a8c98; S3 8d2c21e7 with 21 dirty/untracked entries.
Integration-shared 187c0ffd; only managed presets dirty. All suite/task manifests ready and preserve baseline ef805796.
Shared entry points: AutomationCommand/SceneCommands/Transaction/WriteService, AssetEditor, AssetHandlers, BuildAssetGraph, Test/CMakeLists.

## Target Outcome / Milestones / Current Milestone
Current: shared prerequisites released; S1 M1 owner public acceptance and S2 domain review repairs remain. S3 M1 PASS approved_glue, own M2 authorized; S4 NOT_STARTED.
Releases: S1 transaction574d29e1, S1 placement/MCP704075d6, S2 animation4ac5f634. Owners alone apply and record provenance. Latest user policy: batch edits, minimize intermediate builds and only run necessary correctness checks.

## Progress
- S1 latest reviewed base91ca507c; shared704075d6 released for one necessary owner Editor increment/MCP preparation and combined public acceptance.
- S2 a7e8da68 passed existing127/224/33/Graph/baselines/defaultDebug/actualEditor183 exit0; three newly found preservation/order defects are being fixed together.
- S3 followup270b7c5a passed required120/42/69 and final25source/6binary/6patch review; M1 closed, M2 authorized.
- Main Integration owns all shared edits; private stage16a67a72 retains managed presets and approved UI graph test dirty hunks. No S4 merge/push.

## Decision Log
- Failed rollback preserves actual revision and original cause plus rollback_failures, state_restored and undone_operation_indices.
- Undo retries only pending children. A failed execute with residual state retains a recovery-only history entry; successful recovery cannot redo the failed transaction.
- CRigidBody/CCollider contain numerical values, no SDK ownership. Capture exact prior value and enabled state; do not run strict new-authoring validation during removal restoration.
- A historical scalar value rejected by its strict writer remains a reported partial rollback; do not loosen writers or falsely claim restoration.
- Domain WIP may be imported only into private integration-shared validation context. Shared commit deltas must exclude domain code; this is not S4 integration.

## Surprises & Discoveries
Earlier UI missing-controls claim was a preview-tool interpretation error, disproved by raw PNGs; it is withdrawn. Actual native Undo sync and listener/parent validation defects were separately fixed. Animation exit AV was proved by native stack and fixed in production ClipLibrary cleanup before allocator shutdown.

## Validation
Latest shared evidence: integration-shared/m1-shared-20261204-03 (animation127/146/29, Editor183+exit0, defaultDebug) and m1-placement-20261204-01 (Mesh57+exit0, affected4CPU PASS, explicit targets/PrepareMcp PASS, MCP conversion13 PASS). Real Editor-to-MCP failure projection remains S1 acceptance. Earlier failure reports are preserved below; source/compile/runtime/capture/visual layers are distinct.

## Blockers / Next Step
Follow S1 owner public acceptance on704075d6; review S2 batched domain fixes and remaining necessary Script tests; respond to new S3 M2 shared requests only when supplied. Do not repeat passed unaffected tests/builds/captures. CPU/native slots coordinate via wrapper and owner messages.

## Known Follow-ups / Outcomes
S3 M1 required HUD lifetime/negative/native/cold checks are complete. S1/S2 M1 remain unaccepted. No S4 integration or Cook/Player result. Detailed prior attempts below are historical, not instructions to reapply old candidate chains.

## Resume Protocol
Read README/progress/current reviews/this file, then actual status and current owner requests. Preserve all existing dirty state and failed evidence.

## Historical implementation checkpoints (superseded by released bundles above)

- Generic recovery: `4811d23d02de5af76836cea4fbf55e8c0e738024`; existing AutomationError overload correction: `d7ca554d77c381df1eeb19a4d6060ec914b47f9c`.
- Animation scoped publication + preview collection: `8de9cb00c839d6c2d5c1934ab8352312cc7eb7df`.
- Private validation tree has explicit staging merges of S1 `2c913265`, S2 `069a8c98`, updated S1 test checkpoint `b905dc56` and S2 tests `4efd3ec4`.
- Shared-only staging deltas: S1 registration/final-validation/CMake `d2737ca9b178844ea8aa89e68c3959022ab70d7e`; S2 dispatch/targets `f25c85a2573b30eb9885b38babea07bd4052f3a8`.
- None of these candidates is an M1 PASS or S4 merge. Do not apply an individual registration commit without common prerequisites.
- Integration-shared has validation-only S3 B + negative dirty hunks in BuildAssetGraph.cpp/BuildAssetGraphSmoke.cpp, recorded in m1-shared-20261204-01/context.json; keep them out of S1/S2 shared commit deltas.
- Current additional uncommitted staging source: Debug-only Animation lifecycle CLI/harness/CMake, awaiting owner 3-argument Run(app, fresh_output, expected_project) correction.
- Owner task manifests isolate native-animation vs integration-shared projects. The lifecycle fixture will strictly compare an explicit manifest.project; do not connect another task's project to satisfy a hardcoded test guard.
- Shared build driver prepared at integration-shared/m1-shared-20261204-01/build_shared.py; not launched yet. It Configure/Builds through PeripheralWorkspace and records complete logs/exit codes.

## Additional approvals and owner facts

`3bcdbd27dae13af4d3cb821b34fa63969afe35e3` approves S3 B-negative and IR003 exact temporary test glue and scoped S2 BlendSpaceAssetEditor.h test friend. See S3-IR-003 review.
S3 owner applied both with provenance, linked incremental targets, and reported native owner fixture failing at Scene Save; later lifecycle checks have not passed.
S3 actual preview loses nontext controls; a trial ObjectId cache change was reverted. Visual M1 gate remains FAIL, not waived.
S2 repeated-sprite header dependency dedup is a known independent follow-up; current new-save fixture deliberately uses three distinct Sprite GUIDs and two saves.

## Validation checkpoint · first shared build

All four task wrapper Check calls PASS; receipt: resume-20261204-01/workspace-checks.json. The earlier coordinator appended d5fef698 after the initial 8abe snapshot; that documentation commit was preserved as an ancestor of new work.
Private Configure PASS. First target batch FAIL at Physics3DAuthoringAutomationSmoke link: MultiComponentEditor.obj unresolved g_pCommandMgr (LNK2001/LNK1120). Engine and shared Automation sources compiled; no new CPU fixture ran. S1 was asked to supply its own minimal standalone-test host symbol, matching existing VFX/Animation/UI smokes. Full log retained in m1-shared-20261204-01/target-build.log.
S2 test updates 5a72f638 and fb939c72 remove hardcoded-owner output/project assumptions with explicit expected_project/expected_tests guards; must apply fb939c72 before running Integration CPU fixtures.
Shared Debug lifecycle entry is 03d4cd79e6cf5fc3e35c70cfe47638c8f1a2ecd1; requires owner test source and paired --animation-editor-lifecycle / --animation-editor-project.
Delivery verification uses task-artifact temporary indices, not owner worktrees. Physics candidate chain applies cleanly. Animation chain had an adjacent registration include conflict because private staging also contains Physics; resolved only in the temporary delivery index by replaying exact Animation include/Register on its own parent. Final delivery will be a shared-only bundle per owner with no cross-domain service source dependency. No owner application authorization issued yet.

## Behavioral validation and follow-up fixes

The ten explicit targets compiled/linked after two retained failures: first missing S1 fixture g_pCommandMgr (owner 1822f783 fixed), then Integration graph fixture assigned Guid to a serialized String header (7b31522f / staging3919f934 fixed). build-retry-03/target-build.log ends PASS. This is not default build-debug or M1 acceptance.
CPU run m1-shared-20261204-01/cpu-results.json: VfxAuthoringSmoke PASS, VfxRuntimeAutomationSmoke PASS, combined legacy-preview + approved UI B/negative BuildAssetGraphSmoke PASS, Test security PASS, animation baseline PASS, Physics scene PASS, Physics serialization PASS.
Physics authoring FAIL at 168 checks: first three new recovery groups passed, invalid-parent rollback changed a genuinely unparented entity to SceneRoot. Shared fixes bb77d563 +227fbb9d introduce Scene-owned exact hierarchy restoration, preflight anchors, original local transform/attach state and checked Undo. New owner sibling/missing-anchor fixture pending; these fixes are NOT_BUILT/NOT_RUN.
AnimationAuthoringSmoke FAIL at 68 checks: event kind serialized as {} because EAnimationEventKind lacked reflection. AnimationAutomationSmoke FAIL only at actual cold child reopen; parent, new-save preview header and dependency assertions passed. S2 is fixing its enum via normal AHT/codegen and replacing Load<Object> with actual registered type loading, keeping failure oracles.
Shared legacy compatibility de320d26 adds AnimationEventDocument custom Deserialize: only historical empty _kind object keeps Cosmetic; missing stays default; canonical names strict, nonempty/unknown rejected. Original kind is unrecoverable; no global serializer change or source rewrite. Pending normal AHT/build and owner full-Clip compatibility fixtures.
Private shared lifecycle context correction def827ec makes --animation-editor-lifecycle explicitly use hidden-compat/batch context, rather than relying on a --graphics flag only consumed by the unrelated batch path. NOT_REBUILT yet.
UI reported native Graphics owner fixture PASS38, negative graph PASS and repeated capture investigation; current visual issue remains an owner blocker. Integration did not mark UI M1 PASS.
Next: merge new owner test/domain fixes; synchronize the shared changes above into integration-shared; rebuild affected targets together, rerun affected failure oracles, then real private Editor lifecycle and default build-debug. No shared bundle released yet.

## Current second validation round

Integration-shared now includes S1 fixture 4acea6c2 and S2 enum/cold-load fix 381a6bef (normal owner AHT-generated AnimationEvent files), plus all current shared hierarchy, event compatibility and hidden-Editor hook fixes. m1-shared-20261204-02 holds exact context, isolated runners, delivery indices and active Configure/target-build logs. Configure PASS; target build still RUNNING. S1 and S2 delivery indices are based on their latest checkpoints and include only shared deltas, with only their own domain service in VFX source closures; no shared bundle has been released.

UI visual correction: initial tool-preview interpretation was unreliable. Raw PNG bar/button/icon RGBA regions from Light/Dark are byte-identical; owner confirmed 18 captures. The missing-controls/threading defect claim is withdrawn. See S3-IR-003 review; temporary experiments are being removed by owner. M1 is still unaccepted pending frozen final source/binary and complete actual workflows.

S1 shared bundle released for owner application/validation: `574d29e13df3e07282905cd2e4ef70b5a4517fb3` (parent 4acea6c2cc8c353ec46a3a961aecafc97f397eb5); Physics463 and relevant regressions PASS. It is not domain M1 acceptance. See S1 review and delivery receipt. Animation native121 PASS, but independent cold-child remains FAIL; S2 is diagnosing it. Real Animation Editor lifecycle currently running under integration-shared Desktop wrapper.

## Exit-crash diagnosis and current coordination

Second round: Physics463 PASS; Animation native121 PASS including local legacy reader/canonical and binary-kind oracles; all VFX/graph/security/baseline/Physics regressions PASS. AnimationAutomation parent still reported child failure.
The actual hidden Editor lifecycle report completed **183 checks / 0 failures**, but process exit was 0xC0000005 after Allocator shutdown. Entire lifecycle remains FAIL, not PASS. Evidence: m1-shared-20261204-02/editor-lifecycle-01; runtime restored, no session remaining.
Existing local CDB at D:/Windows Kits/10/Debuggers/x64/cdb.exe reproduced the CPU cold child using a fresh copied task-private persisted fixture. cold-debug-01 was debugger option failure only; cold-debug-02/cdb.log has the native PDB stack: AnimationClipLibrary::s_clips CRT destructor -> shared_ptr<AnimationClip> -> HeapVector<AnimationEvent> destruction after allocator shutdown. The .dump command had a path-escaping failure; no dump is claimed, the symbolized live stack is preserved. This disproves the earlier inference of bootstrap failure from buffered output. The test diagnostic checkpoint 1384d53f enables unitbuf and raw child status; not yet merged/built.
S2 was asked for the minimal existing ClipLibrary Clear() API and release/re-add oracle, with no fixture-only cleanup workaround. Integration will call it at ResourceMgr::ReleaseRuntimeResources after production BeginShutdown/Drain, before allocator destruction. Do not change Add/Get first-snapshot semantics in this fix.
S1 has applied bundle574d29e1 with provenance and owns the current full Debug CPU slot. UI has corrected a real saved-baseline native Undo sync issue in its domain and reports native/cold workflows PASS; its final full Debug is queued behind S1. No domain M1 has been accepted yet, no M2/S4 started.

## Current checkpoint · 2026-12-04 22:35 HKT

S1 applied574d, own Physics463/regressions/defaultDebug PASS, actual four-body public MCP/final-state/Undo/Redo/save PASS and Editor exit0. New shared IR004 automated Mesh placement replaces old native drag allowance; IR005 MCP details loss confirmed. S1 current b9ee6be2; only owner source/test drivers changed since release.
S2 production ClipLibrary clear hook af3f2f8f, owner Clear API2955 and diagnostic1384 are now built/tested. Round03 all6 CPU groups PASS, parent146/cold29 exit0; native127. Actual Editor lifecycle183 PASS with natural exit0, runtime restored/no session. Defaultbuild-debug PASS. Normal AHT AssetDocument header macros committed a35db3d1. Shared-only bundle **4ac5f63428100cb84f9fb38b353768b4f25aba76** approved; S2 newer binding/Prefab fixture650fa remains NOT_RUN and M1 unaccepted.
S3 submitted ab52b7b5 (13 domain files). Frozen source/binaries and existing native/CPU/cold results verified, but review found copied publication callback lifetime and invalid-parent/anonymous-node batch failures. See S3-M1.md: NEEDS_CHANGE, M1 reopened; M2 implementation waits. All earlier false missing-controls claims remain withdrawn.
Resources currently released after Integration default build and hidden Editor. No S4 acceptance or owner directory edits; no push/worktree cleanup.


## Public placement / bridge validation queue

Shared candidate20bb6021 adds strict `scene.place_mesh` via existing WriteService/EditorCommandManager and full MCP error-details projection. Includes real Application/Graphics MeshPlacementAutomationSmoke and real DLL/private-pipe bridge regression. Main source static diff/160-column checks PASS; runtime NOT_RUN. Private stage1258d0ad retains both existing Physics include and new ReadModel include, and both Animation and Mesh target blocks after adjacent-addition conflicts. No owner directory edited. Stage still has only managed presets + exact S3 graph temporary hunks outside committed source.

Evidence/runner: integration-shared/m1-placement-20261204-01/context.json + build_verify.py + run_mesh.py. Wait for sequential CPU queue: S2 own fullDebug/regressions released, S3 review-repair incremental targets running, then Integration shared targets/MCP. Actual Mesh smoke requires Gpu wrapper; there is no CPU Scene-loader bypass. All logs for this round are captured via an outer process file handle.

S2 applied released4ac5f634 as84ee2686 above650fa and corrected one test-only adapter bootstrap in a7e8da68; owner native127/parent224/cold33/graph and fullDebug/animation16/security31 PASS. Script regression target not located yet, explicitly NOT_RUN; owner hidden Editor validation pending.
S3 exact IR004 temporary harness approved8bd01854/hash81ec4395..., owner applied with provenance and rebuilt six-patch/ten-shared-file state via artifact temporary index. Source review of token/parent fixes PASS, actual new lifecycle/negative tests pending; M1 remains reopened.

Default shared build receipt round03 is valid exit0; native wrapper console output bypassed PowerShell redirection, leaving its build-debug.log empty. Receipt now explicitly records this limitation. No full local default-build log is claimed; no redundant rerun was done solely to create a log.


## Mesh/bridge test checkpoint and latest gates

Shared stage1258d0ad Configure, explicit6 targets and isolated PrepareMcp all PASS. Mesh actual Application/Graphics smoke **57 checks, natural exit0**; Physics/VFX authoring/VFX runtime/security regression all PASS. Gpu wrapper initially refused transient PIDs46920/52956 before runner launch; both naturally exited before read-only identity query, one bounded retry succeeded. No other process stopped. Evidence m1-placement-20261204-01.
MCP direct error-format checks passed but private-pipe fixture failed at reflection parameter-count mismatch (test JsonObject enumeration), so bridge complete-chain result remains FAIL pending test-only correction/retry. No rebuild needed for that script correction. No owner shared placement release yet.
S3 fixed both review findings; current source review PASS, owner reports120 validator/42 native/69 actual Widget lifecycle with natural exit0 and defaultDebug. Waiting new domain commit/freeze for final review; prior crash was fixture listener armed before constructor unrelated Texture publication, not production token failure, and remains archived.
S2 domain review has three new patch-preservation/order findings in S2-M1.md. Previously verified checks remain valid; domain M1 still NEEDS_CHANGE. User efficiency policy now explicitly forbids redundant intermediate rebuilds/unchanged tests; no automatic further full build queued by Integration.


## Current releases and gates · 2026-12-04

S1 IR004/005 shared-only704075d6033899f112c816cc3fab79499342f6e5 released on own91ca507c. Mesh57/exit0, explicit build/PrepareMcp, four affected CPU groups, MCP conversion13 PASS; real public bridge path remains owner session. Final test-script-only fix main e9f58e46 / stage16a67a72 did not rebuild production. Native stage binaries remain from1258d0ad source, matching the release except own service closure. MCP failed artificial test attempts01–03 preserved;04 scope excludes IPC. Owner granted current CPU/Desktop to combine only necessary new acceptance.
S3 M1 accepted at270b7c5a in approved_glue context after final25source/6binary/6patch hash review. Approval20716d18; owner may enter ownM2. No S4 integration. S2 M1 remainsNEEDS_CHANGE for three patch-preservation/order findings and Script checks; owner batches domain repairs before one affected compile.


## S3 M2 interface preflight (no shared implementation yet)

After approved M1, read only S3 current m2-observation-validation plus existing GameUI/Gameplay snapshot boundary. Agreed per-Widget completed layout/frame tokens, no synthetic min/max domain stamp; contract clarified. Domain Snapshot takes explicit trusted runtime Scene (null cannot silently fallback); shared runtime observation must bind actual run Scene weak lifetime/instance. Native GameUI value delegate is opt-in, run owns subscribe/unsubscribe and rejects wrong scene/lifetime, preserving existing 2D event fields. Capture metadata must match the actual captured frame/layout rather than a request-time synthetic summary. Await owner IR005 exact types/signatures before shared code; no M2 PASS claim or extra build.
