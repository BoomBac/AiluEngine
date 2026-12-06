# S2 integration requests

## Scope / baseline

Owner: Integration Agent. S2 worktree HEAD at request creation: `8d2c21e76ddc79e884db0fac4dba8d3e88bbd0e2`.
All requests below are **PROPOSED**, not approval. User selected the shared-commit delivery route on 2026-12-04; this is not approval of the diff and no shared SHA has been supplied. No shared file or temporary glue has been modified/applied.
The proposed domain API is implemented in `Editor/{Inc,Src}/Automation/AutomationAnimationService.*` and
`Engine/{Inc,Src}/Animation/AnimationAuthoring.*`. Native tests: `Test/AnimationAuthoringSmoke.cpp`.
M1 cannot PASS until the approved shared context and all required behavioral/build/Editor checks pass.

### S2-IR-001 — public asset.create / service registration / smoke targets

Status: PROPOSED

Target files / owner: Integration owns `Editor/Src/Automation/AutomationContentService.cpp`,
`Editor/Src/Launcher/EditorAppProjectHandoff.cpp`, `Test/CMakeLists.txt`.

Current evidence: ContentService schema limits kinds and dispatches VFX only; no S0 animation stub exists.
Engine and Editor existing CONFIGURE_DEPENDS glob discover the new domain source/header files without changes to their CMake files.
The explicit Test target below is new and requires approval. ContentService is also compiled into VfxAuthoringSmoke, so its new direct
service reference requires the service source there (inherited by VfxRuntimeAutomationSmoke).

Minimal proposed diff (context from the actual baseline):

```diff
--- a/Editor/Src/Automation/AutomationContentService.cpp
+++ b/Editor/Src/Automation/AutomationContentService.cpp
@@
 #include "Automation/AutomationVfxService.h"
+#include "Automation/AutomationAnimationService.h"
@@
-                kind_param._enum_values = {"script", "sprite", "material", "prefab", "texture", "input_action", "widget", "vfx"};
+                kind_param._enum_values = {"script", "sprite", "material", "prefab", "texture", "input_action", "widget", "vfx",
+                                           "animation_clip", "animation_controller", "blend_space"};
+                desc._input_schema.AddParam("animation", "Animation body: FPS sprite sequence, named controller, or existing 1D/2D blend samples.",
+                                            EAutomationValueType::kObject);
@@
             if (kind == "vfx") return AutomationVfxService::Create(context, arguments);
+            if (kind == "animation_clip" || kind == "animation_controller" || kind == "blend_space")
+                return AutomationAnimationService::Create(context, arguments);
--- a/Editor/Src/Launcher/EditorAppProjectHandoff.cpp
+++ b/Editor/Src/Launcher/EditorAppProjectHandoff.cpp
@@
 #include "Automation/AutomationVfxService.h"
+#include "Automation/AutomationAnimationService.h"
@@
                 AutomationContentService::Register(_automation_service->Registry());
+                AutomationAnimationService::Register(_automation_service->Registry());
--- a/Test/CMakeLists.txt
+++ b/Test/CMakeLists.txt
@@
-    Automation/AutomationVfxService Automation/AutomationContentService Automation/AutomationAssetService
+    Automation/AutomationVfxService Automation/AutomationAnimationService Automation/AutomationContentService Automation/AutomationAssetService
@@
 add_test(NAME VfxSimulationSmoke COMMAND VfxSimulationSmoke)
+# S2 native authoring smoke: requires a fresh manifest.tests child directory argument.
+add_executable(AnimationAuthoringSmoke EXCLUDE_FROM_ALL AnimationAuthoringSmoke.cpp)
+ailu_configure_test_target(AnimationAuthoringSmoke)
+add_custom_command(TARGET AnimationAuthoringSmoke POST_BUILD
+    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AnimationAuthoringSmoke>"
+    COMMAND ${CMAKE_COMMAND}
+        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
+        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
+        "-Dconfiguration=$<CONFIG>"
+        "-Ddestination=$<TARGET_FILE_DIR:AnimationAuthoringSmoke>"
+        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
+    VERBATIM)
+add_dependencies(ailu_test_targets AnimationAuthoringSmoke)
```

The second, domain-owned fixture is now concrete: `Test/AnimationAutomationSmoke.cpp` (no shared files modified).
It invokes the actual asset.create public route and spawns the same owned executable for a new-process handler load check.
Add this exact target after the existing vfx_authoring_sources reuse block (the list already includes AnimationService via the hunk above):

```diff
--- a/Test/CMakeLists.txt
+++ b/Test/CMakeLists.txt
@@
 target_sources(VfxRuntimeAutomationSmoke PRIVATE ${vfx_authoring_sources})
+add_executable(AnimationAutomationSmoke EXCLUDE_FROM_ALL AnimationAutomationSmoke.cpp)
+target_sources(AnimationAutomationSmoke PRIVATE ${vfx_authoring_sources})
+ailu_configure_test_target(AnimationAutomationSmoke)
+add_custom_command(TARGET AnimationAutomationSmoke POST_BUILD
+    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Engine>" "$<TARGET_FILE_DIR:AnimationAutomationSmoke>"
+    COMMAND ${CMAKE_COMMAND}
+        "-Dpackages_directory=${AILU_EXT_PACKAGES_DIR}"
+        "-Dpix_directory=${ENGINE_ROOT_PATH}/Ext/pix"
+        "-Dconfiguration=$<CONFIG>"
+        "-Ddestination=$<TARGET_FILE_DIR:AnimationAutomationSmoke>"
+        -P "${CMAKE_SOURCE_DIR}/Scripts/cmake/CopyMissingRuntimeDependencies.cmake"
+    VERBATIM)
+add_dependencies(ailu_test_targets AnimationAutomationSmoke)
```

Native smoke: 3-frame Clip/controller evaluator/AnyState/trigger/exit-time/events/blend weights/names/remap/invalid-input/documents/artifacts.
Automation smoke: public kinds, actual Save/Load handlers, stable GUID/typed references, read-only rejection, invalid creation no residue,
patch edit+published conflict/dirty rejection/candidate atomicity, caller operation-container preservation, SpriteClip/BlendSpace modifications,
Animator descriptor writers and new-process reopen. No Scene transaction/Prefab/GPU/visual PASS is implied by its source.
Run both only through wrapper Cpu with separate fresh manifest.tests child directories. Both target executions remain NOT_RUN until approved.
Also update the two existing asset.create description strings to list the three animation kinds; no recipe expansion.
Domain body/operations are documented in `m1-authoring-api.md`; public method names are `animation.inspect`, `animation.validate`, `animation.patch`.
`Register` installs only its Animator descriptor with existing registry semantics. Creation remains safe-write;
inspect/validate read-only; patch destructive-write/Edit, requires edit and published revisions, rejects dirty assets, publishes a fresh candidate;
then caller uses existing `asset.save` with the new edit revision. No automatic save, Undo claim, new registry or runtime JSON format.
Runtime authoring edits take effect on the next Play-session clone; no same-GUID immediate hot-reload claim.

API / lifecycle / threading / serialization: main-thread-only authoring, copied candidates, existing asset handlers and stable GUIDs;
no runtime or persistent structure changes. M1 native test covers actual Controller evaluation, event boundaries, BlendSpace weights,
reference/name/finite/index rejection, rename/delete remapping, documents and clip artifacts.

Test commands / expected: wrapper Build -targets AnimationAuthoringSmoke, wrapper Invoke -resource Cpu with a fresh tests/m1/native-* directory;
wrapper Build -targets Editor Test VfxAuthoringSmoke VfxRuntimeAutomationSmoke; existing Test --animation-tests / --automation-security-tests;
wrapper locked Editor/MCP creates all three kinds, validation/patch conflict checks, binds Animator through scene transactions, saves/reopens.
Then wrapper default Build (internally build-debug). The AnimationAutomationSmoke target above supplies production Automation behavioral coverage; Editor/native input and Scene/Prefab acceptance remain separate.

Rollback / dependencies: revert only these shared hunks; domain branch remains unreachable from public dispatch, no asset format migration.
Approval / approved SHA or patch hash: none.
Local validation receipts: no glue applied; new target NOT_RUN pending approval.
Integration resolution: pending owner review; choose one reproducible shared commit or hashed temporary patch per protocol.

### S2-IR-002 — AssetEditor publication lifecycle notification

Status: PROPOSED

Target files / owner: `Editor/Inc/Editors/AssetEditor.h`, `Editor/Src/Editors/AssetEditor.cpp` (shared; Integration).
Evidence: animation editors cache raw object pointers and subscribe only to ResourceMgr reload callbacks through AssetEditor.
`PublishEditedAsset` swaps `_p_obj`, retires the old owner and notifies AssetRegistry publication, without a reload callback.
Patching a clean open asset therefore requires the existing Editor to refresh before the retired object is released.

Minimal proposed diff (existing owner/destructor and close path; no UI geometry/theme changes):

```diff
--- a/Editor/Inc/Editors/AssetEditor.h
+++ b/Editor/Inc/Editors/AssetEditor.h
@@
             u64 _asset_reload_listener_id = 0u;
+            u64 _asset_published_listener_id = 0u;
--- a/Editor/Src/Editors/AssetEditor.cpp
+++ b/Editor/Src/Editors/AssetEditor.cpp
@@
 #include "Assets/Asset.h"
+#include "Assets/AssetRegistry.h"
@@
         AssetEditor::~AssetEditor()
         {
+            if (_asset_published_listener_id != 0u)
+                ResourceMgr::Get().GetMutableAssetRegistry().RemovePublishedListener(_asset_published_listener_id);
@@
             _asset_reload_listener_id = ResourceMgr::Get().AddAssetReloadedListener(
                 [this](Asset *reloaded_asset) { HandleAssetReloaded(reloaded_asset); });
+            if (_asset_published_listener_id != 0u)
+                ResourceMgr::Get().GetMutableAssetRegistry().RemovePublishedListener(_asset_published_listener_id);
+            _asset_published_listener_id = ResourceMgr::Get().GetMutableAssetRegistry().AddPublishedListener(
+                [this](const AssetPublishedEvent &event)
+                {
+                    if (_asset == nullptr)
+                        return;
+                    const auto handle = ResourceMgr::Get().GetOrCreateAssetHandle<Object>(_asset->GetGuid());
+                    if (handle._index == event._asset._index && handle._slot_generation == event._asset._slot_generation)
+                        HandleAssetReloaded(_asset);
+                });
@@
         void AssetEditor::Close()
         {
+            if (_asset_published_listener_id != 0u)
+            {
+                ResourceMgr::Get().GetMutableAssetRegistry().RemovePublishedListener(_asset_published_listener_id);
+                _asset_published_listener_id = 0u;
+            }
```

Owner decision: all asset editors or only the three animation asset types? Prefer restricting the subscription to animation types for this request,
since other editors' working-copy semantics have not been audited by S2. Insert a type condition around subscription if Integration selects this option.
Also avoid re-subscribing the existing reload listener on repeated Open(same_asset); current Open already has this unrelated leak risk.

Impact: synchronous owner-thread notification at existing publication boundary; no worker UI calls, no second global state, no serialization changes.
Domain patch rejects dirty assets before publication; clean editors reload from the new snapshot, retaining the same Asset/GUID.
Tests: open each domain editor, patch a clean candidate, inspect and save without changing unrelated names/references; dirty patch rejects;
close editor, patch again and repeated open/close under ASan/Debug if available; no stale callback/UAF. Editor visual and input are separate evidence.
Rollback: remove only these listeners/field; then keep public animation.patch unregistered until an equivalent lifecycle fix is integrated.
Approval / SHA / hash: none. Local glue: none. Integration resolution: pending.

### S2-IR-003 — animation preview mesh build-only dependency

Status: PROPOSED

Target files / owner: `Engine/Src/Assets/AssetHandlers.cpp`, `Engine/Src/BuildPipeline/BuildAssetGraph.cpp` (shared; Integration).
Evidence: Clip Save writes `_preview_mesh_guid` as runtime at AssetHandlers.cpp:2709-2710;
BuildAssetGraph adds separate body PreviewMesh build-input and header runtime edges; the build-input edge does not cancel the runtime requirement.

Exact new-save hunk:

```diff
--- a/Engine/Src/Assets/AssetHandlers.cpp
+++ b/Engine/Src/Assets/AssetHandlers.cpp
@@
     if (!doc._preview_mesh_guid.IsEmpty())
-        doc._header._dependencies.push_back(AssetDependency{doc._preview_mesh_guid, EAssetDependencyType::kRuntime});
+        doc._header._dependencies.push_back(AssetDependency{doc._preview_mesh_guid, EAssetDependencyType::kBuild});
```

Existing-document graph correction: **the original Clip-branch insertion draft is superseded by Integration review**.
CollectDocumentReferences runs before AddHeaderReferences, so lowering a not-yet-added header edge in the Clip branch cannot fix the later runtime header edge.
Integration will instead classify only AnimationClip header-origin references matching an already-collected PreviewMesh/kBuildInput edge inside AddHeaderReferences.
Keep independently collected Skeleton/SpriteFrames runtime edges, even if their GUID happens to match preview identity. No source document rewrite/GUID migration.
Both collector entry points and actual package-required closure need separate runtime checks. Final exact shared diff/SHA comes from Integration; do not apply the old draft.
Test: existing BuildAssetGraphSmoke plus a native fixture with legacy runtime preview header; preview-only mesh must not be runtime required,
while skeleton and Sprite/Texture/Controller/BlendSpace closure stays required. S2 cannot claim M1 closure PASS without this test.
Rollback: revert these two local hunks; old cook behavior restored; no format migration or artifact payload change.
Approval / SHA / hash: none. Local glue: none. Integration resolution: pending.

## Review coordination — 2026-12-04 (no shared SHA supplied yet)

Integration ownership moved to chat `01a24117-c99d-7863-9dda-89df4b0fa64b`; user authorized S2 to message Integration directly.
Review requirements were received through chat; S2 did not read another Agent worktree.
The shared-commit route remains selected. No draft glue is applied and no request is self-approved.

For IR002, Integration will scope publication handling to Clip/Controller/BlendSpace or explicit opt-in, cache the stable asset handle only after Open succeeds,
and deduplicate published/legacy reload callbacks by published revision. External patch makes the asset dirty; dirty status must not suppress cache refresh.
Repeated Open(same asset), Open failure, Close and destructor need symmetric listener cleanup. WidgetEditor working-copy behavior must remain unaffected.

S2 domain fixtures in preparation (NOT_RUN):

- AnimationAutomationSmoke: new-save header PreviewMesh=kBuild, distinct Sprite refs=kRuntime, identity/typed refs stable across two actual handler saves.
- AnimationEditorLifecycleSmoke: actual three editor caches/Controller working copies after clean public patch, native Save/reopen, real dirty edit then patch rejection,
  plus base AssetEditor observer counts for reload de-duplication/repeated Open/Close/failure/destruction. Report the two oracle scopes separately.
- Proposed safe invocation: bool Ailu::Tests::AnimationEditorLifecycleSmoke::Run(Editor::EditorApp &, const std::filesystem::path &fresh_output, const std::filesystem::path &expected_project),
  called only in initialized real Editor on its owner-thread stable update boundary, under wrapper Desktop/Gpu ownership.
  Test source is in Test; any CMake/harness hook is Integration-owned. No production test method or alternate registry is added by S2.

New-save fixture uses real registered SkeletonMesh metadata solely for PreviewMesh identity/header classification; it does not claim renderability/import/Cook.
Existing handler emits duplicate dependency GUIDs if several sprite frames reuse one Sprite; distinct-frame regression does not cover that independent issue.
Integration has been notified for a scope decision; S2 has not modified the shared handler.
### S2-IR-004 — real Editor lifecycle fixture hook / narrow test-access scope

Status: PROPOSED for shared harness/source hook; BlendSpace header test-access scope APPROVED by Integration document commit 3bcdbd27dae13af4d3cb821b34fa63969afe35e3. Shared source SHA remains pending.

Targets / owner: `Editor/CMakeLists.txt`, existing `Editor/Inc/Automation/EditorTestHarness.h`, `Test/EditorTestHarness.cpp`,
`Editor/Src/EditorMain.cpp` invocation/options plumbing are Integration-owned. S2 owns the new `Test/AnimationEditorLifecycleSmoke.h/.cpp`.
Do not add a second app/bootstrap/test registry; no new production Automation test method.

Exact CMake source addition to the existing Debug acceptance-harness source list:

```diff
--- a/Editor/CMakeLists.txt
+++ b/Editor/CMakeLists.txt
@@
-    "${CMAKE_SOURCE_DIR}/Test/VfxPreviewLifecycleSmoke.cpp")
+    "${CMAKE_SOURCE_DIR}/Test/VfxPreviewLifecycleSmoke.cpp"
+    "${CMAKE_SOURCE_DIR}/Test/AnimationEditorLifecycleSmoke.cpp")
```

Invocation contract: `bool Ailu::Tests::AnimationEditorLifecycleSmoke::Run(Editor::EditorApp &, const std::filesystem::path &fresh_output, const std::filesystem::path &expected_project)`.
The shared existing harness must call it on its owner-thread stable update boundary, after the isolated project/Automation/UI initialization;
propagate false to the existing harness exit result. Require a fresh output directory under the runner-selected task manifest.tests and strict equality with its explicit manifest.project.
No Scene/render advancement, capture, fake input or implicit runtime setup. Run only with wrapper Desktop/Gpu resource ownership.
EditorMain/options must use the same existing test-mode guards and reject incompatible lifecycle modes; Integration chooses that exact plumbing.

Test access: the two Animation* domain headers are already allowlisted. S2 proposes only a guarded friend declaration in
`Editor/Inc/Editors/BlendSpaceAssetEditor.h` for the same Debug-harness accessor, so the fixture can inspect the actual cached `_blend_space`.
This header is absent from the literal Animation* glob. Integration explicitly approved only this test namespace/Debug friend delta in 3bcdbd27dae13af4d3cb821b34fa63969afe35e3; S2 now maintains it in the domain test commit. No shared CMake/harness write permission is implied.
No runtime fields, listener counters, serialization or control geometry changes are needed in the three domain headers.

Review semantics received from Integration: same-asset Open is idempotent and must not call OnOpen/OnClose or lose the working copy;
publication/reload revision de-duplication is exact once; dirty post-publication must still refresh; close/destruction expires a weak guard before unregister,
including callbacks already copied for dispatch. A Probe subclass supplies base-notification counts; real domain caches/content are checked separately.
Tests will not claim actual three-domain callback counters, visual appearance, native mouse/keyboard acceptance or general UAF proof from one successful run.

Expected validation: build the existing approved Debug Editor/harness target after shared commit; wrapper-owned real Editor run writes structured report.json.
Verify three types: clean patch -> fresh actual cached pointer/working copy -> native Save/reopen; dirty patch reject without loss;
ordinary reload once; repeated Open/Close; failed open; post-close/destruction publication; already-copied callback invalidation.
Rollback: remove shared hook/source entry and the guarded domain test friends; public animation behavior is unaffected.
Approval / SHA / glue: no SHA supplied, no temporary glue. M1 stays BLOCKED until all required oracles execute and pass.
Integration clarified Open semantics: repeated Open(same Asset) is idempotent success, does not call OnOpen/OnClose and preserves existing working copies.
A new/switching Open that fails OnOpen must clean up; same-asset idempotence is not used to simulate OnOpen failure.
Shared listener closures capture per-Open weak guards, invalidated before close/destructor unregistration, protecting copied pending-dispatch callbacks.
S2 fixture includes a temporary earlier registry listener that closes/destroys its own Probe during publication so this copied-callback path is exercised.

The approval document SHA is provenance for the narrow domain header ownership only. It is not a shared implementation SHA and has not been cherry-picked.
## Explicit runner project revision

Integration confirmed its own environment is `.../ai-native-gameplay-20261204/integration-shared/project` with tests at its parent.
The fixture no longer hardcodes native-animation as the only valid running Editor. The three-argument Run receives expected_project from the trusted runner's
current task manifest.project, strictly matches CurrentProject.RootDirectory and records expected/actual project plus derived tests root in report.json.
The paired shared CLI flags are `--animation-editor-lifecycle <fresh_output>` and `--animation-editor-project <manifest.project>`; Integration requires both or neither.

Expected project must be absolute, exist, and canonically match the standard fixed suite layout
`F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/<single-lowercase-task-name>/project`.
Derived allowed tests root is exactly that project's parent. Canonical fresh_output must be a new strict descendant of that root, outside the project source tree;
paths in another task, outside this suite, through an escaping existing junction, or already existing outputs are rejected before test asset writes. A mismatched CurrentProject is rejected before even creating the report output directory.
This supports each runner's isolated project without permitting an arbitrary project or borrowing the S2 project's runtime/MCP.
Integration will drain an already-pending render frame at its shared safe point without advancing Scene/render.
No new compilation or execution is claimed for this guard revision; new runtime evidence still awaits the shared implementation SHA.
## Explicit CPU smoke test-root revision

Integration requested isolated execution of the two S2 CPU smokes in its own task. Both now accept optional `--expected-tests <manifest.tests>`;
without the flag the original native-animation task-root default is preserved. Flag and run path can appear in either order; duplicate/missing/unknown options reject.
The explicit expected root must be absolute, exist and canonically name the fixed suite's single lowercase task-name directory.
The canonical run is confined strictly below that root, cannot equal it, and cannot enter the task's top-level project source subtree.
Authoring requires a fresh run. Automation reload requires an existing completed authoring fixture (expected.json) and a fresh reload-process directory.

Automation always passes `--expected-tests` with the same already-validated canonical root to its owned --reload child, including when the parent used its default.
Path arguments are quoted for CRT spawn; stdout records expected_tests/run_root/mode for auditable runner receipts. No SDK/global/runtime registration changes.
No new build/run is claimed; Integration can add this domain test revision after its unrelated shared targets complete.
### S2-IR-005 — normal EventKind reflection/codegen

Status: APPROVED for domain header + normal private wrapper codegen by Integration chat 01a24117-c99d-7863-9dda-89df4b0fa64b (2026-12-04).
No global CMake/serializer/registry source edit requested or applied by S2.

Production failure evidence: integration-shared/m1-shared-20261204-01/animation-authoring.log fails at check 68 (original Clip document kind oracle);
actual saved Animation/{Idle,Run,Attack,PreviewDependency}.alasset have `_kind: {}`. EAnimationEventKind lacked AENUM/StaticEnum specialization;
generic enum serialization returned early when reflection was null, and prior reads left the default Cosmetic kind. This is not a fixture tolerance issue.

Domain change: Engine/Inc/Animation/AnimationEvent.h includes the normal generated header and marks the existing enum AENUM.
Keep u8 values Gameplay=0/Cosmetic=1, native structures/evaluator/event IDs and binary artifact layout unchanged.
Normal generated outputs are Engine/Inc/Animation/generated/AnimationEvent.gen.h/.cpp; never hand-edit them.

Provenance: S2 private wrapper Configure first failed because newly declared source-tree generated outputs did not yet exist.
Then wrapper Invoke of the same worktree's prebuilt AiluHeadTool bootstrapped the normal generator outputs;
wrapper Configure + Build -targets ailu_reflection_codegen completed exit0. No Engine/Editor compilation or full build.
Logs/receipt: native-animation/m1/event-kind-repair/codegen*.log and codegen-retry-receipt.json.
AHT SHA256: 6BB963C73B967175EA9AEAE25EFD168CAC19FCA040B71DEDCD8A401D0AFBC882.

Tests preserve the original failing Clip oracle and add real canonical string/two-kind document/artifact and missing-field checks.
A successful codegen is not a serializer/runtime PASS. Integration must compile/run the corrected combination.
Rollback: revert the domain AENUM/include + generator outputs together; do not leave the template specialization declaration without its generated object.
No asset document version or artifact version bump: the intended enum field and binary u8 layout already existed; correct metadata now makes the existing string serializer usable.

### S2-IR-006 — AnimationEventDocument legacy empty-kind compatibility

Status: APPROVED scope; implementation owned by Integration, candidate reported implemented but not yet compiled/released.
Target files: Engine/Inc/Assets/AssetDocument.h (local Deserialize declaration), Engine/Src/Assets/AssetDocument.cpp (implementation).
No S2 shared-file edit or temporary glue.

Required behavior (Integration confirmed): canonical kGameplay/kCosmetic strictly map; missing _kind retains the prior default;
only historical empty object _kind:{} explicitly defaults to Cosmetic. Nonempty objects, unknown strings and other wrong JSON types reject.
No inference from event_id/hash/GUID: historical Gameplay identity has already been destroyed and cannot be recovered.
No blanket change to SerializerWrapper or JsonArchive, no disk rewrite/new persistent format.

Existing helpers: JsonArchive::IsCurrentNodeObject plus GetCurrentObjectKeys identify only an empty object while positioned at _kind;
HasField retains missing-field semantics. Production Vector<AnimationEventDocument> uses SerializerWrapper's Deserializable hook.
Direct JsonArchive >> a non-Object event struct traverses reflected properties and does not call that custom hook: legacy regression must use the production wrapper
or full AnimationClipAssetDocument/handler path, not a misleading direct-struct read.

S2 prepares positive missing/empty-object and strict negative fixtures while preserving the failed original Clip/document and independent cold-child oracles.
After shared combination, run them with real handlers. Do not treat newly rejected legacy Clip assets as a compatibility PASS.
Rollback: Integration reverts document-local handling; if reverting domain reflection too, retain the original failure record rather than weakening expectations.

### S2-IR-007 — release the existing Clip library at runtime teardown

Status: APPROVED through Integration chat 01a24117-c99d-7863-9dda-89df4b0fa64b (2026-12-04); shared call pending its released commit.

Confirmed evidence: `integration-shared/m1-shared-20261204-02/cold-debug-02/cdb.log` shows the actual cold child AV at process exit:
AnimationClipLibrary::s_clips dynamic atexit destructor -> map/shared_ptr<AnimationClip> destruction -> Clip HeapVector release after allocator shutdown.
This supersedes the earlier unresolved bootstrap-versus-shutdown question. It does not independently prove the Editor AV has the same cause.

Domain paths / minimal diff:

- `Engine/Inc/Animation/Clip.h`: add public static `AnimationClipLibrary::Clear()`.
- `Engine/Src/Animation/Clip.cpp`: implement only `s_clips.clear()`; no Get/Add/name-cache semantics change, new manager or weak ownership.
- `Test/AnimationAuthoringSmoke.cpp`: allocate actual event HeapVectors, drop caller owner, assert library holds it, Clear releases last owner,
  repeated Clear is empty and same-name re-add works/releases. CPU Automation and real Editor fixtures do not call Clear to mask product cleanup.

Integration-owned real path / minimum shared change:
`Engine/Src/Framework/Common/ResourceMgr.cpp`, `ResourceMgr::ReleaseRuntimeResources`: call `AnimationClipLibrary::Clear()` at the official drained cleanup point,
before allocator shutdown and while dependent runtime assets are still valid. Integration owns exact placement and include reuse.

Ownership/lifetime/threading: the existing library is a static strong owner independent of ResourceMgr maps; Clear releases that owner while allocator pages live.
The owner must first stop/drain asset/import jobs and other users, as for existing runtime resource cleanup. This adds no worker call, queue, lock or live mutation API.
No persistent asset layout, GUID, serializer, event-kind values or evaluator changes. Data flow remains handler Load -> existing library cache; cleanup now empties it.

Validation: minimal native oracle, real cold parent/child normal process exit, real Editor lifecycle report plus successful process shutdown, then current M1 Debug gate.
No new compilation was started in S2 during Integration/S1's build window. Rollback: revert the shared call and domain API/test together, retain failing exit evidence.
No temporary glue was applied. Shared provenance/validation_context will be recorded when Integration releases its source commit.
Known follow-up: AddClip still keeps the first snapshot for a name; same-name live reload/cache replacement semantics are unchanged and not claimed here.


## Approved shared bundle provenance · 2026-12-04

Integration coordinator `01a24117-c99d-7863-9dda-89df4b0fa64b` explicitly released
`4ac5f63428100cb84f9fb38b353768b4f25aba76` (parent `2955a86a`, shared-only 28 files).
S2 reviewed the scope and used `git cherry-pick -x` on `650fa7c4`, producing local `84ee2686613c3156558ab2578cae0f0babedc76d` without conflicts.
This replaces the pending-delivery state of IR001/002/003/004/006/007; IR005 domain reflection/codegen is already in the domain history.
No temporary glue or draft patch was applied. Common Scene/transaction safety hunks and generated AssetDocument output are Integration-owned approved bundle content.

Integration validation context: own integration-shared project/runtime/binaries, third-round native127, Automation parent146/child29 with natural exit0,
real hidden Editor183/natural exit0 and default full build-debug PASS. Evidence root `integration-shared/m1-shared-20261204-03`.
S2 must still validate its own current source (including the later binding fixture) using its manifest/tests/runtime and wrapper; integration PASS is not M1 acceptance.


### S2-IR-008 — preserve equal-X BlendSpace sample priority on handler load

Status: APPROVED-FOR-OWNER-VALIDATION. Integration supplied `527c81a0aeb8bdd0711c508f941eed827e61951f` (one file, one insertion/deletion),
source/diff review PASS; not separately built/run. S2 verified the exact single keyword hunk and applied `git cherry-pick -x` onto c4bbb384,
producing local `c2e9ba9f5d09ce518535aab01df689d7c8105f66` without conflict. No independent shared edit or draft glue was applied.

Confirmed source chain: BlendSpaceAsset::AddSample uses lower_bound(x), so rebuilding an already sorted valid 2D description reverses equal-X entries.
2D AddSamples stable-sorts by distance then consumes at most four candidates. Five points (-13,0), (-12,-5), (-12,5), (-5,-12), (-5,12)
all have squared distance169 from origin; reversing the last equal-X group changes which Clip receives the fourth weight.
The existing handler additionally std::sort's loaded samples by X alone, which does not guarantee persistent equal-X priority for valid unsorted legacy documents.

Domain minimum fix: `Engine/Src/Animation/BlendSpace.cpp`, AddSample uses upper_bound with (x,sample) comparator, preserving equal-X input order.
No interpolation/evaluation rewrite, format or public schema change. 1D unique-X behavior is unchanged; new 2D creation and read/build preserve caller priority.

Integration-owned real path/minimum diff: `Engine/Src/Assets/AssetHandlers.cpp`, BlendSpaceAssetHandler::Load, replace only std::sort with std::stable_sort;
retain the current X comparator and ascending normalization. No other handler/source hunk, serialization migration or source rewrite.

Ownership/lifetime/threading: sorting acts on a newly loaded local candidate before publication, with the same existing load owner/thread/lifetime.
No new global state, locks, worker scheduling or callbacks. Save still persists the native ordered samples; load now preserves equal-key document order.

Tests: public 2D creation / far-sample replacement / real 4-nearest evaluation must retain non-target sample order and weights;
normal save/reload, a normal-serializer legacy interleaved-X document, and independent child loading must retain complete ordered bodies and evaluations.
Use >32 entries to exercise meaningful equal-X order, with the five exact integer-distance points defining the winner boundary.
The requested regression is source-prepared, NOT_RUN until a coordinated affected-target Debug batch. Existing unrelated checks will not be repeated.
Rollback: revert handler keyword and domain insertion policy together, retaining the failing order oracle/evidence; no temporary glue is planned.


IR008 owner validation (2026-12-05): source b3403c5a, wrapper Debug Engine/AnimationAutomationSmoke/Editor increment PASS;
focused public parent55 / independent child28 and raw exit0 PASS. Normal/legacy equal-X source order and actual four-nearest evaluation stayed identical.
Source/Editor/Test DLL SHA256 all match; exact receipts are native-animation/m1/local-20261204-04/build-blend-priority-retry-01 and blend-priority-focused.
Earlier near macro compile failure is retained. No unrelated native170/Script/Editor183/default Debug/Graph/security replay was performed.


### S2-IR-009 — failed Recipe transaction revision and recovery semantics

Status: CLOSED / PASS (approved_shared_commit), final Integration review451f71ca (2026-12-05).
User explicitly resumed S2; initial read-only diagnosis was sent to Integration chat `01a24117-c99d-7863-9dda-89df4b0fa64b`.
Integration owns all shared implementation; no unapproved patch or shared source edit is applied.

Baseline: own HEAD `b84cd7cf52dfc13611c93e2eeada0bc7321e6f8d`; compiled source `b3403c5ab8a3f936765962197e0ce91485737ae4`.
Evidence: `m1/local-20261204-04/recipe-own-02/{receipt,calls,checks}.json` under manifest.tests.
Wrong Clip GUID as Animator Controller is correctly rejected (call15), but edit revision4->5 and Scene Asset revision8->18 fail preservation.
Post-negative entity/property/file comparison was short-circuited and remains NOT_RUN. Entity count2 alone proves no rollback/content guarantee.

Owning source / diagnosis:
- AutomationSceneCommands.cpp CreateEntityCommand::Undo calls Scene::RemoveObject and immediately returns success.
- Scene.cpp RemoveObject only queues deletion. TransactionCommand::Execute restores edit revision after UndoPending reports success;
  later EndUpdate/DeletePendingEntities actually destroys the entity and TouchStructure increments edit/structure and marks the linked Asset dirty.
  This source path explains the observed edit drift; no new dynamic tracing was run during initial diagnosis.
- Scene::MarkDirty -> ResourceMgr::MarkAssetDirty -> Asset::MarkModified advances Asset revision. Transaction restores only edit revision,
  not linked Asset revision/saved dirty state. Successful execute/undo operations account for the observed revision changes.
- AutomationContentService.cpp failure exit rebuilds AutomationResult and discards command_result details; its rollback_failures array covers
  Recipe-created assets only. Missing state_restored/scene failures must not be interpreted as restoration success.
- Recipe typed reference preflight lists Script/Sprite only. Animator writer rejects the wrong type before assignment. Do not weaken that writer.

Owner repair requirements: make failed-Execute rollback completion truthful at a safe owner boundary; preserve original Scene lifetime/identity and
partial-recovery behavior; restore edit/linked Asset revision and previous dirty state only on complete restoration; keep structure epoch monotonic.
Forward Transaction details and distinguish/merge Recipe asset failures without masking scene failures. Preflight alone cannot accept general rollback.
No new manager, persistent format, global revision rewind or draining unrelated queued deletion to hide the failure.

Validation: retain old failures and unaffected passes. New owned runner/run label must fully collect all entity identity/component lists, all existing
Animator values, edit/Asset revisions and saved Scene bytes before independently recording assertions, then repeat after later Editor processing.
Owner focused tests must cover exact deferred-delete boundary, partial rollback/error detail propagation and Scene-instance/lifetime conflicts;
reuse unaffected existing evidence. Public dirty/saved revision is not currently exposed by asset.inspect, so exact state restoration requires owner native tests.
Only wrapper/build-debug affected targets in one coordinated batch; Editor uses own project/session and Desktop/task locks.

Prepared artifact runner: `m1/local-20261204-04/run_recipe_ir009.py`; original run_recipe_owned.py is preserved with SHA256
`5CACE76DA3863B1D90A084D9FAF13A14EDF558614F8C0955D20B7161239DBAC2`.
New runner is AST-checked only, NOT_RUN until explicit approved shared delivery/provenance and resource coordination.
Approval / approved SHA / local application / validation receipts: pending. M1 is not PASS; M2/M3 remain NOT_STARTED.


IR009 approved application (2026-12-05): formal approval `4514480e69c678d909e709c6bd961988ccc09555:integration-reviews/S2-IR-009.md`.
Exact shared origin `f55190cff8cfc8463915c589ba1bb5964f6364a0`, parent own b84cd7cf; applied via cherry-pick -x as
`03f6c2d6982e2c3d3b3d86bd7da7fcbe5e2f369a`. Eight production files only; all added/removed lines match reviewed source
fddad881..37e813cc and local tree equals approved tree. No Physics fixture/service/CMake or parent-branch content imported.
Provenance receipt: `m1/local-20261204-04/ir009-provenance-01.json`.
Integration shared83 checks/exit0 and affected Debug evidence are preserved in integration-shared/transaction-recovery-20261205-02;
owner-delivery-candidates.json, post-review-freeze.json, native-exit.json and recovery-run/report.json were inspected.
Native83 covers saved/dirty state and real deletion boundary; public asset.inspect does not expose those fields.
S2 local build/Recipe remain NOT_RUN pending coordinated CPU release. No unaffected passes replayed.
Final prepared Recipe runner SHA256 `e07e6efb9278284ed85bc79c1f9205b2294ad5341f8543ff7f39b75f4ebf2cc4`;
wrapper runner run_ir009_owned.py SHA256 `b7a9533777c105c7305494af94167c6fa24759a72a6ba5d716633a48b8944856`.
Old runner/01/02 preserved; new runner requires matching build/actual binary hashes and five actual executed rollback indices.


## IR009 owner validation · 2026-12-05 · PASS97 / M1 final review pending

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

Integration final M1 review requested with these exact receipts and existing evidence. M1 not promoted pending review; M2/M3 remain NOT_STARTED/unloaded.


## Final M1 gate / documentation freeze · 2026-12-05

M1 PASS (approved_shared_commit) at compiled source03f6c2d6982e2c3d3b3d86bd7da7fcbe5e2f369a.
Formal gate: `451f71cac70dc333fea37680b7b681042bc71ed1:integration-reviews/S2-M1.md`, final section.
Independent receipt: `F:/AiluEngine/TestArtifacts/AI-Native-Gameplay/integration/s2-m1-final-review-20261205-01/receipt.json`.
Integration checked exact-tree provenance, actual Engine/Editor binary hashes, full97/30calls/exit0/runtime/session and two complete snapshots;
prior passing domain/runtime/Script/lifecycle/closure evidence is retained at its original source context. No additional product run is needed for documentation freeze.
Current source is clean; managed presets and own documentation are the only dirty files before the exact documentation-only commit.
HANDOFF.md remains the original historical stop checkpoint. Old FAIL/NOT_RUN evidence is preserved verbatim, never retroactively promoted.
This follow-up closes IR009 and M1. M2/M3 files have not been loaded and no implementation started in this turn; no merge/push or shared-independent edit.


### S2-IR-010 — M2 runtime Snapshot/Assert and run-owned animation events

Status: PROPOSED (2026-12-05), baseline79a7774b; M1 PASS by451f71ca. Shared implementation is Integration-owned; no shared edits or temporary glue.

Domain declarations under preparation (native APIs contain no Automation/Gameplay dependency):
- AnimationSystem::ReadSnapshot(const ECS::Register &, ECS::Entity) const -> AnimationRuntimeSnapshot, owning bounded value copy.
  No asset load, Scene advancement, skinning wait or matrix output. Full Entity identity, current evaluation stamp, missing/disabled/not-started/stale reasons;
  real AnimationInstance times/parameters and AnimationEvaluation sample weights; Sprite/Skeleton binding facts and RootMotion evaluated/consumed/applied flags.
- AnimationSystem::ObserveEvents() -> Delegate<std::span<const AnimationEventMessage>>::EventView. Subscribe/unsubscribe by token on owner thread.
  A completed CPU evaluation batch is invoked at the end of AnimationSystem::Update, before Scene's existing ScriptAnimator dispatch and next queue clear.
  Observer callback copies values only, never mutates Scene/re-enters animation; only subscribed runs construct provenance strings and controller-condition traces.
  Existing Lua event queue/router and emission/filter rules remain unchanged; no second persistent event queue or global recorder.
- Additive AnimationEventMessage values: existing entity/event_id/kind plus clip Guid, state name (empty in direct mode), key_seconds, sample_seconds,
  provenance_available. Existing Clip format stores only event hash ID, not names. Expose event_name_available=false; caller name selector hashes through
  existing AnimationEventNameHash. Do not invent reverse mapping or new persistent format. CollectAnimationEvents retains current loop rules:
  forward range(previous,current], wrap tail then head; delta>=duration emits each authored key once, not once per crossed loop.
- AnimationController::Update optional observation pointer collects results from the actual CheckTransition/CheckCondition calls, bounded128;
  no duplicate state machine. Later candidates after the winning transition explicitly remain not evaluated. No subscriber means no trace collection.
- AutomationAnimationService::Snapshot(const SceneManagement::Scene *, const AutomationObject &) -> AutomationResult.
  Exact explicit Scene borrow, null returns unavailable with reason; no active/authored fallback. Arguments entity_guids, max_items(default64,1..128),
  omitted selectors=bounded enumeration, present empty=[] selects none, duplicate/malformed selectors reject. Returns available/reason/source=runtime,
  animators/diagnostics/truncated; no duplicate run/step clock. Per-entity source/asset revision, direct/controller mode, current/next names,
  state/next raw seconds, playback normalized_unwrapped and phase, exit_normalized(raw state_seconds/duration), transition seconds/progress,
  typed parameters, actual evaluated motions/weights, binding and root-motion facts; no pointers/instance handles.
- AutomationAnimationService::Assert(const SceneManagement::Scene *, const AutomationObject &) -> AutomationResult.
  Per-assertion result passed/type/actual/expected/message; invalid payload fails invalid_argument. Unknown, unavailable, stale or truncated cannot PASS.
  animation_state(entity_guid,state,slot=current|next); animation_parameter(entity_guid,name,value,tolerance[finite>=0;float only]);
  animation_transition(entity_guid,min,max in normalized0..1); animation_motion_weight(entity_guid,clip_guid,value,tolerance;sum actual matching samples);
  animation_time(entity_guid,field,min,max;state_seconds/motion_duration_seconds are seconds, normalized_unwrapped/phase/exit_normalized unitless);
  animation_binding_valid(entity_guid,value bool, defaulttrue). No writable private state or new runtime-control RPC: real Lua ScriptAnimator/input drives fixture.
- animation.inspect adds entity_guid+scene_guid alternative to authored asset identity, with explicit source=runtime and Scene revision; validate stays authored-only.

Shared paths / minimum requested changes:
1. Engine/{Inc,Src}/Gameplay/GameplayRunSession.*: reuse approved RuntimeScene/RunLifetime/CurrentStep/EventsTruncated contract and active original weak Scene/full instance checks.
   Explicit observe_domains:[animation] before run Start; subscribe only to that runtime Scene's AnimationSystem. Capture weak run token and weak Scene lifetime;
   expire token before unsubscribe/Stop/Fail/scene retirement. At native callback, recheck actual run Scene/full identity, copy full entity GUID and native message values
   into existing single earliest128 GameplayEvent queue. Sequence increments for every attempted emission, including dropped; no separate history/replay queue.
   Existing 2D/Lua event fields remain intact. Add typed animation value payload (native event value, domain=animation,sequence,schema_version1) as necessary.
2. Editor/{Inc,Src}/Automation/AutomationGameplayService.*: parse domains:[animation] in snapshot and max_items/selectors; explicitly pass session.RuntimeScene() to domain Snapshot.
   Forward animation_* predicates to domain Assert. Shared wrapper must validate required run_id/scene_guid/step and actual RuntimeScene edit revision, not cached revision.
   animation_event is handled against the run-owned unified event queue: name XOR event_id, entity_guid, optional clip_guid/state, min_count(default1), max_count,
   first_step/last_step inclusive; require animation observer enabled and reject lost/truncated/unknown/stale history even for absence. Preserve existing legacy assertions.
   Serialize additive typed event data with event_id/kind/clip/state/key_seconds/sample_seconds; names marked unavailable, legacy payload remains string.
3. Test/CMakeLists.txt: register new S2 native AnimationRuntimeSmoke (Engine-link standard test helper) and if needed affected gameplay/MCP fixture source closure.
   No S1/S3 service dependency or cross-domain blanket source import. Domain runtime source stays in existing AnimationSystem/Controller/AnimationService TUs.
4. Doc/architecture/threading.md / e2e-game-acceptance.md or relevant animation section: Integration owns permanent shared contract documentation after validation.

Validation / acceptance: native 60Hz replay twice, known Idle/Run/Attack/exit/loop/nonloop/blend weights and pending command consumption; Sprite and actual Skeleton CPU fixtures
without visibility-dependent snapshot data; wrong/missing parameter/motion/event negatives and repaired replay; Scene/Stop/disable/reload/entity-generation reuse and overflow.
Actual C# MCP gameplay.step/snapshot/assert replay on own project/runtime/session through task/Desktop lock, not only native public pipe.
Batch source/fixtures/static checks first, then one coordinated necessary wrapper/build-debug affected-target batch. Preserve M1 original-source passes/failures without rerun.
Rollback is an owner-approved revert of the eventual shared bundle plus corresponding domain API/test delta, never reset/stash/clean or manual generated edits.
Exact shared commit/parent/provenance, approved predicate schemas and native event payload fields: pending Integration review before application.

IR010 fixture/source clarification: two new domain targets are prepared: AnimationRuntimeSmoke (Engine only) and AnimationRuntimeAutomationSmoke using existing vfx_authoring_sources closure. Test/AnimationRuntimeFixture.h is shared only between these S2 fixtures. Schema/limits are documented in m2-runtime-api.md. Both are NOT_RUN; no CMake hunk applied locally.

IR010 Integration coordination (2026-12-05): architecture/signatures acknowledged; no shared SHA yet. Per-assert identity keys are run_id/scene_guid/step_index/scene_revision. Shared wrapper requires units for animation_time (s for *_seconds, unitless for normalized/phase), validates then strips them before domain Assert. No new control RPC; use real ScriptAnimator/input. No build before exact source-only checkpoint/shared delivery.


## M2 IR010 review follow-up / source-only

Three confirmed pre-build findings are repaired together in domain source: current Sprite/Skeleton consumer validation,
explicit invalid-command diagnostic loss, and evaluated BlendSpace identity/revision staleness after same-GUID publication.
New native/adapter negatives preserve actual control behavior and require real rebind/complete evaluation to repair assertions.
Common run_instance and canonical string event_id contract are recorded in m2-runtime-api.md; MCP runner prepares repeated caller-ID rejection.
No shared source changed, no M2 build/test/Editor launched locally, and M3 remains unloaded. Approved shared SHA and coordinated CPU window remain pending.


## S2-IR-011 · M3 preview owner hooks / native targets · PROPOSED, no shared edit

M2 prerequisite PASS5a3285a1; current final M2 docsa76eeeb3, compiled2ec/shared071 frozen and reused.
Domain first source-prepared: Engine AnimationClipTrim.h/.cpp and Test/AnimationClipTrimSmoke.cpp. No M3 build/runtime yet.

### Exact proposed shared lifecycle (Editor-owned, main owner thread)

New domain type `Ailu::Editor::AutomationAnimationPreviewService` in Editor/{Inc,Src}/Automation/AutomationAnimationPreviewService.*:
`AutomationAnimationPreviewService(); ~AutomationAnimationPreviewService(); void Register(EditorAutomationRegistry&); void Tick(); void BeforeRender(); void Shutdown();`.
Existing equivalent VFX owner is in EditorApp.h + Launcher/EditorAppProjectHandoff.cpp:761-773/805-815/968-982.
Request Integration-only changes:
- forward declaration + Scope<AutomationAnimationPreviewService> _animation_preview_service in EditorApp.h;
- include/create beside existing VFX/ViewCapture services; call Tick and BeforeRender in the existing two subscribed delegates, no second clock;
- Register on the already initialized registry alongside AutomationAnimationService; Shutdown/reset before registry/graphics/runtime teardown.
All request/generation tokens expire before cancellation/owned-resource release. No global PreviewManager, active Scene swap or gameplay Lua execution.
Domain implementation and registration bodies remain S2-owned; no direct shared edit will be made here.

### Proposed domain public contract (for review before final source freeze)

`animation.trim` (Edit/write): source_guid,expected_revision,expected_snapshot_revision,start_seconds,end_seconds,target_uri,loop,event_rule=keep_window|drop.
Pure native `AnimationAuthoring::TrimClip(const AnimationClip&,const ClipTrimOptions&,const AssetResolver&,Ref<AnimationClip>&,ClipTrimReport&)`;
only candidate creation, then existing CreateAndSaveAsset to a fresh writable project://*.alasset. Invalid input leaves source/outputs unchanged.
Retain metadata SkeletonGuid/PreviewMeshGuid/RootMotion; times are playback seconds. [start,end) events and Sprite terminal hold inside window.
Linear channels only because current artifact drops interpolation/tangents. Minimal bracketing native keys can fall outside the playable duration;
these preserve original NLerp without new evaluator/resampling/format. Source/output boundary actual sampler must match within float tolerance.
Please review this explicit guard-key policy, including existing handler/artifact/Cook roundtrip, rather than assuming normalized boundary re-keying is exact.

`animation.preview` (temporary Editor resource): asset_guid, optional state for Controller, typed parameters, optional mesh_guid,
times[1..8], time_units=s|normalized, loop(defaultfalse), width/height32..1024, camera=fit (only supported preset initially).
Return fresh opaque request_id/project identity/source edit+published revision, status and per-sample actual state/motion/pose-or-Sprite summary.
Controller state selection uses a private native AnimationInstance/AnimationController::Evaluate, existing BlendSpace samples/weights and bindings;
no transitions/gameplay or source/runtime entity changes. Missing/ambiguous state/parameter/mesh/skeleton/unsupported tracks fail explicitly.
`animation.preview_status(request_id)`, `animation.preview_read(request_id,sample_index,max_bytes<=8MiB)`, `animation.preview_cancel(request_id)`.
Each actual PNG sample includes requested/actual seconds, source identity/revisions, real image-session/engine-frame, resolution/camera/path/hash algorithm+value.
Native direct ImageCaptureService session for the existing preview RT, async status/read polling; no GPU-fence wait on RPC thread, no ViewCapture camera mutation.
One active sample job, max8 retained completed requests and total8Mi pixels; partial failures/cancel retain their evidence but release owned runtime/GPU resources.
Fresh request Guid and exact project token prevent reused-index/cross-project aliases. Assets pinned by owning refs; publication/revision drift cancels, not silent refresh.
Output generated only under current task project/Saved/Automation/AnimationPreview (the project itself is under F:/AiluEngine/TestArtifacts).
No output directory/path accepted from untrusted RPC. File/hash/PNG limits and path containment checked; original source PNG/metadata retained.

### Native/test/CMake closure request

Add Engine-only `AnimationClipTrimSmoke` with the same ailu_configure_test_target/runtime-copy contract as M2 native target.
Source includes existing AnimationRuntimeFixture.h, calls existing sampler/artifact/RootMotion and independent5-time oracles; usage fresh-output --expected-tests manifest.tests.
A new preview-service fixture target/closure will be specified with the final domain checkpoint; do not link S1/S3 new sources or alter old M1/M2 targets speculatively.
Source-only checkpoint will be sent after native fixture/static check and preview interface agreement; no intermediate build requested.

### Other M3 boundary audit / pending concrete implementation

No asset.import public registration found; ResourceMgr::ImportResource is the existing importer. Domain import adapter will accept only authorized project URI
and return all discovered take/mesh/skeleton identities, requiring later explicit Clip GUID selection (never choose first take).
Do not change importer/AssetDocument/BuildAssetGraph shared code speculatively. Existing handler deps should cover new real Clip; any actual missing closure gets a precise followup.
Contact Sheet is external CLI composition from real captured PNGs; no engine texture-pack module, no generated placeholder/AI image.
M3 all compile/native/capture/visual/public-Cook workflow remain NOT_RUN. Only source/static preparation currently authorized resource-wise.


### IR011 final domain interface / source-only checkpoint (2026-12-05)

The earlier proposed preview schema above is superseded by these actual registered fields:
`animation.preview`: required project_guid,asset_guid,expected_revision,expected_snapshot_revision,times,units=s|normalized;
optional state (required for Controller),parameters[{name,type=float|int|bool|trigger,value}],blend_position[x,y] (direct BlendSpace),
loop=false,skeleton_guid,mesh_guid,resolution[width,height]. No arbitrary output path or caller-generated request ID.
`animation.preview_status/preview_cancel`: required project_guid,request_id.
`animation.preview_read`: required project_guid,request_id,sample_index; optional max_bytes1..8MiB.
One active/retiring job,8retained receipts,8samples,8Mi total pixels,32..1024 dimensions,60s owner timeout,128 dependencies,256 receipt joints.
Controller time is the actual private state clock; its native state speed is preserved. Motion values include normalized_time so phase is not called seconds.
Preview never updates a Scene clock/Controller transition/Lua or live Animator. Default loop=false explicitly retains the terminal pose/frame.
3D uses existing AnimationClipPreview native binding/skinning/RT, with a fixed conservative union of requested sampled skin bounds.
2D uses existing RenderPipeline::SubmitCapture owning a dedicated Scene/orthographic camera, native SpriteRenderPass and ImageCaptureService.
Sprite forces the existing deferred Camera route because SpriteRenderFeature excludes forward views; no new renderer/Shader/global recorder.
Each used source/Clip/Controller/Blend/Skeleton/Mesh/Sprite/Texture pins object+edit+published+dirty and rechecks before rendering/completion/read.
Dirty working copies are observed without saving or mutation. Completed receipts release owning refs but retain identities for stale-read rejection.
Token expires before cancel/resource release. Queued Sprite callbacks capture only owning render values and a weak token, never service/job references.
A cancelled in-flight capture retires without waiting on the RPC thread. Source PNG/metadata evidence is never recursively deleted.
Capture completion is transport evidence only; numerical and visual acceptance remain independent NOT_RUN until actual verification.
Integration owns EditorApp.h, Launcher/EditorAppProjectHandoff.cpp and the additional EditorApp.cpp complete-type include-only requirement.

Exact new targets requested (2 total, no third sample-only target):
- AnimationClipTrimSmoke: Test/AnimationClipTrimSmoke.cpp, existing Engine link/configuration/runtime-copy contract, no Editor source dependency.
- AnimationPreviewAutomationSmoke: Test/AnimationPreviewAutomationSmoke.cpp + existing vfx_authoring_sources + these6 domain source files:
  Editor/Src/Animation/AnimationPreviewSample.cpp; Editor/Src/Automation/AutomationAnimationPreviewService.cpp;
  Editor/Src/Animation/AnimationClipPreview.cpp; Editor/Src/Animation/AssetPreviewViewport3D.cpp;
  Editor/Src/Render/AssetPreviewMaterial.cpp; Editor/Src/Common/CameraControllers.cpp.
  Test/AnimationPreviewSampleFixture.h includes the existing AnimationRuntimeFixture.h and supplies CPU value/oracle cases.
  Fixture defines Ailu::Editor::g_pCommandMgr=nullptr with Common/Undo.h, matching the existing VFX/Animation adapter closure.
  Do not add Physics/UI M3 sources or modify old M1/M2 targets. Use existing ailu_configure_test_target + Engine copy/runtime dependencies.
Both targets require fresh manifest.tests descendants and --expected-tests. Source-ready does not mean built or tested.
The adapter covers public trim/revision/fresh-target/permission/BuildAssetGraph references and preview public capability/parser/shutdown;
no Application is created by the CPU fixture, so actual GPU/project/dirty/cancel/read assertions remain the real public MCP workflow.
INT32 input finding: IsInt plus AsFloat range check before cast (signed32 integers are exact in f64); UINT64_MAX/max-1 reject, valid -1 parses.

`animation.import` domain capability is intentionally scoped: project_guid + source_uri(project://*.fbx), dedicated otherwise empty project asset directory,
source1..128MiB, all existing assets clean, no existing registered output in the directory. It calls the existing ImportResource with
animation|skeleton, import_all_animation_stacks=true and is_copy=false; returns every take/Skeleton identity and requires later explicit Clip GUID.
No mesh/material import: existing no-material mesh flow still loads external textures through embedded-material construction.
This source boundary finding is sent to Integration; shared importer expansion is not self-authorized.
No implicit first take, no arbitrary external path, no forced save of dirty working copies, and no atomic rollback claim for the existing multi-output importer.
Incomplete import returns exact discovered outputs/source hash and rollback_claimed=false, retaining all diagnostic evidence.
Actual fresh project import/preview/controlled repair/save/cold reload/Cook/contact-sheet acceptance remains NOT_RUN.


IR011 native fixture completeness followup: AnimationClipTrimSmoke now also saves the real guarded-key candidate with the normal handler,
extracts Clip/Skeleton persisted references with BuildAssetGraphCollector, executes actual CookPipeline, requires typed AnimationPayload (no compatibility fallback),
decodes using the returned artifact key and repeats the independent5-time oracle. Same Engine-only target, no new closure/dependency.
This preparation is NOT_RUN; the earlier artifact-only checkpoint is not retroactively called Cook PASS.
Integration explicitly approved constrained animation-only import; guides/receipts must not describe it as public mesh import.
Own Engine/Res persisted-header scan found no SkeletonAsset or skeletal Clip document, and only WaterTest/Alpha_Joints.alasset SkeletonMesh
(GUID61719aa4-e2e6-4ba7-bab7-5d6e6b78935f, _skeleton empty, source WaterTest/YBot_Walking_M.fbx).
No legitimate persisted matching Mesh/Skeleton/Clip pair has yet been established; public runtime query/inspect is NOT_RUN.
This exact gap has been reported to Integration for the narrow importer decision; no GUID patch/guard weakening is allowed.


### IR011 scoped mesh import approval supersedes the animation-only limitation above

Integration explicitly approved optional `animation.import.include_mesh=true`, defaultfalse. No shared source extension.
Exact flags mesh|animation|skeleton, all stacks, materialoff, is_copy=false; FbxParser::ConfigureIOSettings sets IMP_FBX_MATERIAL/TEXTURE=false.
Before normal ImportResource, call existing LoadExternalMesh with the same source/settings and keep returned Mesh/Clip/Skeleton refs through import
so its ordinary FBX source cache remains available. Every imported material slot's complete _textures array must be empty; any nonempty path rejects
with animation_import_external_texture before the embedded-material loader can read it. Do not clear paths/rewrite source or relax Skeleton identity.
Source SHA is checked before/preflight/after import; receipt freezes settings hash/flags/materialoff/allstacks, preflight counts and all real output GUIDs/types.
The ordinary importer creates and binds Mesh/Skeleton/Clip identities. Caller explicitly selects Clip and mesh_guid by public query/inspect.
The earlier animation-only scope remains the default; it is not a claim that all no-material FBX imports read textures.
Metadata call paths can read textures if present, so actual cache material values are checked rather than inferred from flag names.
The native adapter fixture uses the same FbxParser on a byte-identical private existing YBot_Walking_M.fbx copy, verifies actual geometry/Skeleton/takes,
all texture slots empty and both source hashes, writing mesh-preflight.json. Actual result NOT_RUN.
ResourceMgr::LoadExternalMesh ends in Mesh::Apply (GPU upload), so the CPU-only fixture does not call it without a graphics context;
the real public Editor MCP workflow must additionally exercise the exact product loader/cache/preflight path. No fake CPU graphics backend.
Target count/closure unchanged (existing adapter already has native SDK include/runtime configuration). No intermediate compile or native launch.


IR011 final validation entrypoint (same target, source-only): AnimationPreviewAutomationSmoke additionally accepts
`--cook-project <actual-MCP-project.ailuproject> <fresh-run> --expected-tests <manifest.tests>`.
The supplied project must be under this task's m3 tree; its assets are read/hashed independently before/after. A separate fresh native environment owns all outputs.
Production BuildAssetGraphCollector::Collect uses the actual saved project and its windows_development profile; no reconstructed fixture graph replaces this workflow.
CookPipeline uses that same full graph, fresh external cache/library outputs and requires every package-required node to appear in results and every Clip to use typed payload.
Actual source/trimmed Clips, SkeletonMesh and Skeleton must be in closure. No Player/CMake build or package-delivery claim is made by this validation mode.
This closes the planned real project Graph/Cook test without adding a third target or calling the broad old Cook smoke. NOT_RUN.
New m3/local-20261205-01 runner/project preparation/value-oracle/contact-sheet scripts are AST-only; the actual MCP workflow driver is still being prepared.


### IR011 strict public SkeletonMesh binding / Integration typed command extension

Public workflow audit found no current CSkeletonMesh descriptor in AutomationReadModel, although native Component/Inspector/serializer already support it.
Integration approved S2 domain registration of stable Ailu.ECS.CSkeletonMesh with only _mesh_guid. Reader returns the actual persistent GUID;
writer rejects wrong-type/unknown/malformed/null/nonstring, uses normal ResourceMgr::Load<SkeletonMesh> and changes Ref+GUID only after a valid candidate.
Explicit empty GUID string clears both fields. Material/bounds/motion state is untouched. No new material authoring or shared ReadModel/renderer/Scene edit.
Existing ComponentEditorRegistration.cpp already registers CSkeletonMesh with ordinary Add/Remove; the CPU fixture uses that same generic registry capability.
Audit then confirmed generic SetProperty only saves AutomationValue and reloads GUID on Undo, while Remove only snapshots Physics values.
This cannot preserve a retained old Ref or full removed CSkeletonMesh. No test will claim pair rollback through that old path.
Integration owns the4 Command/SceneCommands h/cpp repair: typed owning Ref+GUID for SetProperty, exact pair restore without reloading, full component+enabled for Remove,
weak actual Scene lifetime + full Entity generation/pending-delete checks. No generic descriptor callbacks or new global registry/framework.
Domain adds AnimationMeshBindingFixture.h to the same AnimationPreviewAutomationSmoke target, no new cpp/target/link dependency.
Strong unrun cases: public typed adapter rejects without state changes; empty GUID+nonnull oldRef Undo; real same-GUID new-object publication with retained oldRef Undo;
actual failed transaction restores full component and edit/asset/saved revisions/dirty; Remove full mats/bounds/motion/enabled; ordinary Add/Undo;
pending delete, entity GUID reuse/new full generation and Scene GUID reuse/new actual Scene reject stale Undo without changing the replacement.
CPU mesh fixtures are explicitly metadata-only and do not claim renderability/capture. Actual public Recipe/MCP and cold binding still required.
Shared patch has not been copied/applied here. All new cases NOT_RUN until exact approved shared delivery/provenance and first necessary wrapper/build-debug batch.


IR011 binding candidate refinement after private CPU02: normal CPU-only ResourceMgr::Load rejects all Mesh types before the existing loaded cache.
Writer now first consumes the existing ready AssetHandle<SkeletonMesh> snapshot, requiring exact current Asset._p_obj identity; if not ready, ordinary typed Load.
Both paths require final exact type, Asset object and ready registry snapshot identity before assigning Ref+GUID. No CPU special case/global Load change.
Earlier phrase "uses normal Load" remains the fallback contract; published ready assets need no reload. CPU metadata fixture makes this distinction explicit.
Retained-old-Ref Undo and complete transaction/Remove assertions remain unchanged; actual Editor import/Recipe/cold Load is still required, NOT_RUN.


### IR011 actual04 rendering findings / necessary native output contract

Actual C# MCP own04 produced source/trimmed3D native5pose/capturemanifest/hash/read receipts and Sprite5color-frame receipts.
Sprite pixel-area oracle FAIL: actualcolored720/65536=1.0986%, required>=2% unchanged. Camera LookTo builds Size10/aspect1.777 defaults;
subsequent Size1.2/OutputSize256+MarkDirty does not recalculate. RenderSnapshot preserves matrices. Domain fix explicitly RecalculateMatrix after final settings.
3D visual review FAIL independently: all5PNG SHA10f4e327 identical despite sampledpose max changes0/.434/.888/1.317/1.770.
Current native CPU SkinningSystem::Submit stores separate output VB; Clear does not advance_frame_index, so Submit487 skips later same-frame valid entries.
Existing preview DrawMesh(matrix) binds Mesh bind-pose VB; neither existing call consumes the native CPU output. Pose receipt PASS cannot establish image PASS.
Proposed native API, pending Integration decision: BeginCpuFrame (wait/clear tasks, advance local CPU frame without setting global active or enabling compute),
instance GetVertexBuffer(const SkeletonMesh*,u32 entity) returning only current completed cache output. No extra sampler, global switch, queue or recorder.
Owned ClipPreview begins its local CPU frame and passes completed borrowed VB to owned Viewport. Viewport uses existing DrawIndexed/global per-object buffer,
original mesh indices/material and explicit native VB; no CommandBuffer/Renderer/shared render mutation. Caller-owned skin cache outlives viewport submission.
Will preserve source/Scene/runtime isolation and add actual animated-PNG diversity assertion alongside existing independentpose oracles before rerun.
Actual imported Alpha_Surface is the body mesh, Alpha_Joints is decorative joint geometry; caller can explicitly select the real named body with same strictSkeleton.
No shared/native engine edit applied yet. Batch final source before necessary Editor/adapter increment; no intermediate compile.


Integration subsequently source-approved the2nativeAnimation files as S2-owned domain (not new shared glue): BeginCpuFrame() and constmesh/entity getter.
Implemented Clear/wait then advance private cache generation and disableGPUmode, no s_active_system write. Getter validates exactmesh key/pointer,
currentgeneration/outputvalid/notpending before returning borrowedVB. ClipPreview clears override before cache/mesh/destructor changes,
BeginCpuFrame/Submit/Wait/getter, checks sourceVB identity preserved, and assigns only an independent nativeoutput. Missingoutput remains unavailable.
Service refuses sampledcapture without actualskinoutput, so no silentbindpose fallback. Viewport explicitDrawIndexed uses nativeoutputVB + originalindices/material
and the same existingglobalper-object CB contract; ordinarynonanimated previews retaindefaultDrawMesh. No CommandBuffer/Renderer/Mesh mutation.
Camera RecalculateMatrix is after finalType/Size/Outputsettings. Newanimated3D diversity and unchangedSprite>=2% will validate actualGPUafter onebatch.


### S4-M2 material slots / Integration-directed domain follow-up

Public CSkeletonMesh descriptor adds _material_guids array,0..64 canonical typed Material GUID strings; []clears bothvectors, ""explicitnullslot.
PersistentGUID reader doesnot infer/padRefs. Stage allcandidates usingready-published/currentAsset identity or normaltypedLoad with finalidentity check,
then commit _p_mats/_material_guids together, touchingno mesh/bounds/motion. No CPU specialcase, rendererfallback or implicitAddMaterial action.
Integration explicitly owns SetPropertyCommand h/cpp owningvectorpair snapshot+directUndo, reusing weakactualScene/fullEntity/pendingdelete guards;
restoreoriginalvectorlengths/emptyGUID+nonnulloldRefs withoutreload. ExistingRemove fullCSkeletonMesh snapshot remains valid.
Existingadapterfixture source tests metadata-only readyMaterial binding/CPUgraphicsLoadrejection, invalidlater-slotatomicity/64vs65/read/null/clear,
retainedoldRef aftersameGUIDnewobject, exactfailedtransaction component+Scene/material revisions/saved/dirty, Remove andidentityreplacementnegatives.
All newcompile/runtime/visibility outcomes NOT_RUN. Source-only owner checkpoint requested; shared paths/CMake/presets/otherowners untouched.


S4 material Undo delivery approved25900199: independent7c6681eb(parent3c3aa5f9), onlyAutomationCommand.h/.cpp, applied-x00b64d62.
Static exacttree/twopostimages/normSHA/formal2041equality PASS; receipts in task s4/material-slots-shared-20261206-01.
Formal combined Debug63.002s/CPU187PASS is not owner runtime. Owner doesnotbuild/native; regularScene materialvisual/M5 remains Integrationpending.
OldM3freeze/context/evidence kept; currenttwo commandpostimages explicitly advance for S4 rather than retroactively altering the oldM3claim.


## S4-M2 owned Skinning readiness source checkpoint — 2026-12-06

Integration explicitly approved only SkinningSystem.h/cpp readiness/cache fixes, source-only and without intermediate build/native.
See s4-skinning-readiness-followup.md and task evidence s4/skinning-readiness-audit-20261206-01. Shared Shader/RHI/Renderer/Graph/CommandBuffer remain unchanged.
Proposed GPU source closure: existing Test/MotionVectorGpuAcceptance.cpp narrow skinning_readiness mode, Engine+d3d12 target already configured; no CMake delta.
Independent tiny-mesh palette/readback, pending-source retry, unrecorded-schedule retry, CPU/GPU changes, two-view history and unchanged source VB are required;
Test ownership approval and then actual build/GPU/runtime verification remain pending. New code is NOT_COMPILED/NOT_RUN; formal551a visual FAIL is preserved.
The selected GPU generation is reserved before Graph to retain Renderer/RT data flow, then only ready dispatch recording commits reusable output/input keys.
This is not a GPU completion acknowledgement; a concrete need for actual shared packet-result acknowledgement must be raised as a separate IR.


### Source-review followup ready; shared main patch for Integration only

Owned Test/AnimationSkinningReadinessFixture.h is the real GPU body. Review-only s4-skinning-readiness-main.patch has3hunks for the existing shared main:
include, kHiddenCompat initialization only for skinning_readiness, and the narrow mode/normal-cleanup branch. Existing Engine+d3d12 target needs no CMake delta.
CLI remains MotionVectorGpuAcceptance project.ailuproject output_dir config.json skinning_readiness, launched by wrapper in background only.
Both shared main and CMake are unchanged in this owner tree; git apply --check passed without application. Integration owns independent shared-only hook release.
18 finite cases use native deferred HLSL shader/typed publication+restore, a real queue readiness gate, CPU/GPU transitions, unique unrecorded retry,
independent native position/normal/tangent/history readback, double-view Graph dependencies, original source bytes and independent preview owner.
Both selected-then-rejected boundaries verify initialized same-frame CPU output and consumer binding versions; graph recording is not GPU completion.
Production late fallback uses existing Submit+WaitFor; immutable CPU-upload-stamped GPU targets are replaced only when needed within the existing owner.
No test/private production API or global Shader binding mutation. Everything remains NOT_COMPILED/NOT_RUN until one root-approved affected batch.


### S4 Skinning shared hook approved and applied; hold

Approval1e4600bc accepts origin4d06d00560aec4b8cac8090f89bc3e4f20f7cdf3; applied-xd6c6d96b5ac1babe93d837dbcae8bd564a39c024.
Exactparent0f879f73/tree2f58cbe4/mainblob39102529 verified; three owned source/fixture blobs and hook equal formal compiled04109434.
Reuse formal5target91.719s DebugPASS, affectedCPU187/0, actualhiddenGPU18/18cases378checks/D3D0/naturalexit0 and root scoped ordinary Idle/Attack image audit.
Owner provenance/evidence hashes: native-animation/s4/skinning-gpu-hook-shared-20261206-01/provenance-before.json + provenance-after.json.
Owner no new build/native/image inspection; original seven M3 binaries/current10prior shared postimages and managed hashes unchanged.
Earlier native NOT_RUN nested snapshots and runner outerexit1 are preserved as historical context, with scoped final approval and actual receipts referenced.
No feature or resource expansion; final S4-M2/Physics/E2E gating remains Integration-owned.
