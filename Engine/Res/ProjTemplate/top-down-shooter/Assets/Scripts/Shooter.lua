local script = {}

local kMoveSpeed = 6.0

local kProjectileSpeed = 16.0

local kEnemies = {"Enemy A", "Enemy B"}



local function UpdateHud(self)

    local status = "Health " .. tostring(self._health) .. "   Score " .. tostring(self._score)

    if self._dead then status = status .. "   Dead - R to restart" end

    self._text:set_text(status)

    if self._text:get_text() ~= status then error("HUD update failed") end

end



local function SpawnProjectile(self, hostile)

    local position = self._player:get_transform():get_local_position()

    local entity = self.scene:create_entity(hostile and "EnemyProjectile" or "Projectile")

    local transform = entity:get_transform()

    transform:set_local_position(hostile and Vec3(0.0, 2.8, 0.0) or Vec3(position.x, position.y + 1.2, 0.0))

    ScriptComponent.add(entity, "Ailu.ECS.SpriteRendererComponent")

    entity:get_sprite():set_sprite(self._projectile_sprite)

    entity:get_sprite():set_color(hostile and Color(1.0, 0.15, 0.15, 1.0) or Color(0.4, 1.0, 1.0, 1.0))

    entity:get_sprite():set_order(20)

    ScriptComponent.add(entity, "Ailu.ECS.RigidBody2DComponent")

    ScriptComponent.set_entity_float(entity, "Ailu.ECS.RigidBody2DComponent", "_gravity_scale", 0.0)

    ScriptComponent.add(entity, "Ailu.ECS.Collider2DComponent")

    ScriptComponent.add_entity_box_shape(entity, "Ailu.ECS.Collider2DComponent", Vec2(0.18, 0.5), hostile)

    entity:get_rigid_body2d():set_fixed_rotation(true)

    entity:get_rigid_body2d():set_velocity(Vec2(0.0, hostile and -12.0 or kProjectileSpeed))

    table.insert(self._projectiles, entity)

    if not hostile then gameplay.emit_event("shot", "1") end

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

    player:get_transform():set_local_position(Vec3(0.0, -5.0, 0.0))

    ScriptComponent.add(player, "Ailu.ECS.SpriteRendererComponent")

    player:get_sprite():set_sprite(sprite)

    player:get_sprite():set_color(color)

    player:get_sprite():set_order(5)

    ScriptComponent.add(player, "Ailu.ECS.RigidBody2DComponent")

    ScriptComponent.set_entity_float(player, "Ailu.ECS.RigidBody2DComponent", "_gravity_scale", 0.0)

    ScriptComponent.add(player, "Ailu.ECS.Collider2DComponent")

    ScriptComponent.add_entity_box_shape(player, "Ailu.ECS.Collider2DComponent", Vec2(1.0, 1.0), false)

    player:get_rigid_body2d():set_fixed_rotation(true)

    player:get_rigid_body2d():set_velocity(Vec2(0.0, 0.0))

    self._player = player

end



local function BindPlayer(self)

    self._contact_token = self._player:get_collider2d():on_trigger_enter(CollisionChannel2D.WorldDynamic, function(other, contact)

        if other:get_name() ~= "EnemyProjectile" or self._dead then return end

        other:destroy()

        self._health = self._health - 1

        gameplay.emit_event("hurt", tostring(self._health))

        if self._health == 0 then self._dead = true; gameplay.emit_event("died", "enemy_projectile") end

        UpdateHud(self)

    end)

end



local function Reset(self, report)

    for _, projectile in ipairs(self._projectiles or {}) do

        if projectile:is_valid() then projectile:destroy() end

    end

    self._projectiles = {}

    self._health = 3

    self._score = 0

    self._dead = false

    self._timer = 0.0

    self._enemy_dead = {}

    if report then RespawnPlayer(self); BindPlayer(self) end

    self._player:get_rigid_body2d():set_velocity(Vec2(0.0, 0.0))

    for _, name in ipairs(kEnemies) do self.scene:find_entity_by_name(name):get_sprite():set_visible(true) end

    UpdateHud(self)

    if report then gameplay.emit_event("restart", "health=3,score=0") end

end



function script:on_create()

    self._player = self.scene:find_entity_by_name("Player")

    if not input:has_action("MoveX") then

        input:load_action_asset("project://Input/SampleInput.alasset")

        input:push_context("Gameplay")

    end

    self._projectile_sprite = self.scene:find_entity_by_name("ProjectileTemplate"):get_sprite():get_sprite()

    self._hud = ui.get_scene_hud()

    if not self._hud:is_valid() then error("Sample HUD missing") end

    self._hud:set_blocking(false)

    ui.set_reference_resolution(1280.0, 720.0)

    ui.set_scale_mode("scale_with_screen_size", 0.5)

    self._text = self._hud:find_text("StatusText")

    if not self._text:is_valid() then error("StatusText missing") end

    Reset(self, false)

    gameplay.emit_event("hud_ready", self._text:get_text())

    for _, name in ipairs(kEnemies) do

        self.scene:find_entity_by_name(name):get_collider2d():on_collision_enter(CollisionChannel2D.WorldDynamic, function(projectile, contact)

            if projectile:get_name() ~= "Projectile" or self._enemy_dead[name] or self._dead then return end

            self._enemy_dead[name] = true

            projectile:destroy()

            self.scene:find_entity_by_name(name):get_sprite():set_visible(false)

            self._score = self._score + 1

            UpdateHud(self)

            gameplay.emit_event("enemy_destroyed", name)

            gameplay.emit_event("score", tostring(self._score))

            if self._score == #kEnemies then gameplay.emit_event("victory", "2") end

        end)

    end

    BindPlayer(self)

end



function script:on_update(delta_time)

    if input:is_pressed("Restart") then Reset(self, true); return end

    local body = self._player:get_rigid_body2d()

    body:set_velocity(Vec2(self._dead and 0.0 or input:get_float("MoveX") * kMoveSpeed, self._dead and 0.0 or input:get_float("MoveY") * kMoveSpeed))

    if self._dead then return end

    if input:is_pressed("Fire") then SpawnProjectile(self, false) end

    self._timer = self._timer + delta_time

    if self._timer >= 0.6 and not self._enemy_dead["Enemy A"] then

        self._timer = self._timer - 0.6

        SpawnProjectile(self, true)

    end

    for index = #self._projectiles, 1, -1 do

        local projectile = self._projectiles[index]

        if not projectile:is_valid() then table.remove(self._projectiles, index)

        else

            local y = projectile:get_transform():get_local_position().y

            if y > 10.0 or y < -10.0 then projectile:destroy(); table.remove(self._projectiles, index) end

        end

    end

end



function script:on_destroy()

    if self._contact_token then input:off(self._contact_token); self._contact_token = nil end

    -- The scene owns its HUD lifetime.

end

return script

