# M4 — Validation / PASS / STOP

## Purpose / Scope / Non-goals

2026-12-06，仅验收 M4 AI Terrain Authoring。M1/M2/M3 保持原接受身份；不实现 M5/M6、不同步 streaming、不 push。
产物根：`F:/AiluEngine/TestArtifacts/Terrain/M4/20261206-01/`。当前阶段所有硬门通过后停止。

## Baseline / Architecture Constraints / Target Outcome

实际起点 `0435c1699065df41b92de448628145d72166f690`，M3接受源码 `bd068a1c715a356d251d71c8493dbb49b70a3a21` 是祖先。
CPU immutable TerrainAsset、M3 evaluator/Recipe/TerrainEditSession、既有 Registry/command/Undo/AssetEditor 均复用。
CPU publish、save、render ready/recorded 与 collision applied 分层；world 操作显式 scene/entity；所有跨会话比较使用 GUID/hash。

## Relevant Files / Milestones / Current Milestone

实际合同在 `architecture/terrain.md`、`architecture/content-authoring.md`；实现入口 AutomationTerrainService/Creation/Analysis、
AutomationContentService、AutomationReadModel/WriteService/Command 与公共 schema。当前 M4 PASS / STOP；M5/M6 NOT_STARTED。

## Validation

| Gate | Result | Exact evidence under artifact root |
|---|---|---|
| M4-A1 discovery/schema | PASS | actual97-tool discovery; final-schema-contract-validation.json validates56 actual successful input/output calls across all6 tools; CPU96 pre-handler rejection; independent09 rediscovery includes typed instance_binding |
| M4-A2 end-to-end | PASS | native-author-final-10/mcp transcript: project asset + existing entity transaction + preview/apply/query/save; native-final-probe-11 fresh Editor preserves asset/entity/scene GUID/hash and derives actual ready |
| M4-A3 preview/transaction | PASS | cpu-registry-06:96 checks; native-final-10 preview/apply hash and dirty counts match, exact single Undo/Redo; stale/duplicate AddHeight, mismatch, invalid/foreign fields, Recipe no_change and manual-ID protection |
| M4-A4 permissions/errors | PASS | trusted host native-readonly-05 rejects create/apply; final10 Play refusal; CPU96 safe_write permits edit but save:true additionally requires destructive_write before commit; traversal/GUID/budget/sentinel tests |
| M4-A5 query/map | PASS | CPU plane/asymmetric saddle triangle oracle and known connected flat half-plane; world translation; probe11 map-oracle-numeric/requests/expected-pixels; root Windows Bitmap decode map-pixel-oracle-root.json:9/9 exact RGBA, +X columns/+Z rows; all4 map kinds through actual MCP images |
| M4-A6 status/save failure | PASS | probe11 actual disabled body retirement -> Collider conflict failed -> validate fail -> removal/ready/new owner epoch/full restoration; final10 pending/ready/independent translated epochs; CPU real manifest lock save_failed, retry + Undo/Redo; unsupported explicitly stays unsupported |
| M4-A7 independent Agent | PASS | prompt file + independent07 raw first-leg failure retained; after public contract fix independent09 actual rediscovery/binding,7992 queries/3996 cells covering usable35m circle max0deg;1507 steep samples mean rock weight0.99867286; actual ready/saved and hidden SceneView PNG; parent visual review;1616 production file guard drift0 |
| M4-A8 build/regression | PASS | build-debug targets in build logs08/09/10; CPU96 + VfxAuthoring regression04; M3 TerrainEdit91 and Authoring8297/0fail retain original cpu-accepted-binary-identity identities; final10 actual common Script/Recipe/Prefab transport smoke and Terrain Undo/Redo; Engine/Editor boundary and diff/style review |

CPU fixtures invoke actual production Registry/handlers without a window/device; they are **not** labeled MCP transport. Native transcripts prove
real stdio MCP -> existing Editor pipe -> same Registry. Capture transport, numeric checks and visual review are separate receipts.
No new Editor UI was added; no M4 native-input or two-theme acceptance is claimed. Existing M3 UI acceptance is retained separately.

### Native receipts and background correction

| Session | Native result | Binary |
|---|---|---|
| native-author-03 | PASS,exit0,131 GBVframes/errors0,ERROR/FATAL0 | native-bin-06 |
| native-reopen-04 | PASS,exit0,69 frames/errors0,ERROR/FATAL0 | native-bin-06 |
| native-readonly-05 | PASS,exit0,6 frames/errors0,ERROR/FATAL0 | native-bin-06 |
| independent-agent-07 | NOT PASS: real public discovery gap; normal exit0,12658 frames/errors0 | native-bin-06 |
| independent-agent-09 | PASS,exit0,7885 frames/errors0,ERROR/FATAL0; final capture while actually hidden | native-bin-08 |
| native-author-final-10 | PASS,exit0,117 frames/errors0,ERROR/FATAL0; SW_HIDE startup,602 visibility checks,0 visible-window events | native-bin-08 |
| native-final-probe-11 | PASS,exit0,97 frames/errors0,ERROR/FATAL0; SW_HIDE startup,519 checks,0 visible-window events | native-bin-08 |

CREATE_NO_WINDOW/hidden-compat alone did not prevent earlier Editor foreground windows. The user corrected this; current owned window was actually
SW_HIDE hidden and recaptured. Final10/11 use STARTUPINFO/SW_HIDE plus an owned-PID-only hidden guard, without minimizing, foreground activation,
mouse input or disabling MT/jobs/async PSO. Guard process exits with its Editor. All owned Editor/Player/driver runs have ended; no further native run.
MT/jobs/async PSO were configured true throughout; runtime logs show render-thread activity. No performance/FPS claim is made.

### Identity and source equivalence

Final exercised pair `native-bin-08`: Editor `db454d8505118e8cef39d079009257b5aa5f76c6e92ca0e62e1f7701aeba0b48`,
Engine `ab50b2c4594eee2cc5ff2a904ef272e0dd386993d1d57bcf6ba15a3f2386c6fc`.
CPU hashes are `cpu-final-binary-identity.json and final-status-only-built-identities.json`; older91/8297 receipts keep their original exe identities in `cpu-accepted-binary-identity.json`.
Build identity remains starting HEAD0435c169 + dirty, not a post-checkpoint rebuild. After native sealing, one initializer line was split (whitespace only) and not_required checks were corrected to remain not_required rather than pass.
Build13 and CPU96 cover that state branch; final-status-classification-provenance.json reconstructs the exact compiled native08 source and records
the isolated truth-table delta. Ready/failed/pending/unsupported and all Engine/RHI/physics/authoring code are unchanged. Final built Editor13 was not
native-run; unchanged native paths retain their original08 receipts rather than claiming a repeat.

## Decision Log / Surprises & Discoveries

- New generic opt-in strict object/top-level schemas, array limits and typed outputs propagate through ToolCatalog; no per-Terrain MCP handler.
- Default64MiB exact history rejects overflow, no silent eviction. M3 dirty/edit-pin reload and explicit Discard behavior stay intact.
- Explicit Terrain save needs existing destructive grant; even no-change save uses session.Save to refresh the original Undo lineage.
- Independent Agent exposed missing binding discovery and null scene.create_entity result. Public metadata and existing temporary-result forwarding fixed
  both; same independent Agent rediscovered the live schema and completed the task without source-code/API hints. Existing command/Undo ownership stays intact.
- Optional reflection capability probes used to log missing CHierarchy/qualified Guid errors. Existing type enumeration now gives a quiet optional lookup;
  GUID reads use the existing bridge. No Engine reflection schema/serialization change.

## Progress / Failure history retained

Original failed logs/receipts remain: first CPU build missing explicit math include; old VFX fixture omitted the existing forced invalidation flag for its
own pinned dirty asset; native01 had missing fixture index and optional type-probe ERRORs; independent07 could not discover instance binding; new CPU
GUID tests initially used a closed scene and an incorrect immediate-delete oracle. Each required repair was verified and is not reclassified in place.
Native02 bare-empty initial Scene stalled at one frame and required termination; root cause is NOT_ESTABLISHED. Accepted runs use a valid prelit fixture
containing only actual Sun/MainCamera documents before Terrain creation, with MT/jobs/async unchanged. This acceptance does not claim generic bare-empty
Scene startup correctness. See progress for source exclusions and exact receipts; this is not a failing required Terrain case marked PASS.

## Known Follow-ups / Bounds

`height_query_vs_collision` currently reports unsupported with a reason, including when physics owner is ready; no numerical collision agreement is
inferred from publication or counted as PASS. M1 collision oracles keep their original evidence. Coarse flat regions do not certify building footprints;
independent Agent used exhaustive source-triangle queries for its35m area. Maps are8-bit visualization, not inverse numeric evidence. Default material
textures were used; rock-layer weights and categorical map are verified, not external-art quality. GBV/type-allocation warnings remain recorded;
no memory-leak, GI/RT, performance or new Player acceptance claim is made. M5/M6 are not started.

## Outcomes / Isolation / Resume Protocol

M4 hard gates PASS. Plugin temporary complete canonical roots were removed only after owned processes ended. Original real source roots restored and
all20 tracked SHA256 match (`baseline/plugin-runtime-layout-restored-final.json`); bin junctions remain at M4 outputs. Original presets are local and
excluded from commits. M1–M3 artifacts remain untouched. Later native launch must prepare a new compliant canonical manifest/library root again;
never loosen containment or directly reuse restored source roots with cross-root bin junctions. Accepted local commit is written in
`m4-final-acceptance.json`; actual HEAD may later include documentation-only commits. STOP M4, no push; future stage needs explicit user authorization.
