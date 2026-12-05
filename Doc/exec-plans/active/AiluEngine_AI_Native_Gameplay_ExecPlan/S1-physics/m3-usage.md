# S1 M3 Character Controller and layers — usage / source checkpoint

## Purpose / Scope / Non-goals

Reusable native 3D Y-up capsule control, Scene-authored collision names/matrix, Lua and public Automation observation. This describes native/System APIs through domainfix2eb10285, compiled0d8d0010 with approved shared332177d7. Owner Debug/CPU/public/cold passed; final Integration M3 gate remains pending. Do not treat API examples as acceptance evidence. Ordinary bodies and 2D keep their existing contracts.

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

Owner compiledfca855c7: four affected Debug targets PASS162.693s, fresh Native2669/Adapter134/CharacterScript25 PASSexit0, including actual complete airborne proof and empty-support identity0. Exact source/shared/7binary receipts are in m3-air-proof-20261205-01. Earlier six-target build/NoLua/old-body Lua passed at7c600fcc. First public matrix-fault trial failed because the old support defaultMAX disagreed with engine emptyEntity0; original FAIL/normal cleanup are retained in m3-live-20261205T1016315897. Domainfix3a7d9b86 changes only that support default and adds World/System/Automation/Lua regressions; it does not relax evidence guards. Public movement difference35/60 remains unresolved until actual Lua callback/axis event evidence. No final M3 PASS yet.

Only necessary planned batch: Editor, Physics3DCharacterSmoke, PhysicsCharacterAutomationSmoke, Physics3DCharacterScriptSmoke, Physics3DNoLuaCompile and the directly affected old Physics3DScriptSmoke. Use own wrapper/build-debug and assigned resources; no blanket M1/M2 replay.

Public driver uses actual asset/component/layer transactions, InputAction and typed gameplay assertions, with a genuine matrix fault and unchanged oracle rejection before repair. Save own Main, exit normally, start a new own Editor and replay the saved character/floor/wall/sensor. Then delete only recorded fixture GUIDs, restore original layers and save normally. Preserve original bytes and five-actor semantics; the new writer may add the approved optional default collision field, so do not assert old binary/file identity. No new Scene/SaveAs RPC, raw asset restoration or manual GUID rewriting.

### Lua fixture bootstrap clarification

The Engine-only character Script fixture creates ScriptSystem/Physics3DRuntime and a CPU Scene, without Application/GPU. It explicitly invokes FixedUpdateComponent before each Scene fixed step while its component exists, matching the existing small Script smoke. Production Scene scheduling is unchanged. Hot reload uses on_reload or fallback on_create, without on_destroy; the latter is checked only at explicit component destruction. Initial setup/lifecycle assertion FAILs remain historical evidence, with test-only fixescce07b99/6d560377. Source changes do not themselves establish runtime PASS.

### Approved shared source

Integration approval34795cd4 publishes shared-only332177d7, applied-x79d25195. Exact26paths/normal AHT provenance verified in own m3-validation-20261205-01/provenance.json; no opposite-domain M3 dependency. Final private Script23 PASS remains private context, owner build/newCPU/public/cold and finalM3gate still pending.

### Final owner validation

Current2eb support-refresh integration preserves full actual sensor contacts, including stationary gravity0/zeroXZ initial overlap. Native3049 and Adapter134/CharacterScript25 with current DLL passed; fresh public fault/repaired240 plus newprocess cold240/normal cleanup passed. Exact source/exe/DLL/receipt and historical FAIL distinctions are in m3-review-freeze.md. M3 remains REVIEW_PENDING until Integration approval.
