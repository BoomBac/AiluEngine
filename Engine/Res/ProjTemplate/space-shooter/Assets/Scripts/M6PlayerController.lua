-- M6 fixture: deterministic 2D space shooter controller.
-- The player moves on MoveX, fires with Fire, and owns the projectiles and HUD.
local script = {}

local k_move_speed = 6.0
local k_projectile_speed = 16.0
local k_move_action = "MoveX"
local k_fire_action = "Fire"
local k_enemy_names = { "Enemy A", "Enemy B" }
local k_bar_per_kill = 2.7
local k_min_bar_scale = 0.01

local function clamp(value, low, high)
    if value < low then return low end
    if value > high then return high end
    return value
end

local function update_score_bar(scene, score)
    local fill = scene:find_entity_by_name("ScoreBarFill")
    if not fill:is_valid() then return end
    local transform = fill:get_transform()
    transform:set_local_scale(Vec3(math.max(k_min_bar_scale, score * k_bar_per_kill), 0.6, 1.0))
end

local function spawn_projectile(player)
    local origin = player.entity:get_transform():get_local_position()
    local projectile = player.scene:create_entity("Projectile")
    if not projectile:is_valid() then return nil end

    local transform = projectile:get_transform()
    transform:set_local_position(Vec3(origin.x, origin.y + 1.2, 0.0))
    transform:set_local_scale(Vec3(1.0, 1.0, 1.0))

    ScriptComponent.add(projectile, "Ailu.ECS.SpriteRendererComponent")
    local sprite = projectile:get_sprite()
    if sprite == nil then return nil end
    sprite:set_sprite(player.projectile_sprite)
    sprite:set_color(Color(0.75, 1.0, 1.0, 1.0))
    sprite:set_order(20)

    ScriptComponent.add(projectile, "Ailu.ECS.RigidBody2DComponent")
    ScriptComponent.set_entity_float(projectile, "Ailu.ECS.RigidBody2DComponent", "_gravity_scale", 0.0)
    local body = projectile:get_rigid_body2d()
    if body == nil then return nil end
    body:set_fixed_rotation(true)
    body:set_velocity(Vec2(0.0, k_projectile_speed))

    ScriptComponent.add(projectile, "Ailu.ECS.Collider2DComponent")
    ScriptComponent.add_entity_box_shape(projectile, "Ailu.ECS.Collider2DComponent",
        Vec2(0.18, 0.5), false)

    gameplay.emit_event("shot", "1")
    return projectile
end

function script:on_create()
    if not input:has_action("MoveX") then
        input:load_action_asset("project://Input/M6InputActions.alasset")
        input:push_context("Gameplay")
    end

    self.projectiles = {}
    self.dead = {}
    self.score = 0

    local projectile_template = self.scene:find_entity_by_name("ProjectileTemplate")
    if projectile_template:is_valid() then
        local template_sprite = projectile_template:get_sprite()
        if template_sprite ~= nil then
            self.projectile_sprite = template_sprite:get_sprite()
        end
    end
    if self.projectile_sprite == nil or not self.projectile_sprite:is_valid() then
        self.projectile_sprite = self.entity:get_sprite():get_sprite()
    end

    update_score_bar(self.scene, self.score)

    for _, enemy_name in ipairs(k_enemy_names) do
        local enemy = self.scene:find_entity_by_name(enemy_name)
        if enemy:is_valid() then
            local sprite = enemy:get_sprite()
            if sprite ~= nil then
                sprite:set_color(Color(1.0, 0.35, 0.35, 1.0))
            end
            local collider = enemy:get_collider2d()
            if collider ~= nil then
                collider:on_collision_enter(CollisionChannel2D.WorldDynamic,
                    function(projectile, contact)
                        self:on_enemy_hit(enemy_name, projectile)
                    end)
            end
        end
    end
end

function script:on_enemy_hit(enemy_name, projectile)
    if self.dead[enemy_name] then return end
    self.dead[enemy_name] = true

    if projectile:is_valid() then
        projectile:destroy()
    end
    local enemy = self.scene:find_entity_by_name(enemy_name)
    if enemy:is_valid() then
        local sprite = enemy:get_sprite()
        if sprite ~= nil then sprite:set_visible(false) end
    end

    self.score = self.score + 1
    update_score_bar(self.scene, self.score)
    gameplay.emit_event("enemy_destroyed", enemy_name)
    gameplay.emit_event("score", tostring(self.score))
    if self.score >= #k_enemy_names then
        gameplay.emit_event("game_over", tostring(self.score))
    end
end

function script:on_update(delta_time)
    local axis = input:get_float(k_move_action)
    local transform = self.entity:get_transform()
    local position = transform:get_local_position()
    position.x = clamp(position.x + axis * k_move_speed * delta_time, -12.0, 12.0)
    transform:set_local_position(position)

    if input:is_pressed(k_fire_action) then
        local projectile = spawn_projectile(self)
        if projectile ~= nil then
            table.insert(self.projectiles, projectile)
        end
    end

    for index = #self.projectiles, 1, -1 do
        local projectile = self.projectiles[index]
        if not projectile:is_valid() then
            table.remove(self.projectiles, index)
        else
            local body = projectile:get_rigid_body2d()
            if body ~= nil then
                body:set_gravity_scale(0.0)
                body:set_velocity(Vec2(0.0, k_projectile_speed))
            end
            if projectile:get_transform():get_local_position().y > 9.0 then
                projectile:destroy()
                table.remove(self.projectiles, index)
            end
        end
    end
end

return script
