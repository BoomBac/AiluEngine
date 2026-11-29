local script = {}
local kSpeed = 3.0
local kTurnSpeed = 60.0
local kMouseSensitivity = 0.12
local kSwitchLayerMask = 2

local function UpdateHud(self)
    local status = self._paused and "Paused - Enter resumes, Esc releases mouse" or
        (self._interacted and "Wall switch ON - R restarts  Esc pauses" or "WASD move  Mouse/Arrows look  E wall switch  R restart  Esc pause")
    self._text:set_text(status)
end

function script:on_create()
    if not input:has_action("MoveForward") then
        input:load_action_asset("project://Input/SampleInput.alasset")
        input:push_context("Gameplay")
    end
    self._player = self.scene:find_entity_by_name("Player")
    self._indicator = self.scene:find_entity_by_name("Indicator")
    self._body = physics3d.body(self._player)
    if not self._body:is_valid() then error("3D Player collider missing") end
    self._camera = self.scene:get_main_camera()
    if not self._camera:is_valid() then error("Main camera missing") end
    self._yaw = 0.0
    self._pitch = 0.0
    self._interacted = false
    self._wall_contact = false
    self._hud = ui.get_scene_hud()
    if not self._hud:is_valid() then error("HUD missing") end
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280.0, 720.0)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._text = self._hud:find_text("StatusText")
    if not self._text:is_valid() then error("StatusText missing") end
    self._paused = not input:set_relative_mouse_mode(true)
    UpdateHud(self)
    gameplay.emit_event("hud_ready", self._text:get_text())
    self._contact_token = physics3d.on_contact(self._body, function(kind, other, normal, point, trigger)
        if kind == "begin" and not trigger and math.abs(normal.z) > 0.5 and not self._wall_contact then
            self._wall_contact = true
            gameplay.emit_event("wall_contact", "3D")
        end
    end)
end

local function SetPaused(self, paused)
    self._paused = paused
    input:set_relative_mouse_mode(not paused)
    physics3d.set_velocity(self._body, Vec3(0.0, 0.0, 0.0), Vec3(0.0, 0.0, 0.0))
    UpdateHud(self)
end

local function Observe(self)
    if not gameplay.has_event_sink() then return end
    self._frame = (self._frame or 0) + 1
    local position = self._player:get_transform():get_local_position()
    gameplay.emit_event("first_person_state", string.format(
        "frame=%d state=%s active=%s requested=%s mx=%.5f my=%.5f yaw=%.5f pitch=%.5f x=%.5f z=%.5f",
        self._frame, self._paused and "paused" or "playing", tostring(input:is_relative_mouse_mode()),
        tostring(input:is_relative_mouse_mode_requested()), input:get_float("LookX"), input:get_float("LookY"),
        self._yaw, self._pitch, position.x, position.z))
end

function script:on_update(delta_time)
    if not self._paused and not input:is_relative_mouse_mode() then SetPaused(self, true) end
    if input:is_pressed("Pause") then SetPaused(self, true) end
    if self._paused and input:is_pressed("Resume") then
        if input:set_relative_mouse_mode(true) then self._paused = false; UpdateHud(self) end
    end
    if input:is_pressed("Restart") then
        physics3d.teleport(self._body, Vec3(0.0, 0.75, -4.0), Quaternion(0.0, 0.0, 0.0, 1.0), true)
        input:set_relative_mouse_mode(false)
        self._yaw = 0.0
        self._pitch = 0.0
        if not self._paused then input:set_relative_mouse_mode(true) end
        self._interacted = false
        self._wall_contact = false
        self._indicator:get_transform():set_local_position(Vec3(-2.0, 1.0, -0.7))
        UpdateHud(self)
    end
    if self._paused then Observe(self); return end
    self._yaw = self._yaw + input:get_float("LookYaw") * kTurnSpeed * delta_time + input:get_float("LookX") * kMouseSensitivity
    self._pitch = math.max(-85.0, math.min(85.0, self._pitch + input:get_float("LookY") * kMouseSensitivity))
    local angle = self._yaw * math.pi / 180.0
    local forward = input:get_float("MoveForward")
    local side = input:get_float("MoveSide")
    physics3d.set_velocity(self._body,
        Vec3((forward * math.sin(angle) + side * math.cos(angle)) * kSpeed, 0.0,
            (forward * math.cos(angle) - side * math.sin(angle)) * kSpeed), Vec3(0.0, 0.0, 0.0))
    local position = self._player:get_transform():get_local_position()
    self._camera:set_position(Vec3(position.x, position.y + 0.65, position.z))
    local pitch = self._pitch * math.pi / 180.0
    local sy, cy = math.sin(angle * 0.5), math.cos(angle * 0.5)
    local sp, cp = math.sin(pitch * 0.5), math.cos(pitch * 0.5)
    self._camera:set_rotation(Quaternion(cy * sp, sy * cp, -sy * sp, cy * cp))
    if input:is_pressed("Interact") and not self._interacted then
        local direction = Vec3(math.sin(angle) * math.cos(pitch), -math.sin(pitch), math.cos(angle) * math.cos(pitch))
        local hit = physics3d.raycast(self._body, self._camera:get_position(), direction, 3.0, kSwitchLayerMask, false, true)
        if hit.hit and hit.body:is_valid() then
            self._interacted = true
            self._indicator:get_transform():set_local_position(Vec3(-2.0, 2.0, -0.7))
            UpdateHud(self)
            gameplay.emit_event("interaction", "wall_switch")
        end
    end
    Observe(self)
end

function script:on_destroy()
    input:set_relative_mouse_mode(false)
    if self._contact_token then physics3d.unsubscribe(self._contact_token) end
    -- The scene owns its HUD lifetime.
end
return script

