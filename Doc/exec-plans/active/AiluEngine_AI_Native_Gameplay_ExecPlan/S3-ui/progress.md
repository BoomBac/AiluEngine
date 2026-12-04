# Game UI · Progress

## Current Milestone

M1 · REOPENED / REPAIR_VALIDATED (both review repairs passed focused checks; Integration re-review pending). M2/M3 implementation NOT_STARTED.
S0 release parent is `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; domain commit ab52b7b5 is frozen for review; this checkpoint repairs its two review findings.
Integration shared implementation/clean-head acceptance is separate; this does not claim S4 Cook/Player PASS.

## Progress

| Gate | State | Evidence |
| --- | --- | --- |
| M1 Widget authoring / Patch | REOPENED, repair validated | Review CPU120, actual owner42, real WidgetEditor lifecycle69/exit0, final default Debug exit0; Integration re-review pending |
| M2 Semantics / layout / input | NOT_STARTED | Requires M1 PASS |
| M3 Reuse / lists / animation | NOT_STARTED | Requires M1/M2 PASS |

## Decision Log

- Worktree `F:\AiluEngine\Parallel\ai-native-gameplay-20261204\worktrees\native-ui`, branch `codex/ai-peripheral/ai-native-gameplay-20261204/native-ui`.
  Baseline ef805796 and required shared fix 005b8850 verified ancestors of release HEAD; wrapper Check PASS. Initial dirty files were managed presets only.
- Reuse existing `asset.create kind=widget`, canonical `_design_size` / `_root`, native reflection/property metadata and parent slot factories.
  Actual supported types: Canvas, LinearBox, HorizontalBox, VerticalBox, Border, Text, Image, ProgressBar, Button. Panel is unreflected; use Border.
- Engine/Inc/UI/WidgetEditing.h helpers live in existing WidgetAsset.cpp; main-thread authoring, separate staging, no source mutation/publication/save.
  Strict new authoring validation does not change legacy load, asset format, reflection generation or runtime generation + element GUID semantics.
- AutomationUIService exposes ui.describe/inspect_asset/validate/patch. Patch requires destructive_write, Edit, expected_revision and a clean source;
  stages the entire batch before one existing EditorCommandManager/AssetRegistry publication. Persistence stays explicit asset.save, saved:false.
- WidgetEditor retains a source Ref, subscribes to existing AssetRegistry publication and refreshes separate working/preview copies while preserving
  saved baseline/selected GUID. Listener removed on close/destruction. No Dock/theme/layout/renderer change remains.
- No merge/push, other worktree writes, SDK changes or generated-file edits. CMakePresets/CMakeUserPresets remain local environment files.

## Ownership / Lifetime / Threading / Serialization / Data Flow

ResourceMgr/AssetRegistry owns registered authored snapshots. WidgetPatchCommand owns before/after snapshots and republishes fresh candidates through
existing revision checks. WidgetEditor retains the source snapshot and owns working/preview clones. GameUIService owns live instances independently.
Authoring and Editor refresh run on main; existing native renderer/resource lifecycle is reused. No new serialized fields or asset version.
Scene HUD and build graph are Integration-owned; only exact approved temporary glue is used locally, never staged into a domain feature commit.

## Integration / Glue Provenance

All local evidence uses `validation_context=approved_glue`. Approval documents are not production implementation commits.
Exact blobs and per-file pre-application diff receipts are under manifest.tests/approved-glue; see integration-request.md.

| Request | Approval | Exact LF SHA256 | State |
| --- | --- | --- | --- |
| IR001 registration / strict explicit create | 2234bfd2 | 87dce0580d08f72083c86c2d2a5997b4fcaf36f79acc4b5bd75ea9a2b3cc07d4 | APPLIED, shared files unstaged |
| IR002-A scene.set_hud | 6721ac8c (A originally187c0ffd) | 6e74f844f76d0f8900932c8d265987a0aeaf810228aa9e8353c2aa198c50ebfc | APPLIED, unstaged |
| IR002-B revised brush collector/test | 6721ac8c | 0b5302d55ce5950bf9386ac12d7686ed833cd3fb751ee7209f790b755a0743ab | APPLIED, unstaged |
| IR002-B-negative independent unknown Button foreground GUID | 3bcdbd27 | 3584d56006887bf29ba4a08b9fb4a0e991e6c8fbac8a5266b231486cba9bca28 | APPLIED, unstaged |
| IR003 NativeUIAuthoringSmoke EXCLUDE_FROM_ALL target | 3bcdbd27 | cd0c32ebf4b6f7c6e0b5daf3e1bc9dec8f4f85a087126b3237c7f4ca4bb31451 | APPLIED, unstaged |

Rejected original B (phantom Button foreground field) was never applied. No S1/S2 glue was applied.
Current Integration successor chat: 01a24117-c99d-7863-9dda-89df4b0fa64b; original approvals remain valid only for exact hashes.

## Validation

Artifact root / manifest.tests: `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-native-gameplay-20261204\native-ui`.

| Check | Actual result | Receipt / limits |
| --- | --- | --- |
| WidgetAssetValidationSmoke | PASS102 | final m1-native-20261204-08/report.json (previous -07 also102); schema, strict validation, source immutability, all patch operations, GUID preservation/recycle rejection |
| WidgetAuthoringSmoke | PASS76 final approved glue | m1-authoring-20261204-03/report.json |
| AssetPersistenceSmoke | PASS67 | m1-persistence-20261204-01/report.json |
| BuildAssetGraphSmoke + negative | PASS exit0 | m1-graph-negative-20261204-01; real persisted style/ProgressBar/Button backgrounds collected, unknown unregistered foreground GUID excluded, deterministic/read-only |
| GameUIRuntimeSmoke | PASS exit0 actual Application/GPU | m1-gameui-20261204-01; typed Script Widget/Input, ownership/isolation, scene scope, composite |
| NativeUIAuthoringSmoke | PASS38 actual Application/Gpu lock | final m1-native-owner-20261204-05/report.json (previous -04 also38); permissions/preview/UI publication/Undo/Redo; HUD set/clear/noop/conflicts; Simulate/Play/temporary rejection; switch/reload/same-GUID replacement/destruction; real Play HUD GUID/isolation/exit invalidation |
| Public Automation | PASS scoped authoring/HUD | m1-public-20261204-02 and m1-editor-20261204-06/09; create HUD+PauseMenu, patch, preview, conflicts, Undo/Redo, save/reimport, native open/save, scene binding/Play rejection |
| Capture transport | PASS completed | m1-editor-03/06/08/09/10/11 captures, own PID/session, normal exit0 and private runtime restored where overall run passed |
| Raw PNG numerical control presence | PASS | m1-raw-png-review-20261204-01.json; 18 settled original PNGs across eight runs; bar/button/icon ROI bytes identical within each run and distinct from background |
| Final native HUD Inspector edit/Undo/Redo/save and cold process reopen | PASS | m1-editor-17 and independent PID -18; both themes, full authored tree/GUID comparison, source returns to saved baseline on native Undo; PauseMenu -19 native window edits/save and independent -20 full-tree cold load also PASS |
| Debug build | PASS final full build-debug exit0 | m1-build-debug-20261204-03.log after native saved-baseline correction; historical pre-review build; repair source not covered |
| Affected B1 native/geometry/raw visual acceptance | PASS scoped M1 | m1-theme-native-assessment-20261204-01.json: actual Light/Dark background changes, identical control rects and authored HUD ROIs, native actions; no whole-editor or M2 multi-resolution claim |

## Surprises & Discoveries / Corrections

- **Withdrawn false visual defect:** tool-rendered image previews appeared to omit controls. Raw PNG analysis independently disproved this:
  bar pixel(600,460)=(118,191,239,255), button(1080,440)=(111,132,163,255), background(800,600)=(31,41,56,255).
  ROIs bar(529,454,894,466), button(1026,429,1127,452), icon(531,570,575,595) match byte-for-byte across Light/Dark.
  Earlier missing-control FAIL, theme-trigger and thread-race inferences are withdrawn. Integration independently reproduced the raw-PNG result.
- UIRenderer ObjectId cache guard and retained preview RT experiments did not establish a defect and were fully removed.
  Temporary CPU quad, FrameCapture metadata and direct RT readback instrumentation is fully removed from source; diagnostic receipts retained.
  m1-editor-11 disabled BOTH isMultiThreadRender and enable_graphics_job; its full image is not evidence of a threading fix.
- Native fixture CPU runs -01 FAIL11 omitted physical Scenes parent dir; -02 FAIL12 hit existing CPU-only Load<Scene> graphics_unavailable policy.
  Upgraded fixture to real isolated Application, existing handler and Gpu wrapper lock; no shared loader change. -03 PASS34 then -04 PASS38.
- Native test missing DLL search path fixed only in invoking process PATH. An inherited enum lookup bug was fixed through actual base types.
  A fixture RemoveChild/UIManager crash was corrected in test setup, with no production RemoveChild change. Failed receipts retained.
- Public driver failures: initial inline serializer marker/Button font expectations corrected; -04 scene revision key corrected to scene_edit_revision;
  -05 empty GUID expectation corrected to actual empty string; -07 foreground activation failed and one bounded retry -08 passed.
- External Editor PID25008 caused WAITING_FOR_RESOURCE in -01; never stopped another task process. All subsequent Editor/GPU uses own wrapper locks.

## Blockers

Integration review reopened M1: copied publication callbacks must survive earlier close/destruction safely, and invalid parent GUIDs must not match staged anonymous nodes. Focused regressions now PASS; awaiting Integration re-review. Previous acceptance remains scoped to its frozen source; it does not validate these fixes. The confirmed native Undo saved-baseline bug is fixed by one existing
SyncRuntimeFromWorking call before RestoreRevision; -17/18/19/20 prove correct authored data, clean state, native Redo/save and persistence.
Shared glue is intentionally absent from the domain commit and must be integrated by its owner before clean-head product acceptance.

## Next Step

1. Freeze source/binary/glue identities and commit only the explicit S3-owned review repair paths.
2. Send follow-up SHA/evidence for Integration M1 re-review. M2 remains held; do not repeat already-passed checks.
3. Keep every failed receipt and the corrected raw-PNG interpretation; no diagnostic renderer or synchronization workaround remains.

## Known Follow-ups

M2 real layout/frame revision and routed-input observation; M3 reuse/list/animation capabilities, implementation not started; M2 had read-only preflight before the review hold. S4 owns integrated Cook/Player E2E.
Historical M4.A USER_SKIPPED is never inherited as PASS.

## Outcomes

Historical M1 domain acceptance at ab52b7b5 used approved_glue, frozen under manifest.tests/m1-freeze-20261204-02.
Current M1 gate is REOPENED for both review findings; repair validation and Integration re-review remain required.
Only domain source/tests/docs enter the milestone commit; shared glue, proposal patches and managed presets remain local/uncommitted.
No merge/push. Full S3 is not complete: M2/M3 remain unstarted.

## Resume Protocol

Read required root contract/protocol and S3 README/progress/M1/integration-request only. Verify directory/branch/HEAD, exact approval blobs/hashes,
source/binary alignment and current receipts. Treat original PNG numerical data as authoritative over unreliable displayed tool previews.
Do not reapply glue already present, discard failed receipts or stage shared hunks. Do not restore M1 PASS until focused repair tests/build and Integration re-review complete; previous receipts cover only their frozen source.

## M1 review repair checkpoint

Integration review found two concrete gaps after ab52b7b5. WidgetEditor now creates a per-OnOpen weak owner token and invalidates it before
listener removal on reopen, Close and destruction; copied callbacks never capture raw this. No serialized/threading/UI geometry change.
ApplyWidgetOperation now rejects invalid/empty parent GUID before any FindWidgetNode, preventing anonymous staged Canvas matching.
Focused CPU negative tests cover anonymous Canvas then add/reparent with empty, malformed and zero parent GUID; actual public patch fixture
also checks source pointer/body, edit/published revisions and command history remain unchanged. Real Editor lifecycle fixture prepared under
S3-IR-004; exact shared harness glue applied after approval 8bd01854 (SHA256 81ec4395ecdf1b0be1591f64e8b576dc3e32ca6bd1939d027e07cb301b8a0327), focused compilation/runtime validation completed below. Prior freeze remains evidence only for pre-repair source.

Review validation attempts (retained, not PASS): first targeted build of WidgetAssetValidationSmoke/NativeUIAuthoringSmoke/Editor exited0.
CPU m1-review-validation-20261204-01 failed87 at the explicit first-operation-valid oracle: minimal anonymous Canvas omitted its parent slot;
test now uses real schema defaults plus CanvasSlot. Hidden lifecycle -01 reached3 setup checks then exited0xC0000005: crash stack proves
test earlier listener received unrelated icon-atlas Texture publication during editor construction and called Close on null owner.
Fixture now filters actual target handle index/slot generation and arms only after Open. No production change was inferred from either fixture failure.
Private runtime restored, own session removed and Desktop/GPU lock released. Corrected test target rebuild awaits coordinated CPU window.

## Final review repair validation / iteration policy

Both production review repairs are unchanged since the first target build. Corrected test setup was batch-rebuilt once; no speculative shared/render fixes.
- WidgetAssetValidationSmoke m1-review-validation-20261204-02: PASS120, source immutability, independently valid anonymous Canvas and invalid-parent add/reparent.
- NativeUIAuthoringSmoke m1-review-native-owner-20261204-01: PASS42, actual Application/Gpu lock; public ui.patch rejects all three invalid parents with source pointer/body, edit/published revisions and history unchanged.
- WidgetEditorLifecycleSmoke m1-review-widget-lifecycle-20261204-02: PASS69 at joined real Editor safe point; earlier close/destroy/close_destroy/reopen during actual copied target publication, subsequent publication and four paired Open/Close cycles. Own PID8160 natural exit0, runtime restored, own session absent and Desktop/GPU released.
- Target builds01/02 and final default wrapper Build exit0, all build-debug. Build receipt m1-review-build-receipt-20261204-01.json; retained output tails/partial tool log are explicitly labeled, not a full build log.
- No new capture or visual reacceptance: both fixes affect identity/lifetime, previous frozen B1/native/raw evidence is retained. No sanitizer/full UAF proof or clean-head/S4 claim.

User iteration policy relayed by Integration on 2026-12-04: reduce intermediate compilation; batch related implementation/tests, use static checks and the smallest regression that exposes the current defect first. Do not repeat passed and unaffected tests, full build-debug, Editor launches or captures. Add checks only for new edits, a failure or a concrete unresolved risk. All builds still use build-debug/wrapper and owner/resource locks. This policy governs remaining milestones; passing receipts and milestone gates remain mandatory.

No additional compilation/test launch is planned for this frozen repair. M1 stays REOPENED until Integration explicitly finishes re-review; M2 implementation held.
