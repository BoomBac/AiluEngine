# M5 B4 — Child events and bounded composition

## Target Outcome / Milestones / Current Milestone / Progress

**B4 `PASS_FUNCTIONAL` (scoped); B5 `NOT_STARTED`; full M5 `IN_PROGRESS_NOT_ACCEPTED`.**
B1–B3 remain accepted within their recorded functional scopes. Results below apply only to their stated candidate/scope. Build09 offscreen03 has
functional PASS and normal exit0; final source/diff preservation passed. B4 is accepted within this functional scope; M5 remains unaccepted.

## Purpose / Scope / Non-goals

Add bounded child-asset composition through particle birth/death, emitter/effect completion and explicit gameplay events, reusing accepted
Mesh/Trail/typed-parameter/Lua authoring and evaluation. Child assets are the selected simple target supported by the original M5 composition contract;
this batch does not add same-effect target-emitter dispatch, GPU simulation, a graph editor, a modeler or implicit child parameter inheritance.

## Architecture Constraints / Baseline / Relevant Files

- Required checkout: `C:/Users/BoomBac/.codex/worktrees/vfx-m4/AiluEngine`, branch `codex/vfx-m4`, HEAD
  `c8fcde32b8116a4b1dc1b70ee9de954b07d67875`. HEAD is not an M4 delivery commit; accepted M4/B1–B3 work remains dirty above it.
- Evidence root: `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-children-01/`. Paths below are relative to this root unless stated otherwise.
- Baseline: `baseline-manifest.json` records 571 files, with separately recorded additions. Preserve all prior/other work; no reset, checkout or new baseline.
- Owning sources: `Engine/{Inc,Src}/Vfx/Vfx{Types,Codec,Dependencies,Simulator,System}.*`; Render VFX snapshot/pass; generated ScriptVfx bindings;
  independent VfxPreview; native VfxAssetEditor; shared VfxAuthoring/CommandManager and Automation services.
- Child references flow through all four owners: Authoring publication, AssetHandler persistence, typed AssetReferences and BuildAssetGraph.
  References are typed OptionalRuntime dependencies: package closure remains explicit without eagerly loading renderer/GPU resources.
- CPU simulation and Scene mutation stay on their owner thread. Preview GPU resource creation/advance requires the frontend upload phase.
  Immutable packets retain exact resources; existing render submission/fence retirement governs native lifetime, not CPU pin counts alone.
- Default build remains only `cmake --build --preset build-debug`, using the isolated preset/cache/output. No commit, push or merge.

## Current Implementation / Decision Log

| Area | Current contract |
| --- | --- |
| Event schema | Stable event ID/name, five triggers, local emitter source for particle/emitter triggers, typed child VfxAsset target; max64 declarations. |
| Compatibility / graph | Missing events defaults to empty. Candidate-root validation rejects self/cycles and bounds depth4, nodes256, edges1024. |
| Simulator | Numeric records only for subscribed consumers. Birth position precedes remainder integration; death is finite natural terminal state. |
| Completion | Once per playback after that node's own particles and Trail drain; does not wait for descendants or recursively step children. |
| Runtime owner | One RuntimeEntry owns a flat child list, next-step queues and composition clock; no child/per-particle ECS entities. |
| Bounds / budget | Max64 owned child slots/root, step256 events and pending512; Scene particle/Trail reservations include children; admission failures name a reason. |
| Determinism | Pinned descriptions and source event/particle identities derive child seeds; no address, container order or admitted-slot dependency. |
| Lifecycle | Whole-tree Pause freezes time/queues. Stop closes dispatch and drains; Clear/Restart/revision/disable/remove/reset/shutdown retire owned descendants. |
| Root completion | Composition time continues while children/queues remain; permitted dedicated-entity AutoDestroy waits for the complete tree. |
| Legacy / output | No-event effects retain direct Advance behavior. Per-node immutable snapshots carry instance serials; Views/outputs never simulate again. |
| Preview | Session graph versions remain fixed during replay; bounded tick trigger plans replay after backward Seek. Explicit Restart/Stop clears the plan. |
| Public surfaces | GUI/Agent/Lua trigger stable event IDs; edits use shared revision/CommandManager authoring. Default sampling remains root-only. |

Root and every unique closure asset now own real `kConsumer` residency pins as well as exact-version Refs. Pins are acquired before closure CPU loads,
staged through whole-graph validation and then committed. Unchanged-root Scene Restart acquires replacement demand before old pins retire;
destructive root identity/revision/seed rebuilding releases retired demand even if replacement budget admission fails. Preview Restart retains SESSION
pins. Public snapshot DTOs carry Refs, not hidden residency demand. Explicit publication still invalidates stale sessions; the guard was not relaxed.

GUI controls and parameters share one bounded FIFO. Preview creation folds only the contiguous leading setters into its zero-time birth boundary;
setters after Step/Restart remain deferred in FIFO order. Agent methods opt into frontend dispatch through their existing synchronous RPC futures;
wrong-phase direct Registry invocation rejects. The generic frontend event also supplies the regular offscreen path without requiring a GUI HOLD host.

Root-emitter filters propagate through each descendant's root source; effect/gameplay global sources remain visible. Filtering changes output only.
Child defaults remain independent of root typed overrides. Existing capture feedback geometry and source/generated-code boundaries are preserved.

## Validation

Evidence is candidate- and scope-specific. Build, CPU tests, transport, numerical pixels and visual/physical/performance acceptance remain distinct.
Directory entries in the table refer to their `result.json`, except where a concrete report is named.

| Check | Observed result | Evidence |
| --- | --- | --- |
| Debug build | Builds01–09 exit0; latest fixes honor regular graphics mode and guard offscreen config saving. | `build-01-result.json` … `build-09-result.json`, matching logs |
| Child codec / simulator | PASS on the first focused CPU run. | `cpu-01/results.json` |
| Strict authoring / closure | PASS after corrected clean-state/cycle assertions; includes source-free closure reader scope. | `cpu-02/results.json`, `cpu-02/authoring-project/children-authoring.json` |
| Scene owner / residency | PASS including forced Trim, demand2→1→0, obsolete-pin cleanup on both failed budget gates and same-root restart epoch continuity. | `cpu-04/results.json`, `cpu-04/scene-project/VfxChildSceneSmoke-report.json` |
| Generated Lua | PASS55 using normal generated bindings and the real five-node closure. | `cpu-04/lua-project/VfxChildrenScriptSmoke-report.json` |
| Affected M5 regressions | Parameter/Mesh/Trail simulation and Trail packets PASS; unaffected M1–M4 suites were not repeated. | `cpu-01/results.json` |
| Build06 GUI / HOLD | Dark05 and Light02 PASS7, real production controls/Workspace; both owned processes exited0. | `runtime-dark-05/gui-01/report.json`, `runtime-light-02/gui-01/report.json`, launch receipts |
| Build06 Preview parity | Both `PASS_CHILD_GUI_AGENT_PREVIEW`; paused closure survives beyond12s, Trigger/Step/parity/replay/drain/Clear pass. | `preview-dark-final/`, `preview-light-final/` |
| Build06 child publication | Both `PASS_PIN_REVISION`; parent unchanged, old labeled samples retained, stale writes/capture rejected, fresh child version rendered. | `pin-dark-final/`, `pin-light-final/` |
| Registered child Mesh | Both `PASS_CHILD_MESH_REGISTERED` and `PASS_CHILD_MESH_ONLY_PIXELS`; real registered cube, two draw sources, alive/spawned remain1. | Nested `mesh` reports in both final pin results |
| Cross-theme raw pixels | `PASS_TWO_THEME_CHILD_PIXELS`: seven matching pairs, each max RGBA delta0, RMS0, nonzero pixels0. | `two-theme-child-pixels.json` |
| Build07 parameter FIFO | `PASS_GUI_PARAMETER_FIFO_BIRTH_REBIND`; native queued setters, birth velocity, next commit and asset revision rebind verified. | `fifo-01/result.json`, `runtime-fifo-01/` |
| Build07 child Preview retest | `PASS_CHILD_GUI_AGENT_PREVIEW`; Dark06 owned PID44192 subsequently exited0 normally. | `preview-dark-build07/`, `runtime-dark-06/logs/gui-01.launch.json` |
| Regular offscreen attempt01 | FAIL at the real no-main-HWND guard before VFX validation; 3000-frame cleanup nevertheless exited0. | `offscreen-agent-01/`, `runtime-offscreen-01/logs/agent-01.launch.json` |
| Build08 offscreen02 | `PASS_OFFSCREEN_AGENT_FUNCTIONAL`, but exit `0xC0000005`; this run is not accepted. | `offscreen-agent-02/`, `runtime-offscreen-02/` crash/launch receipts |
| Build09 offscreen03 | `PASS_OFFSCREEN_AGENT_FUNCTIONAL`; true no-HWND path, own PID50824 normal 3000-frame exit0. | `offscreen-agent-03/`, `runtime-offscreen-03/logs/agent-01.launch.json` |

`final-binary-evidence.json` records actual staged launch hashes and the current Engine/Editor/test binary snapshot. Build receipts have no build-time
hashes; original CPU receipts likewise have no run-time executable/DLL hashes. Their command/exit/check scopes remain valid evidence, not a cryptographic
claim that every old CPU suite reran on the final09 binaries. Older cpu01/02/03 evidence is retained only for its supported unaffected subsystem scope.
Build06 Dark/Light captures share the final Engine but use a different Editor; they are **build06 theme UI evidence, not build09 UI captures**.
Build07 FIFO/Dark tests cover the ordering correction; build09 offscreen03 covers the regular windowless launch/finalize corrections. The binary audit
snapshot preceded offscreen03 completion; its final launch receipt supplies the subsequent normal-exit gate.
The seven cross-theme pairs are replay-forward, replay-zero, replay-repeat, completion, new-child, two-outputs and mesh-only. Frozen emitter/renderer/event
IDs and seeds match across themes. Each theme produced seven Agent256² PNGs plus one actual GUI-window PNG. The JSON retains paths, SHA256, simulation
ticks, capture indices and render frames. These are discrete requested samples, not consecutive real-time frames; exact cross-theme matching does not
certify physical input, artistic quality or performance.

Representative inspection is recorded in `raw-image-review.json` (`REVIEWED_SCOPED`): Dark/Light windows demonstrate corresponding themes and shared
event-field/picker/status geometry; Dark visibly presents the pink child and the Mesh-only RT visibly presents green geometry. The Light window PNG
alone establishes layout/control observation, not child-image presentation. Separate fixed-time Preview RT pairs establish GPU output equality, not
whole-window presentation, continuous-frame stability, physical input, artistic quality or performance.

Offscreen03 uses only public Agent APIs in a regular `--graphics offscreen --exit-after-frames 3000` Editor, without lifecycle/HOLD or GUI probe.
Own PID/exe/pipe/ping and no-main-HWND checks, existing assets, three current graph pins, Trigger tick0/Step tick1 paused child1/root0, numerical defaults
and real tick15→0→15 PNG replay all pass. The independent launch receipt records PID50824 exited0 at11:44:07Z. This is the final09 offscreen functional
and shutdown evidence; it does not re-label earlier native theme captures as09.
FIFO runtime evidence is birth-sensitive: Size2 → Velocity1 → Step → Size3 → Velocity2 yields tick1 paused, Size active2/pending3 and Velocity
active(1,0,0)/pending(2,0,0). The actual initial particle has velocity(1,0,0) and size≈.4, ruling out premature future overrides or skipped leading setters.
The next Step commits Size3/Velocity2, with old velocity1 retained and new birth velocity2; asset revision rebind clears overrides and returns to authored
Size4/Velocity≈.1 at tick0. Window capture completed; owned FIFO PID52180 exited0. Source/queue-only fixture reports are not substituted for this runtime result.

## Failures / Corrections / Surprises & Discoveries

| Finding | Correction and verification |
| --- | --- |
| Source review: empty-root completion, Play with completed root/live children, and Prewarm initial boundary. | Common initial Advance0, whole-composition Play/Resume and lifecycle tests; retained in focused CPU evidence. |
| Source review: business Update/control could Prepare resources when a child appeared. | GUI FIFO and opt-in Agent frontend dispatch; CPU fail-fast guard and actual native paths. Earlier M1–M4 scoped evidence is not rewritten as failed. |
| cpu01 Authoring restored Reload failed; cyclic rejection initially only proved the dirty guard. | Save both assets, assert clean state and exact `child_asset_cycle`; cpu02 PASS. |
| Dark01 Save/Reload hit `ASSET_RELOAD_CONFLICT` while the real editor held an edit pin. | Test Save/Close/Reload/reopen; production protection retained. Dark01 PID47868 exited1; evidence preserved. |
| Dark02/03 paused closure falsely staled; root pinned/current5/5, both children1/2. | Probe confirmed eviction despite live Refs; add real root/closure consumer pins, not a weaker stale guard. cpu03/04 and native grace/revision tests pass. |
| Destructive A→B rebuild could leave A's obsolete root pin after B budget rejection. | Clear retired root demand at rebuild start; both particle/Trail failure regressions and same-root transactional restart checks PASS in cpu04. |
| Separate control/parameter queues could move setters across Step; future desired overrides could affect initial births. | Unified FIFO plus leading-setter creation prefix; build07 and the real birth-sensitive FIFO/rebind test PASS. |
| Offscreen01 parsed the flag but did not copy it into Application context, remaining windowed. | Real no-HWND guard rejected it; two-line EditorMain propagation fix built08, confirmed by true offscreen02/03. |
| Offscreen02 passed Agent/pixels but automatic finalization crashed with `0xC0000005`. | Stack: `SaveEditorConfig:385` → `Finalize:240`, null `_p_window`. Guard only window-size refresh, retain saved size/other persistence; build09 + offscreen03 functional PASS/exit0. |

Supporting diagnosis/fix receipts: `runtime-dark-03/revision-probe.json`, `residency-ownership-source-fix.md`,
`residency-rebuild-failure-source-fix.md`, `fifo-birth-fixture-source.md` and the failed run directories.
Offscreen02 crash stack: `runtime-offscreen-02/profiles/agent-01/crash.log`; its functional PASS never cancels the failed native exit. Dark04's first successful native chain
(`preview-dark-02/`, `pin-dark-01/`) remains supporting evidence; the build06 two-theme final reports are the controlled comparison baseline.
No gray-board/alternating-image defect is inferred, and no withdrawn M4 rendering/prepared_ui speculation is restored.

## Blockers / Known Follow-ups / Outcomes

B4 PASS_FUNCTIONAL is recorded in acceptance.json after final09 offscreen03 PASS/exit0 and final source preservation. Scoped image review is recorded above. Offscreen01's exit0 validates frame-limit
cleanup of that actual windowed run, not offscreen rendering or VFX frontend execution. No lifecycle/HOLD or WM_CLOSE fallback may masquerade as offscreen.

The earlier source-review v2 was interim: 55 changed files,9 created,0 deletions, read-only reverse check exit0. Its initial predecessor accidentally
included an artifact-only backup deletion; no patch was applied. The final FIFO/documentation patch was regenerated against the declared baseline and
explicit original additions. `CMakePresets.json` remains local isolation configuration; `FileAppender_log.txt` is excluded from delivery.

B5 still owns the original T1–T7 scenarios, at least three controlled T2/T4/T5 A/B groups, CPU/multi-View/release/Player/package checks and future GPU note.
Source-free document closure tests are not full packaging verification. No Player acceptance, GPU simulation, platform certification or artistic/performance
conclusion follows from these tests. Release/Development performance remains UNVERIFIED under the Debug-only build rule. No M5 gate has been reduced.

## Next Step / Resume Protocol

1. Recheck actual branch/status/diff, current processes and preset/cache ownership; preserve M4/B1–B3 and other dirty work.
2. Honor any newly requested external measurement window. Use completed final09 offscreen03 functional/exit receipts; do not repeat unaffected tests.
   New failures/changes require fresh F: evidence and separate PID/pipe, frontend, pixel and normal-exit gates; never substitute GUI lifecycle/HOLD.
3. Use the completed final review/b4-from-b3-final.patch/.json and reverse-check-final.json receipts; update them after new relevant changes.
4. Proceed to B5 with every original M5 final gate intact. Do not commit/push/merge.
## Final B4 outcome (2026-12-07; supersedes pending states above)

B4 PASS_FUNCTIONAL within the recorded candidate/evidence limits. build09 exit0; offscreen03 functional/pixels PASS and automatic exit0.
Final aggregation: M5-20261207-children-01/acceptance.json; binary provenance: final-binary-evidence.json/.md.
Final task patch: review/b4-from-b3-final.patch/.json; read-only reverse-check-final.json exit0, zero deletions, local preset unchanged/excluded.
All owned Editors exited. The ordered external window was RELEASED. B5 NOT_STARTED; full M5 IN_PROGRESS_NOT_ACCEPTED.
Next: original T1–T7, controlled T2/T4/T5 A/B, stress/multi-View/release/Player and future GPU note.
Logs retain an optional missing Blender plugin error and framework Type allocation warnings; no whole-process leak-free claim.
No physical-input/art/performance/platform/Player/M5 acceptance follows from B4. No commit/push/merge.
