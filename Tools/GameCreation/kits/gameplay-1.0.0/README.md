# Gameplay kit 1.0.0

Five independent Lua modules for ordinary ScriptComponents. Install with the Game Creation SDK and require the modules from the controller in Assets/Scripts.
The controller owns each instance and its scene lifetime. No module subscribes to input, stores a global game state, or writes assets.
Create instances in on_create, update them in on_update, and discard them in on_destroy. Release any input capture or subscriptions acquired by the controller there.
Editing a loaded module requires restarting the affected play run under the engine's Lua reload contract.

## movement

`require("gameplay.movement").new({speed=3, plane="xz", x_action="MoveX", y_action="MoveY", move=optional_callback})`
creates a mover. `:update(entity, dt)` reads the two actions. `:step(entity, x, y, dt)` accepts explicit axes and normalizes diagonal movement.
Speed is meters per second. The xy plane supports 2D templates. Without a callback, only non-physics entities are moved via world transforms.
For physics bodies supply `move(entity, displacement, dt)` using the appropriate physics API and return true on success.
The caller owns collision handling and physics synchronization.

## camera

`require("gameplay.camera").new({mode="orbit", distance=8, yaw=0, pitch=0.5, min_distance=1, max_distance=30}, scene.main_camera)`
creates a camera controller. Pass the actual valid camera handle, for example `scene:get_main_camera()`.
`:update(target_position, controls)` positions and rotates the camera. Controls can contain yaw_delta and pitch_delta in radians,
zoom_delta in meters, and pan_x and pan_z in world meters. Pan persists in orbit mode. `:reset_pan()` clears it.
Follow mode tracks the supplied target. Both modes keep independent state. The controller supplies input and handles focus/capture.

## interaction

`require("gameplay.interaction").new({distance=2, emit=optional_callback})`
creates an interaction selector. On an action edge call `:perform(actor, candidates, callback)`.
Candidates is an array of entities or a function `(actor, distance) -> array` for a raycast or other bounded query.
Only valid candidates in range are considered. Distance then GUID determines the target. The callback must return true to report success.
The result contains ok, reason and target. An optional emit(name, result) receives interaction_success or interaction_failed.

## economy

`require("gameplay.economy").new({balance=100, emit=optional_callback})`
creates an independent integer wallet. `:credit(amount)` adds funds. `:purchase(amount, create)` checks funds, calls create once,
and charges only when create returns a truthy result. The callback must report success only after its operation completes.
Callbacks that throw or return false/nil leave the wallet unchanged. Nested wallet operations during purchase are rejected.
`:summary()` returns balance, earned and spent. Optional emit(name, summary) receives balance_changed.
Amounts and cumulative totals must be integers from 0 through 1,000,000,000. A callback's own side effects cannot be rolled back by the wallet.

## placement

`require("gameplay.placement").new({wallet=wallet, width=10, height=10, emit=optional_callback})`
creates an independent occupancy map with integer cells [0,width) by [0,height). `:preview(x,z)` returns a cell and validity or nil.
The controller can show a ghost using an ordinary scene entity. `:cancel()` clears preview without charging.
`:confirm(x,z,price,spawn)` validates the cell and purchases once. `spawn(x,z)` must return the valid entity created using
`scene:spawn(facility_prefab)`. The controller positions that entity using the grid's world mapping.
`:remove(x,z,destroy)` passes the exact stored entity to the callback. Return true only when destruction was accepted.
Removal frees occupancy without a refund. `:clear()` forgets occupancy when the scene owner stops the scene.
Results contain ok, reason and entity. Optional emit(name, result) receives placement_success or placement_failed.
This map covers only entities placed through this instance. It does not query world physics or reserve other scene objects.

## Integration

Declare the typed prefab at module scope so normal Cook dependency collection can discover it.
The Lua modules themselves are not inferred from require calls by the current cooker. Keep direct typed declarations such as `local kCameraSource = Script("project://Scripts/gameplay/camera.alasset")` in the controller, or add only the actual modules as explicit build profile roots.
A dynamically constructed asset path needs an explicit build profile root. The kit has no Engine, Editor or SDK dependency at runtime.
The game may forward events with `gameplay.emit_event(name, tostring(payload.balance))` for wallet summaries.
Events are observations and do not control the operation. An event callback error is contained.

```lua
local facility_prefab = ScriptAssetValue.prefab("project://Prefabs/Facility.alasset")
local economy = require("gameplay.economy")
local placement = require("gameplay.placement")

function script:on_create()
    self._wallet = economy.new({balance=100})
    self._grid = placement.new({wallet=self._wallet, width=8, height=8})
end

function script:on_destroy()
    self._grid:clear()
end
```

The example intentionally leaves action bindings, world coordinates and actual prefab choice to the game.
See LICENSE for the kit license.
