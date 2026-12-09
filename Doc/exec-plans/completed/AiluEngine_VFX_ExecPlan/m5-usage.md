# M5 VFX public usage


## Final user release — 2026-12-09

**USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED.** The user explicitly said “性能检测可以跳过”.
M1–M4 and M5 B1–B5 retain their recorded functional acceptance; the remaining optimized performance check is **USER_SKIPPED_NOT_VALIDATED**, not PASS.
No Release configure/build, new performance native run, GPU simulation or new milestone was started. The actual local CMakePresets.json is unchanged.
This final decision supersedes older NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, NOT_STARTED and active-coordination wording retained below as history.
Original thresholds, failed attempts and experiment/physical-input/art/platform/allocator limitations remain in the existing evidence.
See [final outcome](m5-outcome.md) and [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json). The plan is archived under `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan`.
Do not automatically resume skipped tests or infer authorization for optimized builds. No commit/push/merge.


Final source receipt: [25-file export / reverse-check / unchanged index and572-row preservation](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/review/final-debug-functional-05/manifest.json).
The first review exporter omitted no-final-newline markers; its failed check is preserved. Exporter-only correction changed no source bytes.
M5 remains NOT_ACCEPTED / UNVERIFIED_DEBUG_ONLY. No commit/push/merge or next milestone.

Current acceptance and failures: [progress](progress.md), [runtime evidence](m5-b5-runtime-validation.md).
This is a usage guide, not an M5 acceptance receipt. Replace every example GUID/token with values from your own assets/sessions.

## Discover, create and save

Call `vfx.describe {}`; use `schema`, `templates[].vfx`, `patch_operations` and `patch_usage` from that running Editor.
Templates have fresh emitter/renderer IDs on each describe call. Pass the chosen complete body as `vfx` to `asset.create`;
`vfx.validate {"vfx":body}` validates it first. The smallest creation request omits `vfx` and uses the installed default template:

```json
{"kind":"vfx","asset_path":"project://Vfx/Demo.alasset"}
```

Send that object to `asset.create`. Read `asset.inspect {"asset_guid":"11111111-1111-4111-8111-111111111111"}`.
Use its actual `revision`, `snapshot_revision` and stable emitter/renderer IDs. An atomic `vfx.patch` example:

```json
{"asset_guid":"11111111-1111-4111-8111-111111111111","expected_revision":0,"expected_snapshot_revision":0,
 "operations":[{"op":"set","emitter_id":"22222222-2222-4222-8222-222222222222","path":"initialize.size","value":[0.2,0.2]}]}
```

Both example zero tokens must be replaced; a stale token fails with `asset_revision_conflict`. `set` paths are emitter-relative,
or renderer-relative when `renderer_id` is supplied. Use `add_parameter`/`replace_parameter` and `add_event`/`replace_event`
with complete canonical objects from the current schema. No project asset file writes or GUI-only saving path are needed.
Re-inspect, then persist with `asset.save` using the returned current editor revision:

```json
{"asset_guid":"11111111-1111-4111-8111-111111111111","expected_revision":1}
```

## Output and composition boundaries

- Mesh requires a registered nonempty `mesh_guid`, valid `mesh_submesh`, scale/rotation and `world` or `velocity` alignment.
  Discover/inspect actual Mesh assets through `asset.query`/`asset.inspect`; default empty material selects the built-in VFX shader.
  Mesh uses indexed instancing; particle size maps to `(x,y,x)`. Multiple outputs share one emitter simulation.
- Trail is finite, world-space emitter trajectory, not per-particle/local-space Trail. Set `trail` lifetime, distance/time thresholds,
  max points, width/curve, age gradient, UV distance and teleport distance. A stationary emitter produces no moving ribbon;
  Preview `emitter_velocity` supplies controlled world motion without editing the asset. No GPU simulation or general modeling is provided.
- Child triggers are `particle_birth`, `particle_death`, `emitter_complete`, `effect_complete`, `gameplay`; each points to a VFX child GUID.
  The first three require a source emitter; effect_complete/gameplay are global. Closure validation rejects cycles and excessive depth.
  RuntimeEntry owns child instances without per-particle ECS entities: depth4,64 live children/root,256 event admissions/step,512 pending,
  plus Scene particle/Trail budgets. Dispatch is next-step; pause freezes the composition, stop drains without new descendants,
  stop_clear clears children. Auto-destroy waits for the whole composition; inspect explicit rejection/budget diagnostics.

## Preview, instance parameters and stale versions

Create an independent session with `vfx.preview`; store its returned `session_id` (the example1 below is a placeholder):

```json
{"action":"create","asset_guid":"11111111-1111-4111-8111-111111111111","seed":617,"resolution":[128,128],"fixed_step":0.016666666666666666}
```

`vfx.preview` actions include `step`, `seek`, `play`, `pause`, `trigger`, `stop`, `stop_clear` and `close`.
Set a declared float instance parameter with this request; use `clear_parameter` without `value` to restore its default:

```json
{"action":"set_parameter","session_id":1,"parameter_id":"33333333-3333-4333-8333-333333333333","value":0.6}
```

Float/vector3/linear-RGBA/bool values must match the declared type/range. Setters queue until a simulation boundary;
paused setters remain pending until a step/resume. Create-only `parameter_overrides:[{parameter_id,value}]` handles initial births.
`vfx.preview_status`, `vfx.sample` and `vfx.capture` expose actual state/samples/images; capture status/read return completed PNG metadata.
Scene instances use `vfx.control` with `scene_guid`, `entity_guid`, `action`, `parameter_id`/`value` or gameplay `event_id`.
Overrides are ephemeral and do not write the asset/shared Material. Inspect active/pending values rather than assuming a setter already committed.
A published root/child revision stales the pinned Preview: close/create for current versions; old completed capture metadata remains versioned.
Camera inputs are relative to initial emitter origin; captures report world camera coordinates. A fixed camera does not follow emitter velocity.

## Lua gameplay

Inside a script with a valid `self.scene`, use the registered asset and declared color/float/gameplay IDs (placeholders here):

```lua
local effect = self.scene:spawn_vfx(VfxAsset("project://Vfx/Demo.alasset"), Vec3(0, 0, 0))
if effect:is_valid() then
    local vfx = effect:get_vfx()
    if vfx ~= nil and vfx:is_valid() then
        local tint_ok = vfx:set_color("44444444-4444-4444-8444-444444444444", Color(0.25, 0.7, 1, 1))
        local intensity_ok = vfx:set_float("33333333-3333-4333-8333-333333333333", 0.6)
        local trigger_ok = vfx:trigger("55555555-5555-4555-8555-555555555555")
        -- Check these booleans; trigger queues for the next simulation step.
    end
end
```

Handles provide `get_state`, `play/pause/resume`, `stop`, `stop_clear`, `restart`, typed setters and `clear_parameter`.
They are Scene/entity/owner-thread checked; gameplay code receives no particle storage. Stop/clear or destroy an owned effect when appropriate.

## Where to inspect real evidence

[T6 project](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/runtime-t6/project) contains the authored Lua/gameplay assets.
[Package04](F:/AiluEngine/TestArtifacts/VFX/M5-20261207-final-01/runtime-t6/project/Build/player-package-04) and its isolated test copy exist;
static packaging passed. Player04 remains FAIL; Player05 passed supplied telemetry/two colored PNGs/normal exit with55source files restored.
B5 DEBUG_FUNCTIONAL_VALIDATED; M5 NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, with source preservation/review PASS.
[Runtime validation](m5-b5-runtime-validation.md) links CPU composition/package, multi-View/release, repeated Preview and external reload smokes.
Hidden/background runs, actual PNG metadata and normal exit are scoped evidence, not physical-input/artistic/physical GPU leak certification.
Only `cmake --build --preset build-debug` is allowed; optimized Release/Development performance is UNVERIFIED_DEBUG_ONLY. Latest status is in [progress](progress.md).
