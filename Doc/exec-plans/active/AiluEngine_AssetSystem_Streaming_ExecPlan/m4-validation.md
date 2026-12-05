# M4 residency and eviction validation

Status: **PASS — 2026-12-05; STOPPED AT M4.** All six M4 criteria passed. Local code checkpoint: `7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017`.
No M5 implementation/validation or push. Historical failures remain failures; this is scoped milestone acceptance.

## Purpose / Scope / Non-goals

Validate RAII owner-group residency, Required concrete-version ownership, identity-preserving eviction and actual native fence retirement.
Preserve accepted M2/M3 metadata/commit/request/publication contracts. No Scene asset separation, entity streaming, performance or global leak-free claim.

## Architecture Constraints

Catalog is owner-only metadata authority; Registry current is the only system-level registered-current strong cache.
Handle is identity without demand; AssetRef is identity plus RAII demand; Ref owns an exact version, including retired versions; SoftAssetRef is GUID-only.
New pins require owner affinity; copies/releases touch independent standard-heap atomic controls. Late destruction does not call a destroyed Registry/allocator.
ThreadPool IO preparation, JobSystem work, owner integration, CPU render join, upload submission, GPU completion and native retirement remain separate.
Normal multithread rendering, graphics jobs, async PSO, hot reload and native assertions remain enabled. Existing RHI fence retirement is reused.

## Baseline / Target Outcome

Resumed HEAD424471d0; M3 code31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e, identity e67b4185fb9fd3aff812eb38e2836144402bac23
and M2 b57273c21b6fe361ce78349e53e7e428d798e345 were verified ancestors. Later committed changes were documentation only at resume.
Initial dirty CMakePresets.json/untracked CMakeUserPresets.json and junctions are local isolation environment, preserved and excluded from the checkpoint.

All paths below are relative to **F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M4_20261205_01/** unless explicitly absolute.
Before overwriting old working outputs, baseline/freeze-receipt.json froze and hash-verified538 files, including reusable M3 binaries/configuration/suite.
Frozen M3 Engine SHA256:2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917;
suite:be90167cba548261a110d516c9c18fe9893bc080a6068dffb15d6f78653b7042. Original M3 evidence was not overwritten.
Frozen M3 metadata is comparison only; no old M3 executable/DLL proves new M4 behavior.
Target outcome: all six criteria in m4-residency-eviction.md independently pass against current M4 source and binaries.

## Relevant Files / Milestones / Current Milestone

Core: Assets/AssetResidency, AssetRef, AssetRegistry; Framework/Common/ResourceMgr; Assets/AssetLoader and AssetEditor; Objects/Object.
Consumers: Material/Sprite/Mesh/FrameResource/RenderDefaults, render passes, Scene/animation/UI/audio/script and Editor preview/edit sessions.
Tests: AssetResidencySmoke.cpp, AssetResidencyGpu.inl, EngineRuntimeBaseSmoke.cpp and retained M2/M3 regression suites; Test/CMakeLists.txt.
Architecture synchronized: asset-system.md, threading.md, runtime-lifecycle.md and rendering.md. Sole delivered milestone is M4.

## Progress / Decision Log

- Per-group controls classify Consumer/Dependency/InFlight/EditorDirty/EditSession/ExplicitKeep; no business decision uses use_count.
- Acquire and Load obtain demand through the same ResourceMgr-owned M3 loader. Explicit LoadSnapshot returns exact versions for audited fixed-version callers.
  AssetRef has no unregistered weak fallback, get() or operator->; unresolved domain GUIDs remain separate. Resolve never performs IO.
- Required demand is acquired at planning time, including already-Ready dependencies. Successful versions carry their own dependency bundle and exact snapshots;
  failed/cancelled candidates release demand. No self-group pin, parallel owning pool, Asset wrapper, URI cache or new loading/upload path.
- Material owns actual Shader/Texture bindings and their pins; specialized bundles omit duplicate binding edges. Dynamic canonical and actual-snapshot cycle checks
  reject cycles through current or retired versions before field mutation. New Object identities do not inherit published provenance from copy/move.
- Postcommit provenance installation uses prepared, nonthrowing moves. Dirty bookkeeping and weak retirement observation are best-effort/noexcept with failure counts;
  Catalog IsDirty independently protects unsaved data even if pin bookkeeping allocation fails.
- Dirty/edit sessions block ordinary reload/Unregister. Explicit authoring delete/unmount/discard may invalidate controls; old snapshots retire independently.
- Owner trim observes zero demand, defaults to10s grace and sorts by time/GUID. Manual/pressure trim skips grace only, never dirty/pin/in-flight protection.
  A callback reacquiring then releasing another candidate cancels its old unused timer; revalidation prevents same-pass stale eviction. Cascades wait for a later tick.
- ECS Mesh/Material and selected animation/skeleton objects remain documented fixed exact instance versions. SpriteRenderer auto-follows registered sources;
  Play creates its existing independent runtime Material instance and preserves the source GUID. This does not implement Scene asset separation.
- FrameResource retains unique Mesh/Material snapshots before parallel extraction until fenced slot reuse. Shader passes keep local snapshots for recording scope;
  mipmap workers copy the owner-prepared pin. No per-draw Acquire or worker Catalog access.
- GameUI active Widget and Image textures have real owners; the URI strong texture cache was removed. Script compiled prototypes and native audio state have independent
  owned lifetimes. RenderDefaults/editor sessions/previews keep explicit demand. Procedural resources keep Ref owners.

## Surprises & Discoveries

Ready dependencies need planning-time pins. Material custom clones must explicitly preserve version ownership. Existing weak UI/raw borrowers needed actual owners.
A GUID graph alone cannot detect an edge through an old exact snapshot after reload; the actual retired object graph is checked too.
Default Unregister now correctly refuses edit/dirty demand; old test cleanup must explicitly release sessions or request intentional invalidation.
Fixture-generated transient aliases are reconstructed by the existing M2 owner publication contract; persistent alias tests must use actual document local IDs/legacy slots.

## Validation — final identities and source review

Final full build: build-m4-06-receipt.json, exit0, command:
`cmake --build --preset build-debug --target ALL_BUILD asset_system_m4_acceptance_targets AiluBuild PsoRecipeCacheSmoke package_player`.
windows_development below is the package profile name; no build-develop preset was used.

Final Engine SHA256: **e8f4ef43fecf1949f25f57e346df4256e7be91c7928170ad4b62649c7e4471bd**.
Official suite ID: **6676adde6ef4eca8f073c945ad4a515da422d15a15eca792d59200352d5db71d**.
validation-06/sealed-inputs.json seals2146 source files,38 binary files,403 inputs and2 schemas.
driver-inputs-06.json seals the M4 runners/wrapper/Editor driver/fixture manifest. No production/test source changed after final build/seal.
Build metadata predates the delivery commit; source-byte seals, DLL/suite hashes and the checkpoint record establish identity without claiming a rebuild from that SHA.
Final aggregation: final-native-acceptance.json, produced by fresh FinalizeM4Evidence.py; it rechecks sealed groups/driver hashes and checkpoint ancestry.
The precheckpoint state is VALIDATED_PENDING_CHECKPOINT, not final checkpoint PASS. A saved checkpoint and a successful final recheck are required.

Root/core/consumer review found no remaining M4 blocker: ownership/lifetime/worker boundaries, alias/serialization/commit and retirement contracts remain intact.
No third-party source edits, feature/thread disabling, module-guard bypass or AL_ASSERT weakening. Generated headers came only from normal AHT build flow.
`git diff --check` passes. Environment-only presets and junctions remain excluded.

## Validation — automated and native layers

| Layer / check | Final result | Evidence |
| --- | --- | --- |
| CPU/focused/M2-M3 regression | PASS25/25, source_drift=false, binary_drift=false | validation-06/summary.json and sealed-inputs.json |
| RAII/group/trim/CPU cycles | PASS183 final stdout checks (JSON records182 before its successful receipt-write assertion); copy/move/reset/generation/late destruction, no implicit IO, grace/reacquire, dirty/edit/keep, budgets, cancel/late completion,20 cycles, remount/shutdown | validation-06 AssetResidencySmoke output |
| Registry / registration / persistence | PASS259 /52 /111; original OOM matrices and52/110 semantic assertions retained; persistence adds cleanup assertion | validation-06 individual receipts/logs |
| M3 single-flight regression | PASS1224 checks;1000 owner-queued waiters =1 prepare/1 integrate/1 commit | validation-06 AssetLoadPipelineSmoke output |
| Actual M4 GPU residency | PASS20 cycles,110 GBV frames, errors0/warnings313; shared B, Material V1, dynamic+retired cycles, persistent mesh alias, payload/native retirement | gpu-06/receipt.json and native/run-24470621231900/asset-residency-gpu.json |
| GPU capture transport | PASS two64x64 M4ResidencyOutput PNGs, frames4/5; actual render targets, separate from FinalBlit | gpu-06/native/run-24470621231900/capture/ |
| GPU pixels + scoped visual | PASS nonuniform ROI,968 unique RGB, shared B versus retained V1 byte-identical; both originals viewed | capture-analysis-gpu-06.json |
| Actual Mesh/Texture prepare/upload | PASS decode2/hydrate2, worker!=owner, first-load native/draw usable, revisions2; GBV errors0/warnings35, frames0 | load-gpu-06/receipt.json and native asset-load-gpu.json |
| CPU-only runtime/JobSystem | PASS normal exit0,0 lifecycle failures | cpu-lifecycle-06/receipt.json |
| Editor real cold/hot workflows | PASS both normal exit0; Main180/Streaming2008, Play/Stop/Physics3D, scripts create1/destroy1, native ERROR/FATAL0 | editor-07/native/results.json and per-run raw results |
| Editor GBV |599 frames/run, errors0, warnings270 cold/271 hot | editor-07 per-run debug-layer records |
| Editor capture transport | PASS two3-frame FinalBlit sequences, consecutive69/70/71,576x256 | editor-07/native/run-1-{cold,hot}/capture/session_1/ |
| Editor pixels + scoped visual | PASS nonuniform; adjacent RGB MAE .001266/.001148; same-index cold/hot byte-identical; representative originals viewed | capture-analysis-editor-07.json |
| Strict package static delivery | PASS133 assets/513 files, suite/structure/staticDependencies; runtime=not_run correctly retained | strict-build-report-06.json and strict-build-06-receipt.json |
| Actual packaged Player | PASS first frame/loading/init, scripts1/1, native ERROR/FATAL0, normal exit0, current Engine/suite | player-06/results.json and run-1/result.json |
| Persistent closure comparison | PASS133 identities/6 children/81 Shader layouts, startup/ABI/strictness equal; M3 metadata comparison only | closure-comparison-06.json |

GPU fixture CPU-owned payload8391815 bytes was reclaimed after exact refs released. Whole-context native live bytes loaded18415616 then drained13893632;
first and last stable cycle both13893632. Per-cycle fixture identities retire and fixture current/live payload reaches the asserted baseline.
This is scoped convergence, not a claim about process memory, every native object or physical GPU residency; reserved allocator pages may remain.
Required cascades, child/alias owner demand and same-identity reload revisions are verified by real fresh Embedded.gltf document-derived local IDs/legacy slots.

## Validation — environment and delivery integrity

Editor wrapper is serialized; editor-07/environment-report.json proves exact manifest restoration, SHA
d942bbc4b43e43fd71351fae0038d5af96d150c908e8623d8dadcf7092c542af, no backup left. All task native/debugger processes exited before any deployment.
An unrelated worktree Editor held default BlenderLiveLink port17777 and was left untouched. Final run used the existing supported process-local
AILU_BLENDER_LIVE_LINK_PORT=9249 override; plugin remained active. Inputs/configuration are recorded in editor-07-inputs.json.
DDC cold0->44/hot44->44 is isolated project Artifact cold, not OS/Engine/driver-global cold.
Startup dock-layout template SHA matches both actual runner input records. Normal DockManager destruction saves to the same --dock-layout path;
post-exit dock layouts are outputs, recorded separately from reconstructed startup inputs by the final verifier.

package-inputs-06.json checks66 authored fixture inputs unchanged and the current Recipe hash. Current capture produced237 PSO records (225 graphics/12 compute)
including project://Fixture/Shaders/S.alasset. Strict package warning PSO_RECIPE_VARIANT_SKIPPED for non-Catalog
engine://pre_exposure_domain_transform:PreExposureDomainTransform:0 remains visible.
Real Player uses current official Debug suite; desktop-module-pins-06.json re-read/reverified the existing8 exact MacType/Sogou path+SHA pins.
The module guard is unchanged. Exact pins do not establish universal desktop-module isolation; author-source isolation remains unconfirmed.

## Validation — failed and superseded attempts (retained)

- build01 FAIL Engine: missing Vector include in RenderDefaults, DDGI six Ref-to-raw Dispatch sites, Material incomplete type in Component.cpp. Fixed; logs retained.
  build02/03 passed at earlier source states, build04 focused passed, build05/06 full passed; only final06/seal/native identities claim acceptance.
- quick03 FAIL at check33: a transient hand-registered alias preceded owner publication, which correctly rebuilds child aliases from document metadata under M2.
  Fixture registration moved after initial Ready; persistent document alias behavior is independently tested by actual GPU06. No production alias rule was weakened.
- quick04 CPU173 and preliminary GPU04 passed earlier M4 binary db6e...; not final06 acceptance.
- validation05 FAIL22/25, with no source/binary drift. Pipeline fixture used dirty Create then reload notification; new correct dirty protection rejected it.
  Fixture now CreateAndSave before notification. Registration cleanup uses explicit intentional invalidation for edit/dirty identities; original52 assertions remain.
- Persistence05's31 failures surfaced as Unicode rename/move behavior but were stale fixture ownership: Atlas edit session kept a pin, normal Unregister refused it,
  then old test deleted files while Catalog remained. Same-binary fresh persistence-repro-05/diagnosis.json confirmed this. Tests release sessions and assert Catalog
  cleanup before file deletion, save/reset input sessions before reload, explicitly discard pending dirty state, and preserve unresolved Sprite GUID via SetTexture.
  Original110 assertions remain plus one cleanup assertion. No production MovePath workaround or weakened failure assertion was used.
- editor06 FAIL: startup memory.stats settling RPC timed out; owned process was forcibly terminated exit1 and manifest restored. Root cause is **not established**.
  Same-binary editor-hang-01 diagnostic sampled225 real thread stacks at38s (main in Profiler cleanup, render waiting for a next frame) but did not reproduce the timeout.
  It completed the workflow/captures and exited0, yet two BlenderLiveLink startup ERRORs on default port made it FAIL. It is not promoted to PASS.
  Existing supported port override allowed final regular editor07 cold/hot PASS. This does not prove the original timeout was fixed or fully diagnosed.
- capture-analysis-gpu-attempt01.json FAIL records an arbitrary roi_std>10 analyzer calibration gate (actual8.10198). Native acceptance was unchanged;
  final analysis uses nonuniform textured ROI plus exact shared-B/V1 pixel equality and actual visual inspection. No milestone numeric threshold was silently relaxed.

- Final verifier precheck initially FAILed on comparing post-exit dock_layout.json to its startup SHA (final-verification-failure.json retained).
  Independent owning-source/runner inspection proves normal destructor Save writes that path; sealed template reconstruction exactly matches both startup records.
  The verifier distinguishes initial template/configuration from separate post-exit output; no native result, sealed input or production source was changed.

## Known Follow-ups / Limits

- GBV errors0 does not mean warnings0: final M4 GPU313, load35, Editor270/271. Historical M3 GPU35/Editor270/271 limits remain.
- Shader/Scene/Widget and selected animation/skeleton/external embedded Texture work remains owner-side and can exceed soft budgets; no performance conclusion.
- 22 reflection base Type allocations remain (M4 report size488, Type.cpp ownership unchanged). M2 CRT same-size exclusions are not exhaustive OOM validation.
- Controlled cancellation/late completion and actual GPU frames do not exhaust all UAF/scheduler interleavings.1000 owner requests are not1000 threads.
- Two small GPU fixture images and Editor representative3-frame sequences are not full B1 Light/Dark, native input, all-asset or long-sequence visual acceptance.
- Player author-source isolation, universal desktop module isolation, full-process leak freedom and physical GPU residency were not established.
- Optional non-Catalog PSO recipe skip remains. All earlier M2/M3 limitations continue unless specifically revalidated here; old failures were not rewritten.

## Outcomes / Resume Protocol

M4 all six criteria PASS. Independent source/diff/architecture review and current native evidence complete; preserve the explicit limits above.
Local code checkpoint: `7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017`; F-root code-checkpoint.json links it to the final Engine/suite identities.
Subsequent identity-record changes are Markdown only; the final aggregator checks checkpoint ancestry and unchanged production/test source. No push, no M5 reading/implementation.
On restoration: AGENTS.md, README.md, progress.md, m4-residency-eviction.md, this report, checkpoint/source status and final-native-acceptance.json.
Default action is STOP AT M4. Any future milestone requires new explicit authorization; historical M2/M3 pause/handoff text is not current capability state.
