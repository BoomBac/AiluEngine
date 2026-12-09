# M6 dependency origins, authoring reimport and current-main regression — 2026-12-08

## Scope / identity

User authorized completing dependency-reference origins, consolidating reimport, real Texture/Mesh GPU/DDC/eviction checks and current-main critical workflows.
Current master/HEAD remains `058eebf910375b46006eea4dd21e628df3580b13`; existing WIP is retained, with no commit/push or M7 work.
Evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M6Acceptance_20261208_01/`.
The baseline preserves397 originals; additional exact copies preserve the baseline runner, Physics retirement harness and Editor entry before their changes.

Final Engine_d.dll SHA256: `9ddd4a8b3c222a4390300854af5a6d8b84cc86bb75e438034ef2d37bd215b7a9`.
Final Editor.exe SHA256: `5071ad1d1c578295b229be8c805c05199e0179f163db31ed66d7a520e5d2217a`.
Production/Test/Editor Engine DLLs match. Per-process EXE/DLL identities and window visibility are recorded; current source seals and WIP checks are separate.

## Implementation / decisions

- Transient `AssetDependencyOrigin` values in Catalog retain canonical GUID, authored URI, classification and field occurrence. Repeated fields are retained;
  merged dependency edges and reverse indexes keep their existing authority. Registration, accepted loader candidates and authoring saves update origins
  within their existing commit/rollback boundaries. Alias changes normalize both edge targets and origins; unresolved valid GUID/URI values remain valid metadata.
- `asset.inspect` preserves its scalar `origin` compatibility field, exposes all known `origins`, and returns complete `dependency_origins` values, including
  unresolved URI references. Assets details use the same Catalog query. Query/inspect do not read documents, load assets or acquire pins to fill unknown fields.
  Records established only from the startup database index can remain unknown until normal typed discovery; this is not universal field-coverage acceptance.
- `AssetEditor::Reimport(Guid)` is the explicit authoring entry for Editor and Automation. It forwards to the original unified loader with ManualReimport and
  forced import. The public AssetSystem::ReimportAsset wrapper is removed. Failed reimport preserves last-known-good and exact old readers.
- Regression found SaveCandidate used CanonicalGuid's empty result for a valid, unregistered Texture GUID. The fix overwrites an origin only when canonical
  lookup succeeds. The unchanged real Sprite persistence regression now passes, preserving unresolved-reference fallback behavior.

## Build / source validation

Only build-debug is used. `build-debug-01.log` contains the combined ALL_BUILD plus selected smoke targets; it exits0.
After the actual Sprite regression, build02 incrementally recompiles AssetEditor and relinks production/tests, exit0.
Build03/04 target only Physics3DRetirementSmoke to migrate its old manual frame driver; build05 targets only Editor to repair explicit startup options.
All five logs and commands are retained. No production Engine source changes follow build02.

Physics harness compatibility required both its callback frame and production Render frame to use explicit Begin/terminal/Seal/generation wait.
The initial seal-only repair still allowed an extra implicit frame from redundant legacy notifications. Native stack evidence under physics-stack-03 shows
Main waiting in the next EnterPlayMode and the worker waiting for an empty implicit frame. The final harness uses BeginSubmissionFrame's existing wake,
calls Application::EndFrame to Seal and retains all original production Render wait/Scene retirement oracles. Engine rendering code is unchanged.

The first Editor supervisor attempt detected a visible window and stopped that test before any scenario steps. EditorMain parsed graphics/fixed-delta/render-size
options but applied them only in batch. Common ApplicationInitContext assignment now honors explicit options for ordinary startup as well; batch defaults and
special harness overrides retain their ordering. Subsequent runs report zero visible Editor HWNDs. No foreground interaction was performed.

## Real GPU path

`native-final-results.json` / `native-final-summary.json` combine14 current-Engine passes from native-02 with the independently rebuilt Physics test from native-04.
All15 final EXE/DLL hashes are rechecked against the current files; no binary drift. Failed/superseded attempts remain separate.

| Test / oracle | Actual result |
| --- | --- |
| Texture TGA + FBX Mesh first Load | Native uploads ready immediately; real worker decode, cold misses1/hits0 per owner |
| Same-GUID warm Reload | Validated cached payload hydration; misses1/hits1 for both owners |
| Authoring force Reimport | New usable version, ManualReimport reason and measured duration; counters remain1/1 because lookup is bypassed |
| Residency / exact snapshots |20 full acquire/evict cycles, shared-last-pin and retained V1 protections, actual draw/capture transport and fence drain |
| Actual tracked native allocations | Every drained cycle has fixture native allocation count0 and resident fixture payload count0 |
| Native live bytes |13,893,632 at both first and last drained cycle; Mesh DDC hits1→20, misses1 throughout |
| Native debug / GBV | Load and residency reports completed with GBV=true, ERROR/CORRUPTION0; native Shader PipelineLibrary miss warnings retained |
| Physics retirement |10 runtime +10 temporary Scene retirements; real worker reads after logical retirement, Render joins then releases world; SDK allocations/errors0 after shutdown |

The physical test's optional dual-observer mode requires InfoQueue1, unavailable in this run. It uses its existing local preservation/poll capture instead,
with GBV selected, all ERROR/CORRUPTION and lifetime assertions retained. Its report records `debug_transport=info_queue_poll` and production_render_wait_release=1.
It does not claim whole-shutdown D3D capture coverage beyond its existing test capture scope.

## Current-main comprehensive regression

Final native subset:15/15 PASS. Relevant CPU/authoring results include AssetPersistence111, AssetDiagnosticsAutomation48, AssetLoadPipeline1235,
AssetLoadMetrics57, Registry259, SceneAssetSeparation156, real import encoding/DDC, Physics3D Scene groups and Lua/physics integration.
The origin smoke saves an actual Widget with two Image fields sharing one unloaded Texture, queries while the document is temporarily offline, verifies both
field paths without load/pin/publication, then saves a distinct same-GUID version and verifies removal of the stale second field.
Persistence covers import/save/Unicode rename/move, rollback, retained identity, source metadata and reload; Scene separation covers18 Prefab refreshes/demand,
independent Scene instances, Play/Simulate and exact-version behavior. NativeUIAuthoring passes42 checks including patch/Undo ownership, HUD binding and Play lifetime.

`editor-driver-03/result.json` and `current-main-editor-03/` are the final functional Editor cold/hot pair:

- Both actual Editor processes use hidden-compat;1881 supervisor visibility samples observe zero visible HWNDs. No OS focus activation is requested.
- Same authored fixture, Main180 entities, Streaming2008 entities; normal MT/jobs/async-PSO alltrue, native Debug layer enabled, GBV disabled for the diagnostic control.
- Real asset query/load/await/save/reimport/release succeed. A new valid PNG source is written only to the project copy; initial focus message establishes
  FileWatch's snapshot and the next hidden WM_SETFOCUS triggers its real PollChanges/dispatch path. No manual reload substitutes for the watcher.
- SourceChanged publishes revision2, ManualReimport revision3. Cold hit/miss0/2 and hot1/1 remain unchanged across forced reimport.
- Play/Stop succeeds; physics advances12 steps in each run; Observe.on_create/on_destroy each occur once. Both Scene switches/reopen succeed.
- Each process completes600 frames and3 FinalBlit PNG captures; native Debug reports errors0, warnings267. Capture completion is transport evidence only.

## Failed GBV scenario / remaining gates

The same complete Editor scenario with GBV enabled (`current-main-editor-02/`) fails during startup with DXGI_ERROR_DEVICE_HUNG `0x887A0006`.
Its steps list is empty; its empty native message file is not a clean GPU validation result. D3DQueue observes the device-removed fence sentinel on a later submit;
this does not identify the earlier failing GPU pass. The subsequent same-scene Debug-layer control passes, isolating a configuration-sensitive failure without
establishing a cause. No MT/jobs/async-PSO feature was disabled. Full-Editor GBV remains FAILED/UNRESOLVED; no claim that lowering instrumentation fixes production.
Future diagnosis can enable DRED breadcrumbs/page-fault data and correlate exact submissions, without rerunning the unchanged passing asset smokes.

The successful Editor reports retain warning IDs971 (PipelineLibrary misses),974 (unwritten MRT channels),677 (PS output/RT type warning) and679 (unbound MRT output).
These warnings are not ERROR/CORRUPTION and are not a clean-render or visual acceptance. Shutdown also logs Type::InitBaseTypeInfo allocator warnings;
this run makes no leak-free/performance claim.

M6 stays IN PROGRESS / NOT ACCEPTED. Actual B1 Light/Dark visual/input, full delivery/package/Player, real five-minute TTL expiry, performance A/B and the complete
Editor GBV failure remain open. No A PHASE PASSED, M7, commit or push. Resume with README/progress/m6 and this focused report, then verify current identities.

Final identity/preservation check: final-verification.json verifies3387 runtime/test source files with zero drift,397 archived originals with zero corruption or
unexpected outside-task changes, all additional harness/entry backups, empty staged/unmerged state and git diff --check exit0. Its PASS denotes this requested
implementation/functional-test subset and preserved evidence; it separately records whole_editor_gbv.passed=false and m6_accepted=false.
