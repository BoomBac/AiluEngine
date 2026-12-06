# M5 — Scene document / runtime instance validation

## Purpose / Scope / Non-goals

M5 separates the registered SceneAssetDocument from independently owned ECS Scene instances, reuses common entity restoration for eager Scene/Prefab/subset,
and preserves explicit editing-instance saving and ordinary Editor/Player workflows. This report covers M5 only. No entity scheduler/distance streaming,
M6 implementation/acceptance, push, performance target or process-memory claim is included.

## Baseline / Architecture Constraints / Relevant Files

- Worktree: C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine; branch codex/asset-system-streaming; resumed HEAD4f91456a.
- Accepted M4 code7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017 is an ancestor; subsequent committed changes at restoration were Markdown only.
  Initial dirty CMakePresets.json and untracked CMakeUserPresets.json are local isolation configuration, preserved and excluded from commits.
- Evidence root (all relative evidence paths below): F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/.
  Actual M4 binaries/config/suite were frozen before overwrite: baseline/freeze-receipt.json,464 files,443 cross-checked against M4 seals.
  Plugin supplement was later copied from immutable accepted M4 staged evidence; its receipt states that chronology. M4 baseline/ held M3 and was not substituted.
- Catalog remains owner-only metadata authority; Registry remains sole system current cache. AssetLoader/single-flight/Required scheduling and M4 demand,
  version binding, dirty/edit protection, grace/budget/manual eviction and RHI fence retirement are retained.
- Core owners: AssetHandlers/AssetLoader/AssetEditor/AssetDatabase, SceneMgr in Scene.h/.cpp, EntitySerializer/PrefabSystem,
  explicit Editor saves and existing Player OpenScene. Architecture updates: asset-system, scene-ecs, threading, runtime-lifecycle, rendering.

## Target Outcome / Milestones / Current Milestone

All five M5 criteria pass on final batched build08, sealed29/29/Scene156 and matching native08/09 gates. Source/diff/architecture review passed; independent aggregate/hash/checkpoint verification3332 checks PASS. STOP AT M5, no push.
M0–M4 remain accepted; M6+ remains USER HOLD. This split ExecPlan stays active because future milestones are held, not completed.

## Progress / Decision Log

- Registry publishes only the pure document. Loading it creates no ECS, scripts, physics or GPU state and acquires no entity payload demand.
  Original GUID/URI/format and compatible full or short Scene header spelling survive load/save; Build closure retains all required dependencies.
- SceneMgr prepares the actual eager instance closure through existing requests/WaitLoad, validates every occurrence/type and final whole-batch exact version,
  then activates a fully restored replacement. Failed open preserves active instance and Play/Simulate state. Dirty reopen is rejected.
- ResolvedAssetSet is concrete transaction/instance consumer ownership, not a second cache or resource pin counter. EntitySerializer borrows it,
  does no IO/Catalog lookup/new pin acquisition, and shares initial component restoration with Prefab. Existing Prefab remap/override/refresh stays domain-owned.
- Preflight precedes shells/components/hierarchy; failure destroys only new shells and restores revisions/dirty state without flushing unrelated deletions.
  ComponentManager parallel-array/lookup allocation rollback and disabled Register copy/move were minimally repaired for those guarantees.
- Explicit SaveScene captures the manager-owned editing instance and uses expected edit/snapshot revisions plus the existing atomic authoring transaction.
  Generic dirty Scene document Save refuses stale data. Notification-time new edits remain dirty. Play/temporary clones cannot overwrite source documents.
- Play intentionally retains existing exact/procedural ECS snapshot clone semantics, including unsaved edits/retired versions; it shares common runtime reset,
  clears borrowed editor commands, preserves disabled components and creates independent mutable GPU caches. Reacquiring current assets through a document clone
  would violate the accepted fixed-version contract. Actual source Scene render capability decides whether GPU cache allocation is needed.
- Prefab prepared bundles use actual entity consumers in the existing Scene collection. Each group shares one Ref/binding control; Refresh probes borrow it,
  actual/new subtree consumers retain it, and successful Refresh replaces their effective closure. A latest actual+incoming union is installed before mutation
  so partial failure remains safe and bounded. Actual destruction releases the consumer; Unpack/detached survivors keep demand. No independent count/cache.
- Owner/main restoration, JobSystem preparation jobs, ThreadPool IO, render recording/submission and GPU queue/fence remain distinct.
  Scene Ref retirement waits for recording readers; native allocations retain existing RHI fence retirement. No feature/guard/assertion was disabled.

## Validation — final identity and independent acceptance

Final full build08: `cmake --build --preset build-debug --target ALL_BUILD asset_system_m5_acceptance_targets AiluBuild PsoRecipeCacheSmoke package_player`.
Log/receipt: logs/build-m5-08.log and build-m5-08-receipt.json. No build-develop was used. All related fixes were batched; no further intermediate build
was used during final native/package/review closeout.

- Engine SHA256: `cd85dea6a2610cdd927c02f01dd29f2d9af6940352c6c438550f5f2c2b268c75`.
- Official suite ID: `0ec9a4f83b49867ced4648899b4f922b215ff93a27963c1e559c5135df5a9905`.
- Source/build seal: validation-08/sealed-inputs.json (2147 source files,27 selected test executables); driver-inputs-08.json seals26 driver/input identities; driver-inputs-09.json adds3 exact observation/config inputs (all original26 unchanged).
  Current Engine/test/Editor/official-suite/strict-package/private-Player copies are independently compared; M4 binaries cannot prove this acceptance.

| M5 criterion | Actual final evidence/result |
|---|---|
| Pure CPU document and persistent identity | SceneAssetSeparationSmoke156 checks; no GraphicsContext/ECS/script/physics/entity dependency load; real missing graphics dependency document still loads; short Scene alias read/save preserved |
| Two independent instances and retirement | CPU GUID/instance/edit/destroy independence; retirement-08 actual4 runtime+4 temporary scenes,8 CSV rows with real render reader borrows; joined reader ordering preserved;16 GBVframes/errors0/warnings240 |
| Scene/Prefab/component/save/workflow compatibility | Physics3DSerialization7 groups (Prefab local identity/overrides/refresh/disabled/component slots/reload/numerics), Physics3DScene8 groups; Scene156 includes hierarchy/Environment/2D/HUD metadata/disabled Play/dirty/save listener/Simulate; migration record/replay; normal Main/Streaming/Play and Script lifecycle below |
| Subset and atomic failure/common serializer | Scene156 subset/missing parent/invalid/preflight checks; targeted ComponentManager fault3 and postconstruction1 rejections, no allocation-size exclusion; revision/GUID/other-entity preservation; owning-source review confirms one initial restore switch and no serializer Load |
| Ordinary Editor/Player/BuildGraph/Debug | Full Debug08; sealed29/29; current Editor09 cold/hot plus HUD09 actual native/captures/visual inspection; current strict133assets/513files; separately actual Player08 normal exit0 |

Sealed CPU/regression: validation-08/summary.json + results.json,29/29, source_drift=false/binary_drift=false.
Includes Registry259, Residency183, Registration52, Persistence111, Pipeline1224 (1000 owner requests ->1 prepare/1 integrate/1 commit),
ScriptResourceDelivery49, BuildGraph/Cook/Shader URI/Widget/encoding/script/migration checks. 1000 requests is not1000 threads or a performance result.
CPU-only runtime lifecycle: cpu-lifecycle-08/receipt.json, current binary, JobSystem0 failures.
Animator now has an explicit real CPU Clip, nondefault speed/play/root-motion and disabled-state instance/capture/SaveSceneDocument/reload field-equality test,
with runtime handles reset. Normal fixture Animator/Clip eager load/Play is additional evidence, not exhaustive animation playback or pose/visual acceptance.
The real demand oracle also performs18 Prefab Refresh calls across two instances, source switch, actual override, actual root deletion and Unpack/detach child
survival/deletion, checking existing Registry dependency/total pin baselines without use_count or new production counters.

Native Editor09: editor-09/native/results.json and per-run raw logs/configs/captures. Cold and hot independently exit0, native ERROR/FATAL0,
Main180/Streaming2008, real Physics3D advances, Play/Stop/scripts1 create+1 destroy. Each has599 GBVframes/errors0, warnings270/271.
MT rendering, graphics jobs and async PSO remain enabled; plugin enabled with process-local port9249 isolation. Original plugin manifest exactly restored,
backup removed. Startup config is reconstructed/verified separately from legitimate normal-exit persisted output; no unconditional drift exclusion.

Render validation uses repository ailu-render-frame-validation skill. Capture transport and pixel/visual results remain separate:
- capture-analysis-editor-09.json: two actual3-frame FinalBlit sequences,cold77/78/79 and hot70/71/72,576x256,consecutive/nonuniform; cold/hot representatives actually viewed.
  Pavilion room/columns/stairs/material spheres/textured floor are present with consistent framing. Original bright exposure is not an artistic acceptance target.
- Base offscreen FinalBlit excludes HUD composition. HUD was verified separately through the real GameView target, not inferred from Scene metadata.
- editor-hud-fixture-02 retains original SampleHUD17 root children/design1280x720 and original enabled Controller script, appending one real Text widget.
  HUD09 normal hidden-compat run passes original Controller and M5 HUD create/destroy1/1, native errors0, GBVerrors0/warnings270.
  hud-analysis-numeric-09.json preserves transport/numeric-only result. hud-analysis-09.json adds actual800x450 visual inspection:
  visible original AUREL title/footer and actual “M5 Scene HUD READY” label (low contrast over the bright fixture background); no static overlay/mock business state/OCR claim.
- Player08 actual first image was viewed:1600x900 room/geometry/materials and original HUD title/footer are present. It is scoped first-frame smoke.

Strict delivery: strict-build-report-08.json and strict-build-08-receipt.json; CPU-only cook/static verification PASS133 assets/513 files,
6 stable children and81 shader source/variant closure matching accepted M4 identities. Package inputs66 authored files matched final Editor fixture exactly;
no post-exit authored input restoration was necessary. `--no-build-player` used the exact official Debug suite. Static runtime=not_run is retained.
Player runtime is separate: player-08/run-1/result.json + results.json, current private-package Engine/suite/module identity, normal Play startup,
first-frame capture, scripts1/1, no native errors, normal exit0. Exact8 permitted desktop extension DLL pins rehashed against baseline; final Player actually observed3 MacType modules, with5 permitted Sogou DLLs unused.
The exact3 observed identities are sealed separately in desktop-modules-observed-08.json/desktop-module-observation-08.json; module guard remains enabled.

## Surprises & Discoveries — all failures preserved

| Attempt | Actual failure / resolution (never relabeled PASS) |
|---|---|
| build01 | VfxSceneSmoke duplicate local scene_manager declaration; migrated fixture compile repair; full build02 passed |
| quick01 / physics-quick01 | Scene63 passed; Physics fixture lacked registered Prefab/Enum prerequisite; corrected fixture, retained original identity/override assertions |
| physics-quick02 | In-memory Ready graphics assets were unnecessarily requested through CPU graphics gate; use existing Ready exact snapshot shortcut with final batch checks |
| validation03 |26/29: CPU Play AV from global facade CPU flag, Vfx ordinary Unregister correctly refusing demand, Script delivery stale generic Scene Save; owner fix/source capability and explicit test migrations; full04 then29/29 |
| retirement03 | Competing D3D debug captures and missing project DB startup errors; use read-only InfoQueue1 observer under existing NativeValidation and valid isolated project fixture; original GBV/error/lifetime assertions retained |
| retirement04 / diagnostic04,04b | Held callback was drained by initial Shader update before retirement assertion. Flush pending startup Shader work before enqueue and assert callback still held at retire; no change to40ms/order/timeouts/features. Debugger found slow DXC startup, no retirement stack conclusion |
| targeted retirement build05 | Accidental double-CRLF/C4335 retained; normalized only touched test CRLF; build06 passed. Final full07 includes exact test prerequisite; no final overlay needed |
| HUD04 | Wrong supplemental fixture replaced all SampleHUD controls, causing23 normal enabled Controller errors. M5 label script alone passed but overall run FAIL. Additive fixture02 restores all original controls/Controller unchanged; preliminary HUD08 and current HUD09 pass |
| Final review after07 | Temporary Refresh probes accumulated Scene-lifetime demand; fixed with actual-entity shared ownership/replacement and18-call demand/deletion regression in build08. No07 PASS inferred for the fix |
| Aggregate finalizer first attempt | Assumed all8 permitted desktop DLL pins were observed; final Player loaded only3 MacType modules. Failure receipt preserved; exact actual subset/config supplement sealed, native guard/results and all26 original driver inputs unchanged |
| Editor07 | Startup memory.stats RPC timeout recurred, owned forced exit1; manifest restored. Same07 binary/normal features then passed independent Editor08 cold/hot; these are preliminary identities, separate from final08 build/Editor09. Root cause remains unestablished; successful retry is not a fix |

Preliminary Editor03/04/08, HUD08, validation04/07, CPU lifecycle04/07, retirement06/07, strict/Player07 pass receipts remain historical matching-binary evidence only.
All build/log/fixture/driver/analyzer failures and original M4 failures/limits are retained. Early doc assumption that base scene had no HUD was wrong:
Main already uses SampleHUD; the offscreen render path omits composition, which is why a separate real GameView HUD check was required.

## Known Follow-ups / Limits

GBV errors0 != warnings0. Final retirement240, Editor270/271 and HUD270 warnings remain; M4 GPU313/load35 are historical baseline values.
22 reflection Type base allocations remain. The focused Create allocation sweep is not exhaustive engine OOM/UAF; M2 same-size CRT exclusions are not exhaustive.
Owner-side Shader/Widget/selected animation/skeleton/external embedded Texture can exceed soft budgets. Optional non-Catalog PSO recipe skip remains.
Three-frame/representative capture and one HUD image are not full B1 dual-theme/input/long-sequence acceptance. Cold means project artifact cache,
not OS/driver all-cold. Player author-source isolation remains unconfirmed;8 exact desktop pins are not universal isolation.
No performance/process-memory/GPU physical residency/whole-process leak-free claim. Scene asset payload excludes ECS after separation and must not be called
process-memory savings. CPU join, upload submission and GPU completion are not interchangeable. No entity streaming scheduler is implemented.

## Outcomes / Resume Protocol

All five M5 criteria pass with final08 source/build/CPU and native08/09 identities; final source/diff/architecture review passed. Independent aggregate/hash/checkpoint verification3332 checks PASS. Existing07 evidence remains preliminary matching old identity.
Read AGENTS, README/progress, m5-scene-asset.md and this report; recheck final-native-acceptance.json/code-checkpoint.json and current status/source.
Preserve both original isolation presets and all evidence. Stop at M5, no push, no M6 reading/implementation without new explicit authorization.

## Accepted local checkpoint / stop boundary

- M5 code checkpoint: `1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8` (M4 accepted checkpoint is an ancestor).
- Engine/suite above are unchanged after full Debug08; every exact validated authored/generated source is committed. Only the original two local presets remain dirty.
- Independent verifier: `python F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/FinalizeM5Evidence08.py F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/final-config-09.json`.
  Final-native-acceptance.json and final-verification-checks.json PASS3332, including exact reviewed diff, source/binary/input/driver identity and checkpoint/source equality.
  driver-inputs-09.json preserves all26 original08 inputs and adds3 observed-module/config identities. First aggregate calibration failure remains unchanged.
- Code identity: code-checkpoint.json; only Markdown identity records may follow. No push, no M6 file read/implementation/acceptance. STOP AT M5.
