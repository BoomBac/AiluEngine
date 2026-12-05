# S1 M3 Character Controller and layers — usage / source checkpoint

## Purpose / Scope / Non-goals

Reusable native 3D Y-up capsule control, Scene-authored collision names/matrix, Lua and public Automation observation. This describes native/System APIs through domainfix2eb10285, compiled0d8d0010 with approved shared332177d7. Owner Debug/CPU/public/cold and final Integration M3 gate passed at08300d55. Do not treat API examples as acceptance evidence. Ordinary bodies and 2D keep their existing contracts.

Static platforms only. Moving platforms, character-pair collision, complex dynamic pushing, advanced shapes and networking remain follow-ups. No proxy rigidbody, new global service, second fixed-step loop or historical character contact queue. Existing World ray/sweep/overlap queries enumerate SDK bodies; this virtual character has no inner/proxy body and is not a query hit target. Read/control it through the typed character API. Queryable character proxies require a separately designed pose/lifetime contract and remain a follow-up.

## Owner / Lifecycle / Threading / Data flow

Physics3DRuntime owns SDK lifetime. Physics3DWorld owns bounded CharacterVirtual slots (64 default, maximum128), releasing them before its PhysicsSystem. World/slot/generation handles reject stale ownership. Physics3DSystem binds full Entity identities and owns pending intents/configuration. Scene owns persistent authored configuration; clones carry no native handles, commands, support/contact caches or transient velocity.

On the existing Scene fixed step: synchronize authored candidates, invoke fixed scripts, consume native body step, update each character once, publish the native origin to Transform, then dispatch existing ordinary contact events. A failed/busy body step does not advance characters under an unchanged step index. No extra accumulator or Lua gravity integration.

Call facade/System from the existing Scene update owner thread. Native methods use the existing runtime lock; overlapping calls return explicit busy/errors. Readback never creates a body, synchronizes, advances time or changes configuration. Stop, disable, delete, rebuild and World retirement invalidate native/transient state.

## Authoring / Numeric contract

Add `Ailu.ECS.CCharacterController3D` using ordinary component transactions. Persist only these flat fields:

| Field | Default | Finite accepted range / meaning |
| --- | --- | --- |
| `_radius` |0.3|0.001..100 metres |
| `_cylinder_half_height` |0.6|0..100 metres; total capsule height=2*(radius+half_height) |
| `_center` |[0,0.9,0]|each axis -10000..10000 local metres |
| `_step_height` |0.3|0..2 metres |
| `_max_slope_degrees` |45|1..89 degrees |
| `_gravity` |9.81|0..1000 positive down, m/s² |
| `_max_speed` |6|0..50 m/s |
| `_jump_speed` |5|0..50 m/s |
| `_layer` |0|integer0..31 |
| `_mask` |4294967295|u32 |

Transform is the public origin, in world metres within±1e6. Authoring requires unit scale and normalized yaw-only rotation (norm² tolerance1e-5). An active character may be unparented or directly under an identity Scene root; unsupported effective parents reject. Disabled metadata may persist, but numeric/schema validation still applies. Active characters reject any enabled ordinary3D collider/body or2D collider/body on the same entity; re-enable validates the whole final candidate.

Character local schema1 rejects unknown versions. Scene/Prefab persistence retains enabled state and configuration, without runtime handles/velocity. Final Prefab Refresh/Revert must validate projected values after retained instance overrides, before mutation.

## C++ / Lua control

`Physics3D::SetCharacterIntent(scene,entity,intent)` accepts one desired world-XZ velocity in m/s and jump bool per fixed step. Y must be exactly0; length must not exceed configured max speed. Missing intent means zero XZ/no jump. Jump succeeds only when actual native support permits it. Gravity is integrated once by the controller. Teleport queues an explicit origin/rotation; clear_velocity also cancels earlier queued movement, unless a later explicit intent replaces it.

```lua
local controller = {}
function controller:on_create()
    self.character = physics3d.character(self.entity)
end
function controller:on_fixed_update(dt)
    local axis = input:axis("HarnessMove")
    physics3d.move_character(self.character, Vec3(axis > 0.5 and 2 or 0,0,0), axis < -0.5)
end
return controller
```

`physics3d.character_state(ref)` returns actual position/rotation/velocity and contact availability flags. Grounded, blocked, ground_normal, support and triggers are absent/nil when contacts are unavailable or truncated; callers must not interpret unknown as false/empty. Native numeric pose/velocity can remain available after teleport while support evidence awaits the next real update. Weak Scene lifetime and full Entity identity reject stale references. Generated Lua declarations come only from normal AHT generation.

## Layer persistence / Automation

Scene-authored `Physics3DCollisionConfig` contains exactly32 unique nonempty UTF-8 names (<=64bytes, no control chars) and32 symmetric u32 masks. Default names Layer0..31, allbits enabled. Missing optional `_physics3d_collision` in old Scene documents means defaults; unknown local schema and malformed arrays reject. A successful real authored edit marks revision once; unchanged config is a no-op. System stages and applies at its existing safe synchronization. Lua runtime overrides remain per-World; unchanged authored values do not overwrite them. Failed transaction A→B→rollbackA before synchronization cancels pendingB and preserves prior runtime overrides.

- `physics.inspect_layers({scene_guid,pair_entity_guids?})` reads authored configuration; optional pair has exactly two distinct GUIDs.
- `physics.preview_layers({scene_guid,expected_scene_revision,names,masks,pair_entity_guids?})` validates candidate pairs and reports actual authored rejection reasons.
- `physics.apply_layers` takes the same fields and uses ordinary Undo transaction operation `scene.set_physics3d_collision_config` with arguments `{scene_guid,names,masks}`. Revision stays at transaction top level.

Snapshot `domains.physics.characters` contains bounded value copies, actual applied origin/velocity/support/trigger GUIDs, availability, diagnostics, epoch/step and authored config. Bodies and characters share the existing total max_items budget. Native support/contact proof is invalidated by real geometry/filter changes until a real character update; no-op matrix writes preserve proof.

Each `physics_character_state` assertion carries run_id, run_instance, scene_guid, step_index and scene_revision. Select one field: grounded, blocked, position, velocity, support_entity_guid or trigger_overlap. Numeric predicates require finite vec3, tolerance0.000001..1 and units `m` / `m/s`; boolean/support/absence predicates require complete contact proof. Trigger predicates require an explicit available sensor GUID. Unknown identities, stale runs and incomplete contacts cannot prove absence.

## Validation / Outcomes / Resume Protocol

**M3 PASS, approved_shared_commit**, Integration08300d55741c6faaedaec964099030e39aceb0a0. Accepted deliveryeb21824d, compiled0d8d0010/production2eb10285 with shared332177d7→79d25195. Current Editor+Native build-debug PASS17.127s, full affected Native3049 PASS; existingfca Adapter134/CharacterScript25 exe bytes were reused with the current matching Engine DLL and passed. They were not newly compiled. Earlier NoLua/old-body Lua retain their original7c evidence context.

Fresh public fault/repaired240 and new-process cold240 passed all native position/velocity/ground/support/trigger/blocked assertions, actual60Lua callbacks/axis1 and no event truncation. Independent review verified47sources/26shared/7binaries/171evidence hashes,80+66rawMCP calls and18+16strong per-assert identities/units. Normal own-GUID cleanup/layer restore/save preserved all original five actors; relative to old M2 bytes, only the approved optional default collision document was added.

The fixed integration uses solid-only support refresh, followed by the full native update/contact filter. Independent sensor/no-sensor60step paths match exactly; zero-gravity/zeroXZ initial sensor overlap remains observable with no motion/ground/support. Native World→System→Automation/Lua empty support uses Entity0; unknown or incomplete evidence still cannot prove absence.

The Engine-only Lua fixture explicitly invokes FixedUpdateComponent before each Scene step while its component exists, without Application/GPU. Production Scene scheduling is unchanged. Hot reload uses on_reload or fallback on_create, while on_destroy is checked at explicit teardown. Earlier compile/bootstrap/lifecycle/source-URI/support-sentinel/sensor-air FAILs and exact red-green evidence remain in m3-review-freeze.md and the task artifact roots.

Historical test-only BuildIdentity relink was source-equivalent, not binary-identical; archived fca binaries and the later real2eb functional build/public/cold results are separate contexts. No native visual/input/capture/Cook/Player/S4 acceptance is implied. Stop domain expansion at M3, retain dirty/presets/evidence and wait coordinated formal integration; no merge/push.
