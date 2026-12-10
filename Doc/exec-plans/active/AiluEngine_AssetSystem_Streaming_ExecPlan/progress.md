# Asset System & Entity Streaming — Progress

## Current Milestone

**2026-12-09 continuation (Editor Streaming UI Opt): Step 1 (eliminate unrelated UI rebuilds & redundant queries) and Step 2 (TreeView viewport virtualization & incremental structural deltas) IMPLEMENTED / NECESSARY BACKGROUND CPU & DEBUG BUILD PASS on master; full M8 acceptance remains OPEN.**
当前优化记录见 [m8-editor-streaming.md](m8-editor-streaming.md) 末尾两项工作包，验证证据目录：`F:/AiluEngine/TestArtifacts/EditorStreamingUiOpt_20261209_01/`；未启动前台 Editor/Player，不以 CPU 指标替代真实帧率或 M8 验收。
用户本轮要求按“场景默认策略＋实体继承＋集中分组＋少量例外”调整 M8，支持批量配置和 Scene Settings 窗口；流送是该窗口第一批设置。
禁止自动空间分区；集中修改后编译，只做必要后台测试，不启动前台应用/输入/图像验收。
HEAD: `589402058fb40282d97507db31533059b11668f9`；已有 M8 与其他进度/Asset UI/PSO dirty 变化已保存基线，全部保留。
Current evidence: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M8_Authoring_20261209_01/`；此前 `AssetSystemStreaming_M8_20261209_01/` 的337/42/BuildGraph结果保留原身份，不自动覆盖本轮新行为。
当前入口：README、progress、m8-streaming-delivery；本轮设计与验证增量见 [m8-authoring-refinement.md](m8-authoring-refinement.md)。
原 M6 GBV/视觉/完整交付、M7渲染/GPU/固定距离路径性能缺口与 M8完整验收缺口继续保留，不写成 PASS。

### Historical M5 acceptance baseline

**M5 — PASS (2026-12-05); previous STOP AT M5 superseded by D15.** M0–M4 remain accepted for their recorded identities.
M5 source-branch code checkpoint `1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8`; acceptance identity docs `4cf05b645844d05bc9f76b8eb52d226cbb92a8b2`; later commits may be Markdown only.
Historical restoration: resumed HEAD4f91456a had accepted M4 code7d07a01c as ancestor and only Markdown after M4 at that time.
Historical accepted source-branch read-only status/hash recheck confirms only the initial local CMakePresets.json dirty and CMakeUserPresets.json untracked; no accepted M5 source/binary drift.
Those environment files and existing junctions remain preserved/excluded. No reset/checkout/push.
M5 scope/order/independent AC: m5-scene-asset.md. M6+ was held at that historical checkpoint; current M6 work is authorized above.
New evidence root: F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M5_20261205_01/.
Actual M4 binaries/configuration/suite were frozen/hash verified there before working output replacement; M4 baseline/ contains M3 and was not reused as M4 identity.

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
| M2 | PASS | m2-validation.md; current native/CPU/source evidence in M2/final-native-acceptance.json |
| M3 | PASS | m3-validation.md; M3 final-native-acceptance.json; local code31b5ffaa |
| M4 | PASS | m4-validation.md; Debug06, sealed25/25, GPU20cycles, Editor cold/hot, strict package + actual Player; STOP |
| M5 | PASS | code1b8c3c80; m5-validation.md; Debug08/sealed29/29/Scene156/native08/09/strict+actualPlayer08 |
| M6 | USER RELEASED WITH GAPS | 2026-12-08；原 GPU/视觉/完整交付缺口保留 |
| M7 | USER RELEASED WITH GAPS | 2026-12-09；用户放行，原未测门槛保留 |
| M8 | IN PROGRESS | 2026-12-09 实现/Debug/必要 CPU 子集 PASS；完整 UI/GPU/交付验收未完成 |

## Decision Log

| ID | Status | Decision |
|---|---|---|
| D01 | HISTORICAL | Sequential milestones; original A-stage stop at M6 is superseded by explicit per-milestone user holds/releases. |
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
| D14 | USER CONFIRMED 2026-12-05 | Resume M5 only; independent acceptance then local checkpoint and STOP AT M5, no push/M6. |
| D13 | USER APPROVED 2026-12-04 | B02: preserve valid engine/project shader source URI semantics in cook and strict delivery. Includes recipe/manifest checks so accepted packages match runtime source identity. |
| D15 | USER AUTHORIZED 2026-12-08 | Continue on current master; batch changes before compilation; necessary background tests only. Preserve existing WIP. M6 precedes M7. |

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

No remaining M5 acceptance blocker. Source/diff/architecture review and independent3332-check source/binary/input/checkpoint verification PASS.
Editor07 startup RPC timeout recurred; root cause remains unconfirmed. Successful Editor08 retry is not a fix. GBV warnings and scoped coverage remain in m5-validation.md.

## Next Step

STOP AT M5. Local code checkpoint1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8 is saved; no push, M6 reading/implementation, new build or extra unaffected regression.
Preserve both original local isolation presets/junctions and all evidence.

## Known Follow-ups

M5 separates documents/instances and reuses restoration; it does not implement entity streaming/scheduling. Existing owner-side handler budget limits,
22 reflection allocations, M2 OOM limits, GBV warnings, unresolved RPC timeout, module/source isolation and visual/concurrency limits remain in m5-validation.md.
No performance/process-memory/physical-residency/global leak-free claim.

## Outcomes

M0–M4 acceptance remains unchanged. All five M5 criteria, matching necessary gates, final review and independent checkpoint verification PASS.
Catalog authority, Registry sole current, existing pipeline/demand/fence contracts retained; registered document and runtime instances now have independent ownership.
M5 report: m5-validation.md; current machine evidence: new M5 F-root final-native-acceptance.json (written by independent closeout verifier).

## Resume Protocol

Read worktree AGENTS.md, README.md, this file, m5-scene-asset.md and m5-validation.md; inspect status/checkpoint/actual owning source as needed.
Recheck final-native-acceptance.json and code-checkpoint.json identities before consequential claims. Do not load all historical milestones by default.
Historical sections preserve chronology/superseded states; current execution is M5 only. Stop after M5 local checkpoint; new explicit authorization is required beyond M5.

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

## Historical — M2 frozen WIP (superseded)

- Latest user instruction: stop at the nearest checkpoint and prepare handoff. All implementation and agents are frozen; no M2 build or test was started.
- Latest accepted checkpoint: M1 7a6e663c. M2 remains unaccepted, with no checked Acceptance Criteria.
- Registry/Material,22 handlers and actual non-asset owners have partial source migrations; Editor/Undo/tests are incomplete.
- Root ResourceMgr.h has the new contract, while ResourceMgr.cpp remains M1. Engine AssetEditor.cpp does not exist. Current source is expected not to compile.
- Exact state, blockers, file inventory and recovery order: handoff-2026-12-05.md; frozen source copy and hashes under M2/handoff-20261205/.
- Source WIP stays uncommitted. Only handoff/status documents are committed; local CMake preset adaptations remain outside the commit.
- Preservation snapshot:86 code files including4 new files, all copied hashes verified; tracked source diff --check exit0, no NUL/CRCRLF. This is not M2 functional validation.

## Historical — M2 resumed execution — 2026-12-05

- User explicitly authorized completing all M2 core migration, old API removal and verification, batching changes before builds; stop after M2 acceptance, do not enter M3.
- Work remains in the original isolated worktree. Existing WIP was preserved. Core/authoring, Editor consumers, runtime/default owners and Test migrations were integrated.
- Removed old Asset payload adapter and 50 obsolete ResourceMgr function definitions. Registry remains sole registered-current owner; default payload creation is under EngineRuntime-owned RenderDefaults.
- Candidate/owner-child commit, Catalog local-node rollback, atomic Registry group staging, metadata-only group registration, exact save snapshots and durable-file rollback are implemented but not accepted.
- Static old Asset pointer/pool scan and diff check passed at the integration point. These are not compilation/runtime evidence.
- Build attempt 01 failed: Engine target, AssetCommon generated include ordering (AHT skipped regeneration), missing Shader Queue/Material declarations, protected runtime getter consumers, const handler getter, TextRenderer internal BOM. Causes were batch repaired; generated outputs use normal AHT build flow only.
- Build attempt 02 is running. Logs: M2/logs/build-m2-01.log and build-m2-02.log under the task artifact root. No M2 smoke/native/visual/package result yet.
- RegisterDocument new-owner metadata atomicity is being closed in the same IndexSubAssets/Registry CommitMetadata operation; latest edits must be included in the next build if necessary.
- Earlier PAUSED/frozen descriptions above are historical handoff state, superseded by this explicit resumption section. M2 AC remain unchecked until actual evidence passes.
### Historical — M2 integration validation update

- Full Debug + focused asset_system_m2_acceptance_targets + package_player first passed in build-m2-06, then build-m2-07 after test harness fixes. Official suite 07 ID: 8b4accd11e1eac7945e49c226c772f1299d2cd22a6c1de4eaebae88271928170.
- All logs/receipts/runners are under task-root M2/. Current test runner is Run-M2Validation.ps1 (Seal/Run); F-only fixture/temp/log paths, actual code/exe/DLL/suite SHA recorded.
- validation-01 stopped at Registry exit3. Read-only Windows debugger proved Debug STL noexcept vector move allocated an iterator proxy before Registry and process aborted. Fault harness now excludes sizeof(std::_Container_proxy) allocations; this size filter also excludes unrelated same-size allocations and is explicitly reported, not claimed exhaustive.
- validation-02 Registry PASS243 checks; four fault modes rejected89/39/13/70 allocation points. 1k/10k publication+removal operation counts passed. Database10000/0payload, shared references and real Catalog fixture checks also passed.
- validation-02 stopped at ResourceRegistrationSmoke check37: conflicting reload header reached handler before rejection. Production Reload now validates header identity first and retains last-known-good; build-m2-08 and validation-03 are running.
- Independent SDK build initially caught nonconst reflection GetType call through const handle view; switched that test acquisition to explicit mutable snapshot without payload mutation. SDK build-02 and six native cases passed (CPU, exception, assertion, symbols, direct-owned Audio, graphics), evidence M2/sdk/run-20261205-133648-504/. Later Reload fix requires final matching-binary verification before acceptance.
- No M2 Editor scenario, image analysis or strict project package/Player run has passed yet. Wrapper prepared as M2/RunEditorWithStagedPlugin.py, adapted from accepted M1 environment staging with the same plugin containment/restoration checks.
- Next: finish CPU/Registry/handler/migration suite; no-project lifecycle, independent SDK final identity, one Editor cold/hot pair and FinalBlit continuity/pixel inspection; strict package and native Player; final diff/architecture/AC review; mark M2 accepted and stop. M3 remains unread/on hold.

## M2 final outcome — 2026-12-05

- PASS. All five M2 acceptance criteria are checked in m2-single-registry.md. Root source/diff/architecture review passed.
- Final CPU/Registry/handler/migration summary: M2/validation-final/summary.json PASS23 checks; Registry243, Registration52, Persistence110.
- Native Editor cold/hot pair, scoped FinalBlit continuity/pixel inspection, exact Recipe URI, no-project CPU/GPU, independent SDK six cases,
  strict133-asset/513-file package and one real Player run passed. All final Engine DLL copies share the same SHA.
- Asset/child/startup/strict Shader variant closure matches M1. Package net extra file is the actual project PSO Recipe; optional non-catalog recipe skip is recorded.
- Final lifecycle smoke assertion was migrated from the removed Font pseudo-asset cache to the actual RenderDefaults Font/page owner and passed build/run16.
- Production code remained unchanged after the passing native/CPU package suite; later changes were targeted test-oracle migration and documentation.
- Evidence and explicit limits: m2-validation.md; M2/final-native-acceptance.json. Earlier failures remain historical evidence, not retroactively passing runs.
- Local CMakePresets/CMakeUserPresets adaptations remain environment-only. Main checkout dirty work was preserved. Local M2 checkpoint b57273c2 is saved, not pushed.
- M3+ remains user-held. No worker prepare/pin/eviction/entity-streaming claim is made. STOP after checkpoint delivery.

## M3 execution checkpoint — 2026-12-05 (not accepted)

- Single owner coordinator, two-stage document discovery / Required-leaf payload preparation, Mesh/Texture worker IO/decode,
  owner integration budgets and submitted-resource fence gating are implemented in source. No pin/eviction work started.
- All 22 handlers use prepared documents and resolved snapshots; legacy handler recursive Load and `_async_tasks` scheduling are removed.
- Review closed notification-triggered reload loss, mount DDC lifetime, Script declaration identity/domain preservation,
  nonresident source-change retry, stale epoch candidate reuse and dependency invalidation during GPU-pending publication.
- New native pipeline/Registry/reference tests are written; explicit ThreadPool lifecycle is added to direct ResourceMgr test hosts.
- First focused build failed at AssetLoader.cpp: rapidjson include path. Log/receipt: new task root logs/build-m3-01.log and build-m3-01-receipt.json.
  The path is corrected. No M3 runtime result exists yet; no old binary is being claimed as M3 evidence.
- Next: finish scoped real GPU test oracle, batch Debug/focused/suite build, run sealed current-binary CPU/native/image/package validation,
  close failures, review architecture/diff, save local M3 checkpoint and stop.

### M3 validation update — build04 / preliminary native checks

- Full Debug + M3 focused targets + current official Player suite PASS in build-m3-04-receipt.json; suite abc14e6d9cf8c196a5287ef370a72422c348450cd0bba896fc64933cf56330b0.
- Registry PASS258 and actual Build graph/Widget brush closure PASS. Shared-reference test found unsupported-node phantom Widget refs; fixed in source.
- Pipeline native observed 1000 requests =1 worker prepare/1 integrate/1 group commit and correct cold chain/shared/cycle/missing/OnDemand behavior;
  later failed at a test trying to author engine:// metadata. Fixture now enters via a real Engine database at initialization, preserving the readonly production contract.
- GPU oracle PASS with real cold decode2/warm hydration2, native-ready first Load, correct old snapshots/revisions, actual worker provenance;
  native validation report completed=true, GBV=true, errors0, warnings35 (sampler comparison/pipeline-library misses), frames0.
  This is resource/CPU draw-state evidence, not rendered-frame evidence. The full FileAppender also reports22 process reflection base-type allocations at shutdown;
  no whole-process leak-free claim is made. Earlier GPU failure was the test's missing debug-layer prerequisite and remains preserved.
- Build05 is running after the readonly fixture, Widget phantom-field and true top-level Required self-cycle fixes. Current-binary full CPU/native/render/package gates remain pending.

### M3 validation update — build06

- Full Debug/M3 focused/current official suite PASS; suite bed371b551375f167fd993af7edaca8d1d381e0db1dd578afffed592b3aee5ee.
- Sealed validation06 completed24 checks with no source/binary drift:22 PASS,2 FAIL. Pipeline PASS1224; Registry258; registration52; persistence110;
  references/Catalog/script/handler/migration/offscreen checks passed. The original readonly URI and unresolved Sprite assertions are retained and now pass.
- ScriptResourceDelivery first failed package directory rename with system5 AccessDenied; after all other native checks exited, same binaries + fresh serial directory PASS48.
  Lock owner was not established; do not relabel the original failed attempt. Evidence logs/serial-delivery-06.log.
- BuildAssetGraph failed in a new test fixture: no Enum::InitTypeInfo before serializing an explicit Header dependency, yielding _type:{}.
  Read-only debugger captured JsonArchive String exception → terminate → CRT modal; failed owned process cleanup recorded in buildgraph-debug06.
  Only the test initialization prerequisite is being repaired; production assertions and package collector remain intact.
- GPU06 PASS: cold decode2/warm hydrate2, first-load usable natives, old snapshots/revisions and unbound Material GUID preservation.
  Full GBV report completed/errors0/warnings35; rendering multi-thread=true, graphics jobs=true, async PSO=true. No rendered-frame claim from its frames0 report.
- Next: build/reseal after the test-only enum prerequisite, run necessary failed/current gates serially, then native Editor cold/hot/FinalBlit and strict package/Player.

### M3 validation update — build09 / final review

- Full Debug/focused/official suite09 PASS; test-only10 PASS compilation. GPU09 PASS against current production DLL SHA
  2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917, GBV/errors0/warnings35.
- Sealed validation08 passed24/24. Real Editor07 then exposed a Scene Prefab expected-type mismatch before session publication; failure retained.
  Final owning-source audit corrected the extractor to actual PrefabAssetDocument; all other emitted expected types match current reflected declarations.
- Validation10 passed23/24 without source/binary drift; only the new actual-reflection assertion in AssetReferencesSmoke AVs because its pure extraction
  host had no logging initialization before Type::Find lazy registration. Repairing that test prerequisite; no production assertion is weakened.
- Handler/coordinator/Registry ownership review found no additional blocker; original Registration52/Persistence110 assertions remain unchanged.
- Next: final test-only rebuild/reseal, actual Editor cold/hot/captures, strict package/Player, final documentation/checkpoint, STOP at M3.

### Final M3 acceptance — 2026-12-05

- PASS all six M3 criteria. Current full Debug09 + test-only11; production Engine SHA2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917.
- Sealed24/24 checks PASS, final source/binary rehash no drift; 1000 waiters=1 prepare/1 integrate/1 commit. Registry258 and original Registration52/Persistence110 pass.
- Actual GPU cold decode2/warm hydrate2 and first native/draw usability pass; normal MT/jobs/asyncPSO true, GBV errors0.
- Real Editor cold/hot Main180/Streaming2008, Play/Stop/Physics3D, scripts1/1, normal exits0, native errors0;599 GBV frames each/errors0.
- Two actual three-frame FinalBlit sequences passed transport/continuity/pixels; cold/hot representative images inspected. Scope/limitations remain explicit.
- Strict package133 assets/513 files; persistent133/child6/startup/Shader81 source+variant closure equal M2;237 captured PSO records.
- Real Player passed normal exit0/first frame/scripts1/1/native errors0 after exact8 desktop module pins; initial Sogou module-guard failure retained.
- Final source/architecture/diff review passed; no third-party code or local isolation presets/junctions added to production. All prior failures retained in m3-validation.md.
- Aggregate: F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/final-native-acceptance.json.
- Local code checkpoint: 31b5ffaa. No push. M4 was not read or started; remain STOPPED AT M3.

### M3 accepted handoff / future-chat prompts — 2026-12-05

- Added handoff-m3-accepted-2026-12-05.md and updated resume-prompts.md with current M3 checkpoint, evidence identities, limits and new-chat-only M4 authorization text.
- Code checkpoint31b5ffaa and identity-record commit e67b4185 remain unchanged; later documentation-only commits are allowed.
- This update is documentation only: no build/native rerun, no production source change, no reading/starting M4 or push. M4 remains USER HOLD.

### Historical — M4 implementation / initial validation — 2026-12-05

- M3 baseline538 files frozen/verified before replacing working outputs. No initial production dirty changes; local presets/junctions preserved.
- RAII pin/control, canonical Acquire/Load, explicit LoadSnapshot, version Required ownership, dirty/edit and owner group trim implemented.
- Existing consumers audited/migrated without changing Scene asset architecture; runtime fixed-version instances keep exact Ref, auto-follow consumers keep pins.
- Source review found/fixed planning-time Ready dependency demand, postcommit allocation hazards, dynamic Material old-binding retention and actual retired-snapshot cycles.
- Build01 failed on three migration compile issues; build02 full Debug/focused/tools/official suite passed. Final build03 includes last source hardening.
- New M4 CPU/GPU runners and negative cases are prepared. No M4 native acceptance or PASS claimed yet. M5 remains held/unread.

### Final M4 acceptance — 2026-12-05

- All six M4 criteria PASS. RAII reasoned owner-group demand, version-bound Required ownership, dirty/edit safety, grace/budget trim and alias-preserving eviction implemented.
- Final Debug06 PASS; Engine e8f4ef43fecf1949f25f57e346df4256e7be91c7928170ad4b62649c7e4471bd;
  official suite6676adde6ef4eca8f073c945ad4a515da422d15a15eca792d59200352d5db71d. Source bytes unchanged after final build/seal.
- Sealed25/25 PASS,2146 source files, no source/binary drift; Residency183, Registry259, Registration52, Persistence111, Pipeline1224.
- Real GPU20cycles/110frames, shared B/retired V1/current+retired-cycle/real persistent alias/native retirement PASS; errors0/warnings313.
  Real Mesh/Texture decode2/hydrate2 first native/draw usability and CPU-only JobSystem lifecycle PASS.
- Actual Editor cold/hot normal exits, Main180/Streaming2008, Play/Stop/scripts1/1, native errors0;599 GBVframes/run/errors0/warnings270/271.
  Actual FinalBlit3frames/run transport/continuity/pixels and scoped representative visual inspection PASS.
- Strict133assets/513files package static PASS (runtime=not_run); actual current packaged Player separately PASS normal exit0/first frame/scripts1/1.
- Failures remain in m4-validation.md: compile/fixture cleanup/alias attempts, original Editor startup timeout unresolved, diagnostic plugin-port errors and analyzer calibration.
  Existing process-local Blender port override used with plugin active; original manifest precisely restored. No unrelated native process touched.
- Root/core/consumer source/diff/architecture review PASS; original assertions/MT/jobs/asyncPSO/reload/module guard retained; no third-party source edits.
- Local code checkpoint: `7d07a01c2eb259f96b2a9900bdd0c4e93cf8d017`. Identity-record changes afterward are documentation only.
- Independent finalizer checks all source/binary/input/driver hashes and checkpoint identity; final-native-acceptance.json is the machine-readable receipt.
- STOPPED AT M4. No push; M5+ remains held/unread. Only the original two local isolation presets remain dirty/untracked.

### M4 accepted handoff / future-chat prompts — 2026-12-05

- Added handoff-m4-accepted-2026-12-05.md and updated resume-prompts.md with context-only and user-send-only M5 authorization templates.
- Code checkpoint7d07a01c and identity-record commitb4e0351d remain unchanged; current final aggregate/report hashes were verified before writing docs.
- This is documentation only: no production/test source changes, no build/native rerun, no M5 stage-file reading/implementation and no push.
- Actual future M5 scope/AC must be read only after new explicit authorization. STOP AT M4 remains in force.

### M5 authorized restoration — 2026-12-05

- Read handoff first, worktree AGENTS, README/progress, M4 implementation/report and current M5; no M6+ files read.
- Verified branch codex/asset-system-streaming, checkpoint ancestry, docs-only post-M4 history and no new source dirty changes.
- Actual baseline: Scene handler currently builds ECS and Registry publishes Scene; SceneMgr cached LoadSnapshot<Scene>; Prefab Instantiate has separate restore code.
- M5 order: pure Scene document mapping/IO → prepared instance dependencies and common serializer → explicit SceneMgr open/save/Play and consumer migration → focused regressions/Debug/native business/image/package gates → diff/architecture/evidence/checkpoint → STOP.
- File ownership: entity_restore owns EntitySerializer.h/.cpp and PrefabSystem.cpp; scene_asset_core owns Scene AssetHandler/AssetLoader/AssetEditor/type resolver/ResourceMgr; m5_validation owns Test/CMake and new F-root baseline/runners; root owns Scene.h/.cpp, runtime/Editor consumers, plan/architecture and all build/deploy/native orchestration.
- Interfaces agreed before edits. No dependent milestone parallelism, no concurrent build/deploy/native, no changes to M2/M3/M4 contracts.
- Independent AC remain unchecked until matching M5 evidence. Historical M4 PASS is baseline only; every failure/limit will be preserved.

### M5 first implementation and review — not accepted

- Batch build01 failed only at VfxSceneSmoke duplicate local scene_manager declaration after Engine and focused Scene/Physics/GameUI binaries compiled; test migration fix pending build02. Original log/receipt retained.
- First-binary focused SceneAssetSeparationSmoke PASS63 (quick-01), not final-source/native acceptance.
- First-binary Physics3DSerialization passed document/scene/legacy groups then failed persisted Prefab Scene eager preparation: direct-handler fixture lacked registered Prefab dependency and Enum initialization; fixture is being migrated without removing identity/override assertions. Failure retained under physics-quick-01 and quick-01 documents.
- Integration review repairs batched before next build: dirty-only MarkDirty editing state, legacy Save-All upgrade marker, every-occurrence type validation before dependency dedup, final whole-batch identity/revision consistency and document recheck before activation.
- Play retains existing exact/procedural ECS clone semantics, reuses common runtime reset, independently rebuilds GPU caches and clears borrowed editor command queue; Ref ownership retires scenes through original render join. No per-resource GPU idle added.
- Existing owning-source defects found by M5 rollback/clone review: ComponentManager partial allocation rows, Register disabled-state copy/move omission and Animator empty command sidecar insertion. Minimal repairs in those owners; focused allocation/disabled tests added; no claim of exhaustive engine OOM/UAF coverage.

### M5 sealed build03 collection — not accepted

- Full Debug02 and incremental Debug03 passed; current03 Engine af2e92418c6d7e7c59c6eb38cc01ffc13c553038243a4257d508b20abb6be218 / suite cbbc7e82b9192c00a425d173ef26ec5f38e2c30012d5c241ad405d773f7e6169.
- Sealed03 completed29 checks with no source/binary drift:26 pass,3 fail. M5 CPU83 (including save listener dirty preservation and component fault3/postconstruction1/no size exclusions), Physics serialization7 groups, Residency183/Registry259/Registration52/Persistence111/Pipeline1224 and migration record/replay passed.
- Failed Physics3DScene: first3 groups passed then CPU ModeRestore AV. Owning source traced new Play TLAS allocation to global uninitialized ResourceMgr cpu flag; repair uses actual source Scene render capability (no disabling native rendering).
- Failed VfxScene: ordinary Unregister correctly refused Scene prepared demand, so metadata-only fixture reused still-resident row; adapt explicit intentional invalidation while asserting ordinary protection and retaining original payload/old-version checks.
- Failed ScriptResourceDelivery: fixture edits runtime Scene then generic Save of registered document; adapt explicit capture SaveSceneDocument and retain closure assertions.
- Retirement03 failed before cycles: test custom D3DDebugMessageCapture competed with RHI native-validation capture. Preserve failure, use a read-only InfoQueue1 observer when existing capture active; retain whole-run native report/GBV/error assertions. Missing fixture project database startup errors are also retained and fixture prereq repaired.
- Normal actual Editor03 cold/hot PASS, normal exits0, no native ERROR/FATAL, Main180/Streaming2008, Play/Stop/Physics/scripts and3-frame FinalBlit/run. This is preliminary matching03 evidence; after source changes final acceptance requires current matching binaries.
- User explicitly requested fewer intermediate builds: collect all remaining failures, batch source/test repairs, compile only after task native processes exit, then run final necessary checks.

### M5 final matching gates — 2026-12-05

- Final full Debug07 PASS; Engine1b45bc48b2bef976fd442a23f586587885a6469648b6495c3854b7259e50cf1c,
  suite683946c3d45d67c2a4b2467db43b03de14156a9a68044387a5e26a782efb54ef; source/binary seal07 no drift.
- Sealed29/29, Scene92, Physics serialization7/Scene8 groups, Registry259/Residency183/Registration52/Persistence111/Pipeline1224.
- Actual retirement07 four runtime+four temporary scenes/16 GBVframes/errors0/warnings240; CPU lifecycle07 PASS.
- Actual Editor08 cold/hot normal exits0, Main180/Streaming2008/Play/Physics/scripts1/1,599 GBVframes each/errors0/warnings270/271.
  Two3-frame FinalBlit sequences and representatives actually viewed. HUD08 real composited GameView/800x450 image and label actually viewed,
  original SampleHUD controls and enabled Controller preserved; scripts1/1/errors0/warnings270. Manifest precisely restored, no unrelated process touched.
- Strict133assets/513files/6children/81shader closure static PASS (runtime=not_run). Separate actual current Player07 Play/first-frame/scripts1/1/normal exit0 PASS.
- Full failures and limited claims are preserved in m5-validation.md, including final-binary Editor07 RPC timeout recurrence, HUD04 fixture failure,
  retirement03/04 failures/test prerequisites, double-CRLF targeted build05 warning and all early build/CPU migration failures. No retry is called a root-cause fix.
- User requested fewer intermediate builds; final native/package/review reuse final full07. No additional build unless a concrete source blocker appears.
- Remaining: final diff/architecture review, independent aggregate/hash check, local checkpoint and identity-only docs; STOP AT M5/no push/no M6.

### M5 closeout review blocker — not accepted

Final entity/Prefab review found Refresh temporary probes retained prepared demand in a Scene-lifetime append-only vector. Final07 gates remain valid
for their exact old identity but do not establish this missing lifetime property. No M5 PASS/checkpoint was claimed.
Fix is batched before one necessary new full build: existing Scene bundle vector tags actual Prefab root consumers, replaces their ownership on Refresh,
and releases after actual entity destruction; probes borrow one prepared union rather than append owners. Refresh preinstalls actual+incoming closure before
mutation and narrows to effective closure on success; partial failure retains a bounded conservative latest union. No cache/count/global service is introduced.
Add repeated-refresh/source-switch/actual-delete pin regression plus explicit nondefault Animator capture/save/load equality; then repeat matching necessary gates.
No further intermediate compile; all prior07 and failed evidence stays untouched.

### Historical final M5 matching gates — before checkpoint

- Batched full Debug08 PASS, Engine cd85dea6a2610cdd927c02f01dd29f2d9af6940352c6c438550f5f2c2b268c75;
  official suite0ec9a4f83b49867ced4648899b4f922b215ff93a27963c1e559c5135df5a9905. No source edit/rebuild after this freeze.
- Final validation08 29/29, Scene156, fault3/postconstruction1/no allocation-size exclusions; new actual Animator save/reload field equality and18 Refresh calls
  pass real Registry demand baselines, source-switch/override/delete and Unpack+detached surviving consumer ownership. No public counter/use_count inference.
- Retirement08 PASS4runtime+4temporary/16GBVframes/errors0/warnings240; CPU lifecycle08 PASS. Existing CPU join vs GPU fence boundaries retained.
- Editor09 cold/hot each normal exit0/Main180/Streaming2008/Physics/scripts1/1/599GBVframes/errors0/warnings270/271; HUD09 normal exit0/239GBVframes/errors0/warnings270,
  enabled original Controller/controls preserved and actual M5 Text lifecycle1/1. Precise plugin manifest restore and process-local free port9249 isolation.
- Actual cold77/78/79 and hot70/71/72 FinalBlit transport/nonuniform pixels pass; representative originals actually viewed. HUD800x450 original viewed;
  actual Player1600x900 original first-frame viewed. Frame differences are not a cold/hot pixel-equivalence or exhaustive animation conclusion.
- Strict08 CPU cook/static verification133assets/513files/6children/81shader closure PASS; separate actual current Player08 Play/first-frame/scripts1/1/normal exit0 PASS.
  Eight exact desktop pins reverified, author-source isolation remains unconfirmed; module guard/native features/assertions retained.
- Root/core/entity/test source and architecture review passed; git diff checks clean; no third-party/M6+ edits. Original two local preset dirty changes excluded.
- Remaining closeout: independent finalizer08 over exact reviewed source/docs and evidence; save local code checkpoint, identity-only docs and final recheck. STOP AT M5/no push.

- Closeout verifier parameter calibration preserved in final-verification-failure.json:8 exact desktop DLL pins permitted, but final Player actually observed3 MacType modules (Sogou5 unused). Source/native guards/results unchanged. Actual3 identities plus observation/config sealed by driver-inputs-09.json; original26 driver08 inputs unchanged. No new build/native rerun.

### M5 accepted local checkpoint — STOP

- Code checkpoint1b8c3c80a37fbc34e10b980b7fb0ddcc714fb7c8 saved locally; exact final08 source/generator output committed, M4 accepted code remains ancestor.
- Independent FinalizeM5Evidence08.py/config09 PASS3332 including checkpoint ancestry, exact current source bytes, Engine/suite/CPU/native/image/strict/Player identities,
  reviewed diff, original/final driver inputs and exact observed3 desktop modules (8 were explicitly permitted; no blanket module allowance).
- All five M5 criteria checked in m5-scene-asset.md; consolidated report m5-validation.md and new M5 F-root final-native-acceptance.json/code-checkpoint.json.
- Only original CMakePresets.json/CMakeUserPresets.json isolation changes remain dirty/untracked and preserved. All failures/GBV warnings/timeout/coverage limits retained.
- Later identity-record commit is Markdown only. No additional compilation/native run needed. STOPPED AT M5; no push or M6 reading/implementation.

### M5 accepted handoff / future-chat prompts — 2026-12-05

- Added handoff-m5-accepted-2026-12-05.md and replaced current resume-prompts.md with M5 context-only and user-send-only M6 authorization templates.
  Old M4 handoff/Git history retained; README now points to M5. Template generation is not execution authorization.
- Read-only recheck:2147 source/42 binary/29 driver-input hashes match; aggregate/checks hashes match delivery-checkpoint.json and3332 prior checks PASS.
  Accepted aggregate observed HEAD4cf05b64/hash a7e7715f263b448461d15538c433ca4ee6807f895bd0b4d2e6465ebc6546c283 stays untouched.
- This is documentation only, no source edits/build/native/finalizer rewrite/M6+ stage-file reading or push. Code checkpoint1b8c3c80 remains unchanged.
  Original two local isolation presets stay preserved. STOP AT M5 remains in force.

## Local main integration — 2026-12-06

User subsequently authorized local main merge, with M5 still the stop boundary. Original accepted M5 above remains a historical source/binary identity;
newer committed main Gameplay/Character/Animation/UI changes require separate combined-tree validation. See main-merge-20261206.md for current integration,
failures, artifact identities and preservation of main WIP. No M6 work or push is authorized by that merge request.


Combined main integration validation is complete (Debug13, unchanged production Engine2099e841/suite329a481a, assets29/29, gameplay12/13 with unchanged Character baseline,
Animation4/4 including native cold child, real Editor lifecycle/UI/Skinning/retirement, normal Editor captures, strict133/513 and actual Player). Source/architecture review
and exact evidence reuse remain separate from main WIP. Local master now contains code checkpoint9d4600ba3660902c10ecd32c8a23bab592aab9c6 with reviewed WIP restored; main-merge-20261206.md holds final scope/failures/limits.
M5 remains the stop boundary. No push or M6 work.


Local main application:code merge9d4600ba3660902c10ecd32c8a23bab592aab9c6; both original parents/accepted M4/M5 are ancestors. Post-FF guarded recovery and independent
byte verification PASS; source/index failures remain in journals.73 originals archived,49 unchanged in place,13 reviewed tracked overlays,11 old plan collisions archived;
39 tracked dirty+22 untracked remain, no original WIP staged. A final Markdown-only identity commit may follow; delivery-checkpoint.json names the exact final master.
Original source branch and local isolation presets remain preserved. STOP AT M5, NO PUSH, NO M6.

## M6 current-main continuation — 2026-12-08

M6 IN PROGRESS, superseding historical M5 stop notes. User requested current master, batched builds, necessary tests only and no foreground tests.
Resume HEAD058eebf910375b46006eea4dd21e628df3580b13 remains unchanged; no branch switch, commit or push. Original WIP preserved.

### Implementation / decisions

- Runtime facade/configs/header/implementation migrated to AssetSystem. EngineRuntime remains the owner; Registry current remains the sole system current cache.
  Engine/Editor/Player/Plugins/Test consumers use GetHandle/exact Ref, pin-owning Load or nonblocking Acquire. Public mutable Registry accessor removed;
  publication listeners go through facade; test-only friend retains fault-injection access. Core access/load overloads14→8, mutable accessor1→0.
- Shared AssetDiagnosticSnapshot drives metadata/no-IO/no-load/no-pin queries and explicit covered-payload captures. Unknown measurements remain explicit;
  logical payloads, retired exact versions and native pending retirement are distinct. CPU reader join is not a GPU fence wait.
- Memory Insights Assets tab provides filtering/sorting/value-only selection, known dependency details, confirmed Trim and bounded Retry ticket cleanup.
- Agent query/inspect/stats/trim/load/await/release reuse the normal loader. Request ownership binds caller/session/token, bounds64 total/8 per session,
  retains ExplicitKeep demand, and releases on timeout/session release/5-minute TTL/project shutdown. Existing resident reflected/VFX inspection remains available without loading.
- Initial broad shell replacement was rejected; its denied first write caused no partial source edits. Safer lexical/context migration was independently checked,
  approved and archived before writing. A later inventory omission (Plugin and .inl) was repaired, then whole tracked-source/fragment scanning adopted.

### Validation

Evidence root: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M6_20261208_01/`; detailed failures/commands/limits in m6-validation.md.

| Layer | Current result |
| --- | --- |
| Source / diff |1764 source/header/fragment files sealed; legacy API/include issues0; git diff --check PASS |
| Debug compile/link |Final combined build-debug-04 exit0; previous three concrete migration failures retained |
| Necessary background tests |cpu-01 PASS10/10; CPU metadata/Registry/registration/load/residency/Scene/Automation/BuildGraph/Cook/base lifecycle; all exit0 |
| New Automation test |37 checks; actual CPU Ready, owner isolation, timeout, session release and shutdown pin/ticket cleanup |
| Evidence / WIP |361 original files archived;92 unchanged,269 changed in identified task paths, unexpected drift0; staged/unmerged empty |
| Foreground / GPU / delivery |Not run; no UI visual/input/GPU retirement/current full package-Player acceptance claim |

### Outcomes / next step

M6 source/build/background subset verified; **M6 NOT ACCEPTED, NO A PHASE PASSED, NO M7**.
Known gaps: per-asset load reason/time/DDC counters remain untracked; actual five-minute TTL expiry was not waited out; B1 Light/Dark native interaction,
real GPU retirement/live allocations and full authoring/package/Player regression remain deferred. Do not transform source/static/CPU results into those acceptance layers.
Resume with README/progress/m6 and m6-validation; verify source/binary identity before reusing evidence. Do not repeat passed unchanged checks or start foreground tests
under the current user restriction. No further compile is required absent a new source change or concrete failure.

## M6 load-statistics follow-up — 2026-12-08

User explicitly requested implementation of the three remaining per-asset observations: load reason, load duration and Asset DDC hit/miss counts.
Current master/HEAD and prior WIP are retained. New evidence root: `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M6Metrics_20261208_01/`;
19 current source/UI/test/plan files archived before edits, independently of the first M6 run.

Implementation uses Registry slot scalar metadata, one per canonical owner, with existing request/slot/mount/generation guards. Ready reuse and shared waiters do
not produce additional attempts. Actual Texture/Mesh prepare and Clip integration DDC lookup/hydration outcomes are returned through existing candidate data;
no second cache, global telemetry service, worker Registry mutation or IO during diagnostic queries. Terminal attempt duration includes queue/dependency/integration
time and covers success/failure/cancellation; force/Cooked/no-cache paths do not fabricate misses. Child rows share owner observations and eviction retains history.

Validation: PASS for the requested statistics implementation and necessary background subset. Production ALL_BUILD compiled/linked in build-debug-01;
the new tests needed two scoped incremental repairs (Render::g_pGfxContext namespace and AutomationValue::IsFloat/AsFloat).
Final build-debug-03 (four related targets) exits0; no production code edits after its first successful compile. All three logs remain in the new evidence root.
`background-01/summary.json` PASS4/4 with exit0/no timeout/no binary drift: AssetLoadMetricsSmoke57 checks, AssetLoadPipelineSmoke1224,
AssetDiagnosticsAutomationSmoke38, AssetRegistrySmoke259 (including1k/10k linear index counts). Real Clip DDC cold/warm/corrupt/forced/no-cache cases,
measured queue latency, coalescing, Ready reuse, failure/cancellation and unregister reset are covered without Window/Application/graphics creation.
GetAssetDiagnostics(false) and Agent field reads retain metadata-only/no-load/no-pin behavior; UI/Agent expose the same measured values.

The prior per-asset statistics gap is resolved. Entire M6 remains IN PROGRESS: original foreground/GPU/full-delivery gates are still deferred;
no A PHASE PASSED, no front-window tests, no M7. Native metrics evidence covers Clip CPU/DDC loading; Texture/Mesh producer markers are source-reviewed and compiled,
not rendered/GPU-validated. Epoch/slot/generation guards and existing pipeline regression retain their original scope; no performance/leak-free claim.

## M7 implementation and necessary background validation — 2026-12-08

### Progress / Current Milestone

M6 USER RELEASED WITH GAPS by explicit user authorization. M7 implementation and CPU regression are complete on current master WIP;
M7 remains IN PROGRESS for its independent rendering/GPU/performance acceptance, with no M8 work.

### Decision Log

- D-M7-01: Preserve M6 unresolved GBV/visual/full-delivery gaps; user release authorizes M7 but is not test PASS.
- D-M7-02: SceneMgr owns runtime scheduler/document identity; AssetSystem remains the sole load/residency authority. No worker Scene mutations or new cache.
- D-M7-03: Editor scenes remain eager. Enabled Play captures current persistent values and borrows the unchanged editing source's exact resource selections;
  changed/expired source revisions fail explicitly. Player reads the document directly, with an explicitly selected MainCamera source.
- D-M7-04: Published Header dependencies can aggregate entity references; group-owned GUIDs remain grouped, Header-only Runtime Required references remain
  Scene-global, and Build-only references do not load. Prefab definition demand belongs to the instance group.
- D-M7-05: Necessary CPU tests only; no foreground application, image capture, GBV or visual acceptance in this run.

### Surprises & Discoveries / Validation

Corrected startup AlwaysLoaded state, async root sibling order, unknown-component diagnostics/Tag whitelist, token owner collisions,
Play procedural/retired Mesh selection, Header-only dependencies and test fixture/compilation errors. Original failures are retained.
Final native PASS 4/4: SceneStreamingSmoke 261, SceneAssetSeparationSmoke 156, AssetLoadPipelineSmoke 1235, AssetResidencySmoke 198.
Actual ECS fixture covers 2048 entities, a 40-entity oversized group, actual removal/new handle generations and shared Mesh/Material pin/eviction lifetimes.
Final source/binary drift zero; Engine DLL copies in Editor/Player/Test match the target. Build history and coverage limits: [m7-validation.md](m7-validation.md).
Final default `cmake --build --preset build-debug` PASS / exit 0; post-build source/binary identity recheck PASS with no drift.

### Blockers / Known Follow-ups / Outcomes / Next Step

CPU source/build/background layer is verified; this is not M7 full acceptance. Outstanding gates: true render/capture equivalence, GPU debug-layer/retirement,
fixed camera-distance path and actual frame costs. The 2048-entity fixture is Manual rather than a camera-driven performance benchmark.
No foreground tests, commit, push or M8. Resume from README/progress/m7/m7-validation and the F-root identities; do not repeat unchanged passed gates.

## M8 current-main implementation — 2026-12-09

### Decision Log

- D-M8-01 USER AUTHORIZED: 用户放行 M7，允许 M8；放行不改变历史 GPU/视觉/性能缺口结论。
- D-M8-02: 共享 authoring service 使用既有 Undo/dirty/Scene document capture；持久预算与运行时 override 分离，不增加资产缓存或调度器。
- D-M8-03: 距离 debug override 独立于实际 host source，解除后恢复实际 source；override revision 防止旧 owner 清除后来者配置。
- D-M8-04: 集中编译，最小必要后台回归；不启动前台 Editor/Player，不运行 UI 输入/截图/全矩阵性能验收。
- D-M8-05: 关闭 streaming 选择 eager 模式，保留 dormant 组配置；显式 validate 不将保留配置误报为非法，重新启用时仍检查完整静态安全规则。
- D-M8-06: Automation 使用显式 session release + 有界五分钟 TTL；当前 pipe 的 caller 是 transport 标识，不把每次 RPC 连接关闭当作稳定逻辑 session 结束。缺少传输断连即时清理仍列为限制。

### Baseline / Progress / Validation

当前 master HEAD 和初始 dirty 已存入本轮 evidence baseline/。实现进行中；完成后更新测试身份、结果与限制。

### Blockers / Known Follow-ups / Outcomes / Next Step

M8 完整验收仍受前台测试禁令限制，不能以源码/Debug/CPU smoke 代替真实 GPU/视觉/完整 Player package 证据。先完成实现并集中验证。

### Historical initial M8 implementation and necessary validation outcome

- Authoring：optional persistent SceneStreamingBudget、默认距离继承、root policy/bounds、Edit-only 共享服务及既有 Undo/Redo；关闭 streaming 保留 dormant 配置，旧场景仍 eager。
- Editor：Object Detail 配置/校验/单组及全场景 bounds 重建；子实体只读继承摘要；Scene Streaming 原生面板低频值快照、手动 token、Retry、依赖诊断和 revision-owned source freeze。
- Agent：configure/set_policy/validate/rebuild_bounds/request_load/request_unload/set_source/query/stats/await_ready/retry，校验 runtime ObjectId/weak lifetime，caller/session 隔离、取消、超时和 TTL 清理。
- Capture：共同 document capture 入口拒绝 partial runtime；runtime source override 与 host source 分离，解除后恢复实际 source。
- Debug：集中产品/测试构建 exit 0；两项新夹具修复只补编对应 smoke，Player/AiluBuild 显式补建，最后仅增量 Editor 刷新修正。未更改生产 scheduler 来迁就测试。
- Native CPU：核心337 checks、Automation42 checks、BuildGraph PASS；最终 aggregate3/3，复用两个哈希未变的已通过结果；source/binary drift0，当前 Engine DLL 四处一致。
- 初始 FileAppender_log.txt patch 完全保留，Library 原有目录保留；master/HEAD 未改变，无 commit/push。证据 final-validation.json；详细范围与失败修复见 m8-validation.md。

### M8 Outcomes / Next Step / Resume

实现和必要后台验证已落地；M8 完整验收尚未完成，保持 active，不归档。禁止前台测试的本轮限制内不运行 B1 视觉/输入、真实 GPU/GBV/retirement、capture equivalence、固定路径 cold/hot DDC 性能及 strict package + actual Player 完整矩阵。
20 轮是 CPU ECS 实例回收证据，不能冒称 GPU payload/fence 回收。Transport disconnect 即时清理仍受当前 pipe identity 协议限制，使用显式 session release + TTL。
下次读 README/progress/m8/m8-validation 与 final-validation.json，核对实际源/二进制；不重复未改变且已通过的 CPU 子集，不把 M6/M7 user release 或 M8 后台子集写成完整 PASS。

Historical UI follow-up: the initial Inspector settings form deferred external refresh until blur. The current refinement replaces it with a read-only summary and centralized Scene Settings; native history/focus input behavior remains untested.

## M8 scene defaults and centralized authoring — 2026-12-09

### Current Milestone / Decision Log

- D-M8-07 USER AUTHORIZED：场景默认策略＋实体继承＋集中配置组＋批量配置＋少量根覆盖；新增 Scene Settings 窗口，Streaming 是首个业务 section。
- D-M8-08：保留0/1/2已有策略编码，增加 Inherit；旧场景默认AlwaysLoaded。省略设置继承场景，已有显式策略不被新默认覆盖。
- D-M8-09：命名配置组管理多个原子子树的共同策略/距离与成员；每个子树独立按自身 bounds 调度。配置组不是新的资产缓存，也不是合并后的巨型原子加载单元。
- D-M8-10：effective precedence 为根显式例外→命名配置组→场景默认。继承场景的已知不安全动态子树保留常驻并显示原因；显式不安全流送仍校验失败；未序列化组件不降低安全约束。
- D-M8-11：修改前保存当前全部 dirty 基线；本轮不碰无关 Progress/Asset UI/PSO 改动；源码完成与静态审查后统一 AHT + Debug 构建，只运行核心/Automation/BuildGraph 的必要隐藏 CPU 回归。

### Progress / Validation / Outcomes / Next Step

本轮实现与必要后台验证完成。Window → Scene Settings 提供Streaming场景默认策略/距离/预算、命名组与批量根例外；Inspector改为有效策略/来源/原因摘要与设置入口。配置组成员移动、字段补丁、恢复继承及两套既有history adapter共享业务验证。
正常AHT生成后完成Debug产品/测试构建；最终 build-debug-09.log exit0。首次链接LNK1180磁盘空间问题通过仅本次关闭增量链接缓存处理，保留已有对象；其余重试均为实际编译错误或失败回归后的定点增量修复，无持久构建配置变更。
最终 background-03 三项均PASS：SceneStreamingSmoke352 checks、SceneStreamingAutomationSmoke74 checks、BuildAssetGraphSmoke PASS。四处Engine DLL一致；source/binary drift0；git diff --check通过；9个无关dirty文件与baseline逐字节一致，Library原目录保留，master/HEAD/index未改，无commit/push。
CPU回归发现并修复配置根保护误拦截prepared document restore与scheduler load/unload：在既有validated entity mutation边界允许内部操作，事务外仍拒绝不兼容的普通编辑。修正的测试前置状态和编译问题见 m8-authoring-refinement.md。
最终证据 `F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M8_Authoring_20261209_01/final-validation.json`。本轮未运行前台UI/输入、真实GPU、capture、性能或strict package/实际Player交付矩阵；M8继续active，完整验收保持OPEN。恢复先读README/progress/M8/refinement和本轮final-validation，再核对实际源/二进制，未变的已通过CPU检查不重复。

## M8 LongRun fixture and Editor streaming follow-up — 2026-12-09

### Decision Log / Current Milestone

- D-M8-12 USER CORRECTION：AiluTestProj/Assets/SceneStreaming/SceneStreamingLongRun.almap 的100万卸载距离是刻意保活测试，不应作为错误调低；所有原始逐根加载距离也保留。
- D-M8-13 USER AUTHORIZED：流式场景加载接入既有Editor通用进度面板，Editor编辑态支持流式并采用巨大卸载距离保活；允许一个子代理实现。仍不做前台测试/空间分区，集中构建。
- Editor流送必须保留完整权威文档及已加载实体的编辑内容，不能保存partial覆盖完整文档；继续沿用SceneMgr/AssetSystem owner、owner帧tick及原有render/ECS安全边界。

### Progress / Validation / Outcomes / Next Step

LongRun场景数据调整与注册已完成。1000个Distance根集中到LongRunDistance配置组，实体继承组策略并保留原custom radii；纠正numeric policy与_world_bounds_min/max字段。1002实体的GUID、层级、组件和布局全部保留，1000根的load/unload逐项一致。注册URI为`project://SceneStreaming/SceneStreamingLongRun.almap`，GUID`217b0812-9343-456f-9f77-f1d5bbb274e9`；项目数据库562→563，已有记录不变。
F:/AiluEngine/TestArtifacts/SceneStreamingLongRun_20261209_01/保存scene/database原件、候选、native collect与最终身份。现有AiluBuild在隔离候选上CPU typed document/streaming/closure校验exit0，回写字节一致；无编译、无前台、未添加相机、未修改项目startup/build profile。陈旧editor_session对应进程已结束，未尝试操作用户窗口。
Editor流式编辑与通用进度接入已完成，详见`m8-editor-streaming.md`。显式Editor host opt-in后启用场景按需整合；完整doc+loaded subtree overlay保存未加载数据；临时场景/Play往返复用编辑实例；关闭流送异步drain，partial场景限制层级操作与Simulate，drain期间不允许提前Play。Editor-only实际卸载距离至少100万并给loaded optional roots保活token，不改变持久设置。普通Edit材质引用保留，只有Play克隆runtime material。
最终Debug产品/五项测试构建`EditorSceneStreaming_20261209_01/build-debug-03.log` exit0；源与二进制身份以本轮`background-02/`为准。SceneStreamingSmoke352、Automation74、EditorSceneStreamingSmoke36 checks、BuildAssetGraphSmoke及EditorProgressSmoke全部PASS；source/binary drift0、Engine DLL四处一致。进度UI仅源码接入/编译与状态服务CPU验证，未做前台输入/绘制验收；GPU/视觉/完整交付门槛仍开放。
最终AiluBuild也已对实际AiluTestProj资产/数据库做隐藏CPU collect：exit0，闭包4资产、diagnostics空；实际scene/database哈希仍与本轮回写一致，所有原距离与1002实体数据保留。证据`SceneStreamingLongRun_20261209_01/native-collect-final-report.json`。
