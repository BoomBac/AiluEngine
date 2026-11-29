local script = {}



local function CloseMenu(self)

    if not self._menu or not self._menu:is_valid() then return end

    self._apply:off(self._apply_token)

    self._reset:off(self._reset_token)

    self._menu:off_cancel(self._cancel_token)

    if not self._menu:destroy() or self._menu:is_valid() then error("Menu teardown failed") end

    self._status:set_text("Menu closed. Gameplay input restored. M opens again.")

    gameplay.emit_event("menu_closed", "destroyed")

end



local function OpenMenu(self)

    if self._menu and self._menu:is_valid() then return end

    self._menu = ui.create_widget("project://UI/Menu.alasset")

    if not self._menu:is_valid() or not self._menu:is_visible() or not self._menu:is_blocking() then error("Blocking menu missing") end

    self._apply = self._menu:find_button("ApplyButton")

    self._reset = self._menu:find_button("ResetButton")

    local text = self._menu:find_text("MenuStatus")

    if not self._apply:is_valid() or not self._reset:is_valid() or not text:is_valid() then error("Menu controls missing") end

    self._apply_token = self._apply:on_click(function()

        self._applied = self._applied + 1

        self._bar:set_value(0.75)

        if math.abs(self._bar:get_value() - 0.75) > 0.001 then error("ProgressBar update failed") end

        text:set_text("Applied " .. (self._applied == 1 and "One" or tostring(self._applied)) .. " / value seventy-five percent")

        self._status:set_text("Real retained Button callback updated the ProgressBar.")

        gameplay.emit_event("button_clicked", tostring(self._applied))

    end)

    self._reset_token = self._reset:on_click(function()

        self._bar:set_value(0.25)

        text:set_text("Reset / value twenty-five percent")

        gameplay.emit_event("reset_clicked", "1")

    end)

    self._cancel_token = self._menu:on_cancel(function() CloseMenu(self) end)

    if not self._menu:focus("ApplyButton") then error("Menu focus missing") end

    gameplay.emit_event("menu_opened", "visible_and_blocking")

end



function script:on_create()

    if not input:has_action("OpenMenu") then

        input:load_action_asset("project://Input/SampleInput.alasset")

        input:push_context("Gameplay")

    end

    self._applied = 0

    self._hud = ui.get_scene_hud()

    if not self._hud:is_valid() then error("HUD missing") end

    self._hud:set_blocking(false)

    ui.set_reference_resolution(1280.0, 720.0)

    ui.set_scale_mode("scale_with_screen_size", 0.5)

    self._status = self._hud:find_text("StatusText")

    self._bar = self._hud:find_progress_bar("ValueBar")

    if not self._status:is_valid() or not self._bar:is_valid() then error("HUD controls missing") end

    self._bar:set_value(0.25)

    local image = self._hud:find_image("Thumbnail")

    if not image:is_valid() then error("Image control missing") end

    image:set_texture("engine://Icons/light_probe.alasset")

end



function script:on_update(delta_time)

    if input:is_pressed("OpenMenu") then OpenMenu(self) end

    if input:is_pressed("Probe") then gameplay.emit_event("gameplay_probe", "lower_priority_input_received") end

end



function script:on_destroy()

    CloseMenu(self)

    -- The scene owns its HUD lifetime.

end

return script

