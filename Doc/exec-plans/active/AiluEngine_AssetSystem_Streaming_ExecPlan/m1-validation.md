# M1 validation ledger

Status: PASS. All required build/test/native gates and root diff/source/document review passed (2026-12-04). M2 was not started before acceptance.

## Scope and verification gates

| Requirement | Minimal evidence / task-root-relative path | Current result |
|---|---|---|
| Pure metadata / 10,000 rows / collisions / edit state / owner access | AssetDatabaseSmoke; M1/logs/AssetDatabaseSmoke-01.log | PASS:10,000 metadata rows,0 payloads,GPU absent |
| Shared typed Scene/Prefab references and subasset identities | AssetReferencesSmoke; M1/logs/AssetReferencesSmoke-final.log | PASS:Scene21/Prefab19; shared identity collision cases included |
| Real fixture unloaded GUID/URI/type/child queries, zero handlers/payloads | AssetCatalogFixtureSmoke; M1/logs/catalog-fixture-final.log, catalog-kind-final.log | PASS:156 records,0 handler calls,0 payloads,2 restarts; unknown manifest-child kind negative case PASS |
| Restart, slot reorder, alias, project-only unmount | AssetCatalogFixtureSmoke + AssetPathSmoke; M1/logs/catalog-fixture-final.log, AssetPathSmoke-01.log | PASS scoped CPU checks; URI regression0 failures |
| Unicode import and URI/native path encoding | AssetImportEncodingSmoke; M1/logs/import-encoding-01.log | PASS |
| Registration, conflicts and owner callbacks | ResourceRegistrationSmoke; M1/logs/registration-owner-final.log | PASS:63 checks, including noncreating worker handle lookup |
| Generic file transactions, read-only, rollback, publication and persistence | AssetPersistenceSmoke; M1/logs/persistence-final-02.log, M1/persistence-final-02/report.json | PASS:107 checks; CPU-only, no GUI/GPU/script execution claim |
| Native migration record/replay and load/save/reload | AssetMigrationSmoke; M1/logs/migration-record-final.log, migration-replay-final-03.log | Record + repaired final replay PASS |
| Scene/Prefab/HUD/embedded Build and Script closure | BuildAssetGraphSmoke, ScriptResourceGraphSmoke, ScriptAssetReferenceSmoke; M1/smokes-second/results.json | PASS:each exit0; Cook/Widget also exit0; final strict package/Player PASS below |
| No-project startup/shutdown | M1/logs/no-project-cpu.log, no-project-gpu-final.log | CPU PASS:JobSystem lifecycle0 failures; native offscreen GPU no-project PASS:0 failures |
| Strict package and native Player | M1/strict-build-report-owner-final.json; closure-comparison-owner-final.json; player-owner-final/run-1/result.json | PASS:133 assets/512 files;133 identities/children/startup/81 strict shaders match M0; native Player1 run passed,normal exit0,script1/1,error0 |
| Editor open/Play/Stop/reopen and save/reload coverage | M1/editor-owner-final/native/results.json; CPU migration/persistence above | PASS:one native cold/hot pair,2 normal exits0,all scenario steps pass,script1/1 per run,native errors0; save/reload covered by migration/persistence |
| Worker shader provenance and native Recipe | M1/logs/recipe-owner-final.log; editor-owner-final/native/project-1/Library/PSO/recipes.bin | PASS:235 records=223 graphics+12 compute; exact project://Fixture/Shaders/S.alasset hit by typed inspect; no M0 performance comparison |
| Full compile/link | M1/logs/build-debug-m1-01.log; M1/logs/build-m1-owner-final.log | PASS:prescribed full Debug and combined final targets |
| Final change review / milestone sign-off | Root-owned final diff/source/document review | PASS: staged source/tests/new files, architecture consistency and git diff --check; generated-code edits0 |

All generated logs, runtime files and packages go under F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M1/.
Do not replace the frozen M0 binary, fixtures or evidence. Compare CPU payload, logical GPU and backing domains separately.
A metadata-only test must check actual runtime-object count, not an omitted diagnostic rows array.

## Validation boundaries and remaining work

- Earlier failing runs stay preserved. Registration failures in smokes-first/second are superseded by smokes-final-01's Registration PASS;
  the earlier Persistence failure is superseded by persistence-final-02's107-check PASS. Do not relabel whole mixed batches as passing.
- The initial BuildGraph AV was traced to its missing LogMgr host initialization; the fixture also used an invalid Scene reflected type spelling.
  The targeted fixture/lifecycle repair passed BuildAssetGraphSmoke in smokes-second; no production type alias or failing-case removal was added.
- Final suite:`a3efcc5cc69e81b2a9703060ef950acdd8c3a03476d874d4ab548f261f1079c6`; build-m1-owner-final and strict-owner-final PASS.
  Static package structure/runtimeSuite/staticDependencies passed133 assets/512 files. closure-comparison-owner-final matches133 identities,
  children/startup and81 strict shaders. M1/final-native-acceptance.json gathers the final assertions; root final review/sign-off passed.
- Editor cold/hot JSON was checked directly: both scenario_success=true,exit_code=0,script create/destroy1/1,native_log_errors=[].
  Both native logs show com.ailu.blender_livelink loaded and stopped. editor-owner-final/environment-report.json proves same staged DLL,
  physical library containment and exact original manifest restoration (manifest_restored=true; original/restored SHA equal).
- Recipe typed INSPECT PASS:235 records (graphics223,compute12), exact project://Fixture/Shaders/S.alasset found.
  CaptureRecipe=true was necessary correctness evidence for immutable worker provenance. These runs are not M0 CaptureRecipe=false performance comparisons.
- Player final JSON proves passed=true,normal_exit=true,exit_code=0,script create/destroy1/1,native errors0.
  Eight desktop extension modules retain explicit path/SHA pins; source_isolation.confirmed remains false. Native package proof does not establish source-directory isolation.
- Earlier Editor/Player startup owner-thread failures and6 debugger throws remain rejected attempts. Final repairs use noncreating Registry lookup,
  exact graphics/compute document URI immutable input and owner-serial Editor bootstrap; no Catalog worker access or plugin path policy weakening was authorized.
- All required gates and root final review/sign-off PASS. M1 is accepted; the next milestone may now be read after committing this checkpoint.
  User steering remains batch fixes and one necessary final correctness regression unless a new failure/change requires repetition.

## Temporary migration inputs (remaining staged work)

- Asset is a non-Object candidate/payload adapter. A bound adapter routes GUID/metadata/edit state to AssetDatabase and owns no separate URI index.
- ResourceMgr::_loaded_assets holds only on-demand adapters for the existing handler/save pipeline. Startup catalog enumeration must not populate it.
- Existing _global_resources/_sub_assets/AnimationClipLibrary strong caches remain M2 migration inputs; they have not moved into Catalog.
- Existing transient runtime-resource registration remains an M2 consumer migration input, outside Catalog.
- Historical ResourceMgr/ResourceSystem names and static resolver methods remain temporary entry points. Static resolution delegates only to the live instance Storage; no fallback roots.
- M1/M2 legacy asset loading executes on owner as explicitly approved for C01. M3 must restore parallel immutable prepare with owner commit.

## Source differences addressed by M1

- Scene Build scanning used separate JSON fields while Prefab used typed documents. Shared typed extraction corrects missing Vfx references, entity-GUID false positives and disabled-component handling; diagnostic field origins remain explicit.
- Embedded material canonical/legacy identity calculation and SpriteAtlas child identity extraction now have one CPU implementation for Build and Catalog.
- Static roots previously existed before ResourceMgr; explicit initialization and CPU include roots eliminate that hidden configuration authority without reordering Graphics initialization.
