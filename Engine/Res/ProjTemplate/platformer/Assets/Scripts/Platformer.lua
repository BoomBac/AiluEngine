local script = {}

local kMoveSpeed = 3.0

local kJumpSpeed = 6.0



local function UpdateHud(self)

    local status = self._dead and "Dead - R to restart" or "A/D move  Space jump  R restart"

    self._text:set_text(status)

    if self._text:get_text() ~= status then error("HUD text update failed") end

end



local function IsGrounded(self)

    local position = self._player:get_transform():get_local_position()

    local hits = physics2d.overlap_box(Vec2(position.x, position.y - 0.56), Vec2(0.48, 0.14), 0.0, 0xffffffff)

    for _, hit in ipairs(hits) do

        local other = hit:get_entity()

        if other:is_valid() and other:get_guid() ~= self._player:get_guid() and other:get_name() ~= "Hazard" then return true end

    end

    return false

end



local function RespawnPlayer(self)

    -- input.off releases any ScriptSubscriptionHandle through the existing ScriptSystem API.

    if self._contact_token then input:off(self._contact_token); self._contact_token = nil end

    local old = self._player

    local sprite = old:get_sprite():get_sprite()

    local color = old:get_sprite():get_color()

    old:set_name("Retired Player")

    old:destroy()

    local player = self.scene:create_entity("Player")

    player:get_transform():set_local_position(Vec3(0.0, 0.6, 0.0))

    ScriptComponent.add(player, "Ailu.ECS.SpriteRendererComponent")

    player:get_sprite():set_sprite(sprite)

    player:get_sprite():set_color(color)

    player:get_sprite():set_order(5)

    ScriptComponent.add(player, "Ailu.ECS.RigidBody2DComponent")

    ScriptComponent.set_entity_float(player, "Ailu.ECS.RigidBody2DComponent", "_gravity_scale", 1.0)

    ScriptComponent.add(player, "Ailu.ECS.Collider2DComponent")

    ScriptComponent.add_entity_box_shape(player, "Ailu.ECS.Collider2DComponent", Vec2(0.6, 1.0), false)

    player:get_rigid_body2d():set_fixed_rotation(true)

    player:get_rigid_body2d():set_velocity(Vec2(0.0, 0.0))

    self._player = player

end



local function BindPlayer(self)

    self._contact_token = self._player:get_collider2d():on_trigger_enter(CollisionChannel2D.WorldDynamic, function(other, contact)

        if other:get_name() == "Hazard" and not self._dead then

            self._dead = true

            self._player:get_rigid_body2d():set_velocity(Vec2(0.0, 0.0))

            UpdateHud(self)

            gameplay.emit_event("died", "hazard")

        end

    end)

end



function script:on_create()

    self._player = self.scene:find_entity_by_name("Player")

    if not input:has_action("MoveX") then

        input:load_action_asset("project://Input/SampleInput.alasset")

        input:push_context("Gameplay")

    end

    self._dead = false

    self._airborne = false

    self._hud = ui.get_scene_hud()

    if not self._hud:is_valid() then error("Sample HUD missing") end

    self._hud:set_blocking(false)

    ui.set_reference_resolution(1280.0, 720.0)

    ui.set_scale_mode("scale_with_screen_size", 0.5)

    self._text = self._hud:find_text("StatusText")

    if not self._text:is_valid() then error("StatusText missing") end

    UpdateHud(self)

    gameplay.emit_event("hud_ready", self._text:get_text())

    BindPlayer(self)

end



function script:on_update(delta_time)

    local body = self._player:get_rigid_body2d()

    if input:is_pressed("Restart") then

        RespawnPlayer(self)

        BindPlayer(self)

        self._dead = false

        self._airborne = false

        UpdateHud(self)

        gameplay.emit_event("restart", "spawn")

        return

    end

    if self._dead then body:set_velocity(Vec2(0.0, 0.0)); return end

    local grounded = IsGrounded(self)

    if grounded and self._airborne and body:get_velocity().y <= 0.0 then

        self._airborne = false

        gameplay.emit_event("landed", "ground")

    end

    local velocity = body:get_velocity()

    velocity.x = input:get_float("MoveX") * kMoveSpeed

    if input:is_pressed("Jump") and grounded then

        velocity.y = kJumpSpeed

        self._airborne = true

        gameplay.emit_event("jumped", "1")

    end

    body:set_velocity(velocity)

end



function script:on_destroy()

    if self._contact_token then input:off(self._contact_token); self._contact_token = nil end

    -- The scene owns its HUD lifetime.

end

return script

