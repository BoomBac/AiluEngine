# Asset System & Entity Streaming — Progress

## Current Milestone

**M2 — PAUSED / NOT ACCEPTED (explicit user stop, 2026-12-05).** Latest accepted checkpoint: M1 `7a6e663c`.
M2 WIP is frozen and unbuilt; current source is not a runnable checkpoint. Handoff: handoff-2026-12-05.md.
Do not resume without a new user instruction. The earlier stop-after-M2 boundary remains; M3+ stays on user hold.

## Baseline

- Branch: `codex/asset-system-streaming`.
- Worktree: `C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine`.
- Starting HEAD: `974fa4a2fed7ed33bf9318813ef369d72138f5bf`. M0 source/tests/plan commit: `a4ab93c8`.
- Task root: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/`; each milestone uses its own M#/ directory.
- Main checkout unrelated dirty edits were preserved, not copied. Full source inventory: M0/source-dirty-status.txt.
  Overlap includes pending streaming-render M3 changes to Application/GpuCommandWorker/GraphicsContext/RenderPipeline and their architecture docs.
  This branch uses committed HEAD, not that pending frame protocol. Other gameplay worktrees remain independent.
- Copied only the requested untracked ExecPlan and current AGENTS.md. Local CMakePresets name redirection + untracked CMakeUserPresets isolate build/binaries on F.
  The local preset adaptation is environment-only and excluded from the source commit. Dependency gitlinks restored at exact local revisions (M0/dependencies/revisions.txt).
- Baseline sources/inputs: M0/source-and-binary-hashes.json (868 Engine-domain files + initial binaries), per-fixture FixtureManifest.json.
  Frozen accepted Editor resources/binaries: M0/frozen/; strict package: M0/package-project/Build/m0-strict-final/.

## Progress

| Milestone | Status | Commit / evidence |
|---|---|---|
| M0 | PASS | `a4ab93c8`; m0-audit.md and M0 evidence listed below |
| M1 | PASS | m1-validation.md; final build/native evidence and root diff review passed |
| M2 | PAUSED / NOT ACCEPTED | User stop; partial source migration, no M2 build/test; handoff-2026-12-05.md |
| M3 | USER HOLD | Stop after M2; wait for new user instruction |
| M4 | USER HOLD | Stop after M2 |
| M5 | USER HOLD | Stop after M2 |
| M6 | USER HOLD | Stop boundary revised to M2 |
| M7 | USER HOLD | Future work only; current stop boundary is M2 |
| M8 | USER HOLD | — |

## Decision Log

| ID | Status | Decision |
|---|---|---|
| D01 | USER CONFIRMED | Sequential milestones; deliver and stop at M6. |
| D02 | PLAN | Database authoritative metadata; Registry sole current-version strong cache. |
| D03 | PLAN | AssetRef pin / Handle identity / Ref exact snapshot / SoftAssetRef GUID. |
| D04 | PLAN | Worker prepare, owner commit, unlocked callbacks, existing GPU protocol. |
| D05 | PLAN | Canonical child identity and aliases retained; owner-group load/evict. |
| D06 | PLAN | Migrate internal APIs; preserve persisted assets and old full-scene behavior. |
| D07 | PLAN | Explicitly safe static groups only in future Entity Streaming. |
| D08 | PLAN | No extra async framework/thread pool/world partition/GPU residency. |
| D09 | PLAN | Soft time budget, hard count budget, report nonpreemptible overruns. |
| D10 | USER APPROVED | M0 test prerequisite: add DerivedDataCache definition include to AssetMigrationSmoke; same header-hygiene adaptation for Shader in EngineRuntimeBaseSmoke. |
| D11 | LOCAL ENVIRONMENT | AHT derives source root from executable ancestry; use a junction preserving that path while storing binary/cache data in F. No generator behavior changes. |
| D12 | USER APPROVED 2026-12-04 | B01: clear legacy AnimationClipLibrary at existing drained runtime release boundary, before allocator destruction. M2 still removes/migrates this cache. |
| D13 | USER APPROVED 2026-12-04 | B02: preserve valid engine/project shader source URI semantics in cook and strict delivery. Includes recipe/manifest checks so accepted packages match runtime source identity. |

D12/D13 are the only M0 production-behavior exceptions, approved after concrete failures/source evidence and proposed minimum repairs were recorded in m0-baseline-audit.md.
No core ownership, thread, serialization, request or eviction decision was reversed.

## Surprises & Discoveries

- Current HEAD already uses deferred registration/reload notifications after cache update and unlock. Unregister immediately invalidates slot generation.
  Old public RegisterResource APIs are gone; private CacheResource remains. Preserve these existing fixes rather than implementing stale plan assumptions.
- M0 audit found parallel strong holders in Asset::_p_obj, _global_resources, _sub_assets and Registry current, plus full LUT rebuild and worker Load/callback.
  M1 retains the strong holders/LUT migration inputs but uses the explicitly approved owner-thread serial loading bridge; M2/M3 convergence is not yet implemented.
- AnimationClipLibrary is another legacy strong cache. Actual post-Finalize AV was reproduced under a read-only debugger in its static destructor, reaching
  AnimationClip::~AnimationClip / HeapVector<AnimationEvent>::~vector / Debug STL proxy after Allocator shutdown. B01 fixed this prerequisite only.
- Shader runtime accepted engine:// source URI while cook and strict manifest verification treated it as a relative native name. B02 fixed the full URI flow;
  lexical link identity is retained, physical canonical paths only validate containment, and missing expected keys cannot fall back to an unrelated shader.
- ScenePrimitive/ViewRenderData contain raw borrows; SceneLifetimeReference is weak. GPU command sidecars do not prove every CPU/material borrow owned.
- CPU-only ResourceMgr rejects Scene Load today. M5 pure document loading is a future requirement, not an existing validated capability.
- Complete handler/consumer/owner/CPU join/GPU readiness/retirement audit: m0-audit.md (22 registered handlers).

## Validation

All paths below are relative to the task root; full commands/arguments are in logs, runner JSON and current M0 file.

| Layer / check | Actual result | Evidence |
|---|---|---|
| Full Debug compile/link | PASS, cmake --build --preset build-debug | M0/logs/build-debug-manifest-uri-final.log |
| Matching official Player suite | PASS, package_player via build-debug | M0/logs/build-package-tools-manifest-uri-final.log |
| Eight existing CPU asset/Cook/script smokes, 3 repeats | PASS24/24 | M0/smokes-staged, M0/smokes-remaining |
| Existing format migration Python | PASS7/7 | M0/logs/migration-python.log |
| Native migration record + replay | PASS record +3 replays; Unicode/rename/move/reload/subasset/old handles/Lua watcher/Scene-Prefab roundtrip | M0/migration-native |
| CPU no-project/JobSystem lifecycle | PASS3/3 | M0/no-project-cpu |
| Real offscreen GPU no-project startup/shutdown | PASS3/3 | M0/no-project-gpu |
| B01/B02 targeted regression, 3 repeats each | PASS9/9; registration44 checks/run, Shader5 logical paths +9 rejected inputs/run, CookPipeline | M0/approved-repairs-alias-smokes |
| Static verifier positive/negative matrix | PASS82 checks; source candidate retained unchanged; no runtime claim from static verification | M0/logs/manifest-uri-verification-smoke.log |
| Editor DDC-cold/hot, 3 pairs | PASS6/6 normal exits; fixed hashes/configs; Main180/Streaming2008; scripts1 create+1 destroy and Physics3D advances | M0/editor-approved-repairs/results.json |
| Editor memory samples | Actual CPU payload, GPU logical/backing/allocator domains; 30/30 CPU settle groups have constant last3 samples | M0/editor-approved-repairs/baseline-metrics.json, sampled-cpu-stability.json |
| FinalBlit capture transport/continuity/pixels | PASS6 sequences ×3 consecutive frames,576×256, nonuniform pixels; representative frame inspected | M0/editor-approved-repairs/capture-analysis.json |
| Strict package static delivery | PASS133 assets/512 files; structure/suite/dependencies pass; runtime initially not_run | M0/strict-build-report-final.json |
| Real strict packaged Player | PASS3/3: exact module/binary identity, Play+expected scene, visible first frame, script lifecycle1+1, no native errors, normal exit0 | M0/player-final-pinned-ime/results.json and per-run result.json |
| Diff review | PASS; reviewed B01/B02, preserving alias identity and strict checks; generated files/third-party sources unchanged | M0/frozen/accepted-source.diff; git diff --check |

Reproduce fixture: `python Test/PrepareAssetStreamingFixture.py --output <fresh F task directory>`.
Accepted frozen fixture is M0/fixture-runtime-corrected:44 catalog assets, Main180 entities, Streaming2008 with2000 static entities, two sprites and two embedded materials
plus preserved-GUID slot-reorder variant inputs. Structural preparation is separate from the real runtime tests above.
Runners: Test/RunAssetStreamingBaseline.ps1, Test/RunAssetStreamingEditorBaseline.py, Test/RunAssetStreamingPlayerBaseline.py.
Native Player uses existing PlayerDeliverySmoke transport; its completed log is checked after normal-exit proof because FileAppender can buffer startup text.
Desktop extensions were explicitly pinned by path+SHA using the existing runner option:3 MacType +5 Sogou modules, identical across3 runs. No blanket module acceptance.

Baseline wall-clock examples (same fixed configuration, not optimization claims):
- Editor session publication: DDC-cold median12,829.27ms/max15,424.36ms; hot median2,016.10ms/max2,114.34ms.
- Player native initialized elapsed median2,012ms; first-frame elapsed median3,050ms. Full extrema and per-run data are in summary.json.
- Example fixed-frame CPU asset payload after reopening Main:90,417,713 bytes in each cold sample; Streaming GPU logical1,057,816,292 bytes,
  unique native backing1,295,908,864 bytes and placed allocation278,659,072 bytes. These domains must not be added together or called physical residency.

Limits retained explicitly:
- Generic handler-call/pool-hit/publish/LUT-rebuild counters are unavailable in the existing public diagnostics; UNKNOWN is not zero.
- Startup/command wall time is not pure asset CPU time. DDC cold/hot resets only isolated project Artifacts, not OS/driver caches.
- Point/sampled payload maxima are not true historical asset peaks; allocator peak values are a separate domain. Fixed10-frame settle is not a universal GPU fence guarantee.
- Player private-package/module proof is real, but author source directories were not made inaccessible (source_isolation.confirmed=false).
- This is baseline image evidence, not before/after rendering acceptance or final M6 UI acceptance. Editor six-run binary predates only the subsequent package-manifest URI
  validation fix (unused by ordinary Editor startup); exact per-run binary hashes and final strict package hashes are retained.

Historical failures and rejected preflight evidence were preserved:
- Missing smoke definition includes (C2079/C2680), initial missing runtime DLL launch0xC0000135, arbitrary AHT relocation failure.
- Invalid initial fixture winding/Lua module, rejected editor-baselines; only fixture-runtime-corrected and editor-approved-repairs are accepted.
- DLL deployment attempted during active owned processes failed at copy (MSB3073); retry after exit passed.
- B01 AV and B02 cook/manifest failures; original logs/debugger evidence retained.
- Player preflight detected MacType/Sogou modules before explicit pins; a pre-exit script-log observation timed out due buffering. Final driver preserves lifecycle assertions
  after native normal exit and all final runs passed. Do not relabel these earlier attempts as passing tests.

## Blockers

No remaining M0 acceptance blocker after the two explicitly approved prerequisite fixes.
Current M2 is paused and source-incoherent: new headers/handlers versus old facade cpp, missing authoring implementation and partial consumers/tests. See handoff-2026-12-05.md; do not build or resume without user instruction.
Future gate owners: M3 must validate candidate/worker affinity and upload-before-consume semantics; M4 must prove pins/raw-borrow ownership, lock-free final retirement and
actual last-pin/old-Ref/fence convergence; M5 must prove no-side-effect document load and independent instances. Audit details remain in m0-audit.md.

## Next Step

STOPPED at user request. Deliver the handoff; do not continue implementation, builds or tests.
If the user later resumes M2, follow handoff-2026-12-05.md and complete the partial migration before any acceptance build.
Latest accepted source remains M1 7a6e663c. Preserve all M2 WIP and local environment adaptations; never reset them to create an apparent clean checkpoint.

## Known Follow-ups

README non-goals remain out of scope. Native SDK runtime-owner migrations, AnimationClipLibrary removal and raw Editor preview/material consumers remain required asset-stage
work, not optional deferred changes. M7/M8 remain user-held.

## Outcomes

M0 PASS: evidence-backed ownership/handler/thread/GPU audit and repeatable real baselines established. Two existing asset lifetime/URI delivery defects were repaired with
explicit approval. M1 Catalog/Storage/adapter/shared extraction migration is implemented; all required build/test/native gates pass, and root final review/sign-off passed.
Evidence is consolidated in m1-validation.md and M1/final-native-acceptance.json. M2 source migration started and was paused at explicit user request; no M2 validation or acceptance. M3+ was not read or started.

## Resume Protocol

Wait for explicit user resumption. Then read README.md, this file, current m2-single-registry.md, handoff-2026-12-05.md and relevant source/architecture only.
M2-interface-contract.md contains agreed but partly unimplemented interfaces; actual source and the handoff determine what exists.
Do not read/start M3+. Finish M2 implementation → necessary verification → diff review → progress/sign-off/report → STOP after M2.

## M1 decisions and outcome

- Status: PASS. All six criteria and final root diff/source/document review passed. M2 was not read or started before sign-off.
- User steering: batch fixes and minimum necessary correctness acceptance; no extra regressions or performance comparison from this closeout.
- C01 user-approved owner-serial bootstrap/deferred loading remains the temporary M1/M2 bridge. C02 explicit PSO/icon/font/startup roots preserve original initialization order.
- CPU gates PASS: Catalog10,000/0payload; shared references Scene21/Prefab19; URI/epoch; fixture156/0handlers/0payload/2restarts and unknown-kind rejection;
  Unicode; Registration-owner-final63 checks; Persistence107; Build/Cook/Widget/Script closure; native migration record+replay and CPU/GPU no-project.
- Final combined build PASS:M1/logs/build-m1-owner-final.log; suite `a3efcc5cc69e81b2a9703060ef950acdd8c3a03476d874d4ab548f261f1079c6`.
  Strict static PASS:M1/strict-build-report-owner-final.json,133 assets/512 files; closure-comparison-owner-final matches133 identities,children,startup/81 strict shaders.
- Editor one cold/hot pair PASS:M1/editor-owner-final/native/results.json; both exit0,script1 create/1 destroy,native errors0 and all scenario steps pass.
  Same Blender plugin actually loaded; environment-report.json records containment,unchanged authored manifest and exact original plugin manifest SHA restoration.
- Recipe-owner-final typed INSPECT PASS235 records=graphics223+compute12, exact project://Fixture/Shaders/S.alasset.
  CaptureRecipe=true verifies worker provenance only; it is not comparable with the M0 CaptureRecipe=false timing baseline.
- Player-owner-final one native run PASS:normal exit0,script1/1,native errors0,8 explicitly pinned desktop modules.
  source_isolation.confirmed=false remains a limit. Final assertions are gathered in M1/final-native-acceptance.json.
- First-frame Catalog throws and prior startup/fixture failures remain preserved rejected attempts. Final worker paths use Registry noncreating FindHandle and
  immutable exact Shader document URI; owner-serial Editor bootstrap/canonical icons and pure environment plugin staging preserve thread/security boundaries.
- Temporary strong caches/payload adapters remain listed in m1-validation.md for the next stage, not claimed complete. Recovery evidence and local AHT/plugin
  output junctions/build redirection remain as recorded; local environment changes stay uncommitted.
- Root review PASS: staged source/tests diff, new files, architecture consistency and diff --check; generated-code edits0. Source hashes: M1/accepted-source-hashes.json.
  Commit the checkpoint, then begin M2. User later requested immediate pause; see Current Milestone and handoff.

## M2 frozen WIP

- Latest user instruction: stop at the nearest checkpoint and prepare handoff. All implementation and agents are frozen; no M2 build or test was started.
- Latest accepted checkpoint: M1 7a6e663c. M2 remains unaccepted, with no checked Acceptance Criteria.
- Registry/Material,22 handlers and actual non-asset owners have partial source migrations; Editor/Undo/tests are incomplete.
- Root ResourceMgr.h has the new contract, while ResourceMgr.cpp remains M1. Engine AssetEditor.cpp does not exist. Current source is expected not to compile.
- Exact state, blockers, file inventory and recovery order: handoff-2026-12-05.md; frozen source copy and hashes under M2/handoff-20261205/.
- Source WIP stays uncommitted. Only handoff/status documents are committed; local CMake preset adaptations remain outside the commit.
- Preservation snapshot:86 code files including4 new files, all copied hashes verified; tracked source diff --check exit0, no NUL/CRCRLF. This is not M2 functional validation.
