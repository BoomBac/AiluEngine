# M5 B3 — Typed instance parameters / Lua gameplay

## Purpose / Scope / Non-goals

Add bounded typed public asset definitions and ephemeral per-instance overrides, shared Authoring/GUI/Agent/Preview and normal reflected Lua gameplay.
No particle containers in scripting, arbitrary reflected memory paths, shared Material writes or GPU simulation. Child events remain B4.

## Architecture Constraints / Baseline / Relevant Files

B1/B2 PASS_FUNCTIONAL. Existing branch/HEAD and accepted dirty M4 preserved. B3 baseline backups/status:
`F:/AiluEngine/TestArtifacts/VFX/M5-20261207-parameters-01/baseline*`.
Owners: immutable VfxEffectDesc holds declarations, VfxInstance owns preallocated active/pending typed slots and resolved emitter-index bindings;
VfxSystem owns Scene instances. Asset rebinding/revision creates fresh overrides; StopClear/Restart retains this instance's overrides.
Lua ScriptVfx holds weak Scene identity/full Entity/owner thread and checks current runtime Scene/pending deletion before access.
Preview GPU allocation/advancement stays in frontend upload; GUI callbacks queue requests. Asset edits use existing revision/CommandManager/handler paths.
Files: VfxTypes/Codec/Simulator/System, VfxRenderData, ScriptVfx/Entity/Scene/AssetValue/System/Declarations,
VfxAssetEditor/Preview/AutomationVfx services and focused parameter/Lua smoke tests.

## Target Outcome / Milestones / Current Milestone

B3 PASS_FUNCTIONAL (2026-12-07). Full M5 IN_PROGRESS_NOT_ACCEPTED.

## Implementation contract / Decision Log

At most 64 unique stable GUID/name declarations and 256 explicit emitter-target bindings, no duplicate emitter-target assignments.
Types float/vector3/linear HDR color/bool, defaults/scalar component range/unit/tooltip. Strict type/range validation; no string-to-number or wrong dimensions.
Targets: continuous emission rate multiplier, output size/color multipliers, birth-only additive velocity, update additive acceleration,
emission_enabled gate and output RGB intensity. All bindings resolve once, never per-particle string lookup.
Set/Clear enqueue pending values; initial zero-time birth boundary and actual fixed steps commit. Paused/stopped/sub-step updates do not commit.
Emission gate advances clocks while suppressing birth/Trail sampling; missed bursts are not replayed. Existing particles/Trail drain.
Output changes affect all live samples and Trail geometry; birth velocity affects only future births, in simulation space before world transform.
No asset or shared Material mutation. Runtime component overrides are ephemeral (not Scene/Prefab serialization).

## Progress / Validation / Surprises & Discoveries

Implementation and scoped functional acceptance complete; final Debug build-07 exit0, targeted CPU/Scene/Authoring/Lua and both-theme Preview PASS. Initial tick0 must have a separate committed-boundary bit to avoid applying values
on repeated Advance(0)/sub-step calls after the first initial birth boundary.

## Known Follow-ups / Risks / Blockers

Original B4/B5 and M5 gates retained. Debug-only build policy prevents Release/Development performance acceptance.
No artistic/performance/platform claim or physical-input certification. Existing M4 visual diagnosis stays retracted.

## Outcomes / Next Step / Resume Protocol

B3 accepted within the evidence below. Next B4: bounded child events, dependency/cycle checks and explicit parent-owned lifecycle; inspect source and freeze a fresh baseline first.
Keep the complete M5 gate. No commit/push/merge. B4 and final B5 acceptance remain unstarted.

### Build/review history (retained failures)

- build-01: CMake test dependency was placed before `ailu_test_targets` declaration; moved after its existing declaration.
- build-02: new reflected header's source-tree generated file was not present at CMake generation. Existing worktree AiluHeadTool ran normal
  codegen bootstrap (codegen-01 exit0), followed by the standard build-debug path. No generated file was hand-edited.
- build-03: exit -1 after Engine/Editor and several smoke links, with no compiler/link diagnostic. This is not accepted as a complete build;
  cause is not established. Incremental standard command retried.
- build-04: all selected existing targets linked, new VfxScriptSmoke failed on private Lua C symbols used by direct `sol` userdata extraction.
  The test now asserts actual userdata in Lua and mirrors the same Lua-created Scene entity through the native weak-handle factory;
  no production Lua export or SDK dependency was added. Final rebuild/native tests are pending.
- Pre-build review fixed a callback helper signature, invalid-test-fixture encoding, actual asset save/reload method names, complete numeric
  text consumption and raw f64 parsing in Authoring. Preview settings retain relative camera input separately from actual world capture metadata;
  pending values cannot change paused autofit before commit. GUI override rejects revision conflict and reports failed frontend application.

### Coordination

The external GeometrySnapshotCache measurement window was granted after build-04 fully exited; all subagents had completed and no VFX
Editor/native/compiler/helper remained. `F:/AiluEngine/TestArtifacts/GeometrySnapshotCache_20261207_01/coord-vfx.json` records ready/UTC and observed PIDs.
No new heavy work until explicit release. This is machine scheduling, not a VFX performance result.

- Source review during the coordinated pause also separated internal post-commit camera fitting from explicit camera controls: a fit belongs to the current seek/capture generation and must not cancel that capture. The real Preview driver includes a pending-parameter capture seek to validate this boundary.

### Executed validation (2026-12-07; final)

- build-05 exit0; CPU01 codec102 / parameter simulation / Authoring and directly affected Mesh/Trail simulation/Trail packet regressions PASS.
- CPU01 Scene breakpoint was the fixture's dirty Transform world cache before BindPreview, proven by the isolated focused log/stack in
  scene-diagnosis-01/RESULT.md. Fixture now executes Transform before binding, matching Preview::Create; runtime was not weakened.
- CPU01 Lua failure was a fixture API mismatch: document reader takes logical URI and returns declarations; full Collect resolves the graph.
  Corrected test now checks the closed declarations and actual saved Scene→Script→VFX three-node closure with diagnostics.
- build-06 failed only a newly extended Registry fixture's invented component flag; removed it and used existing manual Control policy.
- build-07 exit0 (Engine/Editor/Player and all selected VFX targets). CPU02 Scene, expanded public vfx.control Authoring and generated Lua PASS.
  CPU01 unchanged successful suites are retained; no unaffected M1–M4 suite was repeated.
- Dark runtime-01/gui-01 production native controls PASS6 (synthetic callbacks, physical input NOT_RUN). The normal hidden Editor PID49480 exited0
  after its scoped integration. preview-01/result.json PASS: GUI/Agent typed slots/counts, actual HDR PNG, Pause pending pixel delta0,
  pending-parameter Capture seek, nonzero emitter camera target stability, birth/update/gate semantics, default clear/rejections,
  Restart pixel delta0 and unchanged asset revisions. This is functional pixel/time evidence, not artistic acceptance.
- Next machine window request GeometryRegressionAttribution was granted only after PID49480 normal shutdown and all VFX helpers/subagents stopped.
  Its coord-vfx.json records ready. Light Editor/test remains unstarted until explicit release. No VFX performance claim.

Light integration subsequently passed the same complete Preview driver. B3 is PASS_FUNCTIONAL; the complete M5 remains IN_PROGRESS_NOT_ACCEPTED.
### Final evidence / Outcomes

- `build-07-result.json`: exit0; normal generator output reviewed, source/generated boundary unchanged.
- `cpu-01/results.json`: parameter codec PASS102, parameter simulator PASS, directly affected Mesh/Trail simulation and Trail packet regressions PASS.
- `cpu-02/results.json`: corrected Scene, expanded real Registry authoring/runtime controls, and generated Lua PASS. Lua report PASS43;
  source declaration and actual strict Scene→Script→VFX graph closure included. Synthetic semantic Skill event, not physical key authentication.
- `runtime-01/gui-01/report.json` and `runtime-light-01/gui-01/report.json`: production controls PASS6 each, canonical same-ID GUI/Agent,
  one-command Undo/Redo/save, complete default text/range rejection and queued instance controls. Native physical input/whole-Editor design NOT_RUN.
- `preview-01/result.json` and `preview-light-01/result.json`: complete real Renderer/ImageCaptureService functional integration PASS each.
  Baseline, paused-pending, post-commit, Restart A/B PNGs each compare RGBA maxdelta0 across themes in `two-theme-preview-pixels.json`.
  Each theme also has Pause pending delta0 and Restart delta0. Actual committed green HDR output was read as a local PNG.
- Owned hidden Editors49480(Dark)/13580(Light) both closed by exact PID/executable/main-HWND WM_CLOSE and exited0. All helpers/subagents stopped.
- Full artifact root `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-parameters-01/` retains every failure/retry/diagnosis and final trace.

No artistic/performance/platform/physical-input conclusion. Player built with its ordinary config/import check, but VFX gameplay/cook/package is still the final M5 gate, not passed
by CPU Lua tests. Release/Development performance remains UNVERIFIED_DEBUG_ONLY. Arbitrary custom shader constant paths, child events and full
T1–T7/controlled A/B/stress/future-GPU-note gates are not supplied by this batch. Renderer intensity is output RGB multiplication, not a shared Material edit.

### Usage

Asset parameter declarations are edited in the native parameters section and published with Apply/Save, or added/replaced/removed atomically
through `vfx.patch` parameter operations. `vfx.describe`/`asset.inspect` expose the exact IDs/types/defaults/ranges/bindings.
GUI Preview instance controls are explicitly not saved. `vfx.control` and `vfx.preview` accept action=set_parameter with parameter_id/value,
or clear_parameter with parameter_id; active/pending values and ephemeral scope are returned. Paused values wait for a step/seek/restart boundary.
Lua uses typed VfxAsset references, `entity:get_vfx()`, `play/pause/resume/stop/stop_clear/restart`,
`set_float/set_vector/set_color/set_bool/clear_parameter` with stable IDs, and `get_state`;
scene:spawn_vfx creates an ordinary auto-destroy entity only in runtime Play. The actual executable example and complete fixture are in
`Test/VfxScriptSmoke.cpp`; rerun VfxScriptSmoke.exe with a fresh artifact directory, not a prior result path.
Final review: both review patches pass read-only reverse apply --check; git diff --check passes. Current branch/HEAD unchanged; CMakePresets/FileAppender excluded, no Ext edits and no commit/push/merge. All coordination windows released and acknowledged.
