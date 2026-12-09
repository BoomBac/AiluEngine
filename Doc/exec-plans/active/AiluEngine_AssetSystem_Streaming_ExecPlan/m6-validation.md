# M6 validation — current master, 2026-12-08

Latest: [origin/reimport, real GPU and current-main regression](m6-origin-gpu-regression.md) records the requested implementation and final15 native passes,
the cold/hot Editor functional passes, all actual failures/repairs and the unresolved full-Editor GBV device hang. Full M6 acceptance remains open.

## Scope and baseline

M6 IN PROGRESS. Resume HEAD `058eebf910375b46006eea4dd21e628df3580b13`, branch master.
Preserve existing main WIP; no commit/push or foreground tests requested.
Evidence root: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M6_20261208_01/`.

`baseline/` archives HEAD/status and 361 original files. The first denied shell write made no partial source changes (all archived hashes matched).
The original unchecked global replacement was rejected by automatic approval review. The accepted alternative validates C++ lexical identifier pairs,
skips comments/literals/generated/third-party/persistent assets/configuration, preserves line endings and records exact before/after hashes in
`type-migration/manifest.json`; `type-migration/before/` preserves this round's completed semantic edits before the type rename.
The controlled migration covered 246 source files; subsequent checks additionally migrated BlenderLiveLink's clean plugin consumer and Test/AssetResidencyGpu.inl.
Final inventory includes C++ include fragments, generated outputs and new files:1764 files, zero legacy API tokens/includes. `source-checks.json` seals their hashes.

## Source checks

- `git diff --check` passes for the implemented changes; pre-existing checkout line-ending notices are not runtime failures.
- Old runtime API tokens and old includes are absent from the audited implementation. Historical messages/comments are retained; source/header ownership moved to
  `Engine/{Inc,Src}/Framework/Common/AssetSystem.{h,cpp}`. Whole tracked-source inventory is used for final checks, including Plugins.
- Scoped access/load surface: old GetAssetHandle(1), GetRef(3), raw Get<T>(3), LoadAssetRef(2), Load<T>(2), Acquire(1), LoadSnapshot(2) =14 overloads;
  final GetHandle(3), Load<T>(2), Acquire(1), LoadSnapshot(2) =8. Static system access is separate. Public mutable Registry access goes from1 to0;
  four facade subscription functions and one read snapshot entry are added. LoadAsync remains a thin wrapper over the existing coordinator for real consumers.
- System-owned current payload cache remains one Registry; no new payload cache/service/loader. New files provide value diagnostics, one native UI panel and
  Test-only fault injection/CPU Automation coverage. Existing lifetime/thread/asset-format rules remain intact.
- Changed Python/JSON diagnostic consumers parse successfully; current and historical profiler symbol names remain recognized.

## Debug build

Command (one combined invocation per repair round):

```text
cmake --build --preset build-debug --target ALL_BUILD AssetDatabaseSmoke AssetRegistrySmoke ResourceRegistrationSmoke AssetLoadPipelineSmoke AssetResidencySmoke SceneAssetSeparationSmoke AssetDiagnosticsAutomationSmoke BuildAssetGraphSmoke CookPipelineSmoke EngineRuntimeBaseSmoke
```

- `build-debug-01.log`: FAIL, Engine. Two migration defects: VolumetricFog ComputeShader::SetTexture needed `blue_noise.get()` after retaining a Ref;
  VolumetricClouds used a legacy `Inc/Framework/Common/ResourceMgr.h` include. Both fixed together after the round completed.
- `build-debug-02.log`: FAIL, BlenderLiveLink's omitted consumer still referenced the old header; Engine/Editor link. Plugin type/include fixed together.
  New smoke directly includes Undo.h for CommandManager, and distinguishes automation ExplicitKeep demand from separate coordinator InFlight demand before shutdown.
- `build-debug-03.log`: production/default targets and nine selected smokes build; last target EngineRuntimeBaseSmoke fails because its included
  AssetResidencyGpu.inl still uses the old type/config names. The resulting100+ errors are a cascade from those names, not100 independent defects.
  Fix the six names and extend the source inventory to .inl/.ipp/.inc/.ixx as well as ordinary translation units/headers.
- `build-debug-04.log`: PASS, exit0 for the initial combined command above. Its identity is historical after the load-statistics follow-up below.
  Four build attempts are preserved; subsequent attempts address concrete failures rather than optional intermediate verification.

## Necessary background tests

Prepared `RunBackgroundSmokes.ps1` in the evidence root. It starts only ten specified CPU/Automation smokes with `CreateNoWindow=true`, redirects stdout/stderr,
keeps fresh per-test fixtures/TEMP/TMP on F, records executable/Engine hashes and exits/timeouts, and performs no foreground Editor/Player/capture tests.
EngineRuntimeBaseSmoke is limited to `--job-lifecycle` (graphics mode None).

`cpu-01/summary.json`: PASS10/10, each process exits0, no timeout/binary drift. Actual Debug DLL is Engine_d.dll;
runner and final source/binary records use that filename, not an assumed Engine.dll.
Engine SHA256: `b4a9025ff8ca08e2583547264dd4caaed1087472e55928d5d3109fbe7fe7111f`.

| Test | Actual result |
| --- | --- |
| AssetDatabaseSmoke |10k metadata rows, payload0, graphics absent |
| AssetRegistrySmoke |259 checks;1k/10k publication slot/index counts linear |
| ResourceRegistrationSmoke |52 checks |
| AssetLoadPipelineSmoke |1224 checks, including existing1000-request single-flight oracle |
| AssetResidencySmoke |198 checks, existing20 cycles plus no-load/no-pin diagnostics regression |
| SceneAssetSeparationSmoke |156 checks; Animator round-trip and18 Prefab refresh/demand-baseline checks |
| AssetDiagnosticsAutomationSmoke |37 checks; metadata query/inspect/stats, ExplicitKeep demand, immediate timeout, caller isolation, actual Ready, session release, shutdown |
| BuildAssetGraphSmoke |CPU closure/diagnostics/deterministic reports |
| CookPipelineSmoke |Cache keys, atomic writes and hit/miss reason regression |
| EngineRuntimeBaseSmoke |CPU JobSystem/base lifecycle,0 failures |

No additional test repetition or compilation is needed for these unchanged final sources. Process wall times in runner JSON are smoke execution times, not asset profiling.
Source preservation check:361 archived originals;92 remain byte-identical,269 change only within the identified migration/documentation/diagnostic consumer set;
unexpected changed paths0. HEAD remains the resume SHA, master; staged/unmerged index empty. This is not a commit of the original WIP or these changes.

## Deferred gates and known limits

- B1 Light/Dark actual visual/input acceptance is not run under the user's no-foreground instruction.
- Actual GPU retirement/live allocation cycles, normal Editor cold/hot, full asset authoring/reimport paths and strict-package/actual Player delivery are not re-certified.
- At the initial run, per-asset timing/reason/DDC counters were untracked; the follow-up below resolves that implementation gap. Logical CPU/GPU payloads cover known subsets only.
  Pending native retirement, retired exact versions, allocator/process memory and physical GPU residency remain different domains.
- Existing accepted M0–M5 evidence remains historical for its exact source/binary identity; it does not certify this dirty combined main tree.
- Five-minute wall-clock TTL expiry is source-reviewed; the smoke tests immediate timeout, explicit session release and service shutdown, without a five-minute wait.
- No performance speedup, leak-free, complete visual, A PHASE PASSED or M7 claim.

## Next step

Current source/build/background subset is verified. Keep M6 IN PROGRESS: deferred UI/GPU/complete-delivery gates are recorded above; the three requested load observations are implemented below.
Resume from this identity and evidence; do not rerun passed unchanged checks or enter M7 without satisfying M6's remaining independent gates.

## Load-statistics follow-up — 2026-12-08

User authorized continuing with the three unimplemented observations. New evidence root:
`F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M6Metrics_20261208_01/`;19 current files archived before edits under baseline/.
Branch/head remain master/058eebf910375b46006eea4dd21e628df3580b13. Prior M6 and unrelated main WIP are retained; no commit/push.

### Implemented contract

- Load observations are scalar Registry-slot data, one canonical owner per load group, with no payload references or additional cache/service.
  Children expose owner data. Evict preserves history; unregister/new slot generation clears it. GetAssetDiagnostics(false) acquires no pin, resolves no payload and performs no IO.
- A new physical attempt records its accepted cause and clears duration. Steady-clock elapsed time ends at Ready, Failed or Cancelled and includes queue,
  dependency waits and integration. Coalesced waiters and already-Ready reuse add no attempt; terminal observations are visible before publication notifications.
- Texture/Mesh worker preparation and Clip owner integration mark actual Asset DDC lookup results. A usable, type-validated artifact is a hit; a missing/unusable
  artifact is a miss. No cache/fingerprint, forced import, Cooked payload and durable .almesh input do not pretend to be misses. Before any observed lookup,
  both counters are unavailable; after the first miss the measured totals are hits0/misses1. Counts accumulate for that registered owner.
- Worker observations enter Registry only after existing generation/epoch/slot/request checks. Discarded completions cannot overwrite new observations.
  Abrupt preparation exceptions that cannot return an observation are not counted as inferred cache outcomes. Shader/PSO/driver caches remain separate.
- Agent nullable last_load_reason joins the existing duration/hit/miss fields; native panel labels identify the owner and end-to-end attempt scope.

### Build and background validation

```text
cmake --build --preset build-debug --target ALL_BUILD AssetLoadMetricsSmoke AssetLoadPipelineSmoke AssetDiagnosticsAutomationSmoke AssetRegistrySmoke
cmake --build --preset build-debug --target AssetLoadMetricsSmoke AssetLoadPipelineSmoke AssetDiagnosticsAutomationSmoke AssetRegistrySmoke
```

First command's production ALL_BUILD succeeds; its first selected new smoke fails only on an unqualified Render::g_pGfxContext test assertion. Scoped build02 fixes
that, then discovers the new Automation assertion used AsDouble rather than existing IsFloat/AsFloat. Scoped build03 exits0 for all four targets.
Production source compiles once; later repairs modify test assertions only. Failure logs are preserved, with no test threshold/guard lowered.

`RunBackgroundMetrics.ps1 -RunName background-01` runs each process with CreateNoWindow=true and fresh F fixtures/TEMP/TMP; results and EXE/Engine hashes are saved.

| Test | Result |
| --- | --- |
| AssetLoadMetricsSmoke |PASS57: real Clip DDC cold miss, warm hit, corrupt artifact miss/rebuild, forced bypass, no-cache unknown, held queue time, coalescing, Ready reuse, eviction, cancellation, failure, unregister/re-register reset; g_pGfxContext remains null |
| AssetLoadPipelineSmoke |PASS1224: existing unified loader/single-flight/dependency/cancellation/generation regressions |
| AssetDiagnosticsAutomationSmoke |PASS38: existing request ownership plus actual last_load_reason/float duration and non-DDC Graph null counters |
| AssetRegistrySmoke |PASS259: existing version/lifetime/transaction and1k/10k linear index regressions |

All four exit0, no timeout/binary drift. Engine_d.dll SHA256:
`4a5c0f5cfd0f7902fe0866f0bd4cb587eff6dbee4519400fda6195518d5f0cc3`.
No foreground Editor/Player, GPU resource loading or image capture is performed. Texture/Mesh DDC producer code is compiled and reviewed; its rendered GPU use is
outside these CPU-workload tests. Original complete-M6 UI/GPU/delivery gates remain open. No additional build/test repetition is required absent a new change/failure.
