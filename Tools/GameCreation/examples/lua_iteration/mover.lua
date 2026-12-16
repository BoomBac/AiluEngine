-- The fixture replaces these constants for each revision.
local version = "v1"
local speed = 1.0
local script = {}
-- @property
script.overlay = Widget("project://UI/Overlay.alasset")

local function Emit(self, phase)
    local p = self.entity:get_transform():get_local_position()
    local payload = string.format('{"phase":"%s","version":"%s","name":"%s","ticks":%d,"x":%.6f}',
        phase, version, self.entity:get_name(), self.state.ticks, p.x)
    gameplay.emit_event("M2Iteration", payload)
end

function script:bind()
    if self.entity:get_name() ~= "MoverA" then
        return
    end
    self.hud = ui.get_scene_hud()
    assert(self.hud:is_valid())
    self.hud:find_progress_bar("Speed"):set_value(speed / 4)
    self.hud:find_button("Probe"):on_click(function() Emit(self, "click") end)
    self.owned = ui.create_widget(self.overlay)
    assert(self.owned:is_valid())
    self.owned:show(false)
    self.owned:set_blocking(false)
end

function script:on_create()
    self.state = { ticks = self.entity:get_name() == "MoverB" and 105 or 0 }
    self:bind()
    Emit(self, "create")
end

function script:on_reload()
    assert(self.state and self.state.ticks ~= nil)
    self:bind()
    Emit(self, "reload")
end

function script:on_update(dt)
    local transform = self.entity:get_transform()
    local p = transform:get_local_position()
    transform:set_local_position(Vec3(p.x + speed * dt, p.y, p.z))
    self.state.ticks = self.state.ticks + 1
    if self.state.ticks % 15 == 0 then
        Emit(self, "update")
    end
end

function script:on_destroy()
    if self.owned and self.owned:is_valid() then
        self.owned:destroy()
    end
end

return script
