local camera_module = require("gameplay.camera")
local movement = require("gameplay.movement")
local economy = require("gameplay.economy")
local interaction = require("gameplay.interaction")
local kCameraSource = Script("project://Scripts/gameplay/camera.alasset")
local kMovementSource = Script("project://Scripts/gameplay/movement.alasset")
local kEconomySource = Script("project://Scripts/gameplay/economy.alasset")
local kInteractionSource = Script("project://Scripts/gameplay/interaction.alasset")
local kInput = InputAction("project://Input/KitInput.alasset")
local script = {}

local function Report(self, phase, result)
    result = result or {ok = true, reason = phase}
    local balance = self._wallet:summary().balance
    local position = self._player:get_transform():get_position()
    local guid = result.target and result.target:get_guid() or ""
    self._hud:find_text("BalanceText"):set_text("Balance: " .. balance .. " | Tokens: " .. self._count)
    self._hud:find_text("ResultText"):set_text(phase .. " / " .. result.reason)
    gameplay.emit_event("M4Kit", string.format('{"kind":"training","phase":"%s","ok":%s,"reason":"%s","balance":%d,"count":%d,"x":%f,"z":%f,"entity_guid":"%s"}',
        phase, tostring(result.ok), result.reason, balance, self._count, position.x, position.z, guid))
end

function script:on_create()
    if not input:has_action("KitInputReady") then
        assert(input:load_action_asset(kInput), "Kit input unavailable")
    end
    assert(input:push_context("KitTraining"), "Kit context unavailable")
    self._input_context = true
    self._wallet = economy.new({balance = 100})
    self._movement = movement.new({speed = 3, plane = "xz"})
    self._interaction = interaction.new({distance = 2})
    self._camera = camera_module.new({mode = "follow", distance = 10, pitch = 0.6}, self.scene:get_main_camera())
    self._player = self.scene:find_entity_by_name("Player")
    self._post = self.scene:find_entity_by_name("TrainingPost")
    self._hud = ui.get_scene_hud()
    assert(self._hud:is_valid(), "Kit HUD unavailable")
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280, 720)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._count, self._moving = 0, false
    Report(self, "ready")
end

function script:on_update(dt)
    assert(self._movement:update(self._player, math.min(dt, 0.05)))
    assert(self._camera:update(self._player:get_transform():get_position(), {
        yaw_delta = input:is_down("OrbitLeft") and dt or 0, zoom_delta = input:is_down("Zoom") and -dt*3 or 0}))
    local moving = math.abs(input:get_float("MoveX")) + math.abs(input:get_float("MoveY")) > 0.01
    if moving ~= self._moving then
        self._moving = moving
        Report(self, "move")
    end
    if input:is_pressed("OrbitLeft") or input:is_pressed("Zoom") then
        Report(self, "camera")
    end
    if input:is_pressed("Interact") or input:is_pressed("Expensive") then
        local purchase
        local result = self._interaction:perform(self._player, {self._post}, function()
            purchase = self._wallet:purchase(input:is_pressed("Expensive") and 1000 or 10, function()
                self._count = self._count + 1
                return true
            end)
            return purchase.ok
        end)
        if purchase and not purchase.ok then
            result.reason = purchase.reason
        end
        Report(self, "interact", result)
    end
end

function script:on_reload()
    input:pop_context("KitTraining")
    self._input_context = nil
    error("restart_required: training session state requires stop and restart")
end
function script:on_destroy()
    if self._input_context then
        input:pop_context("KitTraining")
        self._input_context = nil
    end
end
return script
