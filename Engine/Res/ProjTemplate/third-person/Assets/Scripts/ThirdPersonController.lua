local script = {}

local kWalkSpeed = 1.95
local kRunSpeed = 6.20
local kSprintSpeed = 8.00
local kCrouchSpeed = 1.75
local kRollSpeed = 8.00
local kRollDuration = 0.52
local kRollCooldown = 0.78
local kAcceleration = 28.0
local kDeceleration = 34.0
local kAirAcceleration = 9.0
local kTurnSpeed = 14.0
local kMouseSensitivity = 0.12
local kKeyTurnSpeed = 95.0
local kCameraDistance = 4.4
local kCameraMinDistance = 1.2
local kCameraPivotHeight = 1.35
local kCameraShoulderOffset = 0.32
local kCameraPitchMin = -55.0
local kCameraPitchMax = 72.0
local kCoyoteDuration = 0.12
local kJumpBufferDuration = 0.12
local kJumpAirGraceDuration = 0.16

local function DegToRad(deg)
    return deg * math.pi / 180.0
end

local function NormalizeAngle(rad)
    while rad > math.pi do
        rad = rad - math.pi * 2.0
    end
    while rad < -math.pi do
        rad = rad + math.pi * 2.0
    end
    return rad
end

local function YawToQuat(yaw_rad)
    return Quaternion(0.0, math.sin(yaw_rad * 0.5), 0.0, math.cos(yaw_rad * 0.5))
end

local function YawPitchToQuat(yaw_rad, pitch_rad)
    local cy = math.cos(yaw_rad * 0.5)
    local sy = math.sin(yaw_rad * 0.5)
    local cp = math.cos(pitch_rad * 0.5)
    local sp = math.sin(pitch_rad * 0.5)
    return Quaternion(cy * sp, sy * cp, -sy * sp, cy * cp)
end

local function CameraBasis(yaw_rad, pitch_rad)
    local cp = math.cos(pitch_rad)
    local sp = math.sin(pitch_rad)
    local sy = math.sin(yaw_rad)
    local cy = math.cos(yaw_rad)
    local fx, fy, fz = sy * cp, -sp, cy * cp
    local rx, rz = cy, -sy
    return fx, fy, fz, rx, rz
end

local function MoveToward(current, target, max_delta)
    local diff = target - current
    if math.abs(diff) <= max_delta then
        return target
    end
    if diff > 0.0 then
        return current + max_delta
    end
    return current - max_delta
end

local function ComputeStateLabel(self)
    if self._roll_timer > 0.0 then
        return "DASH"
    end
    if not self._grounded then
        return "AIRBORNE"
    end
    if self._crouching then
        if self._speed > 0.20 then
            return "COMBAT WALK"
        end
        return "COMBAT"
    end
    if self._speed > 7.0 then
        return "SPRINT"
    end
    if self._speed > 3.5 then
        return "RUN"
    end
    if self._speed > 0.20 then
        return "WALK"
    end
    return "IDLE"
end

local function UpdateHud(self)
    if not self._hud or not self._hud:is_valid() then
        return
    end
    local state_label = ComputeStateLabel(self)
    local ground_label = self._grounded and "GROUNDED" or "IN AIR"
    local mode_label = self._walk_mode and "  [WALK]" or (self._crouching and "  [COMBAT]" or "")
    self._stats:set_text(string.format("%s   %.1f m/s   %s%s", state_label, self._speed, ground_label, mode_label))
    if self._paused then
        self._status:set_text("PAUSED   Enter resume   Esc pause   R reset   (Click / Enter locks mouse)")
    else
        self._status:set_text("WASD move  Mouse/Arrows orbit  Shift sprint  V walk  C combat  Space jump  Q dash  E kick  R reset")
    end
end

local function SetPaused(self, paused)
    self._paused = paused
    input:set_relative_mouse_mode(not paused)
    if paused and self._physics_ready then
        self._vel_x, self._vel_z = 0.0, 0.0
        pcall(physics3d.move_character, self._character, Vec3(0.0, 0.0, 0.0), false)
    end
    UpdateHud(self)
end

local function ResetCharacter(self, teleport)
    self._cam_yaw = 0.0
    self._cam_pitch = 16.0
    self._char_yaw = 0.0
    self._vel_x = 0.0
    self._vel_z = 0.0
    self._speed = 0.0
    self._vertical_speed = 0.0
    self._grounded = true
    self._crouching = false
    self._walk_mode = false
    self._coyote_timer = 0.0
    self._jump_buffer_timer = 0.0
    self._jump_air_grace = 0.0
    self._roll_timer = 0.0
    self._roll_cooldown = 0.0
    self._roll_dir_x = 0.0
    self._roll_dir_z = 1.0
    self._wish_x = 0.0
    self._wish_z = 0.0
    self._wish_len = 0.0
    self._pending_jump = false
    self._prev_sim_pos = Vec3(0.0, 0.0, -4.0)
    if teleport and self._physics_ready then
        pcall(physics3d.teleport_character, self._character, Vec3(0.0, 0.0, -4.0), YawToQuat(0.0), true)
    end
    if self._visual and self._visual:is_valid() then
        self._visual:get_transform():set_local_rotation(YawToQuat(0.0))
    end
    if self._animator and self._animator:is_valid() then
        self._animator:set_speed(1.0)
        self._animator:set_float("Speed", 0.0)
        self._animator:set_float("VerticalSpeed", 0.0)
        self._animator:set_bool("Grounded", true)
        self._animator:set_bool("Crouching", false)
        self._animator:reset_trigger("JumpTrigger")
        self._animator:reset_trigger("RollTrigger")
        self._animator:reset_trigger("CheerTrigger")
    end
    UpdateHud(self)
    gameplay.emit_event("third_person_reset", "spawn=0,0,-4")
end

local function UpdateCamera(self, player_pos)
    local yaw_rad = DegToRad(self._cam_yaw)
    local pitch_rad = DegToRad(self._cam_pitch)
    local fx, fy, fz, rx, rz = CameraBasis(yaw_rad, pitch_rad)

    local pivot_x = player_pos.x + rx * kCameraShoulderOffset
    local pivot_y = player_pos.y + kCameraPivotHeight
    local pivot_z = player_pos.z + rz * kCameraShoulderOffset

    local distance = kCameraDistance
    if self._ray_context and self._ray_context:is_valid() and self._physics_ready then
        local ok, hit = pcall(physics3d.raycast, self._ray_context,
            Vec3(pivot_x, pivot_y, pivot_z), Vec3(-fx, -fy, -fz), kCameraDistance, 0xFFFFFFFF, false, false)
        if ok and hit and hit.hit then
            distance = math.max(kCameraMinDistance, hit.distance - 0.28)
        end
    end

    local cam_x = pivot_x - fx * distance
    local cam_y = math.max(0.35, pivot_y - fy * distance)
    local cam_z = pivot_z - fz * distance

    self._camera:set_position(Vec3(cam_x, cam_y, cam_z))
    self._camera:set_rotation(YawPitchToQuat(yaw_rad, pitch_rad))
end

local function Observe(self)
    if not gameplay.has_event_sink() then
        return
    end
    self._frame = (self._frame or 0) + 1
    local p = self._player:get_transform():get_local_position()
    gameplay.emit_event("third_person_state", string.format(
        "frame=%d state=%s x=%.3f y=%.3f z=%.3f speed=%.3f grounded=%s crouching=%s yaw=%.2f pitch=%.2f",
        self._frame, ComputeStateLabel(self), p.x, p.y, p.z, self._speed,
        tostring(self._grounded), tostring(self._crouching), self._cam_yaw, self._cam_pitch))
end

function script:on_create()
    if not input:has_action("MoveForward") then
        input:load_action_asset("project://Input/ThirdPersonInput.alasset")
        input:push_context("Gameplay")
    end
    self._player = self.scene:find_entity_by_name("Player")
    self._visual = self.scene:find_entity_by_name("MannequinVisual")
    self._floor = self.scene:find_entity_by_name("Floor")
    self._camera = self.scene:get_main_camera()
    self._character = physics3d.character(self._player)
    self._ray_context = self._floor and physics3d.body(self._floor) or nil
    self._animator = self._player:get_animator()
    self._hud = ui.get_scene_hud()

    if not self._character:is_valid() or not self._camera:is_valid() then
        error("ThirdPersonController requires Player with CCharacterController3D and a MainCamera")
    end

    if self._hud and self._hud:is_valid() then
        self._hud:set_blocking(false)
        ui.set_reference_resolution(1280, 720)
        ui.set_scale_mode("scale_with_screen_size", 0.5)
        self._stats = self._hud:find_text("StatsText")
        self._status = self._hud:find_text("StatusText")
    end

    self._physics_ready = false
    self._paused = not input:set_relative_mouse_mode(true)
    ResetCharacter(self, false)
    self._prev_sim_pos = self._player:get_transform():get_local_position()
    UpdateCamera(self, self._prev_sim_pos)
    gameplay.emit_event("third_person_ready", "animator=" .. tostring(self._animator ~= nil and self._animator:is_valid()))
end

function script:on_fixed_update(fixed_delta_time)
    if not self._physics_ready then
        return
    end
    -- Snapshot pre-step position to match Scene::UpdateRenderTransforms(render_alpha) exactly.
    self._prev_sim_pos = self._player:get_transform():get_local_position()
    if self._paused then
        pcall(physics3d.move_character, self._character, Vec3(0.0, 0.0, 0.0), false)
        return
    end
    -- Rotate MannequinVisual INSIDE on_fixed_update (fixed_update == true!) so TransformSystem::Update()
    -- never wipes _prev_position during late-update and desyncs the child meshes from Player interpolation.
    if self._roll_timer <= 0.0 and (self._wish_len or 0.0) > 0.05 then
        local target_yaw = math.atan(self._wish_x, self._wish_z)
        local delta_yaw = NormalizeAngle(target_yaw - self._char_yaw)
        local step = math.min(1.0, kTurnSpeed * fixed_delta_time)
        self._char_yaw = NormalizeAngle(self._char_yaw + delta_yaw * step)
    end
    if self._visual and self._visual:is_valid() then
        self._visual:get_transform():set_local_rotation(YawToQuat(self._char_yaw))
    else
        self._player:get_transform():set_local_rotation(YawToQuat(self._char_yaw))
    end
    -- Submit intent on EVERY physics substep so Physics3DSystem::_character_commands.clear() never zeroes alternating steps!
    local jump_now = self._pending_jump == true
    self._pending_jump = false
    pcall(physics3d.move_character, self._character, Vec3(self._vel_x, 0.0, self._vel_z), jump_now)
end

function script:on_update(delta_time)
    delta_time = math.min(delta_time, 0.1)
    if delta_time <= 0.0 then
        return
    end

    if not self._physics_ready then
        local ok, state = pcall(physics3d.character_state, self._character)
        if not ok or not state then
            Observe(self)
            return
        end
        self._physics_ready = true
        self._prev_sim_pos = self._player:get_transform():get_local_position()
        gameplay.emit_event("physics_ready", "character_virtual")
    end

    if input:is_pressed("Restart") then
        local was_paused = self._paused
        ResetCharacter(self, true)
        SetPaused(self, was_paused)
    end
    if input:is_pressed("Pause") then
        SetPaused(self, true)
    end
    if self._paused and input:is_pressed("Resume") then
        if input:set_relative_mouse_mode(true) then
            self._paused = false
            UpdateHud(self)
        end
    end

    -- Read actual character state from Jolt CharacterVirtual.
    local ok, state = pcall(physics3d.character_state, self._character)
    if ok and state then
        self._vertical_speed = state.velocity.y
        if self._jump_air_grace > 0.0 then
            -- Ignore pre-liftoff grounded readings until the next fixed step launches the capsule.
            self._jump_air_grace = math.max(0.0, self._jump_air_grace - delta_time)
            self._grounded = false
        elseif state.contacts_available and not state.contacts_truncated then
            self._grounded = state.grounded
        end
    end

    if self._paused then
        Observe(self)
        return
    end

    -- Update camera orbit (mouse + arrow key fallback).
    self._cam_yaw = self._cam_yaw + input:get_float("LookYaw") * kKeyTurnSpeed * delta_time + input:get_float("LookX") * kMouseSensitivity
    self._cam_pitch = math.max(kCameraPitchMin, math.min(kCameraPitchMax, self._cam_pitch + input:get_float("LookY") * kMouseSensitivity))

    -- Update locomotion mode toggles.
    if input:is_pressed("WalkToggle") then
        self._walk_mode = not self._walk_mode
    end
    if input:is_pressed("Crouch") and self._roll_timer <= 0.0 then
        self._crouching = not self._crouching
    end

    -- Bonus cheer emote when standing still.
    if input:is_pressed("Cheer") and self._grounded and self._speed < 0.25 and self._roll_timer <= 0.0 then
        if self._animator and self._animator:is_valid() then
            self._animator:set_trigger("CheerTrigger")
        end
    end

    -- Timers for responsive UE-style platforming feel.
    if self._grounded then
        self._coyote_timer = kCoyoteDuration
    else
        self._coyote_timer = math.max(0.0, self._coyote_timer - delta_time)
    end
    if input:is_pressed("Jump") then
        self._jump_buffer_timer = kJumpBufferDuration
    else
        self._jump_buffer_timer = math.max(0.0, self._jump_buffer_timer - delta_time)
    end
    self._roll_cooldown = math.max(0.0, self._roll_cooldown - delta_time)

    -- Compute camera-relative desired input direction on XZ plane.
    local forward_in = input:get_float("MoveForward")
    local side_in = input:get_float("MoveSide")
    local cam_yaw_rad = DegToRad(self._cam_yaw)
    local cf_x, cf_z = math.sin(cam_yaw_rad), math.cos(cam_yaw_rad)
    local cr_x, cr_z = math.cos(cam_yaw_rad), -math.sin(cam_yaw_rad)
    local wish_x = cf_x * forward_in + cr_x * side_in
    local wish_z = cf_z * forward_in + cr_z * side_in
    local wish_len = math.sqrt(wish_x * wish_x + wish_z * wish_z)
    if wish_len > 1.0 then
        wish_x = wish_x / wish_len
        wish_z = wish_z / wish_len
        wish_len = 1.0
    end
    self._wish_x = wish_x
    self._wish_z = wish_z
    self._wish_len = wish_len

    -- Trigger dodge forward dash if requested while grounded.
    if input:is_pressed("Roll") and self._grounded and self._roll_timer <= 0.0 and self._roll_cooldown <= 0.0 then
        self._crouching = false
        self._roll_timer = kRollDuration
        self._roll_cooldown = kRollCooldown
        if wish_len > 0.05 then
            self._roll_dir_x = wish_x / wish_len
            self._roll_dir_z = wish_z / wish_len
        else
            self._roll_dir_x = math.sin(self._char_yaw)
            self._roll_dir_z = math.cos(self._char_yaw)
        end
        self._char_yaw = math.atan(self._roll_dir_x, self._roll_dir_z)
        if self._animator and self._animator:is_valid() then
            self._animator:set_trigger("RollTrigger")
        end
        gameplay.emit_event("action_roll", "triggered")
    end

    -- Compute target horizontal velocity.
    local target_x, target_z = 0.0, 0.0
    if self._roll_timer > 0.0 then
        self._roll_timer = math.max(0.0, self._roll_timer - delta_time)
        local boost = 0.65 + 0.35 * (self._roll_timer / kRollDuration)
        target_x = self._roll_dir_x * kRollSpeed * boost
        target_z = self._roll_dir_z * kRollSpeed * boost
        self._vel_x = target_x
        self._vel_z = target_z
    else
        local max_speed = kRunSpeed
        if self._crouching then
            max_speed = kCrouchSpeed
        elseif input:is_down("Sprint") then
            max_speed = kSprintSpeed
        elseif self._walk_mode then
            max_speed = kWalkSpeed
        end
        target_x = wish_x * max_speed
        target_z = wish_z * max_speed

        local accel = self._grounded and (wish_len > 0.01 and kAcceleration or kDeceleration) or kAirAcceleration
        self._vel_x = MoveToward(self._vel_x, target_x, accel * delta_time)
        self._vel_z = MoveToward(self._vel_z, target_z, accel * delta_time)
    end

    self._speed = math.sqrt(self._vel_x * self._vel_x + self._vel_z * self._vel_z)

    -- Handle jump using coyote time, jump buffer, and airborne grace window.
    if self._jump_buffer_timer > 0.0 and self._coyote_timer > 0.0 and self._roll_timer <= 0.0 then
        self._pending_jump = true
        self._crouching = false
        self._coyote_timer = 0.0
        self._jump_buffer_timer = 0.0
        self._jump_air_grace = kJumpAirGraceDuration
        self._grounded = false
        if self._animator and self._animator:is_valid() then
            self._animator:set_trigger("JumpTrigger")
        end
        gameplay.emit_event("action_jump", "triggered")
    end

    -- Drive AnimationController parameters matched to measured planted-foot speeds (Walk 1.95, Run 6.75, Sprint 8.00).
    if self._animator and self._animator:is_valid() then
        local anim_speed = 1.0
        if self._grounded and self._roll_timer <= 0.0 then
            if self._crouching and self._speed > 0.20 then
                anim_speed = math.max(0.80, math.min(1.25, self._speed / 1.75))
            elseif self._speed > 0.20 then
                if self._speed < 1.95 then
                    anim_speed = math.max(0.75, self._speed / 1.95)
                elseif self._speed > 8.00 then
                    anim_speed = self._speed / 8.00
                end
            end
        end
        self._animator:set_speed(anim_speed)
        self._animator:set_float("Speed", self._speed)
        self._animator:set_float("VerticalSpeed", self._vertical_speed)
        self._animator:set_bool("Grounded", self._grounded)
        self._animator:set_bool("Crouching", self._crouching)
    end

    UpdateHud(self)
    Observe(self)
end

function script:on_late_update(_delta_time, render_alpha)
    local curr = self._player:get_transform():get_local_position()
    local prev = self._prev_sim_pos or curr
    local alpha = math.max(0.0, math.min(1.0, render_alpha or 1.0))
    local render_pos = Vec3(
        prev.x + (curr.x - prev.x) * alpha,
        prev.y + (curr.y - prev.y) * alpha,
        prev.z + (curr.z - prev.z) * alpha
    )
    UpdateCamera(self, render_pos)
end

function script:on_destroy()
    input:set_relative_mouse_mode(false)
end

return script
