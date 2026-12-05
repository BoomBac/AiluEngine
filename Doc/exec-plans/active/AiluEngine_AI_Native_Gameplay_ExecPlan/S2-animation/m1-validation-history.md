# M1 validation history · frozen before final Recipe check

Historical status snapshots are retained below. Use [progress.md](progress.md) for current state; earlier BLOCKED/NOT_RUN labels are superseded only by their later scoped evidence.

## Current Milestone

**M1 · VALIDATING (IR008 focused/cold PASS; final public Recipe evidence pending), not PASS** — 2026-12-05.
S0 PASS confirmed, source audit and a domain-only implementation candidate prepared. Do not enter M2/M3.

## Progress

| Gate | Scope | State | Commit / Evidence |
| --- | --- | --- | --- |
| M1 | Asset authoring, validation, patch and Animator binding | VALIDATING | Integrated native PASS127 + Automation PASS146/29 exit0; Editor shutdown pending; new binding fixture NOT_RUN |
| M2 | Runtime Snapshot, events and assertions | NOT_STARTED | M1 not PASS; milestone file not loaded |
| M3 | Preview and domain loop | NOT_STARTED | M1/M2 not PASS; milestone file not loaded |

Scope remains the full S2 plan. BLOCKED is an actual shared ownership dependency, not permission to shrink M1 acceptance.
Current branch: `codex/ai-peripheral/ai-native-gameplay-20261204/native-animation`.
Initial/release HEAD: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; implementation commit is a **WIP handoff**, not milestone acceptance.

Implemented in S2 allowlist:

- Temporary native named DTOs/builders: existing Sprite Clip, Controller and 1D/2D BlendSpace candidates; references, type/time/finite/name/index/link validation;
  structural reachability warnings; rename/remove remapping. Existing evaluation and persistent formats are unchanged.
- Domain Automation adapter: Create entry for shared dispatch, animation.inspect/validate/patch, Animator descriptor.
  Strict nested schema, GUID/URI resolution, typed conditions, main-thread ownership, edit/published revision checks and dirty rejection.
  Patch validates fresh candidates and uses existing PublishEditedAsset; caller explicitly persists with asset.save.
- Existing Controller Editor ReadFromAsset no longer overwrites authored state names with motion asset names.
- Native and Automation fixture sources prepared; their new shared target/routing is not applied or run before approval.
- Actual authoring schema and limits: [m1-authoring-api.md](m1-authoring-api.md).

## Decision Log

- D001: Keep Engine free of Automation/AI dependencies; authoring DTOs are ephemeral native edit inputs, not a second runtime/persistent language.
- D002: External Controller references are unique names; empty transition `from` denotes Any State without reserving a legal state name.
  Internal conversion uses existing AddParameter/AddState/AddTransition once; persistent u16 layout remains unchanged.
- D003: Sprite sequence uses one primary timing input, FPS. Duration includes the last frame interval; events remain seconds;
  transition exit time uses the existing normalized state-time/current-motion-duration rule. Preserve Any State/source order.
- D004: Reuse ResourceMgr CreateAndSaveAsset / PublishEditedAsset and existing asset.save. Patch is destructive-write, not an Undo operation;
  dirty editor assets reject, candidate failure does not mutate the live asset, caller containers are deep-copied before working-copy mutation.
- D005: Reuse existing Serializer/Prefab instantiate/Clone/Build Animator refs. Same-GUID Controller/BlendSpace edits become effective at the next Play-session clone;
  no immediate live-reload promise. Assets, instances and preview clones remain separate.
- D006: User selected **shared commit supplied by Integration Agent** for shared changes. This is a delivery-route decision, not approval of proposed diffs.
  Await an explicit approved SHA; no shared patch, cherry-pick or temporary glue applied.
- D007: Diagnostics retain at most 128 items with diagnostics_truncated; a separate error state prevents omitted errors from being interpreted as success.

- D008: User authorized direct messages to Integration. New coordinator chat 01a24117-c99d-7863-9dda-89df4b0fa64b supplied detailed IR002/003 review semantics through chat;
  S2 did not read other Agent worktrees. Shared SHA still pending; no new full build while only preparing domain fixtures.
- D009: New-save header fixture classifies real PreviewMesh identity separately from renderability/Cook; editor lifecycle tests separate actual cached-pointer/content oracles
  from AssetEditor probe notification counts. No compiler/test/visual PASS may be inferred from prepared test source.

- D010: Integration approved only the BlendSpaceAssetEditor.h test namespace + Debug-harness friend delta in document commit
  3bcdbd27dae13af4d3cb821b34fa63969afe35e3. Verified the commit identity in the common Git object store; no other worktree was read and no document cherry-pick was made.
  This approval is not the shared source SHA; source/harness integration and M1 acceptance remain pending.

- D011: Integration requested an explicit runner project for the real-editor fixture; Run now takes expected_project from the current task manifest.
  CurrentProject must match strictly, and canonical output is confined to that selected task's standard F: suite tests root, excluding its project source tree.
  Shared CLI uses paired --animation-editor-lifecycle / --animation-editor-project. This allows isolated integration-shared validation without using S2 resources.
  Only domain test/docs changed; no new build/run, no shared SHA applied, and M1 remains BLOCKED.

- D012: Both CPU smokes now accept optional --expected-tests <current-task manifest.tests>, retaining the native-animation default.
  Canonical standard suite task-root validation confines fresh runs outside the task project source tree; Automation --reload explicitly inherits the same root.
  Integration requested this test-only revision for its isolated combination checks. No production/shared files changed and no new compilation/run was started.

- D013: First real Integration CPU runs exposed two product defects, not fixture expectations to relax: unreflected EventKind writes {}, and adapter Load<Object>
  hits parent cache but cannot select an actual handler during a cold child load. Fix domain metadata/load dispatch; preserve strong oracles and add failure detail.
- D014: Integration approved normal private AHT codegen for EventKind, plus document-local legacy {} handling in its shared owner files.
  Historical {} kind is irrecoverable; retaining known Cosmetic fallback is compatibility, not recovered Gameplay. Wrong typed/nonempty/unknown values remain strict.

## Surprises & Discoveries

- Existing handlers already persist Clip/Sprite frames/events/root motion, Controller structure, Blend samples and real asset references.
  No new asset handler or format is needed for creation.
- Controller Editor replaced Idle/Run/Attack names with motion names during ReadFromAsset. Removed the six-line overwrite block in S2 scope;
  runtime open/save confirmation still pending.
- Existing Clip handler classifies preview mesh as runtime dependency; BuildAssetGraph retains both body build-input and header runtime edges.
  S2-IR-003 proposes the minimal correction for new and legacy documents.
- AssetEditor listens to reload only. PublishEditedAsset replaces its object and only emits registry publication, leaving cached domain editor pointers stale.
  S2-IR-002 is necessary before production patch registration. Existing animation editor changes already mark Asset dirty, so current dirty rejection is usable.
- Animator basic persistence and cloning already exist. Per-field Prefab override/revert and richer root-motion descriptor coverage remain unverified;
  do not infer them from instantiate/save/load.
- Initial ordinary sandbox wrapper Check failed because a nested git process could not access the specified F: worktree.
  The identical reviewed execution passed; no rollback/reinitialization was used.
- First new-glob build regenerated Editor.vcxproj but did not compile its newly added adapter in that invocation. A subsequent targeted Editor build
  explicitly compiled AutomationAnimationService.cpp, then default Debug rebuilt the final candidate.
- First Test launch failed 0xC0000135 before test code. Deployed only the four missing DLLs from this task's own Debug Editor bin into its Test bin,
  recording matching source/destination SHA256. Shared SDK remained read-only. Retry passed.

## Validation

Evidence root: `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-animation/m1/`.
Validation context: `domain_only_no_shared_glue`. No approved glue hash exists, because none was applied.

| Check | Result / actual evidence |
| --- | --- |
| Directory / branch / release HEAD | Confirmed exact requested F: worktree, branch and 8d2c21e release |
| baseline ancestry | ef805796 and required 005b8850 are ancestors (both git exit0) |
| suite / s0-release / task manifest | Ready; S0 PASS, task-specific build/bin/project/runtime/MCP/tests paths match |
| wrapper Check | PASS, exit0; original environment baseline retained |
| Source scope / whitespace / 160 columns | Checked; final review before WIP commit; only own source/tests/docs staged, managed presets excluded |
| Native Engine / Editor / existing Test compile | Existing wrapper Build -targets Editor,Test exit0; new adapter compile confirmed by targeted Editor exit0 in build-editor-source.log |
| Default Debug build | wrapper Build -> cmake --build --preset build-debug, exit0; build-debug-domain.log / build-debug-domain.err.log / build-debug-domain-receipt.json |
| Existing animation regression | Test --animation-tests, 16 passed / 0 failed, exit0; final candidate rerun baseline-final.log confirms 16/16 |
| Existing Automation security | Test --automation-security-tests, 11+4+3+7+6 = 31 passed / 0 failed, exit0; final candidate rerun baseline-final.log confirms 31/31 |
| Missing-DLL initial attempt | FAIL before test entry; baseline.err.log. Runtime-only correction receipt: test-runtime-deployment.json |
| AnimationAuthoringSmoke | First fb939c72 combined run FAIL (check68); repaired source/codegen prepared, repaired runtime NOT_RUN |
| AnimationAutomationSmoke / public asset.create workflow | First combined run FAIL at cold child first inspect; parent/new-save header checks passed; repaired child NOT_RUN |
| AnimationEditorLifecycleSmoke | Source prepared, NOT_RUN; requires approved shared source and existing harness hook; three Debug-only domain friends, BlendSpace approval 3bcdbd27 |
| Real Editor asset open/save/reopen / Animator / Prefab / dependency closure | NOT_RUN; shared patches pending, not satisfied by Debug compilation or baseline tests |
| Screenshot / numerical preview / visual acceptance | NOT_RUN; no Editor/GPU launched; preview depth belongs to M3 after prior gates PASS |

Initial build-domain-initial.log is empty because wrapper child processes inherited stdout outside PowerShell's stream redirection.
Do not use it as a log receipt; the recorded targeted Editor and default Debug logs capture real child stdout/stderr through ProcessStartInfo.
No baseline test run is proof of the new domain authoring oracle; new fixture execution remains pending.

## First real combined CPU failures / repair checkpoint

Evidence is read-only, explicitly coordinated by Integration:
`F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/m1-shared-20261204-01/`.
No other worktree source was read, and S2 did not write into Integration artifacts.

- AnimationAuthoringSmoke: **FAIL**, checks=68, original Sprite Clip document frame/event/duration compound oracle.
  Actual files show _kind:{} because EAnimationEventKind lacked normal enum reflection; prior deserialization retained Cosmetic instead of Gameplay.
- AnimationAutomationSmoke: **FAIL**, independent --reload child first public inspect of Idle. Parent publication/save/inspect was not accepted as new-process proof.
  Project AssetDatabase.json and saved asset exist with matching GUID; adapter used Load<Object>, whose uncached path has no Object handler.
- New-save PreviewMesh=kBuild and three distinct Sprite runtime dependency checks passed for both saves in the combination; this is not Cook/package acceptance.
- Integration separately reports VFX pair and combined Graph PASS; their receipts do not turn the S2 failed gate into PASS.
- Domain repair uses registered actual asset type for both Resolver and FindAsset cold loads; FindAsset rejects non-animation type before loading.
- EventKind now uses normal AENUM/generated specialization; only its two domain generated files were created by the normal tool.
- Generated formatting review: non-generated staged diff check passed. The untouched AHT output emits trailing whitespace at gen.h:4 and an extra EOF blank line in gen.cpp;
  generated-only diff check exit2 is recorded in event-kind-repair/generated-review.json. Do not hand-edit output or claim that generated whitespace check passed.
- Codegen: first Configure failed on missing generated source. Wrapper Invoke own prebuilt AHT + Configure + Build ailu_reflection_codegen succeeded exit0.
  Evidence in native-animation/m1/event-kind-repair/. No Engine/Editor/full build or repaired test run yet.
- New regression sources include canonical scalar + both-kind document/artifact values, missing kind, precise failed-field diagnostics and strict cold metadata-to-loaded assertions.
  Integration's approved shared local legacy decoder and its new positive/negative checks remain unbuilt/unreleased in S2 context.

These failures are retained. Earlier 16/16 and 31/31 baseline receipts were not new authoring oracles and are not proof of the repairs.

## Blockers

- Integration owner: **S2-IR-001** public kinds/schema/dispatch, production service registration and dedicated test targets.
- Integration owner: **S2-IR-002** synchronous open-editor pointer refresh at publication with matching teardown.
- Integration owner: **S2-IR-003** preview-only build dependency for new saves and legacy build graphs.
- Approval/provenance: user chose shared-commit route; no approved commit supplied yet. No temporary glue. Do not apply shared hunks yourself.
- These block M1 public-workflow/editor/closure acceptance. Existing unit regressions and compilation do not satisfy that gate.

- Integration owner: **S2-IR-004** existing Editor test-harness source/invocation hook. BlendSpace header test-access scope is separately approved by 3bcdbd27 (documentation only).

Requests and reviewable exact shared hunks: [integration-request.md](integration-request.md).

- Follow-up preparation complete: new-save Clip header regression and real-editor lifecycle fixture sources are prepared on top of WIP 069a8c98.
  Current shared SHA is still absent; these new tests are NOT_RUN and no new full compilation was started.
  Repeated Sprite GUIDs in one Clip can duplicate existing header dependencies; Integration records that independent behavior as a follow-up, outside this patch scope.
  Integration review supersedes the original IR003 Clip-branch placement; classification must happen in AddHeaderReferences after body refs exist.

## Integrated CPU second run · 2026-12-04

- Domain source checkpoint: `381a6befcc9e35a0de66912a2c5792fbc209d6f8`; Integration reports AnimationAuthoringSmoke **PASS121** after its shared IR006 decoder.
  Canonical kinds, historical empty object/missing kind, malformed-kind rejection and binary kind values all passed.
- Integration reports AnimationAutomationSmoke still **FAIL** in the independent reload process. Parent six-asset inspect and repeated preview saves passed.
  Explicitly authorized read-only evidence: `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/m1-shared-20261204-02/`.
  This is Integration's combination context, not this task's final acceptance; no shared source SHA has been applied here.
- The available child output contains only reload mode and LogMgr startup, with an empty reload-process/FileAppender_log.txt; no actual child status is recorded.
  The exact failure point is unresolved. Test-only diagnostics now flush each output and print bootstrap phases plus the raw child exit/hex/errno.
  Every unloaded-metadata, public cold-load, full structure and new-process oracle is retained. No fallback to parent caches or reference prewarming.
- Diagnostics source is uncompiled/unexecuted in this worktree; no new full build. Shared Editor lifecycle validation remains Integration-owned and pending.

## Integrated Editor lifecycle run · 2026-12-04

- Authorized evidence `integration-shared/m1-shared-20261204-02/editor-lifecycle-01/animation-editor-02/report.json` was independently read:
  `result=PASS`, `phase=complete`, 183 checks, zero failed assertions. This records fixture-body checks only.
- Integration reports the real Editor process subsequently exited with `0xC0000005` after Allocator::PrintLeaks. Overall lifecycle validation remains **FAIL**;
  it is not M1 acceptance, normal shutdown, visual acceptance, or UAF proof. Integration is capturing a native stack with its installed CDB.
- Domain audit: previous/retained Clip Refs and actual editors/probes are stack-local; the earlier publication listener has an RAII unsubscribe guard.
  UI refresh can transfer old nodes and raw-this closures to UIManager's deferred-destroy queue, cleared by its normal update/destruction.
  No fixture-owned UI/render advancement was added to mask the failure.
- Separate candidate owner chain: AnimationClipLibrary keeps static strong Clip Refs from all handler-load paths; ResourceMgr runtime release does not clear it.
  Clip HeapVectors deallocate through the engine allocator. This is an observed lifetime risk, not a confirmed crash cause; await the native stack.
  No shared lifecycle or library semantics have been changed. The CPU-child failure is recorded separately until evidence establishes its cause.

## Confirmed cold-child shutdown defect · 2026-12-04

- Integration CDB with local PDBs confirms child exit AV in AnimationClipLibrary::s_clips dynamic atexit destructor -> shared Clip destruction -> HeapVector release
  after allocator shutdown. Authorized log: `integration-shared/m1-shared-20261204-02/cold-debug-02/cdb.log`; dump creation failed, native stack exists.
  This supersedes the previously unknown bootstrap/exit location; the original cold new-process oracle is retained.
- Approved S2-IR-007 adds only the domain library Clear API and a native last-owner/HeapVector release, idempotence and same-name re-add test.
  Integration alone adds the call at ResourceMgr's official drained resource-release point. No fixture-exit Clear workaround or Get/Add semantic change.
- This source/test revision is not compiled or executed yet. Integration will rebuild in its available window and re-run cold child + real Editor exit separately.
  Editor's 183 successful assertions still do not prove normal exit; its separate AV remains FAIL until revalidated.
- M1 still has the full entity binding, Scene persistence/Clone/Prefab/closure and final Debug gates; current local TestAnimator covers only descriptor values.
  Those acceptance checks are not waived by native PASS121 or fixture-body Editor PASS. M2/M3 remain untouched.

## Integrated CPU third run and binding fixture · 2026-12-04

- Integration applied the official Clear call at ResourceMgr::ReleaseRuntimeResources in shared candidate `af3f2f8f` (not independently applied here).
  Domain source context is `2955a86ad520849809056095a0d5bcc1695c54e8`, plus Integration-owned shared IR001/002/003/004/006/007 changes.
- Independently read authorized `integration-shared/m1-shared-20261204-03/animation-authoring.log`: **PASS127**, native exit0.
  `animation-automation.log`: **parent PASS146 / real reload child PASS29**, raw CHILD exit0 and native exit0.
  This confirms the cold-child process termination repair in that combination context; no fixture-exit Clear was added.
- Integration is waiting for the Desktop lock to re-run Editor's 183 checks and natural exit. Overall Editor shutdown is still not PASS;
  complete shared-only bundle is unreleased, no shared source is applied here, and own final Debug/public workflow gates remain pending.
- A separate new parent binding fixture is now prepared in AnimationAutomationSmoke, **NOT_RUN**, not included in PASS127/146/29:
  real CPU Scene/entity/Animator setup, public scene.set_property four fields, wrong-type/stale-revision atomic rejection, public asset.save;
  actual Scene handler disk reopen, Clone persistent identity and started-bit reset; actual Prefab handler save/reopen/instantiate.
- Its production source-collector BFS starts only at the saved Scene/Prefab. A dedicated publicly authored Controller refers to a direct Clip and both real 1D/2D BlendSpaces;
  assertions follow Controller -> Blend -> sampled Clip -> Sprite -> Texture, including typed Animator edges. It is not a package or Player check.
- The dedicated Controller is appended after the original six assets in the independent child expected list; their order and unloaded-metadata/public-cold-load/full-body oracles remain.
  Scene/Prefab handler reopens are independent same-process disk loads, not new-process Scene/Prefab or public scene.add_component/Recipe asset_refs/visual validation.
- RAII clears commands, closes the temporary Scene, and explicitly shuts down local Scenes before releasing their owners. No Update/Play/render or fabricated live handle.
  Source review/whitespace/160-column checks pass; all new binding assertions still require compilation and execution after shared delivery.

## Approved shared delivery applied · 2026-12-04

- Integration explicitly released shared-only commit `4ac5f63428100cb84f9fb38b353768b4f25aba76`, parent `2955a86a`, 28 shared files.
  Reviewed its file scope; applied with `git cherry-pick -x` onto domain fixture checkpoint `650fa7c4` without conflicts.
  Local applied SHA: `84ee2686613c3156558ab2578cae0f0babedc76d`. No shared source was independently edited by S2; no draft or temporary glue was applied.
- The approved bundle supplies public dispatch/registration/test targets, scoped AssetEditor publication/reload lifecycle, preview dependency correction,
  document-local historical event-kind decoding, official Clip library teardown, and Integration-owned Scene/transaction lifetime/rollback safety prerequisites.
  Generated AssetDocument output is supplied by Integration; S2 did not hand-edit it.
- Independently read third-round Editor receipt: 183 checks, fixture PASS, natural exit0, runtime restored and no session file left.
  Integration also reports its default full build-debug PASS. These are Integration's context, not this worktree's new binding test results.
- Own wrapper Check/Configure completed. Explicit build-debug targets AnimationAuthoringSmoke, AnimationAutomationSmoke, BuildAssetGraphSmoke are running.
  Own evidence root: `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-animation/m1/local-20261204-04/`.
  The audited artifact runner captures OS stdout/stderr and per-invocation HEAD/executable hash/exit receipts; no SDK or dependency setup/update.
- New domain binding assertions, own full Debug and own Editor workflow still pending. M1 remains not PASS, M2/M3 untouched.

## Own minimum build and first fixture run · 2026-12-04

- Own wrapper Check/Configure and build-debug explicit AnimationAuthoringSmoke/AnimationAutomationSmoke/BuildAssetGraphSmoke targets **PASS** at `84ee2686`.
  Own native AnimationAuthoringSmoke **PASS127**. Logs and executable-hash receipts are in local-20261204-04.
- First own expanded Automation run **FAIL** at the first real scene.set_property with invalid_type, before the new persistence/closure or cold-child assertions.
  Source diagnosis: CPU fixture omitted AutomationAdapterRegistry::Initialize; Editor's real bootstrap initializes it separately from service registration.
  Resolve returned the uninitialized null component adapter despite a valid Animator descriptor. Preserve automation.log and its failed data directory.
- Test bootstrap now invokes the existing adapter Initialize, with no production/global registration change or weaker assertion; failure text also includes the real message.
  Rebuild only AnimationAutomationSmoke, use a fresh run label, then resume graph/default Debug/Editor gates if minimum checks pass.

## Own verification and further review · 2026-12-04

- Own source context `a7e8da6870140cc5f2cb5d614a92f3366a4457f9`: native127, expanded Automation parent224 / independent child33 with raw exit0,
  BuildAssetGraph smoke and required default build-debug all PASS. The first CPU adapter bootstrap failure is retained and fixed in test setup only.
- Own animation16/16 and automation/security31/31 PASS. Own hidden Editor lifecycle183 checks and natural exit0 PASS; runtime files restored, no session residue.
  Editor receipt records temporarily serial render submission/jobs; no visual/capture/native-input or parallel-render acceptance is implied.
- ScriptSmoke/ScriptRegression are defined but excluded from the default target set. Their executables are absent, so neither test has run.
  CPU build window was released to UI then Integration shared work; two explicit Script targets are queued with the next necessary domain rebuild.
- Further Integration review found three real mandatory fixes despite those earlier passes: Sprite patch rebuilt lossy description and discarded opaque metadata/times;
  Controller Read exported global transition order instead of valid source/Any ordered links; Skeleton event assignment and same-time AddEvent disagreed with load order.
  M1 returns to BLOCKED until targeted preservation/priority/event-order regressions run. Earlier PASS evidence remains scoped to its exact source and assertions.

## Reduced verification policy · latest user direction 2026-12-04

- Batch related source and meaningful regression fixtures, perform source/160-column/diff checks, then one coordinated build-debug invocation for affected targets.
- First run the smallest regressions that expose the current defects. Do not repeat already-passed unaffected suites, full default builds, Editor starts or captures.
  Repeat only for actual changes, failures or a specific unresolved risk; keep receipts and mark every unrun check NOT_RUN.
- Current planned batch: Clip copy-preserving patch + nonuniform Sprite metadata regression; ordered Controller links + real evaluation oracle;
  stable equal-time events + public Skeleton/document/artifact/cold roundtrip; explicit ScriptSmoke/ScriptRegression.
  Existing Editor lifecycle/permissions/graph/default Debug receipts remain valid for their unchanged paths; no M2/M3 is started.
- Real 3D test setup uses the existing CPU FbxParser on a private copy of this tree's Walking.fbx, never the source path itself (SDK extraction may write beside input).
  It adds no public import/trim feature, synthesizes no keys, and uses only existing Skeleton/Clip handlers and official artifact serialization for comparison.

## Preservation batch source preparation · 2026-12-04

- Domain Sprite and Skeleton patch now CopyFrom the existing Clip; event changes use AddEvent, frame replacement touches only that GUID,
  and explicit FPS alone retimes. New fixture compares official full artifact bytes plus native start/end and independently reads saved nonuniform Sprite data.
  A separate FPS target prevents destroying the nonuniform source needed for the independent child oracle.
- ReadController validates unique ordered links and projects each source's real order into its existing global source slots, preserving canonical interleaving.
  Native test starts with reversed state/Any links, verifies real winners and normal document roundtrip, edits/rebuilds and verifies the same winners again.
- AddEvent now uses upper_bound for stable equal-time insertion. The native fixture performs two real artifact roundtrips with distinct IDs and both kinds;
  public Sprite and real Skeleton fixtures also use unsorted/equal-time event inputs and compare loaded order/kinds.
- New 3D fixture copies own-tree Walking.fbx into fresh tests input, uses existing animation/skeleton-only parser, persists real Skeleton/Clip handlers,
  publicly inspects/validates/binds/patches/saves, and lets the child compare real motion bytes without source access.
- All batch regressions are **NOT_RUN**. Static diff/160-column checks pass (the untouched Clip constructor's existing 187-column line is not reformatted).
  No intermediate compilation, shared edit, generated edit, new format or temporary glue. CPU window remains released while Integration's queue completes.

## Preservation batch first build attempt

- Domain freeze `a2f3e9e2bb46432d176859a00c30c9d17ab141c2` reached the new native priority fixture and failed its compile at
  `AnimationAuthoringSmoke.cpp:460`, misspelled enum `kLessOrEqual`; the actual existing member is `kLessEqual`.
  Domain Engine compiled; no new regressions were executed and later batch targets were not reached.
- Correct the test spelling only, retain build-preservation-batch log/receipt, review the remaining new fixture API names, and resume the same necessary target batch.
  This is a compile failure, not product correctness or M1 PASS. No unaffected suites/default build/Editor lifecycle rerun.

## Preservation batch result and remaining priority finding

- Freeze `03b326d46dbead80f879f8a01f9b4bc83e08edf5` resumed the single necessary target batch after the test-enum correction.
  AnimationAuthoringSmoke, AnimationAutomationSmoke, current Editor link, ScriptSmoke and ScriptRegression Debug targets all PASS.
- Fresh native **PASS170** and expanded public Automation **parent PASS315 / independent child PASS54 / raw exit0** cover the three reviewed fixes.
  The real copied Walking FBX produced **78 joints / 78 skeletal tracks / duration 1.0333333015441895 seconds**;
  query/bind, stable mixed-kind event patch, source-owner/motion preservation and handler/cold bytes all passed. Source FBX hash/timestamp remained unchanged.
- Affected runtime animation baseline **16/16**, ScriptSmoke PASS and first ScriptRegression **13/13** PASS. CPU was explicitly released.
  No unaffected full Debug/Graph/security/Editor183/capture repeats were performed.
- Self-review found another same-priority defect: BlendSpace lower_bound(X) reverses equal-X entries during rebuild; handler std::sort(X-only) cannot preserve ties.
  Runtime distance ties are stable and capped at four, making this observable. S2-IR-008 requests Integration's one-word handler stable_sort repair.
- Domain upper_bound insertion and a public 45-sample fixture are prepared, NOT_RUN: five exact radius13 points pin the fourth winner;
  changing a farther sample must preserve ordered peers/weights, and an ordinary-serializer interleaved-X legacy file must load stably without source rewrite.
  Both normal/legacy assets are appended after the original seven independent cold checks. No shared file was edited.
- Public Recipe asset_refs / real scene.add_component positive/negative evidence remains the final independent real-Editor check;
  prepare only this targeted pipe session, never rerun the old183/capture merely for a new count. M1/M2 gate remains closed.

## IR008 approved source and final focused validation preparation

- Integration approved shared `527c81a0aeb8bdd0711c508f941eed827e61951f`: only BlendSpace handler std::sort -> std::stable_sort.
  Source/diff review PASS, runtime NOT_RUN. Applied with -x onto domain c4bbb384 as local `c2e9ba9f5d09ce518535aab01df689d7c8105f66`.
  The exact single-file/single-keyword diff was reviewed; no shared source edit or temporary glue by S2.
- Source/static preparation is complete. Wait for S1's current coordinated CPU batch, then build only Engine/AnimationAutomationSmoke/current Editor runtime
  and run the new public Blend/cold oracle. Prior 170/315/54/Script/Editor183/Graph/security evidence is retained, not unnecessarily repeated.
- Artifact-only minimal Recipe runner is syntax-checked, NOT_RUN. It uses the actual existing length-prefixed native public pipe on this task's process/session/project,
  CLI host authority, game.recipe.preview/apply, true add-component/property transaction, independent Scene save inspection and wrong-type rollback.
  It posts normal WM_CLOSE only to the session-verified owned root window and records natural exit/runtime restore; no capture or old183 replay.

## Focused Blend build correction · 2026-12-05

- First IR008 build reached the new test and failed because the variable `near` collides with the existing Windows macro, causing parse cascades at line333.
  It is renamed near_points; no production behavior was changed to accommodate the test. Failed build log/receipt are retained.
- Added test-only --blend-priority-only selection with explicit child propagation. It prepares only real Sprite/Clip dependencies and the normal/legacy Blend cases;
  default full mode and original cold assertions remain intact. The final targeted run will skip unaffected 3D/binding/event cases per latest user policy.
- Resume the same necessary target batch after static checks; no extra full Debug/Script/native170/Editor183/capture runs.

## IR008 focused validation result · 2026-12-05

- Freeze `b3403c5ab8a3f936765962197e0ce91485737ae4`: necessary Engine/AnimationAutomationSmoke/Editor Debug increment passed after the test-only near macro correction.
- Fresh --blend-priority-only **parent PASS55 / independent child PASS28 / raw exit0**. Covers 45 ordered samples, exact radius13 four-nearest winner/weights,
  changing only a farther sample, normal handler reload, ordinary-serializer legacy interleaved-X load without source rewrite, complete ordered bodies and cold evaluation.
- Engine build output, Test runtime and Editor runtime DLL hashes all equal
  `132D8466B65807C386D3AF5554A1908BAAD9304070276B83ED40464A4716DDC9`; source/receipt and deployment hashes are preserved under local-20261204-04.
- IR008 is now approved and owner-validated with the shared one-word handler change. No shared source was independently edited, and no draft/temporary glue was applied.
- CPU has been explicitly released. **WAITING_FOR_RESOURCE** for the coordinated S1 Desktop session to finish; no S2 Editor launch has been attempted during its ownership.
  Only the final public Recipe positive/negative pipe check remains pending; no old183/capture/full build replay.

## Next Step

1. After S1 releases Desktop, invoke the prepared minimal Recipe runner under this task's wrapper lock using the final linked binary.
   Prove readonly preview, path/GUID asset_refs, true scene.add_component/property transaction, independent Scene save and wrong-type rollback, then natural exit0.
2. Review all M1 required evidence, exact source/binary hashes, shared approvals, source/index/untracked files and limitations; update the milestone and commit only S2 files.
3. M1 must actually PASS before reading m2-runtime-observation.md or starting M2. Current M2/M3 remain untouched.

## Known Follow-ups

See README for out-of-scope features. Current M1 candidate does not claim live Controller hot reload, per-field Animator Prefab revert,
root-motion descriptor completeness, inferred condition satisfiability, Editor visual acceptance, Cook/Player or S4 integration.
Preview/3D import/trim, runtime snapshots/events/assertions remain later S2 gates, not completed by this handoff.

## Follow-up source handoff

- AnimationAutomationSmoke adds TestPreviewDependencyHeader: two actual saves and independent header/document reads, PreviewMesh=kBuild and distinct Sprite runtime refs.
- AnimationEditorLifecycleSmoke.h/.cpp implements Run(EditorApp &, fresh_output, expected_project) for the existing Integration-owned joined Editor test harness.
  Three real editor cached-pointer/content and Controller working-copy assertions are distinct from independent base AssetEditor Probe notification counts.
- Guards cover same-asset idempotent Open (without losing dirty edits), clean dirty-after-publication refresh, exactly-once explicit reload, Save/reopen,
  repeated Close/Open, failed Open, destruction/post-close publication and earlier-callback destruction of an already-copied later observer.
- BlendSpace clean patch replaces a sample with a distinct AlternateClip GUID; the content check is not a same-reference no-op.
- Output is a structured per-operation/check report.json in a fresh manifest.tests directory; visual/input/capture/UAF-proof limits are explicit.
- Only Debug test-forward/friend declarations were added to the three domain headers; no runtime state, listener counters, generated or shared files were edited.
- All new checks are NOT_RUN; source preparation/static checks do not replace compilation, execution, Editor acceptance or M1 PASS.
- No new full build was started after Integration requested fixture-only preparation. Prior 16/16 + 31/31 and Debug receipts describe the earlier candidate context.

## Outcomes

S2 M1 implementation WIP is reviewable; baseline and Debug receipts are available. M1 **not PASS**, M2/M3 untouched.
Only S2 source/tests/docs and the normal AHT-generated AnimationEvent reflection outputs are committed.
No shared implementation, manually edited generated files, presets, logs, SDK or temporary glue are committed.
No merge/push, main/other worktree edits, Editor/Player process termination or dependency setup/update.

## Resume Protocol

Read AGENTS, root README/PARALLEL_PROTOCOL/contract/root progress and manifests, then S2 README/this progress/M1 only.
Check actual HEAD/branch/ancestry/status, current shared approval and exact evidence source context. S0 original baseline is an ancestor, not a reset target.
Review WIP diff and pending IRs; do not count user preference for shared commits as approval or independently infer an Integration SHA.
Keep tool-managed CMakePresets/CMakeUserPresets local. Do not load M2/M3 until M1 PASS.
