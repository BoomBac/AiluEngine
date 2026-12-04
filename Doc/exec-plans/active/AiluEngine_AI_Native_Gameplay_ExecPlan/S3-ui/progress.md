# Game UI · Progress

## Current Milestone

M1 · PASS (domain acceptance, `validation_context=approved_glue`). M2/M3 NOT_STARTED and not loaded.
S0 release parent is `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; this checkpoint prepares the independent M1 domain commit.
Integration shared implementation/clean-head acceptance is separate; this does not claim S4 Cook/Player PASS.

## Progress

| Gate | State | Evidence |
| --- | --- | --- |
| M1 Widget authoring / Patch | PASS (approved_glue) | Final native/cold Editor -17/18/19/20, owner05 PASS38, CPU102/76, graph negative PASS, full Debug03 PASS |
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
| Debug build | PASS final full build-debug exit0 | m1-build-debug-20261204-03.log after native saved-baseline correction; no source edits since that build |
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

No remaining M1 domain blocker in approved_glue context. The confirmed native Undo saved-baseline bug is fixed by one existing
SyncRuntimeFromWorking call before RestoreRevision; -17/18/19/20 prove correct authored data, clean state, native Redo/save and persistence.
Shared glue is intentionally absent from the domain commit and must be integrated by its owner before clean-head product acceptance.

## Next Step

1. Commit only S3-owned source/tests/docs by explicit paths after final diff/index/untracked and hash checks; no shared hunks, presets or proposed glue.
2. Send Integration branch SHA and frozen evidence. M2 is not started in this checkpoint; advance only after the M1 gate is established/reviewed.
3. Keep every failed receipt and the corrected raw-PNG interpretation; no diagnostic renderer or synchronization workaround remains.

## Known Follow-ups

M2 real layout/frame revision and routed-input observation; M3 reuse/list/animation capabilities, neither started or preloaded. S4 owns integrated Cook/Player E2E.
Historical M4.A USER_SKIPPED is never inherited as PASS.

## Outcomes

M1 domain acceptance PASS in approved_glue context, with exact source/binary hashes and receipt paths frozen under manifest.tests/m1-freeze-20261204-02.
Only domain source/tests/docs enter the milestone commit; shared glue, proposal patches and managed presets remain local/uncommitted.
No merge/push. Full S3 is not complete: M2/M3 remain unstarted.

## Resume Protocol

Read required root contract/protocol and S3 README/progress/M1/integration-request only. Verify directory/branch/HEAD, exact approval blobs/hashes,
source/binary alignment and current receipts. Treat original PNG numerical data as authoritative over unreliable displayed tool previews.
Do not reapply glue already present, discard failed receipts or stage shared hunks. M1 PASS is backed by the combined behavior/native/raw/Debug receipts, not compile/capture/metadata alone.
