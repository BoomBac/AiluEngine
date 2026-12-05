# S3 Integration Requests

## S3-IR-001 · M1 public registration and existing create validation

Status: APPROVED by Integration in `2234bfd2`, exact hashed temporary glue only. Applied in native-ui; final M1 domain validation PASS in approved_glue context (latest receipt below).

Target files / owner:
- `Editor/Src/Launcher/EditorAppProjectHandoff.cpp` (Integration): register the S3-owned AutomationUIService at the existing registration boundary.
- `Editor/Src/Assets/WidgetAuthoring.cpp` (Integration; outside the literal S3 allowlist): apply the same strict native authoring validation to the existing create body. Do not introduce another create endpoint.

Current baseline / evidence: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`; S0 PASS; native-ui wrapper Check PASS. WidgetAuthoring.Create already validates structure before deserialization, but its current validator does not reject unknown fields, wrong primitive shapes, invalid resource references, or Editor-only UI subclasses. No UI methods are registered at the host boundary.

Need and minimal diff (proposed interfaces implemented by S3 within its allowlist):
```diff
--- a/Editor/Src/Launcher/EditorAppProjectHandoff.cpp
+++ b/Editor/Src/Launcher/EditorAppProjectHandoff.cpp
@@
 #include "Automation/AutomationVfxService.h"
+#include "Automation/AutomationUIService.h"
@@
                 AutomationContentService::Register(_automation_service->Registry());
+                AutomationUIService::Register(_automation_service->Registry());
--- a/Editor/Src/Assets/WidgetAuthoring.cpp
+++ b/Editor/Src/Assets/WidgetAuthoring.cpp
@@
 #include "Assets/WidgetAsset.h"
+#include "UI/WidgetEditing.h"
@@
-            if (!ValidateWidgetDocumentJson(widget_json, path.wstring(), validation._diagnostics))
+            if (!ValidateWidgetAuthoringJson(widget_json, path.wstring(), validation._diagnostics))
```
`ValidateWidgetAuthoringJson` is declared in `Engine/Inc/UI/WidgetEditing.h`, defined in the already-built `Engine/Src/Assets/WidgetAsset.cpp`. New `AutomationUIService.{h,cpp}` follows existing Editor source globbing, with no CMake file edit. Native tests extend the existing S3-specific WidgetAssetValidationSmoke; no new target is required for the native helper. Please approve this precise new Editor source addition as well as registration, or supply an equivalent shared commit.

API / threading / lifetime / serialization impact: main-thread registration/authoring only; no Engine Automation dependency. Uses existing document representation, element GUIDs, validation diagnostics and ResourceMgr. No reflection metadata, asset version or new serialized fields. Strict validation applies to explicit new create bodies; legacy asset load remains on its existing validator. No live or preview instance mutation.

Compatibility / alternatives: creation default/registration-existing behavior is retained. AutomationUIService exposes read-only `ui.describe`, `ui.inspect_asset`, `ui.validate` and destructive `ui.patch`; expected_revision is required for patch and patch preview. Existing create stays safe-write. Strict rejected inputs were previously ignored/defaulted rather than supported authored fields.

Test commands and expected result: own wrapper Build targets WidgetAssetValidationSmoke/WidgetAuthoringSmoke, Invoke CPU smokes; Editor registration + live public create/validate/patch/reload tests under own Desktop lock; current milestone full wrapper Build (build-debug). Failures remain failures.

Rollback / dependencies: revert only the two shared hunks. S3 native helpers and adapter are inert without registration. No SDK/presets/runtime config change. Choose a shared commit or approved hashed patch; S3 will not apply either without explicit approval.

Approval: Integration `2234bfd2`; patch SHA256 `87dce0580d08f72083c86c2d2a5997b4fcaf36f79acc4b5bd75ea9a2b3cc07d4`. Copied from committed blob and verified; original shared diffs empty; git apply --check PASS; applied. Provenance: manifest.tests/approved-glue/S3-IR-001-provenance.json. `validation_context=approved_glue`; shared hunks are temporary and excluded from domain commits.
Local validation receipts: native smoke PASS 98 checks before glue; native functions and AutomationUIService implemented, Editor target compiled. Post-glue public validation pending.
Shared production integration: OPEN; exact temporary glue is approved/applied/validated as recorded in the final checkpoint.

## S3-IR-002 · M1 Scene HUD public binding and brush dependency closure

Historical initial status: NEEDS_CHANGE at 2234bfd2. Superseded by exact A/revised-B approvals at 6721ac8c and the applied/validated records below.

Target files / owner:
- `Editor/Src/Automation/AutomationSceneService.cpp` and/or `AutomationSceneCommands.*` (Integration): expose revision-checked Scene HUD binding using existing Scene setter and EditorCommandManager. This is shared scene mutation, not an S3-side direct setter.
- `Engine/Src/BuildPipeline/BuildAssetGraph.cpp` (Integration): extend `CollectWidgetElementReferences` to collect actual `_texture_guid` resource fields nested in persisted `_style_override` / ProgressBar brushes, retaining the existing exclusion of element `_guid`.

Current baseline / evidence: no public Scene HUD method found in Editor/Src/Automation. WorldOutline has a local SetSceneHudAssetCommand with weak Scene lifetime, `SetGameUIAssetGuid` and `MarkEdited`. BuildAssetGraph.cpp:637 currently reads only each element's direct `_texture_guid` then recurses `_children`; it misses persisted style brush references.

Need / minimal behavior and diff boundaries:
- Add `scene.set_hud` (or owner-selected equivalent) with scene GUID, expected scene revision and Widget asset GUID/explicit clear. Validate active authored Scene, reject Play/Simulate/transient Scene and wrong/missing asset, preserve Undo and lifetime checks. Return before/after HUD GUID and Scene revision; scene.save remains separate.
- In the existing Widget collector only, recurse known serialized style/brush objects and collect `_texture_guid` string fields. Do not treat arbitrary `_guid` strings as dependencies, and do not scan arbitrary Lua text. Add focused BuildAssetGraphSmoke checks for a style-only brush texture and no false element-GUID dependencies.
This request assigns no shared editing permission to S3; Integration owns the concrete command implementation and patch review. Final exact diff/hash is required before S3 uses local glue. If an existing shared method satisfies these semantics, provide its verified name/schema instead.

API / threading / lifetime / serialization impact: binding is a main-thread Scene transaction; no new Scene fields or serializer format. Dependency traversal is read-only cook analysis of the existing persisted fields. No new font asset field is proposed; Text uses the actual existing font role/style properties.
Compatibility / alternatives: WorldOutline human path exists, but cannot satisfy M1 public Automation binding alone. Direct S3 Scene mutation would violate ownership. Plain Image texture closure already works but does not prove style brush dependencies.
Test commands / expected result: Integration's focused scene transaction/BuildAssetGraph tests, then S3 own locked Editor create/bind/save/reopen/Play and graph evidence. Undo/revision/Play rejection and actual style texture reachability must pass.
Rollback / dependencies: revert new public binding registration/command and localized collector traversal; retain pre-existing Scene/Widget/Image semantics. Does not depend on S1/S2.
Approval / approved SHA or patch hash: PENDING; no temporary glue.
Local validation receipts: source audit only; not a runtime PASS.
Shared production integration: OPEN; exact temporary glue is approved/applied/validated as recorded in the final checkpoint.
## S3-IR-002-A/B · approved exact application update

Integration approval: `187c0ffd` (A), superseded/extended by `6721ac8c` patch-specific review. Both are approval documents, not production implementations.

- A applied exact SHA256 `6e74f844f76d0f8900932c8d265987a0aeaf810228aa9e8353c2aa198c50ebfc`, only AutomationWriteService.cpp.
- Revised B applied exact SHA256 `0b5302d55ce5950bf9386ac12d7686ed833cd3fb751ee7209f790b755a0743ab`, only BuildAssetGraph.cpp and BuildAssetGraphSmoke.cpp. Rejected original ed834358 was never applied.
- Both copied from `6721ac8c` committed approved-glue blobs; bytes/hash and git apply --check verified, original shared diffs empty. Full receipts in manifest.tests/approved-glue/<request>-provenance.json.
- `validation_context=approved_glue`; neither shared source/test hunk may enter the S3 feature commit. No coordinated S2 glue was applied or claimed validated.
- Existing approved B test target compiled and actual BuildAssetGraphSmoke PASS at m1-graph-brush-20261204-01. This does not close the missing negative oracle below.

### S3-IR-002-B-negative

Status: APPROVED and APPLIED exact hash, Integration approval 3bcdbd27.
Target file: Test/BuildAssetGraphSmoke.cpp (Integration shared-test ownership).
Proposed exact delta: proposed-glue/S3-IR-002-B-negative.patch.
LF SHA256: `3584d56006887bf29ba4a08b9fb4a0e991e6c8fbac8a5266b231486cba9bca28`.
Base: approved B already applied, no other shared test changes. git apply --check PASS. Adds only nonexistent Button state _foreground._texture_guid with distinct unregistered GUID ...00ad and an exclusion assertion; graph success must not treat it as a resource.
Lifecycle/threading/serialization: test-only fixture; no production format or behavior change. Run existing BuildAssetGraphSmoke through own wrapper; expected success with actual style/ProgressBar references still reachable. Rollback only this test delta. Exact approval/hash verified; provenance: manifest.tests/approved-glue/S3-IR-002-B-negative-provenance.json. Actual execution pending.

## S3-IR-003 · native HUD owner/lifetime fixture target

Status: APPROVED and APPLIED exact hash, Integration approval 3bcdbd27.
Target shared file: Test/CMakeLists.txt. Domain test source already prepared in Test/NativeUIAuthoringSmoke.cpp (S3 owned).
Exact patch: proposed-glue/S3-IR-003.patch.
LF SHA256: `cd0c32ebf4b6f7c6e0b5daf3e1bc9dec8f4f85a087126b3237c7f4ca4bb31451`.
Base: S0 Test CMake plus no CMake glue; git apply --check PASS.

Minimal change: add EXCLUDE_FROM_ALL NativeUIAuthoringSmoke; reuse the existing VfxAuthoringSmoke production Automation source list after removing its smoke main, append the real AutomationUIService.cpp, configure with existing helper, copy own Engine DLL. No CMake source helper/framework refactor, automatic test without an explicit artifact path, or SDK change.

The fixture initializes actual CPU ResourceMgr/SceneMgr/EditorAutomationRegistry/EditorCommandManager, creates Widget and authored Scenes through existing asset APIs, and observes actual Scene getters/revisions/history. It exercises permissions, set/clear/no-op/Undo/Redo, stale/wrong GUID/type/reference, real Simulate/Play and temporary-scene rejection, scene switch without redirection, normal save/handler reload and same-GUID instance replacement, then actual original owner destruction and stale command rejection against a new active Scene. No success mocks, direct delegate input, fake replacement identity, or direct authored .alasset writes. The minimal empty Engine asset DB is test bootstrap, matching existing smoke initialization.

Threading/lifetime/serialization: test-only owner-thread CPU fixture; command implementation remains approved A, no production fields. Cleanup clears command history before SceneMgr/resources; no Editor/GPU session needed. No CMake source registration is authorized by this proposal alone.

Validation requested after approval:
- wrapper Build -targets NativeUIAuthoringSmoke (build-debug only).
- wrapper Invoke -resource Cpu -command_path <own-bin>/NativeUIAuthoringSmoke.exe -command_args <fresh manifest.tests>/m1-native-owner-<run>.
- Expect independent actual owner/lifetime assertions and exit0; any failure blocks M1. Rollback exact CMake hunk only; test source remains S3 owned.
Approval: 3bcdbd27; exact hash above verified before application. Provenance: manifest.tests/approved-glue/S3-IR-003-provenance.json. Target compiled 2026-12-04; first execution m1-native-owner-20261204-01 failed after 11 checks because the fixture omitted the physical Scenes parent directory required by the existing handler. Fixture correction and rerun pending; no lifecycle PASS.

## 2026-12-04 actual validation update

- IR002-B-negative compiled and actual wrapper CPU BuildAssetGraphSmoke m1-graph-negative-20261204-01 exit0 PASS.
- IR003 target compiled, but CPU-only Scene loading is unavailable by existing ResourceMgr policy. Failed receipts m1-native-owner-20261204-01 (11 checks, missing parent directory) and -02 (12 checks, CPU graphics_unavailable) retained. Domain fixture upgraded to real isolated Application owner; exact shared CMake patch unchanged.
- Actual wrapper Gpu execution m1-native-owner-20261204-03/report.json PASS 34 checks, including real owner lifecycle/Simulate/switch/reload/same-GUID replacement/destruction. No shared implementation changed beyond approved hashes. Source/binary checksum receipt will accompany final freeze.
- This behavior PASS alone does not release M1. The former theme-switch image FAIL was withdrawn after original PNG numerical review (see final correction below).

## Final M1 evidence correction / current checkpoint

- Original tool-preview-based missing-control FAIL is WITHDRAWN. Independent raw PNG review m1-raw-png-review-20261204-01.json proves controls present and fixed control ROIs byte-identical across themes. Integration independently verified the same raw bytes. No RHI/renderer or speculative cache/output changes retained.
- IR003 final native-owner-20261204-05 PASS38 with real Application/Gpu lock, including public HUD binding to actual Play instance, GUID/source isolation/exit invalidation plus lifecycle assertions. Earlier CPU-only proposals are superseded by the actual graphics fixture; exact shared CMake patch unchanged.
- Native HUD Editor workflow -17 and independent process -18 PASS; final saved-baseline Undo sync correction is one S3-owned WidgetEditor call. Native keyboard, Undo/Redo, clean/source tree agreement, save/reimport and cold reopen checked in Light/Dark. Menu window supplement and final full Debug -03 pending.
- Shared source/test/CMake hunks are exactly the five approved patches, independently verified using an isolated test Git index at m1-freeze-20261204-01; actual staging remains empty. Domain-only commit is pending. No M1 release claimed yet.

## Final approved-glue M1 domain gate

M1 domain acceptance PASS after combined actual receipts: native-owner05 PASS38, WidgetValidation08 PASS102, WidgetAuthoring03 PASS76, graph-negative01 exit0, public/native HUD17 + independent cold18, native PauseMenu19 + cold full-tree20, affected B1 raw/geometry/native assessment01, full wrapper build-debug03 exit0. Source/binary/glue provenance frozen at manifest.tests/m1-freeze-20261204-02.

Only S3-owned source/tests/docs enter the domain feature commit. Shared implementation/test/CMake hunks, managed presets and proposed-glue patch files are excluded. The approved patches remain available from Integration's committed approved-glue blobs; local proposal files are not part of the feature delivery. M2/M3 are not started in this checkpoint.

## S3-IR-004 · focused real WidgetEditor copied-publication lifecycle harness

Status: APPROVED and APPLIED exact temporary glue, approval 8bd01854. M1 REOPENED; M2 implementation held.
Domain source checkpoint: Test/WidgetEditorLifecycleSmoke.h/.cpp, namespace Ailu::Tests::WidgetEditorLifecycleSmoke.
Exact interface: bool Run(Editor::EditorApp &app, const std::filesystem::path &fresh_output, const std::filesystem::path &expected_project).

Shared target paths / owner: Editor/CMakeLists.txt, Editor/Inc/Automation/EditorTestHarness.h,
Test/EditorTestHarness.cpp, Editor/Src/EditorMain.cpp — Integration only.
Current local baseline is domain ab52b7b5 plus five already approved patches; no Animation/shared lifecycle bundle applied.

Requested minimal glue: add Test/WidgetEditorLifecycleSmoke.cpp to existing Debug-only EDITOR_TEST_HARNESSES;
add optional widget lifecycle output/project options to EditorTestHarness config; parse paired --widget-editor-lifecycle <fresh_output>
and --widget-editor-project <manifest.project>, reject conflicting lifecycle modes and require hidden-compat.
At existing after_update joined safe point, WaitForPendingRenderFrame then call the above Run exactly once; RequestExit and propagate false
as nonzero process status. Unsubscribe callback on completion/shutdown. No Animation implementation/AssetEditor/Scene/CMake target restructuring.
Integration will provide the exact applicable diff/hash for approval; this request alone authorizes no shared mutation.

Ownership/lifetime/threading/serialization: fixture creates real unattached WidgetEditor Probe subclass solely to observe existing virtual
OnOpen/OnClose and destruction. Earlier actual AssetRegistry listener closes, destroys, closes+destroys or closes+reopens the editor during
ResourceMgr::PublishEditedAsset's copied dispatch. Later listener proves dispatch continues. Repeated paired Open/Close verifies active publication
refreshes once and closed publication does not reopen/cache a source. No replacement publisher, direct internal lambda invocation, production
counter API or input delegate. Main-thread safe point, no Scene/render advancement, no serialized fields; real ResourceMgr owns fresh project assets.
Output must be a fresh direct child of native-ui manifest.tests and actual opened project must equal native-ui manifest.project.

Validation: wrapper Debug build targets WidgetAssetValidationSmoke, NativeUIAuthoringSmoke and Editor after CPU-window release;
CPU WidgetAssetValidationSmoke, Gpu NativeUIAuthoringSmoke, then a short Desktop hidden Editor lifecycle run using only native-ui project/runtime/session.
No complete GUI/screenshot suite rerun. Expected real copied-dispatch/repeated-open assertions PASS and exit0. No sanitizer/UAF-proof claim.
Rollback: remove only approved harness glue hunks; domain test and weak-token fix remain independently reviewable. Shared glue never enters domain commit.
Approval 8bd01854; committed blob Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan/approved-glue/S3-IR-004.patch.
SHA256 81ec4395ecdf1b0be1591f64e8b576dc3e32ca6bd1939d027e07cb301b8a0327 verified before apply.
Four shared files had empty prior diff; git apply --check and exact apply PASS. Provenance manifest.tests/approved-glue/S3-IR-004-provenance.json.
Actual target builds and default Debug exit0. Corrected CPU validation -02 PASS120; actual NativeUI owner -01 PASS42;
real WidgetEditor lifecycle -02 PASS69, natural exit0, own session removed/runtime restored. First fixture-only failures retained in progress.md.
No shared hunks staged; M1 re-review pending.

## S3-IR-005 · M2 runtime observation, real event lifetime and capture correlation

Status: APPROVED-for-local-validation and APPLIED exact combined IR005 (1923e45e); NOT_BUILT / NOT_RUN, not M2 PASS. User-requested STOPPED.
Baseline: domain 270b7c5a + exact six M1 patches. Native M2 headers/source are uncompiled checkpoint, no runtime success claimed.

### Exact domain interfaces (prepared on disk)

```cpp
// Editor/Inc/Automation/AutomationUIService.h
static void Register(EditorAutomationRegistry &registry, GameplayRunSession *session = nullptr);
static AutomationResult Snapshot(EditorAutomationContext &context, const AutomationObject &arguments,
                                 const SceneManagement::Scene *trusted_runtime_scene);
static AutomationResult AssertOne(EditorAutomationContext &context, const AutomationObject &assertion,
                                  const GameplayRunSession &session);
// Engine/Inc/UI/GameUI.h, native value definition in UI/WidgetObservation.h
Delegate<const GameUIObservationEvent &>::EventView GetObservationEventView();
// Editor/Inc/Automation/AutomationUIPreviewService.h
explicit AutomationUIPreviewService(EditorApp &app);
void Register(EditorAutomationRegistry &registry);
void Tick();
void Shutdown();
```

Snapshot has NO default/null-scene fallback. Null/stale trusted scene returns not_ready; public outside-run ui.inspect resolves its actual owner explicitly.
Args: max_items default64/range1..128; widget_handles optional array max128 of exact u32 index/generation; max_elements default128/range1..1024,
1024 total element budget. Empty whitelist selects none; malformed/duplicate/stale/wrong-scene handles are errors, never a wider query.
Returned domain: available/reason/diagnostics/truncated/widgets. Each widget carries handle, origin asset GUID/edit+published revisions, ownership/layer,
blocking/visibility, actual viewport/scaler and bounded elements. Each widget owns its completed layout_revision/frame_index/layout_ready.
There is NO min/max/synthetic domain stamp. Semantic fields remain readable while geometry is not_ready; stale rects are omitted/null.
Layout-dependent assertions/captures must match explicit widget tokens, not an aggregate clock.

Native GameUIObservationEvent is a value: source GameUIElementHandle; scene GUID plus internal scene_instance_id for owner validation (not a public selector);
receipt_id, layout_revision, frame_index, type, route, layout_ready. Actual Button click bridge emits only with subscribers; no permanent JSON/event queue.
It captures weak channel/widget plus value identities, never raw Scene/service this. route differentiates native pointer/submit; semantic Interact returns
its actual synchronous receipt (not a queued/next-step claim). Render/Scene/UI advancement is never called from an RPC to manufacture readiness.

### Requested shared hunks / owner

1. Editor/Src/Launcher/EditorAppProjectHandoff.cpp: pass _gameplay_session.get() to the existing UI Register call. Own preview service is created only
   after Application/UI readiness, registered in existing registry, Tick from existing owner update hook and Shutdown before UI/graphics teardown.
   Editor/Inc/EditorApp.h adds only Scope<AutomationUIPreviewService> plus forward declaration; no new global registry/singleton.
2. Engine/Inc/Gameplay/GameplayRunSession.h + Engine/Src/Gameplay/GameplayRunSession.cpp : expose a narrow trusted RuntimeScene
   accessor with existing weak lifetime/instance checks; own the native UI event view/token for a successful run and invalidate per-run weak token BEFORE
   unsubscribe on stop/cancel/fail/scene loss/failed start/destruction. Filter both actual Scene instance identity and GUID, retain bounded earliest128
   events with visible truncation. Record true current run step. Keep legacy 2D normal/payload unchanged; add domain/sequence/data only compatibly.
   Minimal typed UI data may be an optional copied GameUIObservationEvent on GameplayEvent, or the existing owner-approved typed extension; no second queue.
3. Editor/Src/Automation/AutomationGameplayService.cpp (+header only if necessary): domains.ui opt-in Snapshot call with this run's actual Scene;
   old response unchanged when domains omitted. Strict domains/max_items/handles. UI assertions in existing assertions array call AssertOne;
   return its passed/message/code within normal failure aggregation. Types: ui_widget_visible, ui_text_equals, ui_value_near, ui_focus,
   ui_layout_valid, ui_event_occurred. UI assertions require run/scene/step identity; value comparator finite+tolerance+normalized units;
   layout_valid requires exact widget layout/frame, no truncation. Event assertion reads the same bounded native event queue and sequence, never visual inference.
4. Editor/Inc/Automation/ViewCaptureService.h + Editor/Src/Automation/ViewCaptureService.cpp and existing gameplay.capture glue: associate selected full widget
   handles with source asset and REAL completed layout/frame metadata sampled at the captured rendering boundary. Do not copy request-time stamps onto
   a later PNG. Capture frame and last layout frame are distinct for cached unchanged widgets. If correlation cannot be verified, report not_ready/stale
   or fail the association, do not claim layout-matched capture. No renderer/RHI mutation is requested. Domain preview service separately owns its cloned
   Widget/output and uses existing UIManager normal offscreen widget submission + ImageCaptureService after the joined natural boundary, with strong RT retention to completion.
5. Test/CMakeLists.txt: new EXCLUDE_FROM_ALL GameUIObservationSmoke with own Test/GameUIObservationSmoke.cpp; reuse NativeUIAuthoringSmoke support source
   list minus its main, existing configure/dependency staging helper. No automatic test without fresh artifact path, default target or SDK changes.

The list above specifies the minimal requested owner edits; Integration supplies the exact applicable patch/hash. No proposal alone authorizes applying it.
Verified runtime implementation path is Engine/Src/Gameplay/GameplayRunSession.cpp; no other domain implementation bundle is required.

### Lifetime / thread / serialization / validation / rollback

All collection/interaction on UI owner main thread; copied values only, no borrowed UI pointers in async consumers. Origin asset Ref, source asset,
working copy, preview clone and live instance remain independent. Preview sessions bounded and unregister/cancel before UI shutdown; capture retains
its own RT until readback completion. No persisted schema, Widget generation, authored GUID or asset format change.

Batch remaining M2 domain implementation/tests before compilation. Minimum new fixture covers layout-not-ready and invalidation, bounded/stale generation,
actual scaled geometry/clip/text/focus, two instances/preview isolation, native routed click/disabled/occlusion/blocking, real event attach/detach;
mandatory changed-UI GameUIInputScalingSmoke/GameUIRuntimeSmoke regressions. Public own Editor/MCP verifies snapshot/assert and three required real preview
PNGs plus one desktop input path, with actual capture-frame identity. No repeat of unaffected M1 GUI suite. Compile only build-debug via wrapper; native
resource locks mandatory. Rollback exactly approved IR005 shared hunks and domain feature checkpoint; no glue in domain feature commit. Approval, hash,
provenance and actual M2 receipts pending.

IR005 interface clarification from Integration: GameplayRunSession RuntimeScene() const returns const Scene* only for current actual active identity;
EventsTruncated() const and IsUIObservationEnabled() const are booleans. GameplayEvent extends with _domain, _sequence and
optional<UI::GameUIObservationEvent> _ui_event, retaining the one earliest128 queue. UI observer is explicitly opt-in through
new gameplay.start observe_domains:["ui"]; old runs do not subscribe or incur new queue occupancy. Snapshot domains.ui never enables observation.
AssertOne normal results are Ok({passed,message,code}); malformed/stale/not_ready/truncated data returns Fail. step_index matches status (zero valid).
UI assertion identity also checks the supplied scene_revision against status. Shared capture may need a narrow Application after-render owner hook
(header/source Integration-exclusive); this is a proposed extension to the listed files, only exact approved shared patch may be applied.

Preview hook correction from source audit: normal UI Record does not apply viewport projection, whereas existing RecordWidgets does.
Preview uses an isolated registered Widget with existing game-output render role (not a GameUIService live instance), avoiding new content-scale policy.
Tick must be invoked at the natural after-render owner hook for the current prepared frame, joins pending submission, then uses RecordWidgets +
ImageCaptureService in order on its private RT. It rejects/waits if the widget completed frame differs from current frame; never calls Prepare/Tick/
RenderFrame to manufacture that state. No Renderer/RHI edit. Offscreen probes are labeled surface coordinates; no fake OS window mapping.

## 停止时真实状态 · 2026-12-05

S3-IR-005已按唯一combined committed bytes精确应用，审批1923e45efb00c770fa63cf2bd405fccafb4eae02，
SHA25694d9495c8a7001e8355ac2c5680c0203854315c3f260a006f853fef8cf5d7aad；provenance在manifest.tests/approved-glue/S3-IR-005-provenance.json。
无中间patch应用，未编译/运行。原10+新增9=19shared hunks均保留未暂存。用户要求安全停止，后续以HANDOFF-20261205.md为准，
不得把APPROVED-for-local-validation当M2 PASS，不因Integration后续消息自动恢复。

### IR005 domain refinement during explicit 2026-12-05 resume

No shared patch change requested or applied. All 19 shared file raw hashes still match the approved handoff bytes.
Public exact layout assertions exposed a domain clock defect: unchanged Widget Update replaced frame_index even while layout_revision stayed fixed.
Widget now retains first completion frame for that input revision and separately proves current-frame completed preparation via HasCurrentFrameLayout.
Preview requires that current-frame proof before RecordWidgets/readback, records capture frame separately, and retains the exact layout-version token.
Shared ViewCapture already distinguishes application/render frame from layout_frame_index and accepts completed layout frame <= application frame.
No shared-call signatures, serialization fields or Renderer/RHI were changed. Integration owns the eventual long-term architecture documentation:
record stable layout-version tokens, independently current prepared/render/readback frames, and explicit persistent ui.inspect owner outside-run.
Run Snapshot(null) remains not_ready; it does not broaden into persistent/global selection.

### S3-IR-006 · actual RuntimeScene revision projection

APPROVED by Integration3dc989183eab46281b650881d3207f2a3168f3a9, exact committed approved-glue/S3-IR-006.patch.
SHA256 d6e473a1efe5b837c225acae064e205039cda955a0888ebc36156306ea66376d; applied once after exact before hash validation.
Only shared Editor/Src/Automation/AutomationGameplayService.cpp; raw a42fd6d549886558fc29a29532f48da4ff01379d496f8c04e75c25170cc5c73b
becomes d5aabc5969af66d75ff2f4b376d17720ca2ce0638cc9eb15a077b8084f137aa6. Existing19paths, now8patches. Excluded from domain commit.
BuildStatus/snapshot and generic value_within(scene_revision) use valid actual RuntimeScene revision, historical status remains when inactive.
Domain AssertOne independently checks actual Scene revision. Same-step real public Lua callback/public snapshot/assert regression PASS in
manifest.tests/m2-review-public-20261205-01/report.json, native revision/DownScene/capture regressions PASS32; necessary Editor/smoke Debug PASS.
Provenance approved-glue/S3-IR-006-provenance.json. This closes owner validation of IR006; final independent review remains Integration-owned.
