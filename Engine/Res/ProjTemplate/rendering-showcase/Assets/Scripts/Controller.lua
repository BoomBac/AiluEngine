local script = {}

local kViews = {

    {position = {0.0, 3.0, -6.0}, target = {0.0, 0.7, 2.0}},

    {position = {-6.0, 2.2, -3.0}, target = {0.0, 0.7, 2.0}},

    {position = {6.0, 3.2, 0.0}, target = {0.0, 0.7, 2.0}}

}



local function SetView(self, index)

    self._view = index

    local view = kViews[index]

    local position = view.position

    local dx, dy, dz = view.target[1] - position[1], view.target[2] - position[2], view.target[3] - position[3]

    local length = math.sqrt(dx * dx + dy * dy + dz * dz)

    self._camera:set_position(Vec3(position[1], position[2], position[3]))

    -- Preserve the declared eye/target trajectory. Public LookTo currently writes back stale rotation.

    local yaw, pitch = math.atan(dx, dz), -math.asin(dy / length)

    local cy, sy, cp, sp = math.cos(yaw * 0.5), math.sin(yaw * 0.5), math.cos(pitch * 0.5), math.sin(pitch * 0.5)

    self._camera:set_rotation(Quaternion(cy * sp, sy * cp, -sy * sp, cy * cp))

    local labels = {"One", "Two", "Three"}

    self._text:set_text("PBR / sun / shadows - View " .. labels[index] .. " of Three - Space next")

    gameplay.emit_event("view_changed", tostring(index))

end



function script:on_create()

    if not input:has_action("NextView") then

        input:load_action_asset("project://Input/SampleInput.alasset")

        input:push_context("Gameplay")

    end

    self._camera = self.scene:get_main_camera()

    self._hud = ui.get_scene_hud()

    if not self._camera:is_valid() or not self._hud:is_valid() then error("Showcase camera/HUD missing") end

    self._hud:set_blocking(false)

    ui.set_reference_resolution(1280.0, 720.0)

    ui.set_scale_mode("scale_with_screen_size", 0.5)

    self._text = self._hud:find_text("StatusText")

    if not self._text:is_valid() then error("Showcase text missing") end

    SetView(self, 1)

    gameplay.emit_event("hud_ready", self._text:get_text())

end



function script:on_update(delta_time)

    if input:is_pressed("NextView") then SetView(self, self._view % #kViews + 1) end

end



function script:on_destroy()

    -- The scene owns its HUD lifetime.

end

return script

