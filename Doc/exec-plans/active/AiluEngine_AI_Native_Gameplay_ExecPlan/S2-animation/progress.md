# Animation 路 Progress

## Current Milestone

**M2 · IMPLEMENTING (2026-12-05), not PASS.** User explicitly authorized M2; M3 remains NOT_STARTED/unloaded.
Resume checks: actual HEAD79a7774b521bc2aabc6af8e3d9f880dbec6f8f1d, only managed presets dirty, index empty;
M1 source03f6c2d6 is ancestor, manifests/preset hashes match and wrapper Check PASS. M1 remains accepted by451f71ca.
Native value snapshots/actual predicate observation/event provenance are being prepared in the S2 allowlist, no compile/test started.
S2-IR-010 proposes exact shared Snapshot/Assert/run-owned event integration; shared code remains untouched pending Integration approval.
Existing HANDOFF and all M1 evidence remain historical and unchanged. Current M2 implementation state is recorded below, not inferred from M1 receipts.

## Progress

| Gate | Scope | State |
| --- | --- | --- |
| M1 | Clip/Controller/BlendSpace authoring, patch, validation and Animator binding | PASS (approved_shared_commit); Integration451f71ca; old failures preserved |
| M2 | Runtime observation, events and assertions | IMPLEMENTING; IR010 PROPOSED; validation NOT_RUN |
| M3 | Preview/domain loop | NOT_STARTED |

Branch: `codex/ai-peripheral/ai-native-gameplay-20261204/native-animation`.
S0 release `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; suite baseline ef805796 and required fix005b8850 are ancestors, never reset targets.
Latest compiled Engine/Editor freeze: `03f6c2d6982e2c3d3b3d86bd7da7fcbe5e2f369a`. Prior Test/domain preservation evidence remains at b3403c5a or its listed source; Test was not rebuilt/replayed for IR009.

Implemented:

- Native temporary named authoring DTOs/builders reuse existing Clip/Controller/BlendSpace; no new asset format or evaluator/state machine.
- Public asset.create dispatch, animation.inspect/validate/patch and four-field Animator descriptor; typed GUID/URI bindings, permission and edit/publication revisions.
- Candidate-only validation/publication, dirty rejection, explicit asset.save. Clip edits copy the original and change only targets; only set_fps retimes.
- Actual Controller source/Any link priority and stable equal-time events/equal-X Blend samples survive rebuild/loading.
- Existing controller editor retains authored state names. Real editor publication/reload and observer lifetime tests are in place.
- Real entity binding, Scene persistence, Clone/Prefab, source closure and real FBX-derived Skeleton query/bind/event/cold tests are implemented and executed.
- [m1-authoring-api.md](m1-authoring-api.md) defines exact fields, units, priority/preservation semantics and limits.

## Decision Log

- Keep Engine independent of Automation/Editor. Authoring DTOs are temporary; external state/parameter references use names/stable identity, not u16 indices.
- Empty transition from means Any State; literal state name `any` remains legal. Preserve runtime linked-list priority, not arbitrary storage order.
- Sprite creation uses FPS as primary timing. Events stay seconds, ascending with stable equal-time input order; transition exit time follows existing normalized-time rules.
- Copy existing Clips for patching. replace_frame changes one GUID; set_events changes events; only explicit set_fps creates dense index/FPS timing.
- Patch is destructive-write with existing revisions; it does not claim Undo. Asset, runtime instance and preview owners remain separate.
- Same-GUID Controller/Blend edits are guaranteed at the next Play-session clone, not immediate live reload.
- At most128 diagnostics, with independent error/truncation state so overflow cannot hide failure.
- User selected Integration-provided shared commits and authorized direct coordination. No draft or temporary glue has been applied.
- BlendSpace header's Debug-only test friend was explicitly approved by Integration document commit3bcdbd27; no production counter/state/UI geometry added.
- Latest user validation preference: batch related source/fixtures, static-check first, one necessary affected-target build-debug batch; repeat only changed/failing/specific-risk checks.
  Preserve unaffected successful full-build/Editor/capture evidence. Never write NOT_RUN as PASS.

## Shared ownership / provenance

| Request | Delivery / application | State |
| --- | --- | --- |
| IR001/002/003/004/006/007 | shared4ac5f634 -> local84ee2686 (-x) | Approved, owner-validated |
| IR005 EventKind reflection | domain381a6bef, normal private AHT | Approved, compiled/tested |
| IR008 equal-X handler load | shared527c81a0 -> localc2e9ba9f (-x) | Approved, focused/cold validated |

4ac5f634 is a28-file shared-only bundle: public dispatch/registration/targets, scoped AssetEditor revision dedup/weak listener lifetime,
Clip preview classification, local legacy event reader, official ClipLibrary cleanup and Integration-owned Scene/transaction safety prerequisites.
527c81a0 changes only BlendSpaceAssetHandler Load sort -> stable_sort. No shared implementation was independently edited by S2.
Full source/approval/rollback notes: [integration-request.md](integration-request.md). Formal release approval is available as shared object3f952548, integration-reviews/S2-M1.md.
No temporary glue or extra patch hash is required because none was used.

## Surprises & Discoveries

- Parent caches masked generic Load<Object> cold loading; domain resolution now uses registered actual types. Independent child oracle was retained.
- Missing enum reflection had persisted event kind as {}; normal AHT fixed canonical kinds. Only legacy empty-object/missing kind defaults Cosmetic; historical Gameplay identity is unrecoverable.
- CDB proved ClipLibrary static owning references outlived allocator shutdown. Clear is called at ResourceMgr's official drained release point, never as a fixture-exit workaround.
- Lossy Sprite rebuilding, ignored ordered Controller links, reversing equal-time events and equal-X Blend insertion/load were real semantic defects, fixed with targeted regressions.
- CPU fixture needed the existing adapter-registry initialization from real Editor bootstrap. Two compile-only test spelling/macro failures were corrected without weakening oracles.
- Historical failures, exact source contexts and superseded status snapshots: [m1-validation-history.md](m1-validation-history.md). Read only when relevant.

## Validation

All local evidence is under `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-animation/m1/local-20261204-04/`.
Receipts record exact HEAD/command/executable and relevant Engine DLL hashes. Failed attempts and fresh retry directories are retained.

| Check | Source context | Actual result / receipt |
| --- | --- | --- |
| Wrapper Check/Configure | 84ee2686 | PASS |
| Required default build-debug | a7e8da68 | PASS, build-debug-receipt.json |
| Preservation affected Debug targets, including current Editor and Script targets | 03b326d4 | PASS, build-preservation-retry-01-receipt.json |
| Native authoring/real priority/stable events/legacy-kind/artifact checks | 03b326d4 | PASS170, authoring-preservation.log |
| Public authoring + real entity/Scene/Clone/Prefab/closure + metadata preservation | 03b326d4 | parent315 / independent child54, native exit0, automation-preservation.log |
| Real existing-parser 3D fixture | 03b326d4 | 78 joints/tracks, duration1.0333333015441895s; motion bytes/kinds/identity survive cold child; source input unchanged |
| Runtime animation baseline | 03b326d4 | PASS16/16, animation-after-priority.log |
| ScriptSmoke / ScriptRegression | 03b326d4 | PASS /13 of13, script-*-first.log |
| Latest Engine/Automation/Editor Debug increment | b3403c5a | PASS, build-blend-priority-retry-01-receipt.json |
| Focused45-sample normal/legacy Blend priority and real evaluation | b3403c5a | parent55 / independent child28, exit0, blend-priority-focused.log |
| Actual native editor lifecycle | a7e8da68, unchanged lifecycle paths | PASS183 and natural exit0, editor-own-01/receipt.json |
| Graph closure/preview classification + security | a7e8da68, unchanged paths | PASS /31 of31, graph.log + security-baseline.log |
| Public Recipe asset_refs / native add-component / Scene file | b3403c5a binary, docs HEAD b84cd7cf | Positive PASS in recipe-own-01/02; both natural exit0/runtime restored/no session |
| Public Recipe wrong-type rollback | Same final binary | FAIL recipe-own-02: edit revision4->5, asset revision8->18; structure epoch5->9, entity count remains2 |

Prior Engine/Test/Editor DLLs shared hash `132D8466B65807C386D3AF5554A1908BAAD9304070276B83ED40464A4716DDC9` (historical final-runtime-dll-hashes.json). New IR009 Engine/Editor hashes are recorded below; the prior Test binary remains unchanged.
The Editor183 run used own hidden-compat project/runtime with temporarily serial render/jobs, restored runtime files and no session residue.
It is semantic/lifecycle evidence, not visual, native-input, parallel-render, Cook or Player acceptance. Unaffected old passes were not replayed for new counts.
Normal generated EventKind outputs came from own prebuilt AHT SHA256 `6BB963C73B967175EA9AEAE25EFD168CAC19FCA040B71DEDCD8A401D0AFBC882`;
wrapper Configure + ailu_reflection_codegen PASS; logs in m1/event-kind-repair. No generated file was hand-edited.

## Blockers

User explicitly resumed on 2026-12-05. Integration approved f55190cf, applied -x as03f6c2d6; local Debug and Recipe97 PASS. Final M1 review PASS by Integration451f71ca.
Historical recipe-own-02 failed edit/asset revision preservation. New recipe-ir009-01 preserves both revisions and all collected content; M1 final review PASS by Integration451f71ca.
Historical recipe-own-01 expected state_restored, which its pre-IR009 Recipe binary did not forward. IR009 now forwards it; both old failure records remain unchanged.
S2-IR-009 records the subsequent read-only diagnosis and required owner repair/validation. No shared source was independently edited.

## Next Step

1. M1 final review is PASS; preserve [HANDOFF.md](HANDOFF.md), old failures and fresh PASS97 evidence. This IR009 follow-up is complete.
2. IR009 provenance/application/local validation are complete; provide frozen source/binary receipts to Integration without repeating unaffected tests.
   Historical recipe-own-02 compound state check short-circuited; its missing comparisons stay NOT_RUN. New IR009 comparisons all executed and passed.
3. Any required shared change belongs to Integration via exact IR/approved commit. Preserve prior passes and failed evidence; no retry merely to obtain PASS.
4. Only after the true M1 gate passes may m2-runtime-observation.md be read and M2 begin. M3 stays unloaded.

## Known Follow-ups

No live same-GUID Controller hot reload, root-motion descriptor completeness, per-field Prefab revert, visual preview, Cook/Player or S4 claim.
Repeated Sprite GUIDs can duplicate existing Clip header dependencies; separate from IR003 preview classification.
ClipLibrary retains the first snapshot per name until cleanup; replacement semantics are unchanged.
Recipe preview resolves declared Animator refs; actual writer/apply enforces their type. Old recipe-own-02 revision failure is preserved; IR009 now verifies rejection and complete public-state preservation.
Legacy empty event kinds cannot recover a prior Gameplay identity. 3D setup reuses the parser on a private input copy; it does not add M3 import/trim operations.

## Outcomes

Historical stop/failures remain in HANDOFF.md and old receipts. IR009 source/provenance/Debug/public Recipe PASS97 are complete. M1 final Integration review is PASS by451f71ca; M2/M3 untouched in this follow-up.
No merge/push, main/other-worktree edits, other task process termination, SDK update or online setup.
Only own source/tests/documents plus approved shared commits are in history; CMakePresets.json/CMakeUserPresets.json remain expected local environment changes.

## Resume Protocol

Read actual AGENTS and root README/PARALLEL_PROTOCOL/contract/root progress/agent-start, manifests, then S2 README/this file/current M1 only.
Check actual branch/HEAD/ancestry/status and exact shared approval/source context. Read history only for a relevant failure; current evidence is summarized above.
Do not reset to S0, read another agent worktree, apply superseded glue, add -A, commit presets/logs/caches or enter M2 before M1 PASS.


## IR009 owner validation 路 2026-12-05 路 PASS97 / M1 PASS

Source/compiled freeze `03f6c2d6982e2c3d3b3d86bd7da7fcbe5e2f369a`; shared origin f55190cf approved by4514480e.
- One necessary wrapper/build-debug Engine+Editor increment PASS/exit0: `build-ir009-01-receipt.json`.
- Own real native public-pipe `recipe-ir009-01/receipt.json`: PASS97 checks,30 calls, natural Editor exit0;
  runtime_restored=true, session_file_remaining=false. PID30380 is absent. CPU/Desktop/task locks are released.
- Wrong Clip GUID as Animator Controller still reaches the actual writer: command_failed; state_restored=true;
  rollback_failures=[] and asset_rollback_failures=[]; undone_operation_indices=[4,3,2,1,0]. No typed-preflight shortcut.
- `negative-snapshots.json` collects the complete before/after state before independent assertions. Two full post-failure samples0.25s apart:
  edit6->6->6; Asset8->8->8; structure7->11->11. TLAS skipped16->36 confirms continued Editor processing between samples;
  Integration83 native checks independently exercise the exact real deletion boundary and clean/dirty/saved revision semantics.
- All3 persistent entity identities/names/component lists and all3 Animator field sets remain identical, including old01/02 actors.
  Actual saved Scene bytes remain identical, SHA25646e6b2e350ee246521b3046c9d26637af927afcd6a056a21fe821659d1d0f1f3.
- Editor.exe SHA256bf13bca91d81b08367256d28998179313ae34620e9561fc42978884c46e7cccd;
  own Editor Engine_d.dll SHA256524fb5240ecfb31cb22e5f0ccf16c622545836c07e197b6b717ade1237c2ff65.
  Build receipt hashes were verified against actual files before launch; binary_source_head equals source freeze.
- Original runner SHA2565CACE76DA3863B1D90A084D9FAF13A14EDF558614F8C0955D20B7161239DBAC2 remains unchanged.
  recipe-own-01/02 receipts/calls/checks and original failure status remain untouched. Their unexecuted historical checks are not retroactively promoted.
- Unaffected native170/Automation315+54/Blend55+28/Script/Editor183/defaultDebug/Graph/security evidence is reused, not rerun or recounted.
  Public API does not expose saved/dirty fields; their precise evidence remains Integration native83, not invented public fields.
- Actual transport is own native public pipe, hidden-compat with temporary serial render/jobs, not a new C# MCP, visual/native-input/Cook/Player acceptance.

Integration final M1 review451f71ca accepts these exact receipts and prior evidence: M1 PASS. M2/M3 remain NOT_STARTED/unloaded in this follow-up.


## Final M1 gate / documentation freeze 路 2026-12-05

M1 PASS (approved_shared_commit) at compiled source03f6c2d6982e2c3d3b3d86bd7da7fcbe5e2f369a.
Formal gate: `451f71cac70dc333fea37680b7b681042bc71ed1:integration-reviews/S2-M1.md`, final section.
Independent receipt: `F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s2-m1-final-review-20261205-01/receipt.json`.
Integration checked exact-tree provenance, actual Engine/Editor binary hashes, full97/30calls/exit0/runtime/session and two complete snapshots;
prior passing domain/runtime/Script/lifecycle/closure evidence is retained at its original source context. No additional product run is needed for documentation freeze.
Current source is clean; managed presets and own documentation are the only dirty files before the exact documentation-only commit.
HANDOFF.md remains the original historical stop checkpoint. Old FAIL/NOT_RUN evidence is preserved verbatim, never retroactively promoted.
This follow-up closes IR009 and M1. M2/M3 files have not been loaded and no implementation started in this turn; no merge/push or shared-independent edit.


## M2 Progress / Decisions / Validation

- Audit confirms AnimationSystem owns per-entity CPU evaluation and RootMotion; skinning output is separate. Snapshot reads only completed CPU values.
- Events currently store hash IDs, not names; no reverse inference or format migration. Preserve actual loop/transition filtering and Lua dispatch.
- Controller observations use actual predicate results; no new state machine. Sampling/trace collection is bounded and opt-in via run-owned observer.
- Need exact shared commit for Session lifecycle/unified queue/Gameplay RPC dispatch and new native target. See S2-IR-010; no shared file changed locally.
- All M2 static/build/native/MCP checks remain NOT_RUN except ongoing source review. Batch related implementation before necessary correctness validation.
- Next: finish native/API/fixtures, static review; resolve Integration IR010 signatures and approved delivery; then coordinated minimum build/tests.

M2 preparation checkpoint: native DTO/System/Controller observation + runtime service adapters and two real-system fixtures are source-prepared. Domain signatures acknowledged by Integration; shared bundle/CMake/Session approval pending. No M2 compiler/native/MCP result exists yet. API units/limits/provenance in m2-runtime-api.md; M3 remains unloaded. A preparation script default-codepage read failed on the API document; corrected with explicit UTF-8, without a product run.


## M2 IR010 review follow-up / source-only

Three confirmed pre-build findings are repaired together in domain source: current Sprite/Skeleton consumer validation,
explicit invalid-command diagnostic loss, and evaluated BlendSpace identity/revision staleness after same-GUID publication.
New native/adapter negatives preserve actual control behavior and require real rebind/complete evaluation to repair assertions.
Common run_instance and canonical string event_id contract are recorded in m2-runtime-api.md; MCP runner prepares repeated caller-ID rejection.
No shared source changed, no M2 build/test/Editor launched locally, and M3 remains unloaded. Approved shared SHA and coordinated CPU window remain pending.


## M2 first Integration compile / historical FAIL

Integration combination dfbd395c: Check/Configure PASS and Engine Debug linked; Editor stopped on four C2664 at
AutomationAnimationService.cpp669/1175/1200/1291 (AutomationObject cannot implicitly convert to explicit AutomationValue).
Minimal domain correction wraps all four map return values explicitly; public AutomationValue semantics and assertions unchanged.
Preserved evidence: integration-shared/m2-shared-20261205-01/build.stdout.log and build.json,137s/exit1.
Remaining targets and runtime tests were not reached. Integration owns necessary incremental build; no local duplicate compile/Editor.
