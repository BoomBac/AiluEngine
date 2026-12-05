# M3 load-pipeline validation

Status: PASS, 2026-12-05. M3 independent acceptance completed. STOP at M3; no M4 implementation or push is authorized.

## Purpose / Scope / Non-goals

Validate canonical owner single-flight, worker preparation, Required dependency ordering, usable owner publication and lifecycle cancellation.
Preserve accepted M2 ownership, metadata, commit, serialization, GUID and aliases. No residency/eviction or later milestone implementation.

## Architecture Constraints

Catalog owner-only; Registry sole registered-current cache. Prepared data and exact dependency snapshots are temporary request state.
No worker asset/Scene/Editor mutation or GPU creation. Owner integrates, joins prior render CPU readers and publishes only usable upload-backed candidates.
Resource creation/submission/completion remain separate; synchronous Load waits only an actual submitted creation fence, never per-asset device idle.

## Baseline / Target Outcome

M2 accepted code b57273c2; resumed HEAD 3fef2485 has only handoff documentation after M2.
Only initial dirty changes were local CMakePresets.json and untracked CMakeUserPresets.json, preserved as environment-only.
Build/binaries retain the existing isolated root F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/.
All new fixtures, TEMP/TMP, logs, caches and runtime evidence use F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/.
Current M3 source/exe/DLL/suite identities must be sealed after a successful build; old M1/M2 executables are not acceptance evidence.

## Relevant Files

AssetLoader, AssetCommon/Handlers/References/Registry, ResourceMgr, AssetEditor queue integration, GpuResource creation-fence query,
TextureImporter, Basic UI ready-snapshot acquisition, BuildAssetGraph Widget closure and focused native Test targets.
Interface/source boundaries: m3-interface-contract.md. Actual implementation remains source-authoritative.

## Milestones / Current Milestone / Progress

M0/M1/M2 remain accepted. M3 implementation, independent acceptance and final owning-source/diff review passed. M4+ remains held.

## Decision Log

- Existing ThreadPool/TaskGroup executes blocking IO; no JobSystem helper can steal the asset IO task or recursively wait for same-pool work.
- Mesh/Texture first discover immutable document references, then required leaf payload workers decode/hydrate, then owner constructs/uploads.
- Shader/Widget/Scene, AnimationClip artifact handling, skeleton remap/artifact store and unregistered embedded-source texture fallback remain owner work.
  Integration type/time, budget overruns and fallback logs expose these nonpreemptible paths; no performance conclusion is inferred.
- Widget Image and active ProgressBar texture brushes are Required because PostDeserialize consumes them. Strict Build reuses that shared extraction.
- Normal owner authoring ImportAsync remains its explicit authoring queue. Runtime LoadAsync uses the concrete load coordinator.

## Surprises & Discoveries

- Publication-listener reload/cancel must queue Registry state changes until the next owner boundary, including child cancellation paths.
- Mount replaces DDC; workers must drain before replacement. Stale epoch candidates and deleted required identities cannot gain publication authority.
- Texture Apply only enqueues upload; Material draw snapshots can otherwise be marked not ready in the first frame. Candidate publication now waits usable readiness.
- Cold Widget deserialization contained hidden synchronous asset Load calls. Required planning and ready-snapshot acquisition preserve the normal UI path.

## Validation

All paths below are relative to the new M3 artifact root. Failed attempts remain failed; later successful evidence does not rewrite them.

| Layer | Current evidence |
| --- | --- |
| Source review | PASS final worker/context/ownership, lifecycle, M2 contract and diff review; generated change is the normal line-number macro only |
| Build attempt 01 | FAIL: AssetLoader rapidjson include path; logs/build-m3-01.log and build-m3-01-receipt.json |
| Build attempt 02 | FAIL: new AssetLoadPipelineSmoke iterator subtraction selected generic Math overload; production ALL_BUILD completed, but full requested command failed |
| Build attempt 03 | FAIL: AssetLoader Request used missing state qualifier; logs/build-m3-03.log and receipt; corrected in source |
| GPU preflight with build02 binaries | FAIL before asset pipeline: native validation precondition lacked debug-layer config. No complete validation report, no zero-error claim |
| Read-only GPU failure diagnosis | gpu-debug02/debug_events.jsonl: first/second-chance C++ exception at D3DContext.cpp:1373; gpu-preflight02-receipt.json records binary SHA |
| Build attempt 04 | PASS complete Debug/focused/suite; build-m3-04-receipt.json. Preliminary checks below use this actual M3 build |
| Native pipeline attempt04 | Partial then FAIL at readonly-engine test-fixture authoring; 1000=1 prepare/1 integrate/1 commit and dependency cases passed; logs/pipeline-04.log |
| Registry / Build graph attempt04 | PASS258 / PASS actual Widget brush closure; quick-04/*/stdout.log |
| Shared extraction attempt04 | FAIL unsupported Widget field phantom dependency; actual owner fields audited and source fixed; earlier output retained |
| GPU native attempt04 | PASS resource first-use/cold2/warm2, exact snapshots/revisions; gpu-04/run-*/asset-load-gpu.json; GBV completed/errors0/warnings35/frames0 |
| Build05 / validation05 | Debug/focused/suite PASS; sealed24 checks22PASS; true readonly runtime URI/Sprite compatibility failures retained and repaired |
| Build06 / validation06 | Debug/focused/suite PASS; sealed24 checks22PASS, no source/binary drift; pipeline1224,Registry258,Registration52,Persistence110 |
| Script delivery06 | First rename FAIL system5; fresh serial same-binary run PASS48; underlying lock owner unconfirmed |
| BuildGraph06 new fixture | FAIL uninitialized enum serialization → _type:{} → JsonArchive String exception/CRT modal; test precondition fixed in build07 |
| GPU06 | PASS native2/hydrate2 + unbound Material identities, normal MT/jobs/asyncPSO; completed GBV/errors0/warnings35/frames0 |
| Build07 / validation-final | PASS full24 selected checks, source/binary drift false; superseded by later production compatibility repairs |
| Editor07 | FAIL cold startup: Scene PrefabInstances expected nonexistent PrefabAsset; no session/capture, native GBV/errors0; manifest restored |
| Build08 / validation08 | PASS full Debug +24 sealed checks; GPU08 PASS embedded pending/prepared vs authoring Texture fallback |
| Final reference review | Found extractor still emitted PrefabAsset after loader alias repair; changed to actual PrefabAssetDocument and added concrete reflection assertion |
| Build09 / build10 | PASS full Debug/focused/official suite09 + test-only10; production engine SHA 2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917 |
| Validation10 | FAIL23/24, no source/binary drift. Only new AssetReferencesSmoke reflection assertion AV; other original/new checks pass. Debugger proved missing LogMgr before Type::Find log; test-only foundation setup fixed in build11 |
| Native CPU/pipeline/Registry | PASS validation11:24/24, source/binary drift false; pipeline1235, Registry258, original Registration52/Persistence110 |
| GPU09 current production | PASS native decode2/hydrate2/8396256 bytes, first Load natives/draw snapshots usable, prepared and authoring fallback flags true; completed GBV/errors0/warnings35/frames0 |
| Capture / image analysis / scoped visual inspection | PASS two FinalBlit sequences, each3 consecutive frames71–73,576×256, nonuniform pixels; scoped cold/hot representative frames inspected |
| Strict package / actual Player | PASS133 assets/513 files; exact M2 identity/child/startup/81 Shader closure; actual strict Player normal exit0/scripts1/1/errors0 |

## Final independent acceptance — 2026-12-05

Current production is full Debug build09 plus test-only build11. Build10/11 do not alter production DLLs.
Engine SHA256: `2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917`.
Official suite: `be90167cba548261a110d516c9c18fe9893bc080a6068dffb15d6f78653b7042`.
Main/Editor/tests/official suite/strict package/actual Player package all have that exact DLL SHA.
Final checker rehashed all2143 sealed source files plus binaries/inputs/schemas after native validation; no drift.
Machine-readable aggregate: `final-native-acceptance.json`; frozen inputs: `validation-11/sealed-inputs.json`.

| Criterion / validation layer | Actual result / evidence |
| --- | --- |
| Source, ownership and M2 contracts | PASS handler/coordinator/Registry/reference final review; no Asset wrapper/parallel current pool/URI mirror/global service, no persistent GUID/alias/schema change |
| Debug compile/link | PASS `build-m3-09-receipt.json`; full Debug, focused targets, AiluBuild, PSO inspector and package_player. Test-only11 repairs host logging prerequisites |
| Canonical single-flight / budgets | PASS `validation-11/runs/AssetLoadPipelineSmoke/stdout.log`:1000 actual URI/GUID/alias/child waiters=1 prepare/1 integrate/1 group commit; bounded distinct workers/count/time budgets |
| Required closure / errors / soft edges | PASS cold chain3/shared1, cycle/self-cycle/missing errors with origin, OnDemand/build-only unloaded;22-handler typed extractor + Widget/effective Skeleton package closure |
| Lifecycle / state / callback | PASS deterministic real-pool cancel-one/all, newer reload, delete, mount/unmount/remount, shutdown/stale completion; owner callbacks; first/reload failures retain correct published revisions; no intermediate publication |
| Existing selected regression / CPU-only | PASS24/24 `validation-11/summary.json`; Registry258, original Registration52/Persistence110, script/cook/reference/Widget/migration and actual offscreen telemetry. Separate `no-project-cpu-11-receipt.json` exit0/JobSystem handoff+restart |
| Actual Mesh/Texture worker / upload | PASS `gpu-09/run-18043322104700/asset-load-gpu.json`:native decode2, artifact hydrate2,8396256 payload bytes, worker!=owner, revisions2, old snapshots retained; first Load native/draw usable |
| Normal business settings | GPU and both Editor runs preserve multithread rendering=true, graphics jobs=true, async PSO=true. No hot-reload/normal path/assertion disabled |
| Native GPU validation | GPU09 completed GBV/errors0/warnings35/frames0. Editor cold/hot completed GBV/errors0/frames599, warnings270/271. Raw `.messages.log` retained |
| Actual Editor lifecycle | PASS `editor-11/native/results.json`, both normal exit0; Main180/Streaming2008, Play/Stop, Physics3D steps, script create1/destroy1, native ERROR/FATAL0; DDC0→44 then44→44 |
| Capture transport | PASS two actual FinalBlit3 sequences: `editor-11/native/run-1-{cold,hot}/capture/session_1/capture.json` |
| Image/numeric analysis | PASS `capture-analysis-final.json`: consecutive71–73,576×256, nonuniform. Adjacent RGB MAE about0.001/channel; no general temporal/performance claim |
| Scoped visual inspection | `visual-inspection-final.json`: actual cold/hot representatives viewed; hall columns/ceiling/floor/pedestals/colored paths present, no obvious representative missing-content or blank-frame failure. Same frozen fixture M2 images are visual reference only; per-channel reference MAE<0.3 |
| Plugin environment restoration | PASS `editor-11/environment-report.json`:manifest bytes restored to SHA d942bbc4b43e43fd71351fae0038d5af96d150c908e8623d8dadcf7092c542af; no backup left |
| Captured PSO recipe | PASS `logs/recipe-final.log`:237=225graphics+12compute, exact project://Fixture/Shaders/S.alasset |
| Strict static package | PASS `strict-build-report-final.json`:133 assets/513 files, official suite/structure/dependencies; this report correctly says runtime not_run |
| Identity / delivery closure | PASS `closure-comparison-final.json`:133 persistent identities,6 children, startup and81 Shader logical sources/variant layouts equal accepted M2 metadata. No old M2 binary is current evidence |
| Actual packaged Player | PASS `player-final-pinned-ime/run-1/result.json`:loading/init/first-frame, expected Scene, exact exe/DLL/modules, script1/1, native ERROR/FATAL0, normal exit0 |
| Player initial module guard failure | FAIL `player-final/`:late five Sogou modules absent from the initial3 MacType pins. Exact paths/SHA inspected in desktop-module-pins-final.json; fresh rerun explicitly records all8, validator unchanged |

Test-host reflection failure10 remains in `asset-references-av-debug-01/debug_events.jsonl`:both AV chances in
LogMgr::IsEnabled→Type::Find→new assertion. Build11 adds only Allocator/LogMgr setup/teardown; the concrete Prefab-type and no-ResourceMgr/no-graphics assertions remain.

### Final limits

Warning IDs1361/677/679/971/974 are retained (sampler comparison and pipeline-library/PSO diagnostics); zero errors is not zero warnings.
GPU negative fallback tests deliberately log the missing Texture source error; all expected fallback flags pass. These expected errors are distinct from debug-layer errors.
Resource/CPU draw-state readiness is distinct from rendered output; both evidence layers were exercised.
1000 requests are real owner-queued CPU Atlas group requests, not1000 threads or a performance benchmark. Controlled interleavings are not an exhaustive scheduling/UAF proof.
Cold means new project Library/Artifacts, not a global OS/Engine/driver-cache flush. No speedup, peak/process-memory, residency or leak-free-process conclusion.
Owner still handles Shader/Scene/Widget construction, selected animation/skeleton serialization/remap and unregistered embedded external Texture fallback; these costs are nonpreemptible and budget-visible.
M2 OOM harness exclusions, reflection base-type allocation reports and strict Player source-isolation limitations remain unchanged.
No full B1 Light/Dark/input or every-asset visual acceptance is claimed. Local presets/junctions and main checkout dirty changes are preserved outside this checkpoint.

## Known Follow-ups / Limits

M2 limitations remain in m2-validation.md. No new performance or physical-residency claim.
GPU attempt04 produced35 debug warnings (sampler comparison and missing pipeline-library entries), retained in gpu-04-debug.json.messages.log.
Its FileAppender reports22 reflection base-type allocations at process shutdown (Type.cpp:382); this does not establish an asset leak or a leak-free process.
The owning reflection code is unchanged; no unrelated reflection-lifetime redesign is made.
CRT allocation-size exclusions in the unchanged M2 Registry fault harness remain exclusions, not exhaustive OOM proof.
Captured frames and CPU draw-state readiness are distinct evidence; the latter cannot substitute for actual rendered output.
Local CMake presets and junctions are excluded from production changes. Main checkout dirty changes are untouched.

## Outcomes

M3 accepted. All six criteria in m3-load-pipeline.md are satisfied by the final evidence below. Failed attempts remain failures.
Local code checkpoint: 31b5ffaa. M4 was neither read nor started; no push.

## Resume Protocol

M3 is accepted at31b5ffaa; identity record e67b4185 is docs-only. Read handoff-m3-accepted-2026-12-05.md, AGENTS.md, README.md, progress.md, m3-interface-contract.md and this report, then verify git/source identity.
Remain STOP AT M3. Copyable prompts are in resume-prompts.md; only a future explicit user M4 authorization permits reading/starting that milestone. Do not infer authorization from the prompt document itself.
