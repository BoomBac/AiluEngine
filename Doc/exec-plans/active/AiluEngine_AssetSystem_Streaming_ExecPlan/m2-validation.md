# M2 validation and checkpoint

Status: PASS, 2026-12-05. Stop after M2; M3 remains on user hold.

## Purpose / Scope / Non-goals

Accept the single-current Registry migration, unified owner/child publication, Engine authoring, concrete non-asset owners and migrated consumers.
No worker prepare/integrate pipeline, residency pins, automatic eviction, Entity Streaming or M3 implementation is included.

## Architecture Constraints

Catalog remains owner-only metadata authority. Registry is the sole system-level registered-current strong cache; consumer Refs retain exact versions.
Handlers return unpublished candidates or serialized bytes. No Asset payload adapter, parallel URI owning pool or replacement runtime resource singleton remains.
Persistent GUIDs, URI/type identity, child selectors and legacy aliases remain compatible. CPU joins and GPU fence retirement remain distinct.

## Baseline / Target Outcome

Accepted input: M1 7a6e663c. The 2026-12-05 handoff preserved uncompiled M2 WIP; the user explicitly resumed and authorized core migration, cleanup and validation.
The outcome is a compiled and exercised M2 checkpoint, preserving earlier failed attempts rather than relabeling them as passing.

## Relevant Files

- Engine Assets: AssetCommon, AssetDatabase, AssetRegistry, AssetRef, AssetHandlers and new AssetEditor.
- ResourceMgr, EngineRuntime, Application, RenderDefaults, Material, GraphicsContext and actual feature/component owners.
- Editor Browser/drag/preview/session/Undo/Inspector/Automation/Graph/Vfx/Widget consumers; Blender Live Link authoring.
- Test focused target: asset_system_m2_acceptance_targets; independent Test/NativeSdkConsumer.
- Actual evidence root: F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M2/.

## Milestones / Current Milestone / Progress

M0 and M1 retain their prior acceptance. M2 implementation, necessary validation and final source review passed. M3+ was not read or started.
The overall split ExecPlan remains active because subsequent milestones are user-held.

## Decision Log

- Internal current uses Ref<Object> for existing mutable domain contracts; default handle Resolve is const. Mutable acquisition grants no cross-thread mutation permission.
- Owner-synchronous LoadAsync/ImportAsync remain the approved bridge. Load/reload/unregister defer during notifications; authoring rejects reentry and callers may queue explicitly.
- Publication and metadata-only registration stage affected Catalog/Registry nodes, keeping unrelated metadata and versions untouched. Failure restores local nodes without allocation.
- Defaults are EngineRuntime-owned; non-Object Font and generated default textures are excluded from the registered-asset payload collector.
- Save receives concrete snapshots. Legacy material identity preparation runs in authoring before pure handler serialization, not inside handler disk writes.

## Surprises & Discoveries

- Normal AHT regeneration requires generated includes to be last. Generated diffs are macro line offsets only; no generated file was hand edited.
- Debug STL iterator-proxy allocation in noexcept move constructors aborted the original fault harness before Registry. The repaired harness excludes allocations
  of sizeof(std::_Container_proxy), including unrelated equal-size allocations; this is a stated coverage boundary, not exhaustive allocation-failure proof.
- Reload header identity originally reached the handler too early; it now rejects before handler work and preserves last-known-good state.
- Atlas cloning could conceal duplicate input Sprite identities; preparation and clone preflight now reject them before file/metadata changes.
- Legacy import and no-project Font tests still assumed old handler/cache responsibilities. They were migrated while retaining identity, exact-byte and owner assertions.
- A lifecycle-test build attempted deployment while AiluBuild held a DLL. The rejected build is retained; retry after the tool exited passed.
- The composite SDK shell initially inherited a prior native LASTEXITCODE. The SDK report itself passed all six cases, unchanged Engine database and no new source files.

## Validation

All paths below are relative to the M2 evidence root.

| Layer | Result and evidence |
| --- | --- |
| Full Debug / focused targets / official suite | PASS: build-m2-09-receipt.json; final focused tools/targets build-m2-tools-14-receipt.json |
| Final targeted lifecycle test | PASS: logs/build-lifecycle-16.log and logs/no-project-gpu-owner-final.log; only test assertions changed after the sealed main suite |
| Registry versions, group reads, retirement, generation, failures, scaling | PASS243 checks; validation-final/runs/AssetRegistrySmoke/stdout.log |
| Debug CRT failure modes | PASS89/39/13/70 rejected points for publish/unregister/clear/metadata; stated proxy-size exclusion applies |
| 1k/10k publication and removal | PASS exact fixed-degree slot/object/dependency operation counts; no wall-time complexity or optimization claim |
| Catalog / shared extraction / real fixture | PASS: metadata10000 with zero payload; references and catalog fixture in validation-final/runs/ |
| Registration / persistence | PASS52 and PASS110; failure/collision/old snapshot/locked file/read-only/rename/move/Atlas checks retained |
| Import, Script, Build/Cook, Widget, memory and migration | PASS: validation-final/summary.json, 23 runner checks including fixture preparation and migration record/replay |
| CPU and GPU no-project lifecycle | PASS: logs/no-project-cpu-final.log and logs/no-project-gpu-owner-final.log |
| Independent SDK | PASS six native cases: sdk/run-20261205-135750-475/result.json, using matching final Engine DLL |
| Native Editor | PASS one cold/hot pair: editor-01/native/results.json; normal exits0, scripts1/1 each, native ERROR/FATAL0 |
| Plugin staging/restoration | PASS: editor-01/environment-report.json; original manifest SHA restored, no backup left |
| Recipe provenance | PASS236 records=224graphics+12compute; exact project://Fixture/Shaders/S.alasset; logs/recipe-final.log |
| Capture transport / image analysis | PASS2 sequences x3 contiguous 576x256 FinalBlit frames, nonuniform pixels; capture-analysis.json; representative frame inspected |
| Strict project package | PASS133 assets/513 files, suite/structure/dependencies: strict-build-report-final.json |
| Identity and closure comparison | PASS133 identities,6 children,startup,81 Shader sources and variant layouts match M1: closure-comparison-final.json |
| Real strict Player | PASS one normal exit0, first frame, scripts1/1, native ERROR/FATAL0: player-final/run-1/result.json |
| Cross-run Engine identity | PASS main/Editor/tests/official suite/project package/SDK DLL SHA match: final-native-acceptance.json |
| Source review | PASS old adapters/pools/runtime-ID owners removed, third-party sources unchanged, generated offsets reviewed, diff check passed |

## Known Follow-ups / Limits

- No performance conclusion. Provider payload excludes non-asset owners and is neither process RAM nor physical GPU residency.
- Three FinalBlit frames per run are scoped rendering evidence, not exhaustive Editor theme/input or temporal acceptance.
- Player author-source isolation remains unconfirmed. Eight desktop extension paths/SHA pins were verified individually.
- Strict packaging reports one optional PSO_RECIPE_VARIANT_SKIPPED for a non-catalog PreExposureDomainTransform recipe record.
  Shader source/variant closure and real Player still pass. Net package file +1 versus M1 is Project/PSO/recipes.bin.
- Earlier failed build/runtime/fixture attempts remain preserved. Registry fault injection does not cover excluded allocation sizes or every system-level OOM path.
- Existing runtime raw borrows, RAII residency/eviction and actual worker preparation remain future milestone work; no guarantee for those absent capabilities is implied.
- Local CMake preset redirection is environment-only and excluded from the source checkpoint.

## Outcomes

M2 acceptance criteria are satisfied by the source and scoped evidence above. Root final review passed; local checkpoint b57273c2 is saved, not pushed.
The main checkout's unrelated dirty changes were not incorporated or overwritten.
Current handoff: handoff-m2-accepted-2026-12-05.md. Copyable prompts: resume-prompts.md.

## Resume Protocol

STOP at M2. A future explicit user instruction is required before reading/starting M3. Resume from README.md, progress.md, this ledger and actual source;
do not treat the original paused handoff as the current execution state or discard its historical failure evidence.
