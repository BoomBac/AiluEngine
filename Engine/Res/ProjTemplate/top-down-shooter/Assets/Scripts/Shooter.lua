-- REACTOR LOCKDOWN: normal Scene / Sprite / Physics2D / Lua / GameUI sample.
local script = {}
local enemy_a = Sprite("project://Sprites/M6EnemyA.alasset")
local enemy_b = Sprite("project://Sprites/M6EnemyB.alasset")
local bullet_sprite = Sprite("project://Sprites/M6Projectile.alasset")
local hostile_sprite = Sprite("project://Sprites/M6Hostile.alasset")
local explosion_sprite = Sprite("project://Sprites/M6Explosion.alasset")
local ring_sprite = Sprite("project://Sprites/M6Ring.alasset")
local spawn_sprite = Sprite("project://Sprites/M6SpawnRing.alasset")
local pulse_audio = AudioClip("project://Audio/Pulse.alasset")
local impact_audio = AudioClip("project://Audio/Impact.alasset")
local bomb_audio = AudioClip("project://Audio/Bomb.alasset")
local wave_audio = AudioClip("project://Audio/Wave.alasset")
local function Clamp(v, lo, hi) return math.max(lo, math.min(hi, v)) end
local function Position(e) return e:get_transform():get_local_position() end
local function HitsCover(self, x, y, radius)
    for _, cover in ipairs(self._cover) do
        if math.abs(x - cover[1]) < cover[3] + radius and math.abs(y - cover[2]) < cover[4] + radius then return true end
    end
    return false
end
local function Sound(clip) audio.play_one_shot(clip, Vec3(0, 0, 0)) end
local function Rotate(e, angle) e:get_transform():set_local_rotation(Quaternion(0, 0, math.sin(angle * .5), math.cos(angle * .5))) end
local function SpriteEntity(self, name, sprite, x, y, size, order)
    local e = self.scene:create_entity(name)
    e:get_transform():set_local_position(Vec3(x, y, 0))
    e:get_transform():set_local_scale(Vec3(size, size, 1))
    ScriptComponent.add(e, "Ailu.ECS.SpriteRendererComponent")
    e:get_sprite():set_sprite(sprite)
    e:get_sprite():set_order(order or 10)
    return e
end
local function Body(e, vx, vy, radius)
    ScriptComponent.add(e, "Ailu.ECS.RigidBody2DComponent")
    ScriptComponent.set_entity_float(e, "Ailu.ECS.RigidBody2DComponent", "_gravity_scale", 0)
    e:get_rigid_body2d():set_fixed_rotation(true)
    e:get_rigid_body2d():set_velocity(Vec2(vx, vy))
    ScriptComponent.add(e, "Ailu.ECS.Collider2DComponent")
    ScriptComponent.add_entity_box_shape(e, "Ailu.ECS.Collider2DComponent", Vec2(radius * 2, radius * 2), true)
end
local function Effect(self, x, y, size, ring, enemy_spawn)
    local e = SpriteEntity(self, "ImpactFX", enemy_spawn and spawn_sprite or ring and ring_sprite or explosion_sprite, x, y, size, 40)
    table.insert(self._fx, {entity = e, age = 0, size = size})
end
local function Hud(self)
    self._text:set_text(string.format("%06d", self._score))
    self._health_text:set_text(string.format("%02d / 05", self._health))
    self._health_bar:set_value(self._health / 5)
    self._resource_text:set_text(string.format("%02d", self._bombs))
    self._chain_text:set_text("CHAIN  x" .. tostring(self._multiplier))
    self._wave_text:set_text(string.format("%s  %02d / 03", "BREACH", self._wave))
    self._target_text:set_text("HOSTILES  " .. tostring(#self._enemies))
end
local function Hurt(self)
    if self._invulnerable > 0 or self._finished then return end
    self._health, self._invulnerable, self._multiplier, self._chain = self._health - 1, 1.25, 1, 0
    local p = Position(self._player); Effect(self, p.x, p.y, 1.1, true); Sound(impact_audio)
    gameplay.emit_event("hurt", tostring(self._health))
    if self._health <= 0 then
        self._finished = true; self._center:set_text("SIGNAL LOST\nR / RETRY SECTOR")
        Effect(self, p.x, p.y, 1.8, false); self._player:get_sprite():set_visible(false)
        gameplay.emit_event("died", "enemy_projectile"); gameplay.emit_event("game_over", tostring(self._score))
    end
    Hud(self)
end
local function Kill(self, enemy)
    if not enemy.entity:is_valid() or enemy.dead then return end
    enemy.dead = true
    local p = Position(enemy.entity)
    Effect(self, p.x, p.y, .9, false); Effect(self, p.x, p.y, .7, true)
    enemy.entity:destroy()
    self._kills, self._chain = self._kills + 1, self._chain + 1
    self._multiplier, self._chain_time = math.min(8, 1 + math.floor(self._chain / 3)), 4
    self._score = self._score + (enemy.kind == 2 and 180 or 100) * self._multiplier
    if self._kills % 10 == 0 then self._bombs = math.min(4, self._bombs + 1); gameplay.emit_event("nova_recharged", tostring(self._bombs)) end
    Sound(impact_audio); gameplay.emit_event("enemy_destroyed", enemy.name); gameplay.emit_event("score", tostring(self._kills))
end
local function Enemy(self, index, wave)
    local kind = index % 3 == 0 and 2 or 1
    local gate_index = (index - 1) % 4 + 1
    local gate = Position(self.scene:find_entity_by_name("Spawn Gate " .. gate_index))
    local x, y = gate.x, gate.y
    if gate_index <= 2 then y = y - 3 + (math.floor((index - 1) / 4) % 4) * 2
    else x = x - 6 + (math.floor((index - 1) / 4) % 4) * 4 end
    local name = index == 1 and "Enemy A" or index == 2 and "Enemy B" or "Raider " .. wave .. ":" .. index
    local e = SpriteEntity(self, name, kind == 2 and enemy_b or enemy_a, x, y, 1, 12)
    Body(e, 0, 0, .45)
    local hp = kind == 2 and 4 or 2
    table.insert(self._enemies, {entity = e, name = name, kind = kind, health = hp, fire = .8 + index * .22, dead = false})
    Effect(self, x, y, .8, true, true)
end
local function Wave(self)
    self._wave, self._wave_time, self._intermission = self._wave + 1, 0, 0
    if self._wave > 3 then
        self._wave, self._finished = 3, true
        self._center:set_text("REACTOR SECURED\nR / NEW DEPLOYMENT")
        Sound(wave_audio); gameplay.emit_event("victory", tostring(self._score)); gameplay.emit_event("game_over", tostring(self._score)); return
    end
    local count = 3 + self._wave * 3
    for index = 1, count do Enemy(self, index, self._wave) end
    self._sector_text:set_text("BREACH / WAVE " .. self._wave .. " / HOSTILES ENTERING")
    self._banner = .85; Sound(wave_audio); gameplay.emit_event("wave_started", tostring(self._wave))
    Hud(self)
end
local function Shot(self, x, y, dx, dy, hostile)
    local e = SpriteEntity(self, hostile and "EnemyProjectile" or "Projectile", hostile and hostile_sprite or bullet_sprite, x, y, 1, 25)
    Rotate(e, math.atan(dy, dx) - math.pi * .5)
    local speed = hostile and 4.5 or 19
    Body(e, dx * speed, dy * speed, .12)
    table.insert(self._projectiles, {entity = e, hostile = hostile, last_x = x, last_y = y, vx = dx * speed, vy = dy * speed, life = 0})
end
local function DistanceToSegment(x, y, ax, ay, bx, by)
    local dx, dy = bx - ax, by - ay
    local t = Clamp(((x - ax) * dx + (y - ay) * dy) / math.max(.00001, dx * dx + dy * dy), 0, 1)
    return math.sqrt((x - ax - t * dx)^2 + (y - ay - t * dy)^2)
end
local function Reset(self, report)
    for _, list in ipairs({self._enemies or {}, self._projectiles or {}, self._fx or {}}) do
        for _, item in ipairs(list) do if item.entity:is_valid() then item.entity:destroy() end end
    end
    self._enemies, self._projectiles, self._fx = {}, {}, {}
    self._health, self._bombs, self._score, self._kills = 5, 3, 0, 0
    self._multiplier, self._chain, self._chain_time = 1, 0, 0
    self._wave, self._wave_time, self._intermission = 0, 0, 0
    self._finished, self._invulnerable, self._fire, self._banner = false, 1.5, 0, 0
    self._aim_x, self._aim_y = 0, 1
    self._center:set_text("")
    self._player:get_transform():set_local_position(Vec3(0, -4.6, 0))
    self._player:get_rigid_body2d():set_velocity(Vec2(0, 0)); self._player:get_sprite():set_visible(true); Rotate(self._player, 0)
    Wave(self)
    if report then gameplay.emit_event("restart", "health=5,score=0") end
end
function script:on_create()
    if not input:has_action("MoveX") then
        input:load_action_asset("project://Input/SampleInput.alasset"); input:push_context("Gameplay")
    end
    self._player = self.scene:find_entity_by_name("Player")
    self._hud = ui.get_scene_hud(); self._hud:set_blocking(false)
    ui.set_reference_resolution(1280, 720); ui.set_scale_mode("scale_with_screen_size", .5)
    self._text, self._wave_text, self._center = self._hud:find_text("StatusText"), self._hud:find_text("WaveText"), self._hud:find_text("CenterText")
    self._health_text, self._resource_text = self._hud:find_text("HealthText"), self._hud:find_text("ResourceText")
    self._chain_text, self._target_text = self._hud:find_text("ChainText"), self._hud:find_text("TargetText")
    self._health_bar = self._hud:find_progress_bar("HealthBar")
    self._sector_text = self._hud:find_text("SectorLabel")
    self._cover = {}
    for index = 1, 4 do
        local stack = self.scene:find_entity_by_name("Coolant Stack " .. index):get_transform()
        local p, scale = stack:get_local_position(), stack:get_local_scale()
        table.insert(self._cover, {p.x, p.y, 1.05 * scale.x, .81 * scale.y})
    end
    Reset(self, false); gameplay.emit_event("hud_ready", self._text:get_text())
end
function script:on_update(delta_time)
    local dt = math.min(delta_time, .1)
    if input:is_pressed("Restart") then Reset(self, true); return end
    for index = #self._fx, 1, -1 do
        local f = self._fx[index]; f.age = f.age + dt
        if f.age > .55 then f.entity:destroy(); table.remove(self._fx, index)
        else
            local size = f.size * (.45 + f.age * 2.5)
            f.entity:get_transform():set_local_scale(Vec3(size, size, 1)); f.entity:get_sprite():set_color(Color(1, 1, 1, 1 - f.age / .55))
        end
    end
    if self._finished then
        self._player:get_rigid_body2d():set_velocity(Vec2(0, 0))
        for _, enemy in ipairs(self._enemies) do
            if enemy.entity:is_valid() then enemy.entity:get_rigid_body2d():set_velocity(Vec2(0, 0)) end
        end
        for _, bullet in ipairs(self._projectiles) do if bullet.entity:is_valid() then bullet.entity:destroy() end end
        self._projectiles = {}
        return
    end
    self._wave_time, self._invulnerable = self._wave_time + dt, math.max(0, self._invulnerable - dt)
    self._player:get_sprite():set_color(Color(1, 1, 1, self._invulnerable > 0 and (.45 + .55 * math.abs(math.sin(self._invulnerable * 18))) or 1))
    self._chain_time = self._chain_time - dt
    if self._chain_time < 0 then self._chain, self._multiplier = 0, 1 end
    self._banner = math.max(0, self._banner - dt)
    if self._banner == 0 then self._sector_text:set_text("CONTAINMENT / SECTOR C") end
    local p = Position(self._player)
    local mx, my = input:get_float("MoveX"), input:get_float("MoveY")
    local length, speed = math.max(1, math.sqrt(mx * mx + my * my)), input:is_down("Focus") and 3 or 6.5
    if HitsCover(self, p.x + mx / length * speed * dt, p.y, .35) then mx = 0 end
    if HitsCover(self, p.x, p.y + my / length * speed * dt, .35) then my = 0 end
    self._player:get_rigid_body2d():set_velocity(Vec2(mx / length * speed, my / length * speed))
    p.x, p.y = Clamp(p.x, -10.6, 10.6), Clamp(p.y, -5.5, 4.8)
    self._player:get_transform():set_local_position(p)
    local ax, ay = input:get_float("AimX"), input:get_float("AimY")
    if math.abs(ax) + math.abs(ay) < .15 and input:is_down("MouseAim") and input:has_screen_position() then
        local mouse, screen = input:screen_position(), camera:world_to_screen(p)
        ax, ay = mouse.x - screen.x, screen.y - mouse.y
    end
    local aiming = math.abs(ax) + math.abs(ay) > .1
    if aiming then
        local l = math.sqrt(ax * ax + ay * ay); self._aim_x, self._aim_y = ax / l, ay / l
        Rotate(self._player, math.atan(self._aim_y, self._aim_x) - math.pi * .5)
    end
    self._fire = self._fire - dt
    if (input:is_down("Fire") or (aiming)) and self._fire <= 0 then
        self._fire = .16
        local dx, dy = self._aim_x, self._aim_y
        Shot(self, p.x + dx * .75, p.y + dy * .75, dx, dy, false)
        Sound(pulse_audio); gameplay.emit_event("shot", "1")
    end
    if input:is_pressed("Bomb") and self._bombs > 0 then
        self._bombs, self._invulnerable = self._bombs - 1, 1
        Effect(self, p.x, p.y, 4, true); Sound(bomb_audio)
        for _, b in ipairs(self._projectiles) do if b.hostile and b.entity:is_valid() then b.entity:destroy() end end
        for _, enemy in ipairs(self._enemies) do
            local ep = Position(enemy.entity)
            if not enemy.dead and math.sqrt((ep.x - p.x)^2 + (ep.y - p.y)^2) < 4.6 then
                enemy.health = enemy.health - 5; if enemy.health <= 0 then Kill(self, enemy) end
            end
        end
        gameplay.emit_event("bomb", tostring(self._bombs))
    end
    for index = #self._enemies, 1, -1 do
        local enemy = self._enemies[index]
        if enemy.dead or not enemy.entity:is_valid() then table.remove(self._enemies, index)
        else
            local ep = Position(enemy.entity)
            ep.x, ep.y = Clamp(ep.x, -10.5, 10.5), Clamp(ep.y, -5, 5)
            enemy.entity:get_transform():set_local_position(ep)
            local vx, vy
            local dx, dy = p.x - ep.x, p.y - ep.y
            local d = math.max(.01, math.sqrt(dx * dx + dy * dy))
            local approach = enemy.kind == 2 and (d < 4 and -1 or d > 5 and 1 or 0) or 1
            vx, vy = dx / d * approach * (1.5 + self._wave * .2), dy / d * approach * (1.5 + self._wave * .2)
            if enemy.kind == 2 then vx, vy = vx - dy / d, vy + dx / d end
            -- Navigate around the four raised coolant stacks through the central cross corridor.
            if HitsCover(self, ep.x + vx * .45, ep.y + vy * .45, .45) then
                local tx, ty = p.x, p.y
                for _, cover in ipairs(self._cover) do
                    if math.abs(ep.x - cover[1]) < cover[3] + 1.7 and math.abs(ep.y - cover[2]) < cover[4] + 1.7 then
                        tx = cover[1] + (ep.x < cover[1] and -1 or 1) * (cover[3] + .8)
                        ty = cover[2] + (p.y < cover[2] and -1 or 1) * (cover[4] + .8)
                        break
                    end
                end
                local nx, ny = tx - ep.x, ty - ep.y
                local nd = math.max(.01, math.sqrt(nx * nx + ny * ny)); vx, vy = nx / nd * 2, ny / nd * 2
            end
            Rotate(enemy.entity, math.atan(dy, dx) - math.pi * .5)
            enemy.entity:get_rigid_body2d():set_velocity(Vec2(vx, vy))
            enemy.fire = enemy.fire - dt
            if enemy.fire < 0 then
                enemy.fire = 2.6 - self._wave * .25
                local dx, dy = p.x - ep.x, p.y - ep.y
                local angle, count = math.atan(dy, dx), enemy.kind == 2 and 3 or 1
                for n = 1, count do local a = angle + (n - (count + 1) * .5) * .2; Shot(self, ep.x, ep.y - .4, math.cos(a), math.sin(a), true) end
            end
            if math.abs(ep.x - p.x) < .65 and math.abs(ep.y - p.y) < .65 then Hurt(self) end
        end
    end
    for index = #self._projectiles, 1, -1 do
        local b = self._projectiles[index]
        if not b.entity:is_valid() then table.remove(self._projectiles, index)
        else
            -- Collider creation can rebuild a native body after the spawn callback; keep the intended velocity authoritative.
            b.entity:get_rigid_body2d():set_velocity(Vec2(b.vx, b.vy))
            local bp = Position(b.entity); b.life = b.life + dt
            local remove = math.abs(bp.x) > 12 or math.abs(bp.y) > 7 or b.life > 7 or HitsCover(self, bp.x, bp.y, .07)
            if not remove and b.hostile then
                if DistanceToSegment(p.x, p.y, b.last_x, b.last_y, bp.x, bp.y) < .38 then Hurt(self); remove = true end
            elseif not remove then
                for _, enemy in ipairs(self._enemies) do
                    if not enemy.dead then
                        local ep = Position(enemy.entity)
                        if DistanceToSegment(ep.x, ep.y, b.last_x, b.last_y, bp.x, bp.y) < .65 then
                            enemy.health = enemy.health - 1; Effect(self, bp.x, bp.y, .35, false); remove = true
                            if enemy.health <= 0 then Kill(self, enemy) end
                            break
                        end
                    end
                end
            end
            b.last_x, b.last_y = bp.x, bp.y
            if remove then b.entity:destroy(); table.remove(self._projectiles, index) end
        end
    end
    if #self._enemies == 0 then
        self._intermission = self._intermission + dt
        if self._intermission > 1.8 then self._health = math.min(5, self._health + 1); gameplay.emit_event("wave_cleared", tostring(self._wave)); Wave(self) end
    end
    Hud(self)
end
return script
