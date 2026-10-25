# M3 validation checkpoint — 2026-10-23

M3 is **PASSED** by explicit user acceptance on 2026-10-24, with the deferred checks listed in the final checkpoint. The latest gate audit at the end of this file supersedes
the historical checkpoints below. FBX persistent identity is implemented and tested; Player PIX window-close shutdown is fixed and runtime-tested. Chinese rendering
is deferred by explicit user instruction on 2026-10-24; prior glyph failures remain historical evidence.

## Reproduce

Build with `cmake --build --preset build-debug --target AssetPathSmoke AssetMigrationSmoke`.
Executables are under `F:/AiluEngine/artifacts/out/test/bin/x64/debug/`.

Run `AssetPathSmoke.exe` and `AssetMigrationSmoke.exe replay <absolute Fixtures/replay-project>`.
Replay uses a unique temporary project copy and restores the source timestamp from `source-time.txt`.
It does not overwrite the pre-migration project oracle. Test logs live in the system temporary directory.

The original oracle was recorded before changing the ResourceMgr key representation. Its real
ScriptAssetDocument, project descriptor/settings and ResourceMgr assetdb remain available alongside
the original DDC artifact. The only pre-recording production change was the JsonArchive diagnostic
fix for a missing database under an emoji project path.

## Observed invariants

| Observation | Recorded value / assertion |
| --- | --- |
| GUID | `01234567-89ab-cdef-0123-456789abcdef` |
| URI | `project://中文_日本_😀.alasset` |
| Source content hash | `13932247831423851000` |
| Actual artifact key hash | `9416325390373228621` |
| Publication revision after two loads | `2` |
| Loaded document reserialization | Exact byte equality |
| Reopened database | Same URI resolves to same GUID |
| Existing DDC | Exact hit; original serialized payload bytes |
| Rename/move | Same object/handle, revision and dependency links |
| Handler reload | One additional publication revision |
| Duplicate URI | Different GUID rejected; original mapping retained |
| Invalid UTF-16 key | Rejected before registry insertion |
| Subassets | Owner registration and removal asserted |
| Runtime raw key | Unicode registration, lookup and release asserted |

## Acceptance coverage

| Case | Actual coverage | Missing coverage |
| --- | --- | --- |
| AST-01 | Three scheme/domain key goldens; engine/editor resolution; real project mount | Complete domain lifecycle |
| AST-02 | CJK/Japanese/emoji URI, document, source and native project directory | Mesh/texture import |
| AST-03 | Legacy separator/case/dot/trailing behavior; strict URI rejects root escape/native input | Complete alias corpus |
| AST-04 | Recorded Script GUID/URI comparison | Whole legacy project asset inventory |
| AST-05 | Stable Publish, rename/move handles and dependency links | Broader runtime consumers |
| AST-06 | Engine-generated project assetdb and Script .alasset reopen | Additional legacy schemas |
| AST-07 | Generated ProjectDescriptor/settings reopen | Scene/Prefab replay |
| AST-08 | Real Unicode audio import/save/disk rename+move/reload/delete; runtime key release | Interactive Editor operations |
| AST-09 | Owner-scoped subasset registration/removal | Imported embedded-material identity replay |
| AST-10 | Actual source fingerprint, dependency hash, CPU artifact and original DDC hit | Imported mesh/texture artifact parity |
| AST-11 | Handler reload publication | Actual watcher change/delete/restore dispatch |
| AST-12 | Unicode Script document byte-exact round trip | Scene/Prefab documents |
| AST-13 | Unicode ProjectManager/CPU ResourceMgr startup | Live Editor Browser/Player startup |
| AST-14 | Target builds and Debug build evidence in progress.md | Full original asset smoke selection |

No Scene/Prefab, watcher, actual model/texture import or live visual result is claimed. Source headers
with reflection metadata were not changed, and no generated reflection file was edited.

## Implementation boundaries

AssetPath aliases UTF-8 String and SystemPath aliases native Path. Resource URI and pool indices use
UTF-8 keys. Strict logical URI APIs and direct UTF-8 GetAsset are available alongside wide compatibility
entry points. Runtime pool IDs preserve raw spelling rather than acquiring a URI scheme.

The mixed Asset::_external_asset_path remains a wide compatibility field. `_asset_path` is UTF-8 and `_addi_info`
is text (mesh name/shader entry points), not a filesystem path. The mixed external-source field boundary and remaining
public caller boundaries are subsequent M3 work. Aliases alone do not prove those fields migrated.

## Final verification at this checkpoint

Both target builds, both smoke runs, the full `cmake --build --preset build-debug` and
`git diff --check` exited 0. Native mount scheme/root/database storage was included in this final run.
Debug Editor: `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`.
T3.4 is next; M3 as a whole remains IN_PROGRESS.
## T3.4–T3.6 update

Asset::_asset_path and _addi_info now store UTF-8; GetAssetPath/GuidToAssetPath return stored UTF-8
references. Constructors and the explicit AssetPathWide compatibility boundary reject malformed
encoding/NUL. Required Engine/Editor/script/audio callers were migrated; reflected document/project
schemas and generated code were unchanged. AssetMigrationSmoke checks UTF-8 constructor/copy, invalid
input, a legacy runtime://script registration and the original pre-migration oracle. Exact registered
keys are queried before strict normalization to preserve historical runtime key spelling.

Passing runs: AssetPathSmoke, AssetMigrationSmoke replay, BuildAssetGraphSmoke,
BlenderPersistenceSmoke (.almesh/legacy tag defaults), BlenderMeshCacheSmoke. Full Debug build passed.
ScriptSmoke and ScriptRegression built but both aborted before test logic with the existing missing
ScriptSystem initialization assertion (exit -2147483645); their runtime coverage is not passed.

The replay now also imports a valid PCM audio source under a CJK/emoji native directory, saves its
asset document, renames/moves document and sidecar, reloads with stable GUID/handle and verifies the
resolved source exists, then deletes the URI and published object. This is CPU metadata/import/lifecycle
coverage, not audio playback or interactive Editor coverage. Existing registry deletion semantics are
preserved: Resolve becomes empty; IsValid generation changes on slot reuse.

Evidence logs: `Temp/m3-t34-target-final.log`, `Temp/m3-t34-debug-final.log`,
`Temp/m3-t35-artifact-build.log`, `Temp/m3-t35-debug.log`, `Temp/m3-t36-lifecycle-build.log`,
`Temp/m3-t36-debug-final.log`, `Temp/m3-regression-run/*.log`.
Current task: T3.6; full M3 acceptance remains incomplete.
Final continuation check: full build-debug / 0; final AssetMigrationSmoke replay / 0; git diff --check / 0.

## Runtime acceptance continuation

Passed: ScriptSmoke, AssetImportQueueSmoke, full Debug build; new AssetMigrationSmoke checks real
Unicode Lua RunFile/prototype execution and actual watcher modify/delete/restore callbacks (1/1/2).
The actual unchanged HEAD Scene document survives persistent-GUID roundtrip. The v1 Prefab schema
oracle instantiates and resolves the old Script GUID; its provenance is explicitly schema-based.

Real Editor CPU startup in the isolated Unicode project passes 4/4 Cpu.* tests (cpu-report.json).
A task-owned hidden GPU Editor opens the old Scene with 19 entities and confirms correct project
Script/Prefab names, paths and GUIDs through read-only automation (live-queries.json). Both task-owned
Editor processes have exited; original source Editor/Engine config hashes are unchanged.

The HWND capture returns a black image, so actual Browser text visual acceptance remains unproven.
Player startup and full imported texture/model warm-cache parity remain open. Full ScriptRegression
now executes after fixture/owner repairs but still has independent late facade/physics harness failures;
it is not a passing result. M3 remains IN_PROGRESS and the full completion audit is still pending.
## Unicode Player runtime continuation - 2026-10-24

- T3.6 / M3 remains IN_PROGRESS; no M4 milestone started.
- Repaired native Shader metadata file input (Path), locale-dependent FileAppender output (strict
  UTF-8 bytes in binary ofstream), and observed PNG Unicode file opens (_wfopen_s + stbi_load_from_file).
  Internal LogMessage remains wide; invalid UTF-16 writes a stable ASCII rejection record.
- Full Debug builds exit 0: Temp/m3-log-utf8-build.log and Temp/m3-png-native-build.log.
  LogSmoke Unicode/continued-output regression exits 0: Temp/m3-regression-run/log-utf8-smoke.log.
- Player PID 32104 loaded the Unicode startup scene, received one WM_CLOSE and exited 0 in 42.27s.
  Evidence: Temp/m3-runtime-acceptance/player-before-png-result.json and player-before-png-fix.log.
  That run also had Unicode PNG open errors, so it is NOT complete asset acceptance.
- After PNG repair, PID 23924 had no PNG open errors, but did not reach startup scene success or exit
  within 180s. This is FAIL, not a visual/startup pass. Evidence: player-result.json and package
  FileAppender_log.txt under Temp/m3-runtime-acceptance. Verified owned path before forced termination;
  no owned Player remains. Runtime initialization/close wait needs further diagnosis.
- Attempted direct CPU PNG probe could not link internal parser/CubeMap symbols; removed that probe
  and its target addition without extending DLL exports. Existing AssetMigrationSmoke rebuild and
  frozen replay exit 0 (Temp/m3-final-replay-build.log, Temp/m3-final-replay.log).
- Restored original Player user-data file inventory exactly: 1887 files match, 564 test-created files
  individually removed (player-userdata-restored.json). Debug AILU_BUILD_PLAYER remains OFF.
- Remaining gates: actual Browser text/image acceptance; model/texture cold/warm identity and full
  inventory comparison; Player startup/close with real Unicode textures. Previously recorded full
  ScriptRegression facade/physics failures remain unresolved. M3 is not marked PASSED.

## 2026-10-24 final gate audit (authoritative current checkpoint)

T3.1-T3.6 implementation is present; T3.7 acceptance is BLOCKED by reproduced failures. This is not
M3 completion. M4/M5 have not been started. Earlier checkpoint statements of missing startup success
were corrected by inspecting the fully flushed log: the post-PNG-fix Player DID load its startup scene.

### New code and reproducible checks

- Test/AssetImportEncodingSmoke.cpp: actual WIC PNG and FBX SDK imports under CJK/emoji native paths;
  native database inventory; strict same-key cold miss/store/warm byte equality; altered-setting miss;
  texture/mesh artifact deserialize; repeated-import and nonempty embedded-material identity checks.
  Command: cmake --build --preset build-debug --target AssetImportEncodingSmoke, then executable with
  absolute repository root and a NEW absolute output directory (existing output is refused).
- Complete source-DB versus runtime inventory: 125/125 GUID, URI, type and native path entries equal.
  All 125 HEAD document contents equal (only checkout CRLF is normalized by the comparator); no missing
  documents. Source/dependency fields and per-document hashes are recorded. No live asset data rewritten.
  Evidence: Temp/m3-import-encoding-evidence/inventory-comparison.json; reproducible comparator
  Temp/m3_compare_inventory.py m3-import-encoding-evidence. Frozen old project remains separately replayed.
- Texture key=14963649337038106810, source=48409500649021647, artifact=49409 bytes. Original and repeated
  Unicode PNG imports equal. Material-bearing mesh key=7603221660645027499, source=8862735324822741249,
  first artifact=5658 bytes. Both first-import artifacts survive exact DDC warm load and deserialize;
  this is NOT the same as repeated native FBX import equality.
- Final six related smoke results all exit 0: LogSmoke, ScriptSmoke, AssetPathSmoke,
  AssetImportQueueSmoke, BuildAssetGraphSmoke, AssetMigrationSmoke (frozen replay).
  Evidence: Temp/m3-regression-run/final-results.json and corresponding *-final.log files.
- Full required Debug build exit 0: Temp/m3-final-debug-20261024.log. Final import test target build
  exit 0: Temp/m3-import-final-build4.log. git diff --check exit 0: Temp/m3-final-diff-check.log.
- Added render.capture_window via existing ImageCaptureService. RenderPipeline owns only its pending
  session ID; atomic handoff avoids losing a new request during previous-session completion. Capture
  runs after UI composition in the same command buffer and restores render-target state. Capture status
  uses native paths and recursively lists files in service-created session directories.
- Added editor.activate_panel using existing DockManager::ActivateDock and existing reflected type names;
  no new reflected class, global service, generated file, or scene mutation. External capture writes
  use existing automation permissions; panel activation is a safe write.
- Player now waits for GPU after stopping render submission and BEFORE deleting its owned pipeline.
  This repairs an observed lifetime-order defect, but does not by itself fix the remaining GPU stall.

### Reproduced failures (do not report PASS)

1. AST-09/10 repeated material-bearing native FBX import: local IDs change source:40 -> source:84 ->
   source:128 for identical source bytes and settings. The same-parent ASCII/Unicode filenames are used
   so dependency base-directory relocation cannot explain the difference. GetImportedMaterialLocalId
   consumes FbxParser's material GetUniqueID; this is SDK object identity rather than a stable source ID.
   FbxParser/TextureImporter/Physics2DWorld are unchanged by this migration. The original cube had no
   materials; the stronger nonempty-material assertion correctly rejected that vacuous fixture.
   AssetImportEncodingSmoke exits 1 on the retained identity assertion. Evidence:
   Temp/m3-import-encoding-evidence/{material-imports.tsv,mesh-0.artifact,mesh-1.artifact,mesh-2.artifact,
   imports.tsv,subassets.tsv}; Temp/m3-import-encoding-evidence.log. Fixing persistent importer identity
   needs an explicit compatibility/version decision; do not silently change existing GUID derivation.
2. AST-13 Browser: actual GPU readback completes and image is nonblack. Existing AssetBrowser panel
   shows the two project assets, but CJK names render as '?' glyphs. Read-model URIs are correct UTF-8.
   Font::GetChar(char), Map<char,FontChar> and current font atlas form the separate text-layout/glyph
   limitation (M5 boundary). No fake visual PASS. Artifact beside actual Editor.exe:
   F:/AiluEngine/artifacts/out/editor/bin/x64/debug/M3BrowserEncoding20261024d/session_1/window_0000.png;
   responses.json in its parent records asset query, panel activation and capture completion.
3. AST-13 Player: current Unicode package loads the startup scene. A cold run PID 46596 exits 0 in
   156.82s; debugger proves the long initialization was DXC RayTraceGI library compilation. Warm runs
   can stall in D3DContext::WaitForGpu during Finalize. Restricting WM_CLOSE to AiluEngineClass and
   waiting before pipeline destruction did not eliminate the wait. Original old scene was also tested
   from the isolated project path; failed runs force-terminated after executable-path verification.
   Evidence: Temp/m3-runtime-acceptance/player-cold-result.json, player-main-stack.txt,
   player-warm-stacks.txt, player-shutdown-fixed-stack.txt, player-empty-scene-shutdown-fixed.log,
   player-legacy-scene-run.log and isolated package FileAppender_log.txt. Forced exit -1 is NOT a pass.
4. Full ScriptRegression now completes without access violation, 12/13 pass. Harness repairs include
   correct Animator fixture, float tolerances, reacquiring moved component references, explicit Scene
   script-bridge cleanup before PhysicsWorld destruction, and synchronized CPU fixture world positions.
   Remaining sensor integration failure is independent: Box2D types.h explicitly requires BOTH shapes
   to enable sensor events; Physics2DWorld.cpp sets enableSensorEvents only for sensors. Runtime physics
   was not changed. Evidence: Temp/m3-regression-run/script-regression-verified.log and script-crash-stack.txt.

### AST audit

| Cases | Current evidence / result |
|---|---|
| AST-01/02/03 | PASS data/path tests; Unicode PNG/FBX input opens; UI glyph acceptance tracked separately |
| AST-04 | PASS frozen Script replay plus complete 125-asset source/runtime inventory |
| AST-05 | PASS existing handle/revision/dependency assertions in AssetMigrationSmoke |
| AST-06/07 | PASS old assetdb/document/project, unchanged HEAD Scene and explicitly schema-derived v1 Prefab |
| AST-08 | PASS isolated audio create/import/save/disk rename/move/reload/delete; interactive full matrix not claimed |
| AST-09 | PARTIAL: registration, cache-restored owner/local IDs pass; forced native FBX import identity FAIL |
| AST-10 | PARTIAL: frozen old DDC, texture repeat import and mesh/texture warm hits pass; material FBX repeat FAIL |
| AST-11/12 | PASS actual watcher modify/delete/restore and strict UTF-8 document round trips |
| AST-13 | FAIL Browser glyph display and reliable Player GPU shutdown; capture transport and startup data pass |
| AST-14 | PASS Debug and six relevant smoke targets; optional full ScriptRegression still 12/13, separately recorded |

### Cleanup and next work

- All task-owned Editor/Player processes terminated; no other process was stopped.
- Player user-data restored byte-for-byte: 1887 original files, 564 task-created files removed individually;
  player-userdata-restored.json. No original file changed. Editor config hashes exactly match pre-run
  editor-config-before.json; a failed Editor launch's config write was restored using the recorded SHA.
- Debug cache AILU_BUILD_PLAYER restored OFF. Existing dirty work preserved; no commit/reset/clean.
- Next substantive work is resolving the documented stable FBX identity compatibility decision,
  codepoint-aware font/atlas prerequisites, and the GPU queue wait. Keep M3 BLOCKED; do not skip these
  gates or silently relabel them as complete. Source fixes crossing later milestone boundaries must
  stay explicitly scoped and keep persistent schema/key compatibility evidence.

## FBX diagnosis scope and result - 2026-10-24

User explicitly deferred Chinese display work. It is no longer a current M3 work item; retain earlier
screenshots as historical evidence. Current remaining gates are FBX material identity and Player GPU wait.
See m3-fbx-material-identity-investigation.md for the completed diagnosis: independent FBX record UID
2882010777792 versus SDK IDs 40/84/128, reproduced in two processes. Artifact bytes differ ONLY at the
serialized source ID fields, with identical key 7603221660645027499. No production code changed in this
investigation. Evidence: Temp/m3-fbx-identity-diagnosis/diagnosis.json. Repair requires persistent identity
and old-reference compatibility rather than renaming, slot IDs or cache deletion.

## Persistent embedded material identity implementation - 2026-10-24

This checkpoint supersedes the earlier diagnosis-only FBX identity failure. Chinese rendering remains outside the
requested scope. The independent Player GPU shutdown gate remains open; M3 is not marked complete.

- New embedded materials receive a persisted local GUID. Existing owner GUID and local IDs (including `source:40`)
  are retained by reconciliation; version-0 SDK IDs are never trusted as source UIDs.
- FBX material source metadata now comes from actual binary 7.x / ASCII Material records. Matching uses source UID,
  cached local ID, name plus node binding, unique name, then unique binding. Ambiguity rejects publication/save.
- Mesh documents add identity version, binding metadata and legacy slot aliases. Optional artifact section 20 carries
  identity metadata; old version-3 artifacts remain readable. Mesh importer version 4 invalidates previous DDC keys.
- Runtime registration, BuildGraph aliases, native load, save and typed cooking share this identity model.
- Deliberate version-1 limit: duplicate material names in the FBX source are rejected instead of guessing the association
  between file records and SDK objects. Duplicate source UIDs and malformed records are rejected as well.

Validation: `AssetImportEncodingSmoke` passes actual repeated FBX imports, Unicode source paths, literal legacy-document
migration, UUID document replay, parameter/rename/reorder/shared-material matching, transactional ambiguity rejection,
legacy artifact decoding, ASCII/64-bit binary UID decoding, and cold/warm/forced native FBX cooking with stable payloads.
Evidence: `Temp/m3-material-persistent-cook-final.log` and `Temp/m3-material-persistent-cook-final/`.
`BlenderPersistenceSmoke`, `BuildAssetGraphSmoke`, `CookPipelineSmoke`, `PackageBuilderSmoke` and frozen
`AssetMigrationSmoke` all exit 0; evidence: `Temp/m3-regression-run/material-identity-results.json`.
Full Debug build exits 0; evidence: `Temp/m3-material-persistent-final-debug.log`.
No interactive Editor visual acceptance was performed for this identity change.
Final verification after parser failure-guard review: AssetImportEncodingSmoke exits 0
(Temp/m3-material-persistent-verified.log); full build-debug exits 0
(Temp/m3-material-persistent-verified-debug.log). git diff --check passes; new identity files and
the import smoke satisfy the 120-column limit.


## Player shutdown diagnosis - 2026-10-24

Current-binary warm shutdown reproduces with PIX enabled. Same-package PIX-off tests exit 0 twice;
re-enabling PIX reproduces WaitForGpu again under a matched 15-second post-startup runtime.
This narrows the trigger to the PIX-enabled path; its internal mechanism remains unresolved.
Direct state exit also exposes an independent WaitForRender completion-notification wait.
No production code changed. M3 remains BLOCKED; Chinese rendering remains deferred.
See m3-player-shutdown-investigation.md and Temp/m3-player-shutdown-diagnosis/ for exact evidence.
User cache restored: 1887 original files, zero hash mismatches, 978 task-created files removed.


## PIX shutdown cause isolated - 2026-10-24

Controlled tests isolate premature main HWND destruction with PIX GPU Capturer loaded:
capturer-only still stalls; markers-only exits 0; native deferred main WM_CLOSE destruction exits 0 twice;
restoring the original source and rebuilding reproduces the same WaitForGpu stall.
Fresh API completion 0x1457 remains below target 0x145c. PIX/driver private internal mechanism is unproven.
Temporary source changes were restored byte-for-byte; restored build-debug passes. User cache hashes restored.
M3 remains BLOCKED pending production lifecycle repair and retest. Details: m3-player-shutdown-investigation.md.


## Player PIX window-close repair accepted - 2026-10-24

Production WinWindow::WM_CLOSE now requests exit and retains the main HWND until graphics teardown.
Full build-debug exits 0. PIX-on cold, PIX-on warm, two consecutive close requests, and PIX-off baseline
all exit 0 after verified scene startup plus 15 seconds. Evidence: Temp/m3-pix-close-fix/*-result.json
and corresponding logs; implementation and exact case list: m3-player-shutdown-investigation.md.
Player normal-close blocker resolved; overall M3 remains IN_PROGRESS for final AST review / interactive
asset acceptance. Chinese rendering remains deferred. Direct RequestExit synchronization is a separate follow-up.
User cache restored: 1887 original hashes match, zero originals changed, 564 new files removed.

## M3 user acceptance — 2026-10-24

Status: **PASSED**, following the user's explicit instruction “M3标记通过”. This decision supersedes earlier
BLOCKED/IN_PROGRESS milestone states and accepts the current implementation with the following follow-ups.
It does not turn unexecuted checks into successful test results; historical results and unchecked original criteria
remain as an evidence record. No additional source changes or tests were performed for this status update.

Accepted evidence includes legacy replay and asset inventory, UTF-8/native-path and asset lifecycle smoke tests,
persistent FBX material identity and cold/warm/forced cooking tests, PIX-on cold/warm/repeated normal-close and
PIX-off runtime exit checks, and the full Debug build. Exact commands and evidence remain in the validation reports.

Deferred follow-ups (not blockers to this user-accepted M3):
- Editor FBX reimport -> save scene -> close/reopen material-reference acceptance.
- Full AssetBrowser interactive import/save/rename/move/reload/delete matrix beyond existing smoke coverage.
- Consolidated AST-01..14 evidence/diff/compatibility review and remaining-boundary documentation cleanup.
- Chinese glyph rendering remains outside the current scope, as previously requested.
- Direct RequestExit completion-notification synchronization remains an independent runtime follow-up.

Next milestone: M4 / T4.1, still TODO; no M4 implementation was started by this acceptance update.