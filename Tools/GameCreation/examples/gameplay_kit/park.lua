local camera_module = require("gameplay.camera")
local economy = require("gameplay.economy")
local interaction = require("gameplay.interaction")
local placement = require("gameplay.placement")
local kCameraSource = Script("project://Scripts/gameplay/camera.alasset")
local kEconomySource = Script("project://Scripts/gameplay/economy.alasset")
local kInteractionSource = Script("project://Scripts/gameplay/interaction.alasset")
local kPlacementSource = Script("project://Scripts/gameplay/placement.alasset")
local kInput = InputAction("project://Input/KitInput.alasset")
local kFacility = Prefab("project://Prefabs/Facility.alasset")
local script = {}

local function Report(self, phase, result, exact_guid)
    result = result or {ok = true, reason = phase}
    local balance = self._wallet:summary().balance
    local guid = exact_guid or (result.entity and result.entity:is_valid() and result.entity:get_guid()) or ""
    local payload = string.format('{"kind":"park","phase":"%s","ok":%s,"reason":"%s","balance":%d,"count":%d,"x":%d,"z":%d,"entity_guid":"%s"}',
        phase, tostring(result.ok), result.reason, balance, self._count, self._x, self._z, guid)
    self._hud:find_text("BalanceText"):set_text("Balance: " .. balance .. " | Facilities: " .. self._count)
    self._hud:find_text("ResultText"):set_text(phase .. " / " .. result.reason .. " | cell " .. self._x .. "," .. self._z)
    gameplay.emit_event("M4Kit", payload)
end

function script:on_create()
    if not input:has_action("KitInputReady") then
        assert(input:load_action_asset(kInput), "Kit input unavailable")
    end
    assert(input:push_context("KitPark"), "Kit context unavailable")
    self._input_context = true
    self._wallet = economy.new({balance = 100})
    self._grid = placement.new({wallet = self._wallet, width = 4, height = 3})
    self._interaction = interaction.new({distance = 6})
    self._camera = camera_module.new({mode = "orbit", distance = 17, pitch = 0.65}, self.scene:get_main_camera())
    self._actor = self.scene:find_entity_by_name("Player")
    self._ghost = self.scene:find_entity_by_name("PlacementGhost")
    self._hud = ui.get_scene_hud()
    assert(self._hud:is_valid(), "Kit HUD unavailable")
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280, 720)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._x, self._z, self._count, self._placed = 0, 0, 0, {}
    self._grid:preview(0, 0)
    Report(self, "ready")
end

function script:on_update(dt)
    local controls = {yaw_delta = input:is_down("OrbitLeft") and dt or 0,
        zoom_delta = input:is_down("Zoom") and -dt*4 or 0,
        pan_x = input:get_float("MoveX")*dt*3, pan_z = input:get_float("MoveY")*dt*3}
    assert(self._camera:update(Vec3(3, 0, 2), controls), "Kit camera unavailable")
    if input:is_pressed("OrbitLeft") or input:is_pressed("Zoom") then
        Report(self, "camera")
    end
    if input:is_pressed("NextCell") then
        self._x = (self._x + 1)%4
        self._grid:preview(self._x, self._z)
        self._ghost:get_transform():set_position(Vec3(self._x*2, 0.08, self._z*2))
        Report(self, "select")
    end
    if input:is_pressed("Cancel") then
        self._grid:cancel()
        self._ghost:get_transform():set_position(Vec3(0, -10, 0))
        Report(self, "cancel")
    end
    if input:is_pressed("Place") or input:is_pressed("Invalid") or input:is_pressed("Fail") or input:is_pressed("Expensive") then
        self._grid:preview(self._x, self._z)
        self._ghost:get_transform():set_position(Vec3(self._x*2, 0.08, self._z*2))
        local x = input:is_pressed("Invalid") and -1 or self._x
        local price = input:is_pressed("Expensive") and 1000 or 25
        local result = self._grid:confirm(x, self._z, price, function(cell_x, cell_z)
            if input:is_pressed("Fail") then
                return nil
            end
            local entity = self.scene:spawn(kFacility)
            if entity:is_valid() then
                entity:get_transform():set_position(Vec3(cell_x*2, 0.65, cell_z*2))
                self._placed[cell_z*4 + cell_x + 1] = entity
                return entity
            end
            return nil
        end)
        if result.ok then
            self._count = self._count + 1
        end
        Report(self, "place", result)
    end
    if input:is_pressed("Remove") then
        local old = self._placed[self._z*4 + self._x + 1]
        local guid = old and old:is_valid() and old:get_guid() or ""
        local result = self._grid:remove(self._x, self._z, function(entity)
            return self.scene:destroy_entity(entity)
        end)
        if result.ok then
            self._placed[self._z*4 + self._x + 1] = nil
            self._count = self._count - 1
        end
        Report(self, "remove", result, guid)
    end
    if input:is_pressed("Interact") then
        local candidates = {}
        for _, entity in pairs(self._placed) do
            candidates[#candidates + 1] = entity
        end
        local result = self._interaction:perform(self._actor, candidates, function() return true end)
        Report(self, "interact", result, result.target and result.target:get_guid())
    end
end

function script:on_reload()
    input:pop_context("KitPark")
    self._input_context = nil
    error("restart_required: park occupancy is runtime scene state; stop and restart the run")
end

function script:on_destroy()
    if self._input_context then
        input:pop_context("KitPark")
        self._input_context = nil
    end
    if self._grid then
        self._grid:clear()
    end
    self._placed = nil
end
return script
