# Game UI · Progress

## Current Milestone

M1 · PASS after Integration final review of 270b7c5ad4889ab08f78b4e9bcef2dc6243b1797, `validation_context=approved_glue`.
Current state: M3 final PASS (approved_glue) at2dfd41a3, Integration approval9d43b373; feature expansion stopped. M2 identity addendum final PASS approved_glue at14eecf43, Integration12e4f006; user authorized domain continuation.
Original M2 final PASS approved_glue at29044653, Integration c065399d remains historical exact-source evidence.
S0 release parent is `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; final M1 domain commit270b7c5a and M2 domain/repair/test commits f296738c/0db781a1/29044653 are accepted.
Integration shared implementation/clean-head acceptance is separate; this does not claim S4 Cook/Player PASS.

## Progress

| Gate | State | Evidence |
| --- | --- | --- |
| M1 Widget authoring / Patch | PASS, Integration reviewed | Review CPU120, actual owner42, real WidgetEditor lifecycle69/exit0, final default Debug exit0; Integration final PASS |
| M2 Semantics / layout / input | PASS, Integration final reviewed | c065399d; review native32/public callback revision/full response budget and actual same-pipe followup PASS; old unaffected phases retained |
| M3 Reuse / lists / animation | PASS approved_glue, Integration reviewed | 9d43b373; focused native/NoLua, public08, Cook01 + officialPlayer03 |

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

## M2 implementation checkpoint / source ownership audit

Integration explicitly released M1 after independent 25-source/6-binary/6-patch matching and closed both findings. Historical REOPENED notes above
are retained as chronology; the current gate table is authoritative. M2 is authorized; M3 remains held.

Ownership/data flow: ResourceMgr owns authored WidgetAsset snapshots; GameUIService Instance owns runtime Widget and immutable origin asset Ref;
WidgetEditor owns separate working and preview copies. Layout mutates only on UI owner main thread in Widget::Update, reached from
UIRenderer::Prepare (Application/RenderPipeline). Gameplay fixed-step alone is not that boundary. Read RPC copies bounded values only; no Scene/
render advancement. Widget generation+element GUID remain identities, asset origin revision must not be confused with current published revision.
No serializer format, persisted fields, theme/Dock/layout algorithm changes are planned.

Implementation sequence: add completed-layout/invalidation stamp and readonly actual geometry access; bounded native inspection with real probe,
shared asset/preview diagnostics; isolated multi-resolution preview clones; domain Automation inspection/validation/interaction. Reuse GameUIService
HandleMouseEvent and focus/navigation/submit/cancel. New shared gameplay snapshot/assert/run-observer/capture wiring requires exact integration request.
CPU preview layout is explicit isolated work; live inspect never Tick/Render/Present. Geometry includes actual transformed corners, GameView host
mapping and known clipping; unproven occlusion/complex clip returns unknown. Hard bounds/truncation and stale/not-ready are distinct.

Validation policy remains minimum sufficient: prepare related implementation/tests then build once; add only tests for new/changed behavior and
mandatory direct regressions. No repeated M1 GUI/visual suite. M2 required real preview captures and routed/native input will have independent receipts.

M2 source checkpoint (NOT_COMPILED / NOT_RUN): UI/WidgetObservation.h native value types; Widget completed layout stamp and invalidation generation;
UIElement local geometry/matrix, Text cached metrics and ScrollView clip getters; GameUI origin asset/Scene-instance values, bounded Inspect, native
point probes, synchronous Interact and opt-in actual click delegate. Domain AutomationUIService now contains runtime inspection/selectors, isolated
layout profiles/mock setters, public LayoutValue/PreparePreview helpers, run-aware synchronous interactions and AssertOne using the IR005 proposed
RuntimeScene/EventsTruncated/IsUIObservationEnabled/_ui_event API. AutomationUIPreviewService h/cpp owns two previews, bounded capture/read/cancel and
weak registry lifetime guard; after-render-only RecordWidgets + existing ImageCaptureService, explicit RT pin and teardown synchronization. WidgetEditor
uses the shared native asset diagnostic helper; no second validation rule set. No Renderer/RHI/global source edit.

IR005 PROPOSED: exact stable shared-call declarations in manifest.tests/m2-ir005-interface-checkpoint-20261204-01.json (historical header hash snapshot,
subsequent native readonly metadata/helper refinements noted to Integration; shared-call signatures unchanged). Shared patch not yet applied.
Native preview uses existing GameUI render role strictly for viewport/raster scaling and RecordWidgets submission, never a live GameUIService slot;
o extra content-scale policy was kept. Current-frame layout token is required before rendering/capture, not request-time/min/max metadata.

Remaining M2 work: complete static audit (assertion per-type fields/token handling, capture completion/metadata and resource retirement), add
Test/GameUIObservationSmoke.cpp and own public/MCP capture/input driver, receive/hash/apply IR005 exact shared glue, then one related batch build and
minimum actual regressions/captures. Native tests and public multi-resolution visual/input receipts are still NOT_RUN; no M2 PASS claimed.

## 2026-12-05 用户要求安全停止 / 唯一恢复入口

已停止新增实现/审批请求/编译/Editor/MCP/native test。当前无本任务进程，own session不存在，native-ui任务锁与GPU/Desktop锁空闲；
未停止其他进程。暂存区为空；HEAD270b7c5ad4889ab08f78b4e9bcef2dc6243b1797；M1最终PASS保持，M2只有未编译源码，M3未加载。
IR005 combined已精确校验并应用（1923e45efb00c770fa63cf2bd405fccafb4eae02，SHA94d9495c8a7001e8355ac2c5680c0203854315c3f260a006f853fef8cf5d7aad），
19shared文件当前raw SHA都匹配最后批准字节，七份glue均不进领域commit。六个现有binary仍是M1 freeze03；M2 build/runtime/capture全NOT_RUN。

完整交接与下一步见 S3-ui/HANDOFF-20261205.md。状态、源码/patch SHA与资源核对在manifest.tests/handoff-20261205-01/state.json、resources.json。
保持所有dirty/untracked源码、fixture、文档、managed presets和proposal；未stash/reset/clean/commit/push，也未为停止凑PASS跑新检查。
只完成交接整理；此后保持停止，直到用户明确恢复。减少中间编译/合批/最小必要正确性/仅wrapper build-debug偏好继续有效。

## 2026-12-05 explicit resume / M2 gap completion

User explicitly resumed native-ui at HEAD 270b7c5a. Branch/HEAD, task manifest and wrapper Check PASS; all 19 shared raw SHA match handoff.
All seven approved patch SHA match; no glue was reapplied or edited. M1 remains PASS approved_glue; M3 remains NOT_STARTED and unloaded.
Domain changes complete discoverable runtime/layout/interaction/preview schemas and explicit ui.inspect owner=scene(default)/persistent.
The run Snapshot adapter remains strict: null trusted Scene returns not_ready and never falls back to persistent/global selection.
Preview methods reject unrelated fields and malformed capture manifests without unchecked object access. Event assertions validate current owner
and search all candidate events for requested layout/frame tokens rather than failing at the first unrelated token.
Native fixture adds 48 resolution/scaler/DPI geometry profiles, invalid/capacity arguments, persistent isolation, actual reload and Scene switch stale selectors.
First batch wrapper Build failed GameUIObservationSmoke: extracted helper needs qualified LayoutValue; fixture missing AutomationCommand include and
Windows near macro collides with a lambda variable. Corrections are domain-only; no runtime result yet. Public driver is being prepared.
These source checks do not establish M2 PASS. Previous M1 unaffected evidence is reused.

M2 resume actual receipts: targeted Debug batch02 PASS; new GameUIObservationSmoke01 PASS234; GameUIRuntimeSmoke01 and
GameUIInputScalingSmoke01 exit0 under wrapper Gpu, including scaler/DPI, Editor host mapping, keyboard/simulated gamepad and popup cleanup.
Public01 failed fixture-only draft/canonical equality (sRGB roundtrip and Button Text defaults); corrected to direct-vs-MCP canonical comparison.
Public02: actual MCP initialize/discovery/unique asset/layout PASS; three preview PNGs, revision/readback association and numeric control ROIs PASS;
both B1 WidgetEditor captures completed. Runtime layout assertion exposed frame-token churn even with unchanged layout revision.
Domain fix: Widget keeps the first completion frame of each input revision; separate HasCurrentFrameLayout proves natural current-frame preparation.
Preview still requires current preparation and records actual capture frame separately from layout-version frame. No shared-call signature or shared bytes changed.
Batch03 rebuilding this concrete fix; its native/layout/public checks remain pending. Failed public receipts retain natural Editor exit0 and runtime restoration.

Batch03 PASS all four targets; a new native check initially incorrectly required OnDemand runtime widgets to Update every natural frame.
Native02 FAIL173 retained; corrected only that test assumption, preserving exact unchanged version-token equality. Target-only batch04 PASS.
Native03 PASS235; final Runtime02 and InputScaling02 exit0 under wrapper GPU lock. Public03 exact live layout assertion and deliberately incremented
layout revision rejection PASS; three current-frame preview captures retain stable layout-version frames (25/23, 69/66, 167/164), all manifest readback checks PASS.
Actual MCP and B1 Light/Dark paths PASS as public03 phase evidence, but overall public03 failed input_not_ready because private Main has no Camera;
GameView correctly disables its host in that condition. Driver is preparing a reversible public Camera fixture and will reuse hash-matched passed evidence.
Original public03 PNGs individually reviewed: expected letterbox bars, readable status/button and 62.5 percent progress, no relative overlap/clipping;
both WidgetEditor themes keep real native palette/designer/details paths. Actual desktop/runtime association gate remains pending.

## M2 final domain checkpoint · 2026-12-05

All required M2 worktree gates now PASS with exact approved_glue; this is not clean-head/S4 or Integration-independent-review acceptance.
M3 remains NOT_STARTED and unloaded while the frozen M2 checkpoint is handed to Integration. No merge/push or shared-file edit.

| Check | Final evidence under manifest.tests | Result |
| --- | --- | --- |
| Debug related targets | m2-build-20261205-05.stdout.log / .stderr.log | PASS: GameUIObservationSmoke, GameUIInputScalingSmoke, GameUIRuntimeSmoke, Editor |
| Native observation/data/lifetime/input | m2-observation-20261205-04/report.json | PASS235, including 48 profiles, strict invalid/capacity, persistent isolation, actual reload/switch, Lua, default opt-in, copied-dispatch stop, earliest128 |
| Runtime / input-scaling regression | m2-regressions-20261205-02.stdout.log | PASS exit0; unchanged rendering/input implementation, final observation-only fix does not affect these test paths |
| Public actual session / physical input / assertions / association | m2-public-20261205-05/report.json | PASS, Editor PID37072 natural exit0, real GameView SendInput click and event assertion, exact layout + stale negative, associated and legacy capture |
| MCP / three preview PNGs / B1 themes | m2-public-20261205-03/report.json phase evidence, reused explicitly by public05 | PASS phases; original overall03 FAIL is retained, not relabeled |
| Source/binary evidence reuse | m2-host-observation-binary-transition.json and .diff | old/new binary hashes and exact two-file host-observation-only delta; inverse reconstructed prior source SHA explicitly labeled, not a prior independent freeze |
| Preview capacity/strict fields | public05 preview_boundaries | PASS capacity2/third rejection, release/reuse, invalid fields, stale id |
| Pending cancel / retire / recapture / bounded read | m2-preview-lifecycle-20261205-01/report.json | PASS; observed capturing before cancel, cancelled terminal, same preview recapture4096x2048 completed, max_bytes1 rejected, close/stale id; natural exit0/restored |
| Numeric / original image analysis | m2-visual-review-20261205.json plus public03 preview numeric ROIs | PASS scoped fixtures: 1920x1080,3440x1440,800x600, portrait CPU profile, Light/Dark WidgetEditor; associated/legacy PNG exact SHA equal and manifest clocks match |

Public04 failure identified another actual domain issue: Editor game widgets intentionally have no direct InputWindow because the real GameView host routes input.
Observation now accepts only explicit active owner/window/positive-host-rect proof to expose window geometry; preview remains unassociated. Actual input_enabled
also respects the owner's existing keyboard route/focus guard. No routing/render algorithm or shared signatures changed. Final public05 proves mapping and physical input.

Failed build01, native02 and public01..04 reports/logs remain; their causes and fixes are documented above. No unaffected M1 suite/GUI/cold reopen repeated.
All 19 shared bytes and seven patch hashes still match handoff approval. Managed presets, proposal material and the original untracked handoff are excluded from domain staging.
Three generated UI headers changed only through normal AHT build regeneration from modified source headers, never hand edited.
No process/own session remains after final runs; wrapper resource ownership was released. Final freeze contains exact source/binary/glue identities.

Next step: submit only explicit owned paths as an independent M2 commit and send the frozen checkpoint to Integration for review; do not advance M3 from a partial gate.

## Integration review of f296738c / repair checkpoint

Integration review3dc98918, integration-reviews/S3-M2-delivery.md: NEEDS_CHANGE, M3 held. All prior22owned/19shared/7binary/receipts matched.
Three actual findings: AssertOne compared cached rather than actual RuntimeScene revision; CaptureRead raw limit omitted Base64/metadata/envelope;
semantic pointer click could deliver Up/Click to old HUD after synchronous Down Scene switch before service Tick.
Domain repairs compare actual EditRevision, budget complete WriteResult(maxu64) within existing16MiB transport before read/encoding and again after,
and revalidate original full handle/Widget/Scene instance/element/capture after Down. Widget Down also preserves different capture established by callback.
Native fixture adds real Button AddObject without a step and stale/new revision cases, actual Down OpenScene/noTick old-up/click prevention,
and replacement Scene capture preservation. Public driver adds narrow budget and public actual revision fixtures; existing image/theme/MCP evidence is reused.
IR006 exact approved8th patch applied once: SHA d6e473a1efe5b837c225acae064e205039cda955a0888ebc36156306ea66376d, approval3dc98918.
Only shared AutomationGameplayService.cpp changed from approved a42fd6d5 to approved d5aabc59. The same19 shared paths remain excluded.
Provenance manifest.tests/approved-glue/S3-IR-006-provenance.json. Native/Editor build and new regressions NOT_RUN at this source checkpoint.
No M1 or unaffected multi-resolution/theme/input checks repeated. Next: one related Debug batch GameUIObservationSmoke and Editor, then only finding regressions.

## M2 review repair validation · 2026-12-05

All three findings are repaired and owner-targeted validation PASS; Integration final re-review pending, M3 still held/unloaded.
- Build review01 failed only new fixture UIElement::ElementEvent namespace lookup; corrected to namespace UI::ElementEvent. No production change from that failure.
- Related wrapper Debug batch review02 PASS GameUIObservationSmoke + Editor; focused-mode fixture-only build03 PASS. No default/full/M1 rebuild.
- m2-review-native-20261205-01/report.json PASS32, review_regressions_only=true. Actual native callback AddObject changes revision without a step;
  stale token rejected and actual snapshot token accepted. Actual Down OpenScene without Tick leaves old Widget alive, but no old/new Up/Click follows;
  old capture is cleared, and a separate replacement capture established by the callback is preserved. Unaffected235/matrix/nav/queue behavior skipped.
- m2-review-public-20261205-01/report.json PASS, own Editor PID35988 natural exit0, runtime/session restored. Real public Lua script callback via full
  pointer-click route creates entity, fixed step remains1, status/snapshot revision6->7, old UI token rejected, refreshed token/event assertion accepted;
  generic value_within(scene_revision) accepts7/rejects6 with no step/frame advancement to hide the defect. Temporary Camera/HUD/recipe restored through Undo.
- Same public run CaptureRead budget PASS: raw13,637,796 bytes below16MiB, Base64 18,183,728 + metadata/envelope6347 >16,777,216, structured
  artifact_too_large and same-client preview_inspect succeeded afterward. Real smallPNG succeeds at exact raw bound, max_bytes1 still rejects.
  Large input is explicit lossless compress0 re-encoding of a NEW completed capture only, decodedRGBA hash preserved, native writer original/manifest
  backed up unchanged and original file bytes restored. This is reader-boundary evidence, not native writer compression/render/visual acceptance.
- Prior freeze/phase failures retained. Unaffected original multi-resolution/theme/MCP/desktop-input/associated-legacy/cancel evidence is reused with scope;
  none of those acceptance suites was rerun for these three narrow findings. No new image/visual claim.

IR006 retains the same19 shared paths and adds only the approved eighth patch; all shared bytes are checked against the seven-patch freeze except the one
explicitly approved a42fd6d5->d5aabc59 transition. All shared hunks remain outside the domain repair commit. Final repair freeze/commit receipt follows.

## M2 final release and M3 start · 2026-12-05

Integration c065399d56903a1699437257017a9345eb4ee864 formally gives S3 M2 PASS approved_glue, accepting29044653 atop0db781a1/f296738c.
Independent receipt F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-m2-final-review-20261205-01/receipt.json.
Final test-only same-pipe evidence m2-review-budget-pipe-20261205-02: one open OS handle616, error900000001 then successful900000002 without reconnect;
PID41728 naturalexit0/runtime restored. Previous publicReview01 was same client with new pipe per call; it is not relabeled same-connection evidence.
All frozen production/shared/binary bytes retained. User explicitly authorized continuing M3 after this gate; M3 plan first loaded only after final PASS.

M3 audit: reusable style is copied/baked from persisted WidgetAsset control overrides, no registered StyleAsset/global game theme exists.
Authoring copies flatten into normal Widget tree and remap all elementGUIDs; brush dependencies stay in existing approved collector. Runtime row templates use
existing typed Widget(...) ScriptAssetValue references and explicit BuildProfile roots, not hidden string dependencies. Ordinary bounded VerticalBox list is
preferred over rewriting Editor ListView: reconcile stable keys, detached clone+GUID remap, incrementally bind/release only changed subtree button channels.
Existing UIAnimationSystem supplies fade/translate/scale presentation; realtime UI clock continues while gameplay paused/time-scale0. No history is invented.
Script-owned borrowed-HUD lists and tweens need minimal shared owner cleanup; copied Lua subscriptions need per-instance lifetime guard across reload.
These are Integration requests before any shared edit; M3 domain implementation may proceed independently. M3 build/runtime/NoLua/Cook/Player NOT_RUN.

## M3 source/static checkpoint

Copy/style authoring, bounded keyed native list, typed Lua controls/animation facade, new focused native/NoLua consumers and public MCP/real Cook-Player drivers
are implemented but uncompiled. Slider/CheckBox discovery extends9 to11 controls; old schema test oracles updated, no old GUI suite replay.
Independent static cross-review repaired finite nonempty Slider span checks, scene/play identity after diff focus callbacks, pending destroy during mutation,
actual Player driver phase/restore/path checks and saved public scene fixture binding provenance. New real Lua owner/epoch fixture is being completed.
IR007 exact ninth glue applied with approved hashes;21shared paths remain unstaged/excluded. Existing prior receipts and binaries remain M2, not M3.
Integration identified actual repeated caller run_id alias; necessary additional run_instance guard/glue is pending. Build batch is prepared only, NOT_STARTED.
M3 native/NoLua/public/PNG/Cook/actualPlayer acceptance remains NOT_RUN and M3 NOT_PASS.

## M2 shared identity addendum (local reopen) / M3 build attempts

Integration discovered repeated caller run_id may alias a later run. Original c065399d PASS remains historical exact-source evidence;
current M2 increment is NEEDS_SHARED_IDENTITY_FIX until focused native/public review closes. M3 runtime/Cook/Player held; existing M3 source retained.
IR008 approved a8f6086d exact b347dee4 patch applied once, five raw post hashes matched; unique server run_instance and true manual-step scope guard.
Domain ui.inspect/assert/interact reject in-progress step; active assertions/actions require exact run_instance. Interaction receipt freezes original request identity.
Legacy no-domain/native Snapshot compatibility is explicitly retained by approved shared scope; it is not described as a safe completed new-UI snapshot.

Build01 failed only new GameUI list row slot UISlot::SizePolicy call; corrected to the actual LinearSlot API. Normal AHT generated ScriptUI12 structs.
Build02 Engine/Editor linked PASS, then new native test's direct sol callback registration failed24 unresolved Lua C symbols.
IR009 approved7e302a75 exact6253d004 patch applied once, test-only existing onelua provider support for Observation/Runtime, no Engine/SDK/NoLua change.
All failures retained, no unrelated target replay. Build03 continuing only unfinished required targets. Eleven patches/21shared paths excluded from domain staging.

Public identity m2-runidentity-public-20261205-01/report.json PASS, wrapperexit0, own Editor32572 naturalexit0, Main Undo/save SHA and runtime/session restored.
Real MCP same callerID/Scene/revision5/step0, first instance07ad84f7 and second8ff40667 differ. Current legal identities with only old token substituted reject
(shared assert stale_state, interaction run_identity_conflict), no old click; new token focus/assert succeed. Completed captures preserve each original token,
old completed job/metadata/PNG hash unchanged after restart. Pending capture across restart NOT_VERIFIED; no visual or full-matrix claim.
Native fixed-step identity regression remains NOT_RUN until required fixture links; M2 increment not yet closed and M3 runtime still held.

M2 identity native m2-runidentity-native-20261205-01/report.json PASS17 wrapper/nativeexit0; actual Lua fixed step invokes probe once,
new domain AssertOne/registered inspect/interact not_ready during it, current token and actual revision work after boundary. Native legacy Snapshot compatibility separately PASS.
Domain-only14eecf43a50efa972b826edfb49bac033942e4aa commits three owned paths, only eight UI identity/step hunks; M3 style/value implementation stays dirty.
Freeze m2-runidentity-freeze-20261205-01/{validation-context,commit-receipt}.json:30owned source hashes,21shared/11patch/5binaries/3receipts.
Actual Editor/Engine binaries include M3 dirty production source, never claimed clean-head. Public identity driver and its M3 utility dependency are frozen source-only.
Build03 linked Lua support+Observation target PASS, then ReuseSmoke test directly addressed private override; corrected to existing IAssetHandler public virtual interface.
Remaining M3 target build is pending Integration CPU window release. No M3 runtime/NoLua/Cook/Player gate has been passed.

## Historical brief stop checkpoint · superseded by user clarification

Latest user instruction, relayed by Integration, stops all implementation/build/native/MCP/tests/approvals/releases at this checkpoint.
Current handoff: HANDOFF-20261205-M3-checkpoint.md. Preserve the earlier HANDOFF-20261205.md as historical pre-resume evidence.
Initial checkpoint inventory exists at manifest.tests/m3-stop-20261205-01/{state.json,git-status.txt}. The planned final-stop inventory was not emitted after stop was revoked.
HEAD14eecf43, index empty,21shared/11exact patches unchanged, all M3 source/generated/fixtures and managed presets retained.
No current own process/session, task and GPU/Desktop locks FREE. No remaining native launch/build is authorized before explicit user resume.
Do not act on delayed old coordination windows. M2 addendum independent closure pending; M3 PARTIAL_BUILD/NOT_RUN, no PASS.

## User clarification revokes domain stop

Integration relayed user's correction: only the Integration chat stops; the other three domain chats may continue prior authorized work.
The brief all-owner stop record/handoff is preserved as a historical safe checkpoint, superseded by this clarification.
S3 resumes only necessary unfinished incremental build; no M3 runtime/Cook/Player until the M2 identity addendum receives explicit independent closure.
Integration CPU/GPU/Desktop released. All wrapper/ownership/precise glue/minimal-test rules remain. No new shared implementation/approval is inferred.

## M2 identity final closure / M3 actual validation start

Integration12e4f00656663b7ec501e614768bc45dd57e5d52 formally closes the M2 identity/safe-point addendum PASS approved_glue at14eecf43.
Independent receipt F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-m2-identity-final-review-20261205-01/receipt.json.
Pending capture restart remains NOT_VERIFIED dynamically; existing weak lifetime path unchanged and new predicate only adds conjunctions, source-reviewed limited closure.
M3 remaining required targets aggregate compile/link PASS; m3-build-receipt-20261205-01/receipt.json retains attempts01..04 failures and05exit0.
NoLua actual ScriptUI.cpp/generatedTU/consumer macro0+PCHNotUsing threeobjects PASS; not wholeEngine NoLua. Actual officialPlayer suite stage only, no runtime claim.
M3 CPU wrapper m3-cpu-focused-20261205-01 exit0: reuse31/schema120/UIAnimation CPU PASS. No unrelated old Editor/PNG/theme/fullScript replay.
Next M3 native list/presentation/real Lua owner+epoch/focus-cleanup tests are running serially through task GPU wrapper, fresh paths, NOT_PASS until actual results.

## M3 native PASS and real public-path finding

Native m3-native-receipt-20261205-01/receipt.json: reuse31/schema120/UIAnimation CPU PASS; list02PASS49, presentation48,
real Lua owner/reload/copied Delegate/Router/in-diffDestroyComponent+unrelated tween preservation PASS; input cleanup/focus oldstage3/4 PASS.
List01 failed after35 due test missing active blocking scope, fixed fixture precondition and only List rebuilt06/retested02; all earlier evidence retained.
Public01 failed correct profile_roots rejection because private fixture lacked BuildProfiles; driver now seeds official Empty config only when absent and restores it.
Public02 failed strict authored transaction precondition because driver omitted asset.save between edits; corrected to actual public Save per committed edit.
Public03 authoring/layout defect repair/style/template/theme/save PASS and saved-body reopen PASS, but real same-run hot reload timed out.
Normal Editor42684 exit0/Main Undo+save SHA/runtime/session restored, failure logs archived. This is a true shared manual-step queue synchronization gap:
Application skips ScriptSystem::Tick with automatic Scene update disabled, manual GameplayRunSession omitted it. Native direct scripts.Tick proof is separate.
Successor Integration01a24516-f763-7c92-af0b-d8528084f452 approved IR010 at25dd73e7; exact e16516a9 patch applied once,12patch/21shared.
Only GameplayRunSession.cpp da0836c9->75d5ba69 rawSHA, provenance approved-glue/S3-IR-010-provenance.json. Not compiled/run yet.
Next necessary Editor+package_player increment07 waits coordinated CPU window; then fresh runtime04 reuses only hash-verified03 authoring proof,
new Editor verifies exact saved trees, no repeat of unchanged native/NoLua/theme/copy/layout phases. Cook/actualPlayer still NOT_RUN, M3 notPASS.

## Current M3 runtime preparation / external resource wait

Necessary build07 Editor+package_player passed with IR010; Engine_d.dll SHA187d889102756bf6c3a7a84d201f1129272e1de44fbc470646c874355f91d2de.
Official Player RuntimeSuite ID b0fb380ba99069ad6087b1577273e799432a8b325117f98caa26683d210ffd64, staged only; actual delivery still NOT_RUN.
Public04/05 fresh runtime both passed same-run hotreload and ownership replacement. Exact partial raw MCP receipt:
manifest.tests/m3-public-partial-20261205-01/receipt.json. Overall attempts remain FAIL, with naturalexit0/Main/runtime/session restoration.
04 exposed the driver's two single-click operations falling within native Widget's400ms double-click interval; driver now uses an actual0.6s interval.
05 correctly rejected a stale geometry token during presentation animation, applied:false/layout_revision_conflict. Production guard remains unchanged.
Prepared driver uses actual Tab/Shift+Tab+Enter with exact focus, same run/step, fresh sequence and target GUID click/business-event assertions for animated controls.
Baseline/active native PNGs will be copied immutably and measured in an isolated AnimatedStatus glyph region; numeric and visual gates remain separate and NOT_RUN.
06/07 wrapper preflight rejected other-task Editor processes, no UI Editor/MCP/output directory was created. Preserve their stdout/stderr logs.
Integration is monitoring a StreamingRender native batch; do not kill/connect it, bypass the wrapper, or rapidly retry preflight. Next fresh public tag is08,
only after coordinated stable release. Current UI owns no native process/session/resource. No new C++ build is required for driver-only corrections.
Cook preparation uses actual public-saved fixture scene/sidecars/DB, official AiluBuild and PlayerRun, with task Assets hide/restore and exact inventory checks.
Next: fresh public08 reusing only hash-verified03 authoring -> runtime/captures/normal cleanup -> isolated Cook+actualPlayer -> source/binary/glue freeze/review.
Twelve exact approved patches/21shared paths remain excluded from domain commits. M3 and S4 are not PASS.

## M3 final owner validation / resources released

public08 complete runtime PASS/wrapperexit0, Editor43336 naturalexit0.03authoring is explicitly reused with5unchanged source hashes;
fresh08 reopens exact saved bodies, fixes binding in the same run, verifies reload cleanup/borrowedHUD/oldrow retirement, keyed diff/focus/typedvalues/menu/nativekeys.
Paused fixedstep stays unchanged while actual UI presentation values advance; fresh target-GUID click events/business sequences prove6physical keyboard submits.
Baseline/active original PNGs independently inspected: readable HUD/list/controls; AnimatedStatus glyph changes; isolatedROI837changedpixels/meanRGBdelta7.853.
Capture bytes/hash/readback, numeric comparison and visual observations are separate evidence. Main Undo/save SHA/runtime/config/session restored.
Real Cook01 Collect/Cook/Stage/Verify and Widget/texture/script/startup closure PASS. Player01 failed strict audit on3MacType injected DLLs; exact owned fallback exit retained.
Player02 passed actual ready/typedstate/capture but final audit rejected5later-loadedSogou DLLs; overallFAIL retained, process exited and Assets restored.
Player03 uses existing exact desktop_modules(path+SHA) for those8observed extensions, unknownmodule/suite-replacement checks unchanged; no system service changes.
It reuses exact01Cook inventory and current e2e/tool/suite/engine/profile/scene hashes, performs fresh independent packageVerify and actualPlayer39692 run.
Readinesslog, correctScene/MainCamera, health.75/slider.35/checkedtrue/nonblocking and actual1600x900PNG PASS; sourceAssets3roots unavailable throughout run.
Player03 naturalexit0/wrapperexit0/2liveprocess-module identity checks/package unchanged,3Assets inventories restored, inputcooksource unchanged.
PlayerPNG separately inspected:10item labels,bar,typedcontrols,copycards/buttons readable with no clipped/missing UI. No general theme/performance/wholeEngineNoLua/S4 claim.
All native processes exited; ownsession absent, wrapper locks released. Next only source/binary/glue freeze + domain-only commit + Integration independent final review.

## Final independent M3 PASS / stop expansion

Verified Integration approval9d43b37384a822911a0e155fec1b007040fde3dc committed S3-M3.md final section and independent receipt:
F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s3-m3-final-review-20261205-01/receipt.json, gate PASS_APPROVED_GLUE.
Accepted domain2dfd41a3cf08cbe9c5accc8c89cab9440c567443;31owned/21shared/12patch/16binary/23receipt and29domain paths independently rehashed.
Integration reproduced ROI837(maxRGBdelta>2)/mean7.853381642512077 and inspected original PNGs; human interactive visual remains NOT_RUN.
293package inventories in3locations,3Assets restored and two live module identity audits/naturalPlayerexit0 independently verified.
Stable game-ui architecture contract synchronized by Integration. All prior failures and M2 limits remain; no formal branch integration or S4 acceptance.
Per M3 plan stop feature expansion; no new build/native/production changes. Preserve all approved shared glue, managed presets, historical handoffs and proposals.
Next action belongs to Integration after S1/S2 M3 gates: formal branch integration review. This follow-up records documentation only.
