# M5 B2 — Finite world trajectory Trail

## Purpose / Scope / Non-goals

Accept one finite Trail mode: world-space emitter trajectory. Full M5 remains open. No per-particle/local Trail, GPU simulation, graph/modeler,
typed public parameters/Lua, child events or final T1–T7/A–B/performance/package acceptance is implied.

## Architecture Constraints / Baseline / Relevant Files

Continues accepted B1 and uncommitted M4 in the same `codex/vfx-m4` checkout, HEAD `c8fcde32b8116a4b1dc1b70ee9de954b07d67875`.
B1→B2 backups: `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-trail-01/baseline/`.
VfxTypes/Codec/Simulator/System, VfxRenderData/Pass, existing vfx_particle.hlsl, VfxPreview, VfxAssetEditor, AutomationVfx* services and focused Test fixtures.
No generated source, third-party dependency or shared Material asset was edited. Local presets retain existing isolated source/build/output ownership.

## Target Outcome / Implementation

- Each enabled Trail output owns a pre-sized ring in VfxInstance. Simulation ticks sample changed world position only after both time/distance thresholds.
  Tick0 seeds once; Pause freezes; StopEmitting/natural duration stop sampling and drain; StopClear clears points and retains reusable allocation.
- Teleport/inactive emission gaps mark breaks. No connecting indices span a break. UV uses absolute cumulative world distance (excluding Teleport jumps);
  ring eviction does not reset texture phase. Width curve uses retained normalized arc length; gradient uses normalized point age.
- Per-output2..1024 points, per-effect/Scene65536 reserved points and per-View65536 admitted points. Point count/capacity/bytes/overwrites are separate
  from particle payload. Removal/reset/shutdown release reservations; retained StopClear capacity is not treated as a leak.
- Value-only centerline packets own data. Each View creates facing geometry with stable duplicate/tangent/parallel-view handling using FrameAllocator;
  dynamic VB/IB own copied uploads and native command versions/fences. Trail-only uses no dummy particle/instance buffer. Three blend/HDR/soft passes.
- Shared schema/Authoring/GUI/Agent author Trail fields and curves. Production numeric motion controls only queue frontend rebind; they never author assets.
  Agent Preview create accepts bounded world emitter_velocity; each simulation tick derives its input transform from simulation time.
- Preview caches its last motion matrix across zero-clock PrepareForRender so Local particle/Mesh output cannot jump back to the base ECS transform.
  Create/seek/playback/Step use one Euler policy; stored radians are converted for the engine's degree-based vector Quaternion constructor.
  Restart/explicit Seek clear fractional playback remainder. AutoFit includes motion/width and Local particle drain. Raw f64 velocity is validated before f32 conversion.
  Capture/status metadata includes velocity and simulation-time clock for reproduction.

## Milestones / Current Milestone / Progress

B2 **PASS_FUNCTIONAL** (2026-12-07). B1 remains accepted. M5 **IN_PROGRESS_NOT_ACCEPTED**; B3 typed parameters/Lua is next, B4/B5 pending.

## Validation

Paths below are relative to `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-trail-01/`.

| Layer | Result / evidence |
|---|---|
| Source/schema | diff --check and新增160列 checks PASS; `schema-source.json`; CPU/shared curve evaluators and owned-resource path reviewed |
| Debug | `build-04-result.json`, exit0, only `cmake --build --preset build-debug`; Editor/Player/selected smoke compilation and linking |
| Codec | `cpu-01/VfxCodecSmoke.log`, Trail119 PASS; old defaults, strict modes/space/UV/unknown fields/ranges/NaN and point budgets |
| CPU geometry/packet | `cpu-01/VfxRenderDataSmoke.log`, PASS; width/color/UV/winding/duplicate/invalid-break/parallel/zero basis/overflow, immutable packets and no View stepping |
| Registry | `cpu-01/authoring/`, PASS; atomic typed/schema rejection, revisions/history, one-command Undo/Redo, save/reload |
| CPU runtime | `cpu-02/trail-simulation.log`, PASS; thresholds, pause/drain/Teleport,507-step ring wrapping, stable allocations, output isolation/emitter timing |
| Scene/Preview owner | `cpu-02/scene/`, PASS; public SceneMgr owner path, real Transform, budget rejection/release/clone/reset/shutdown, per-tick motion; Local Z90 sample+packet retained across zero-clock prepare and Restart |
| Necessary Mesh regression | `cpu-02/mesh-simulation-regression.log`, PASS; only impacted shared simulator parity group, no repeated M4 suite |
| DX12 raw pixels | `gpu-01/VfxRenderSmoke-report.json`, PASS16 captures, native errors0; three blends/HDR/soft depth/axes/Teleport/mixed3 outputs/producer release+2 Views/view budget/tiny UV rejection |
| Dark/Light real controls | `runtime-01/gui-01/report.json`, `runtime-light-01/gui-light-01/report.json`, PASS; real production widget callbacks/typed curves/one Apply/UndoRedo/saveReload/Agent canonical parity and frontend-only motion queue |
| Real Preview/capture | `preview-02/result.json`, `preview-light-01/result.json`, PASS; .2/.5/1s sequence, GUI Capture,10 points on both GUI/Agent at tick29, full replay RGBA delta0 |
| Drain/Local/API boundary | Same Preview receipts: Finished at2.7000001408s with0 Trail points; captured uniform clear background;1000.00001 velocity rejected; actual Agent90° Local sample position approx(-1.49e-7,0,0), velocity approx(-1,0,0), Restart repeats |
| Theme pixels | `two-theme-preview-pixels.json`, whole GUI511×380 and Agent256² max RGBA delta0, no crop/mask/rescale |
| Cleanup | Both self-owned hidden Editors exited0; launch/close receipts retain exact executable/PID/HWND. Native GPU process exit0 |

The implementing agent viewed the original active Trail PNG. It is a functional tapered gradient ribbon; no artistic score or performance result is inferred.
Images/statistics belong to actual Registry/Preview/runtime/render paths. GUI callbacks are synthetic; physical input and every theme-state pixel are NOT_RUN.
Dedicated DX12 zero-error scope excludes general Editor startup/cache/sampler warnings. Debug Player compilation is not Player packaging/gameplay acceptance.

## Decision Log / Surprises & Discoveries

- World emitter trajectory is the explicitly supported finite mode; local/per-particle requests fail visibly rather than becoming fake support.
- Empty-particle Scene and resource-binding gates had to include Trail points. Trail memory remains distinct from particle reserve.
- Preview zero-clock preparation must retain last motion transform; a raw ECS origin would overwrite Local output motion. New CPU and actual Agent regressions cover this.
- Existing Preview vector-Euler calls double-converted angular units. Fixed while integrating motion; passed a90° actual API regression. Prior M1–M4 acceptance scope is unchanged.
- Extremely small legal UV scale can overflow vertex UV; geometry rejects this explicitly and reports invalid points rather than emitting Inf.

## Failures / Resolution

- build01 renderer iterator subtraction selected an unsuitable overload; std::distance fixes it.
- build02 new Scene fixture used private LateUpdate; use public temporary SceneMgr owner clock, restore original active Scene, then shutdown. No access widening.
- build03 Editor linked an unexported Transform::ToMatrix; use existing shared AiluMath Quaternion conversion. build04 passes.
- cpu01 ring fixture used an illegal100s point lifetime;30s is legal and still exceeds retained4-point span, preserving the same507-step wrap assertions. cpu02 passes.
- preview01 correctly reached Finished but its driver incorrectly waited for render_pending=false before requesting Capture. Agent preview is intentionally
  demand-rendered; preview02 waits for Finished, then requests/reads real capture. No speculative rendering fix was made; failed trace remains preserved.
- Restart/Seek fractional remainder reset has source review and deterministic actual Restart/rewind evidence, not a separately timed half-tick performance claim.

## Known Follow-ups / Outcomes / Resume Protocol

Full M5 remaining: typed instance parameters/Lua, child events/lifecycle/budgets/cycle detection, material/motion modules as required by real tasks,
T1–T7,3 independent controlled A/B, broader CPU/multi-View/release/reload/Player package gates, future GPU note. Non-Debug performance UNVERIFIED
under the current Debug-only build rule. No build-develop or shared Player preset used.
Read README/progress/original M5/m5-batches; inspect actual branch/diff. Preserve accepted dirty M4/B1/B2. Next independent batch is B3, not M5 completion.
