local economy = require("gameplay.economy")
local placement = require("gameplay.placement")
local kEconomySource = Script("project://Scripts/gameplay/economy.alasset")
local kPlacementSource = Script("project://Scripts/gameplay/placement.alasset")
local kFacility = Prefab("project://Prefabs/Facility.alasset")
local kPauseMenu = Widget("project://UI/ParkPause.alasset")
local script = {}

local function Report(self, phase, ok, reason)
    local balance = self._wallet:summary().balance
    local capacity = self._count * 8
    self._hud:find_text("BalanceText"):set_text("Balance: " .. balance)
    self._hud:find_text("VisitorsText"):set_text("Visitors: " .. self._visitors .. " / " .. capacity)
    self._hud:find_progress_bar("CapacityBar"):set_value(capacity > 0 and self._visitors / capacity or 0)
    self._hud:find_text("ResultText"):set_text(reason)
    local payload = string.format('{"phase":"%s","ok":%s,"reason":"%s","balance":%d,"count":%d,"visitors":%d,"capacity":%d,"progress":%.6f,"paused":%s}',
        phase, tostring(ok), reason, balance, self._count, self._visitors, capacity, capacity > 0 and self._visitors / capacity or 0, tostring(self._paused))
    gameplay.emit_event("M5Kit", payload)
end

local function Setup(self)
    self.state = self.state or {spent = 0}
    self._wallet = economy.new({balance = 100})
    self._grid = placement.new({wallet = self._wallet, width = 4, height = 3})
    self._count, self._visitors, self._paused, self._elapsed = 0, 0, false, 0
    self._hud = ui.get_scene_hud()
    assert(self._hud:is_valid(), "Park HUD unavailable")
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280, 720)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._menu = ui.create_widget(kPauseMenu)
    assert(self._menu:is_valid(), "Pause menu unavailable")
    self._menu:show(false)
    self._menu:set_blocking(false)
    self._hud:focus("BuildButton")
    self._build_requested = false
    self._hud:find_button("BuildButton"):on_click(function()
        if not self._paused then
            self._build_requested = true
        end
    end)
    -- Optional extension added to the authored dashboard by the Widget SDK.
    local status_button = self._hud:find_button("ExtraButton")
    if status_button:is_valid() then
        status_button:on_click(function()
            Report(self, "status", true, "status_checked")
        end)
    end
    self._hud:find_button("PauseButton"):on_click(function()
        self._paused = true
        self._menu:show(true)
        self._menu:set_blocking(true)
        self._menu:focus("ResumeButton")
        Report(self, "pause", true, "paused")
    end)
    local function Resume()
        self._paused = false
        self._menu:set_blocking(false)
        self._menu:show(false)
        self._hud:focus("PauseButton")
        Report(self, "resume", true, "resumed")
    end
    self._menu:find_button("ResumeButton"):on_click(Resume)
    self._menu:on_cancel(Resume)
    Report(self, "ready", true, "ready")
end

function script:on_create()
    Setup(self)
end

local function BuildFacility(self)
    local x, z = self._count % 4, math.floor(self._count / 4)
    local result = self._grid:confirm(x, z, 25, function(cell_x, cell_z)
        local entity = self.scene:spawn(kFacility)
        if entity:is_valid() then
            entity:get_transform():set_position(Vec3(cell_x * 2, 0.65, cell_z * 2))
            return entity
        end
        return nil
    end)
    if result.ok then
        self._count = self._count + 1
        self.state.spent = self._wallet:summary().spent
    end
    Report(self, "build", result.ok, result.reason)
end

function script:on_update(dt)
    -- UI callbacks may run after scene transform propagation. Mutate the scene on its next update.
    if self._build_requested then
        self._build_requested = false
        if not self._paused then
            BuildFacility(self)
        end
    end
    if self._paused or self._visitors >= self._count * 8 then
        return
    end
    self._elapsed = self._elapsed + dt
    while self._elapsed >= 0.5 and self._visitors < self._count * 8 do
        self._elapsed = self._elapsed - 0.5
        self._visitors = self._visitors + 1
        Report(self, "visitors", true, "visitor_arrived")
    end
end

function script:on_reload()
    -- Placement owns live scene entities and cannot be reconstructed from scalar script state.
    assert(not self.state or self.state.spent == 0, "restart_required: stop the park before reloading after a purchase")
    Setup(self)
    Report(self, "reloaded", true, "bindings_recreated")
end

function script:on_destroy()
    if self._menu and self._menu:is_valid() then
        self._menu:destroy()
    end
    if self._grid then
        self._grid:clear()
    end
end

return script
