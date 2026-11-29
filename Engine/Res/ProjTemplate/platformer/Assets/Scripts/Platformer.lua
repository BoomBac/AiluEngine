local script = {}

local jump_clip = AudioClip("project://Audio/jump.alasset")
local air_jump_clip = AudioClip("project://Audio/air_jump.alasset")
local collect_clip = AudioClip("project://Audio/collect.alasset")
local checkpoint_clip = AudioClip("project://Audio/checkpoint.alasset")
local hurt_clip = AudioClip("project://Audio/hurt.alasset")
local restart_clip = AudioClip("project://Audio/restart.alasset")
local victory_clip = AudioClip("project://Audio/victory.alasset")
local kSounds = {
    jump = jump_clip, air_jump = air_jump_clip, collect = collect_clip, checkpoint = checkpoint_clip,
    hurt = hurt_clip, restart = restart_clip, victory = victory_clip
}


local hero_idle = Sprite("project://Sprites/Player.alasset")
local hero_walk1 = Sprite("project://Sprites/player_walk1.alasset")
local hero_walk2 = Sprite("project://Sprites/player_walk2.alasset")
local kWalkFrames = {hero_idle, hero_walk1, hero_idle, hero_walk2}

local kMoveSpeed, kJumpSpeed = 4.6, 6.8
local kShardCount, kRequiredShards = 13, 6

local function Sound(name)
    local played = audio.play_one_shot(kSounds[name], Vec3(0.0, 0.0, 0.0))
    gameplay.emit_event("adventure_audio", name .. (played and ":played" or ":unavailable"))
end

local function UpdateHud(self)
    local stage = self._checkpoint == 0 and "01 / THE DEPARTURE" or (self._checkpoint == 1 and "02 / SKY GARDENS" or "03 / THE LAST BEACON")
    self._title:set_text("LANTERNFALL    /    " .. stage)
    self._progress:set_text("LIGHT SHARDS  " .. tostring(self._shards) .. " / 13    |    NEED 6")
    local text = ""
    if self._won then
        text = "BEACON LIT  /  " .. tostring(self._shards) .. "/13 shards  /  R to play again"
    elseif self._dead then
        text = "Thorns claimed this try.  R returns to your lantern."
    elseif self._notice_time > 0 then
        text = self._notice
    end
    self._text:set_text(text)
    self._hint_panel:set_visible(text ~= "")
end

local function Notice(self, text)
    self._notice, self._notice_time = text, 4.0
    UpdateHud(self)
end

local function IsGrounded(self)
    local position = self._player:get_transform():get_local_position()
    local hits = physics2d.overlap_box(Vec2(position.x, position.y - 0.54), Vec2(0.44, 0.13), 0.0, 0xffffffff)
    for _, hit in ipairs(hits) do
        local other = hit:get_entity()
        if other:is_valid() then
            local name = other:get_name()
            if name == "Ground" or name == "Raised Platform" or string.sub(name, 1, 6) == "Island" then return true end
        end
    end
    return false
end

local function RespawnPlayer(self, fresh)
    local old = self._player
    local sprite, color = old:get_sprite():get_sprite(), old:get_sprite():get_color()
    old:set_name("Retired Player")
    old:destroy()
    local player = self.scene:create_entity("Player")
    local spawn_x, spawn_y = 0.0, 0.6
    if not fresh and self._checkpoint == 1 then spawn_x, spawn_y = 15.0, 1.65 end
    if not fresh and self._checkpoint == 2 then spawn_x, spawn_y = 30.0, 1.65 end
    player:get_transform():set_local_position(Vec3(spawn_x, spawn_y, 0.0))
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
    self._player, self._dead, self._won, self._airborne = player, false, false, false
    self._jumps, self._coyote, self._buffer = 0, 0.0, 0.0
    if fresh then
        self._checkpoint, self._shards = 0, 0
        for _, shard in ipairs(self._collectibles) do shard.taken = false; shard.entity:get_sprite():set_visible(true) end
    end
    Sound("restart")
    Notice(self, fresh and "Follow the shards.  Tap SPACE again in the air." or "Lantern restored.  Your shards are safe.")
    gameplay.emit_event("restart", "spawn")
end

function script:on_create()
    self._player = self.scene:find_entity_by_name("Player")
    self._camera = self.scene:find_entity_by_name("Sample Camera")
    if not input:has_action("MoveX") then input:load_action_asset("project://Input/SampleInput.alasset"); input:push_context("Gameplay") end
    self._dead, self._won, self._airborne = false, false, false
    self._checkpoint, self._shards, self._jumps, self._time = 0, 0, 0, 0.0
    self._coyote, self._buffer, self._notice_time = 0.0, 0.0, 0.0
    self._hud = ui.get_scene_hud()
    if not self._hud:is_valid() then error("Lanternfall HUD missing") end
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280.0, 720.0)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._text, self._title, self._progress = self._hud:find_text("StatusText"), self._hud:find_text("TitleText"), self._hud:find_text("ProgressText")
    self._hint_panel = self._hud:find_image("HintPanel")
    self._walk_frame = 0
    self._collectibles = {}
    for index = 1, kShardCount do
        local entity = self.scene:find_entity_by_name("Shard" .. tostring(index))
        local p = entity:get_transform():get_local_position()
        self._collectibles[index] = {entity = entity, x = p.x, y = p.y, taken = false}
    end
    Notice(self, "A/D move  |  SPACE jump  |  tap again for air jump")
    gameplay.emit_event("hud_ready", self._text:get_text())
end

function script:on_update(delta_time)
    local dt = math.min(delta_time, 0.05)
    self._time = self._time + dt
    self._notice_time = math.max(0.0, self._notice_time - dt)
    if input:is_pressed("Restart") then RespawnPlayer(self, self._won); return end
    local body = self._player:get_rigid_body2d()
    if self._dead or self._won then body:set_velocity(Vec2(0.0, 0.0)); UpdateHud(self); return end
    local position = self._player:get_transform():get_local_position()
    local velocity = body:get_velocity()
    local grounded = IsGrounded(self) and velocity.y <= 0.2
    if grounded then
        self._coyote, self._jumps = 0.13, 0
        if self._airborne then self._airborne = false; gameplay.emit_event("landed", "ground") end
    else
        self._coyote = math.max(0.0, self._coyote - dt)
    end
    if input:is_pressed("Jump") then self._buffer = 0.14 else self._buffer = math.max(0.0, self._buffer - dt) end
    local direction = input:get_float("MoveX")
    velocity.x = velocity.x + (direction * kMoveSpeed - velocity.x) * math.min(1.0, dt * (grounded and 22.0 or 13.0))
    if math.abs(direction) > 0.1 then self._player:get_sprite():set_flip_x(direction < 0.0) end
    if self._buffer > 0.0 and (self._coyote > 0.0 or self._jumps < 2) then
        if self._coyote > 0.0 then self._jumps = 1 else self._jumps = 2 end
        velocity.y = kJumpSpeed
        self._buffer, self._coyote, self._airborne = 0.0, 0.0, true
        Sound(self._jumps == 1 and "jump" or "air_jump")
        gameplay.emit_event("jumped", tostring(self._jumps))
        if self._jumps == 2 then gameplay.emit_event("double_jump", "air") end
    end
    body:set_velocity(velocity)
    local frame = grounded and math.abs(direction) > 0.1 and math.floor(self._time*11.0)%4+1 or 1
    if frame ~= self._walk_frame then self._player:get_sprite():set_sprite(kWalkFrames[frame]); self._walk_frame = frame end
    local bob = grounded and math.abs(direction) > 0.1 and math.sin(self._time*18.0)*0.035 or 0.0
    local stretch = not grounded and velocity.y > 0.0 and 0.045 or bob
    self._player:get_transform():set_local_scale(Vec3(1.0-stretch*0.5, 1.0+stretch, 1.0))
    if position.y < -1.0 or position.x < -5.0 then
        self._dead = true
        body:set_velocity(Vec2(0.0, 0.0))
        Sound("hurt")
        gameplay.emit_event("died", "hazard")
    end
    if position.x >= 14.5 and self._checkpoint < 1 and position.y >= 1.3 then
        self._checkpoint = 1
        Sound("checkpoint")
        Notice(self, "Lantern saved.  R returns here.  High paths hold extra shards.")
        gameplay.emit_event("checkpoint", "1")
    end
    if position.x >= 29.5 and self._checkpoint < 2 and position.y >= 1.3 then
        self._checkpoint = 2
        Sound("checkpoint")
        Notice(self, "Last beacon ahead.  Gather 6 shards, then head right.")
        gameplay.emit_event("checkpoint", "2")
    end
    for index, shard in ipairs(self._collectibles) do
        if not shard.taken then
            local bob = math.sin(self._time * 2.8 + index) * 0.10
            shard.entity:get_transform():set_local_position(Vec3(shard.x, shard.y + bob, -0.1))
            if math.abs(position.x - shard.x) < 0.60 and math.abs(position.y - shard.y) < 0.72 then
                shard.taken, self._shards = true, self._shards + 1
                shard.entity:get_sprite():set_visible(false)
                Sound("collect")
                gameplay.emit_event("collectible", tostring(self._shards))
                if self._shards == kRequiredShards then Notice(self, "Light gathered.  Reach the final beacon.") end
            end
        end
    end
    if position.x > 46.0 and position.y > 3.0 and grounded then
        if self._shards >= kRequiredShards then
            self._won = true
            self.scene:find_entity_by_name("Goal"):get_sprite():set_color(Color(1.0, 1.0, 0.75, 1.0))
            Sound("victory")
            gameplay.emit_event("goal_reached", "beacon")
            gameplay.emit_event("won", tostring(self._shards))
        elseif self._notice_time <= 0.0 then Notice(self, "The beacon needs 6 shards.  Explore the nearby ledges.") end
    end
    local camera = self._camera:get_transform()
    local camera_position = camera:get_local_position()
    camera_position.x = camera_position.x + (math.max(3.0, math.min(41.0, position.x + 2.0)) - camera_position.x) * math.min(1.0, dt * 5.0)
    -- Keep the lower route and its thorns in the original framing. Track the
    -- physics body's height only above it; visual squash/stretch does not steer the camera.
    local target_y = math.max(2.0, math.min(4.8, position.y-0.5))
    if math.abs(target_y-camera_position.y) > 0.04 then
        local follow_speed = target_y > camera_position.y and 8.0 or 4.0
        camera_position.y = camera_position.y + (target_y-camera_position.y)*math.min(1.0, dt*follow_speed)
    end
    camera:set_local_position(camera_position)
    UpdateHud(self)
end

return script
