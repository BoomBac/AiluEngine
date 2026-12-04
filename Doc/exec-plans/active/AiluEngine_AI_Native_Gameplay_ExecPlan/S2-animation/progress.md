# Animation · Progress

## Current Milestone

**M1 · VALIDATING, not PASS** — 2026-12-05. Only the final public Recipe asset_refs / real add-component positive/negative check remains.
**WAITING_FOR_RESOURCE:** Integration assigned the current Desktop window to S1; S2 has no running Editor/build/test process.
M2/M3 are NOT_STARTED; their milestone files have not been loaded.

## Progress

| Gate | Scope | State |
| --- | --- | --- |
| M1 | Clip/Controller/BlendSpace authoring, patch, validation and Animator binding | Final public Recipe evidence pending |
| M2 | Runtime observation, events and assertions | NOT_STARTED |
| M3 | Preview/domain loop | NOT_STARTED |

Branch: `codex/ai-peripheral/ai-native-gameplay-20261204/native-animation`.
S0 release `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; suite baseline ef805796 and required fix005b8850 are ancestors, never reset targets.
Latest compiled domain/test freeze: `b3403c5ab8a3f936765962197e0ce91485737ae4`; later commits change S2 documents only.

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
| Public Recipe asset_refs / native add-component / wrong-type rollback / Scene file | Final linked binary | NOT_RUN, waiting Desktop |

Latest Engine/Test/Editor DLLs all hash `132D8466B65807C386D3AF5554A1908BAAD9304070276B83ED40464A4716DDC9` (final-runtime-dll-hashes.json).
The Editor183 run used own hidden-compat project/runtime with temporarily serial render/jobs, restored runtime files and no session residue.
It is semantic/lifecycle evidence, not visual, native-input, parallel-render, Cook or Player acceptance. Unaffected old passes were not replayed for new counts.
Normal generated EventKind outputs came from own prebuilt AHT SHA256 `6BB963C73B967175EA9AEAE25EFD168CAC19FCA040B71DEDCD8A401D0AFBC882`;
wrapper Configure + ailu_reflection_codegen PASS; logs in m1/event-kind-repair. No generated file was hand-edited.

## Blockers

Only coordinated Desktop availability and the still-unrun targeted public Recipe check. No pending shared source approval.
CPU is released. Never end another task's process or borrow its runtime/project/session.

## Next Step

1. After S1 releases Desktop, run the prepared artifact-only run_recipe_owned.py via own wrapper Invoke -resource Desktop using the final binary.
   It checks public readonly preview, path/GUID $asset_refs, true add-component/property transaction, Scene disk save and wrong-type rollback.
   Close only the session-verified owned root window through normal WM_CLOSE; record natural exit0/runtime restoration/session cleanup.
2. Review M1 criteria, source/index/untracked and receipts. Commit only own S2 documents/tests/source; keep presets local. M1 remains not PASS until this succeeds.
3. Only after actual M1 PASS load m2-runtime-observation.md and begin M2. Do not preload M3 or other-domain plans.

## Known Follow-ups

No live same-GUID Controller hot reload, root-motion descriptor completeness, per-field Prefab revert, visual preview, Cook/Player or S4 claim.
Repeated Sprite GUIDs can duplicate existing Clip header dependencies; separate from IR003 preview classification.
ClipLibrary retains the first snapshot per name until cleanup; replacement semantics are unchanged.
Recipe preview resolves declared Animator refs, while actual writer/apply enforces their asset type; the pending negative case must prove rejection/rollback.
Legacy empty event kinds cannot recover a prior Gameplay identity. 3D setup reuses the parser on a private input copy; it does not add M3 import/trim operations.

## Outcomes

M1 source is reviewable and almost fully validated, but final public Recipe evidence is still pending. M2/M3 untouched.
No merge/push, main/other-worktree edits, other task process termination, SDK update or online setup.
Only own source/tests/documents plus approved shared commits are in history; CMakePresets.json/CMakeUserPresets.json remain expected local environment changes.

## Resume Protocol

Read actual AGENTS and root README/PARALLEL_PROTOCOL/contract/root progress/agent-start, manifests, then S2 README/this file/current M1 only.
Check actual branch/HEAD/ancestry/status and exact shared approval/source context. Read history only for a relevant failure; current evidence is summarized above.
Do not reset to S0, read another agent worktree, apply superseded glue, add -A, commit presets/logs/caches or enter M2 before M1 PASS.
