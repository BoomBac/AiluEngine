-- Run from a real ScriptComponent with a disposable non-physics actor and a typed Prefab.
local movement = require("gameplay.movement")
local camera_module = require("gameplay.camera")
local interaction = require("gameplay.interaction")
local economy = require("gameplay.economy")
local placement = require("gameplay.placement")

local checks = {}

function checks.run(scene, actor, camera_handle, prefab)
    local count = 0
    local function Check(condition, message)
        assert(condition, message)
        count = count + 1
    end
    Check(scene:is_valid() and actor:is_valid() and camera_handle:is_valid(), "fixture handles")
    local transform = actor:get_transform()
    local original = transform:get_position()
    local mover = movement.new({speed=2, plane="xz"})
    local moved = mover:step(actor, 1, 0, 0.5)
    local position = transform:get_position()
    transform:set_position(original)
    Check(moved and math.abs(position.x - original.x - 1) < 0.001, "movement uses world position")
    Check(not mover:step(actor, 0/0, 0, 1), "invalid movement rejected")

    local old_position, old_rotation = camera_handle:get_position(), camera_handle:get_rotation()
    local orbit = camera_module.new({mode="orbit", distance=5}, camera_handle)
    local camera_ok = orbit:update(original, {yaw_delta=0.25, pan_x=2, zoom_delta=1})
    local camera_position = camera_handle:get_position()
    camera_handle:set_position(old_position)
    camera_handle:set_rotation(old_rotation)
    Check(camera_ok and math.abs(camera_position.x-old_position.x)+math.abs(camera_position.z-old_position.z) > 0.01, "orbit moves camera")
    Check(not orbit:update(original, {zoom_delta=0/0}), "invalid camera control rejected")

    local target = scene:spawn(prefab)
    Check(target:is_valid(), "prefab spawn")
    target:get_transform():set_position(original)
    local query_count, callback_count, event_count = 0, 0, 0
    local picker = interaction.new({distance=2, emit=function() event_count = event_count + 1 end})
    local query = function()
        query_count = query_count + 1
        return {actor, target}
    end
    Check(query_count == 0, "query not run until action")
    local hit = picker:perform(actor, query, function(entity)
        callback_count = callback_count + 1
        return entity:get_guid() == target:get_guid()
    end)
    Check(hit.ok and query_count == 1 and callback_count == 1 and event_count == 1, "action selects valid target once")
    local miss = picker:perform(actor, {}, function() error("unexpected callback") end)
    Check(not miss.ok and miss.reason == "no_target", "empty interaction fails")
    local other = scene:spawn(prefab)
    Check(other:is_valid(), "second prefab spawn")
    other:get_transform():set_position(original)
    local expected_guid = target:get_guid() < other:get_guid() and target:get_guid() or other:get_guid()
    local tie = picker:perform(actor, {other, target}, function(entity)
        return entity:get_guid() == expected_guid
    end)
    Check(tie.ok and tie.target:get_guid() == expected_guid, "equal distance selects lowest GUID")
    Check(scene:destroy_entity(other), "destroy second interaction target")
    Check(scene:destroy_entity(target), "destroy interaction target")

    local first = economy.new({balance=20})
    local second = economy.new({balance=20})
    Check(not first:purchase(-1, function() return true end).ok, "negative price rejected")
    Check(not first:purchase(30, function() error("unexpected create") end).ok, "insufficient funds rejected")
    Check(not first:purchase(5, function() error("expected failure") end).ok and first:summary().balance == 20, "failed purchase keeps balance")
    local grid = placement.new({wallet=first, width=2, height=2})
    Check(grid:preview(0, 0).valid, "preview available")
    grid:cancel()
    Check(first:summary().balance == 20, "cancel is free")
    Check(not grid:confirm(-1, 0, 5, function() error("unexpected spawn") end).ok, "invalid placement rejected")
    Check(not grid:confirm(0, 0, 5, function() return nil end).ok and first:summary().balance == 20, "failed spawn is free")
    local placed = grid:confirm(0, 0, 5, function() return scene:spawn(prefab) end)
    Check(placed.ok and placed.entity:is_valid() and first:summary().balance == 15, "placement charges once")
    Check(not grid:confirm(0, 0, 5, function() error("unexpected spawn") end).ok, "occupied cell rejected")
    Check(second:summary().balance == 20, "wallet instances isolated")
    Check(not grid:remove(0, 0, function() return false end).ok, "failed removal retains occupancy")
    local removed = grid:remove(0, 0, function(entity)
        return scene:destroy_entity(entity)
    end)
    Check(removed.ok and grid:preview(0, 0).valid and first:summary().balance == 15, "removal frees cell without refund")
    Check(grid:clear(), "scene stop clears map")
    return count
end

return checks
