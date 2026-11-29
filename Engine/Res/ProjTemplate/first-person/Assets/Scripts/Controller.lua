local script = {}
local kSpeed = 3.0
local kTurnSpeed = 60.0
local kMouseSensitivity = 0.12
local kPulse = AudioClip("project://Audio/Pulse.alasset")
local kScatter = AudioClip("project://Audio/Scatter.alasset")
local kHit = AudioClip("project://Audio/Hit.alasset")
local kDamage = AudioClip("project://Audio/Damage.alasset")
local kSwitch = AudioClip("project://Audio/Switch.alasset")
local kVictory = AudioClip("project://Audio/Victory.alasset")
local kStarts = {{-5, 2, 5}, {5, 2, 9}, {-5, 2, 14}, {4, 2.3, 15}, {-1, 2.8, 10}, {2, 2.8, 6}}
local kWeapons = {{name = "PULSE CARBINE", capacity = 24, interval = 0.16, reload = 1.15},
    {name = "SCATTER CANNON", capacity = 6, interval = 0.72, reload = 1.7}}
local kWeaponParts = {
    {name="WeaponCarbine",depth=.65,up=-.20}, {name="WeaponScatter",depth=.65,up=-.20}
}

local function Position(entity, x, y, z)
    entity:get_transform():set_local_position(Vec3(x, y, z))
end

local function Sound(self, clip, label)
    local played = audio.play_one_shot(clip, self._camera:get_position())
    gameplay.emit_event("audio_feedback", label .. " played=" .. tostring(played))
end

local function UpdateHud(self)
    local weapon = kWeapons[self._weapon]
    local status = self._paused and "PAUSED  /  Enter resume   Esc release mouse   R restart" or
        "WASD / Shift move  LMB / Space fire  1/2 weapon  F reload  R retry  Esc pause"
    if self._result_state=="victory" or self._result_state=="defeat" then status="R / PLAY AGAIN" end
    self._text:set_text(status)
    self._stats:set_text(string.format("%03d  SHIELD     %02d / %02d  %s%s", self._health, self._ammo[self._weapon], weapon.capacity,
        weapon.name, self._reload > 0 and "   / RELOADING" or ""))
    local objective = "ACTIVATE CONSOLE [E]  /  TEAL RAMP = HIGH ROUTE"
    if self._interacted then objective = string.format("WAVE %d/3  /  DRONES %d/6  /  %.0fs  /  TEAL RAMP = HIGH ROUTE",self._wave,self._kills,150-self._elapsed) end
    self._objective:set_text(objective)
    self._result:set_text(self._result_state == "victory" and "REACTOR SECURED\nR / PLAY AGAIN" or
        (self._result_state == "defeat" and "SHIELD DEPLETED\nR / TRY AGAIN" or ""))
end

local function SetPaused(self, paused)
    self._paused = paused
    input:set_relative_mouse_mode(not paused)
    physics3d.set_velocity(self._body, Vec3(0, 0, 0), Vec3(0, 0, 0))
    UpdateHud(self)
end

local function MoveDrone(drone)
    if not drone.active then
        for _, entity in ipairs({drone.body,drone.eye,drone.left,drone.right}) do Position(entity,0,-30,0) end
        return
    end
    Position(drone.body, drone.x, drone.y, drone.z)
    Position(drone.eye, drone.x, drone.y, drone.z - 0.43)
    Position(drone.left, drone.x - 0.65, drone.y, drone.z)
    Position(drone.right, drone.x + 0.65, drone.y, drone.z)
end

local function ActivateWave(self)
    for i=(self._wave-1)*2+1,self._wave*2 do
        local drone=self._drones[i]
        drone.active=true
        MoveDrone(drone)
        gameplay.emit_event("enemy_activated",tostring(i))
    end
end

local function Reset(self, teleport)
    -- Script on_create precedes Jolt's first body synchronization. Authored spawn already supplies this initial pose.
    if teleport then physics3d.teleport(self._body, Vec3(0, 0.75, -4), Quaternion(0, 0, 0, 1), true) end
    self._yaw, self._pitch, self._health, self._kills, self._wave = 0, 0, 100, 0, 1
    self._elapsed, self._time, self._cooldown, self._reload, self._feedback_time, self._flash = 0, 0, 0, 0, 0, 0
    self._weapon, self._ammo, self._result_state = 1, {24, 6}, "playing"
    self._interacted, self._wall_contact = false, false
    self._upper_route=false
    Position(self._indicator, -2, 1, -0.7)
    self._feedback:set_text("")
    self._crosshair:set_text("+")
    for i, drone in ipairs(self._drones) do
        local start = kStarts[i]
        drone.active=false
        drone.hp, drone.x, drone.y, drone.z, drone.cooldown, drone.bolt = 5, start[1], start[2], start[3], 1.5 + i * 0.4, nil
        MoveDrone(drone)
        Position(drone.projectile, 0, -30, 0)
    end
    for i, pickup in ipairs(self._pickups) do
        pickup.used = false
        Position(pickup.box, pickup.x, 0.35, pickup.z)
        Position(pickup.cross, pickup.x, 0.62, pickup.z)
    end
    Position(self._impact, 0, -30, 0)
    UpdateHud(self)
    gameplay.emit_event("arena_reset", "shield=100 ammo=24,6 drones=6")
end

local function Finish(self, result)
    self._result_state = result
    SetPaused(self, true)
    Sound(self, result == "victory" and kVictory or kDamage, result)
    gameplay.emit_event(result, string.format("kills=%d shield=%d elapsed=%.2f", self._kills, self._health, self._elapsed))
end

local function Damage(self, amount)
    if self._result_state ~= "playing" then return end
    self._health = math.max(0, self._health - amount)
    self._feedback_time = 0.45
    self._feedback:set_text("INCOMING / TAKE COVER")
    Sound(self, kDamage, "damage")
    gameplay.emit_event("player_damaged", tostring(self._health))
    if self._health <= 0 then Finish(self, "defeat") end
end

local function Direction(yaw, pitch)
    return math.sin(yaw) * math.cos(pitch), -math.sin(pitch), math.cos(yaw) * math.cos(pitch)
end

local function Shot(self, yaw, pitch)
    local origin = self._camera:get_position()
    local dx, dy, dz = Direction(yaw, pitch)
    local wall = physics3d.raycast(self._body, origin, Vec3(dx, dy, dz), 40, 3, false, true)
    local distance, target = wall.hit and wall.distance or 40, nil
    for i, drone in ipairs(self._drones) do
        if drone.active and drone.hp > 0 then
            local vx, vy, vz = drone.x-origin.x, drone.y-origin.y, drone.z-origin.z
            local along = vx*dx + vy*dy + vz*dz
            local perpendicular = vx*vx+vy*vy+vz*vz-along*along
            if along > 0 and along < distance and perpendicular < 0.48 then distance, target = along, drone end
        end
    end
    Position(self._impact, origin.x+dx*distance, origin.y+dy*distance, origin.z+dz*distance)
    if target then
        target.hp = target.hp - 1
        self._feedback_time = 0.18
        self._feedback:set_text(target.hp <= 0 and "DRONE DISABLED" or "HIT CONFIRMED")
        self._crosshair:set_text("x")
        Sound(self, kHit, "hit")
        gameplay.emit_event("enemy_hit", "hp=" .. tostring(target.hp))
        if target.hp <= 0 then
            self._kills = self._kills + 1
            target.active = false
            target.y = -30
            MoveDrone(target)
            gameplay.emit_event("enemy_defeated", tostring(self._kills))
        end
    end
end

local function Fire(self)
    if self._cooldown > 0 or self._reload > 0 then return end
    local weapon = kWeapons[self._weapon]
    if self._ammo[self._weapon] <= 0 then
        self._reload = weapon.reload
        gameplay.emit_event("reload_started", weapon.name)
        return
    end
    self._ammo[self._weapon] = self._ammo[self._weapon] - 1
    self._cooldown, self._flash = weapon.interval, 0.075
    local yaw, pitch = self._yaw * math.pi / 180, self._pitch * math.pi / 180
    if self._weapon == 1 then Shot(self, yaw, pitch) else
        for _, spread in ipairs({{0,0},{-.042,-.022},{.042,-.022},{-.022,.037},{.022,.037}}) do
            Shot(self, yaw+spread[1], pitch+spread[2])
        end
    end
    Sound(self, self._weapon == 1 and kPulse or kScatter, weapon.name)
    gameplay.emit_event("weapon_fired", weapon.name .. " ammo=" .. tostring(self._ammo[self._weapon]))
end

local function Observe(self)
    if not gameplay.has_event_sink() then return end
    self._frame = (self._frame or 0) + 1
    local p = self._player:get_transform():get_local_position()
    gameplay.emit_event("first_person_state", string.format(
        "frame=%d state=%s active=%s requested=%s mx=%.5f my=%.5f yaw=%.5f pitch=%.5f x=%.5f z=%.5f y=%.5f",
        self._frame, self._paused and "paused" or "playing", tostring(input:is_relative_mouse_mode()),
        tostring(input:is_relative_mouse_mode_requested()), input:get_float("LookX"), input:get_float("LookY"), self._yaw, self._pitch, p.x, p.z,p.y))
end

function script:on_create()
    if not input:has_action("MoveForward") then
        input:load_action_asset("project://Input/SampleInput.alasset")
        input:push_context("Gameplay")
    end
    self._player = self.scene:find_entity_by_name("Player")
    self._indicator = self.scene:find_entity_by_name("Indicator")
    self._body = physics3d.body(self._player)
    self._camera = self.scene:get_main_camera()
    self._hud = ui.get_scene_hud()
    if not self._body:is_valid() or not self._camera:is_valid() or not self._hud:is_valid() then error("Arena requires Player/camera/HUD") end
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280, 720)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._text = self._hud:find_text("StatusText")
    self._stats = self._hud:find_text("StatsText")
    self._objective = self._hud:find_text("ObjectiveText")
    self._feedback = self._hud:find_text("FeedbackText")
    self._crosshair = self._hud:find_text("CrosshairText")
    self._result = self._hud:find_text("ResultText")
    self._impact = self.scene:find_entity_by_name("ImpactSpark")
    self._muzzle = self.scene:find_entity_by_name("MuzzleFlash")
    self._weapon_light = self.scene:find_entity_by_name("Weapon worklight")
    self._weapon_parts = {}
    for _, part in ipairs(kWeaponParts) do
        table.insert(self._weapon_parts, self.scene:find_entity_by_name(part.name))
    end
    self._drones = {}
    for i = 1, 6 do
        table.insert(self._drones, {body = self.scene:find_entity_by_name("Drone" .. i), eye = self.scene:find_entity_by_name("DroneEye" .. i),
            left = self.scene:find_entity_by_name("DroneWingL" .. i), right = self.scene:find_entity_by_name("DroneWingR" .. i),
            projectile = self.scene:find_entity_by_name("DroneBolt" .. i)})
    end
    self._pickups = {}
    for i = 1, 3 do
        table.insert(self._pickups, {box = self.scene:find_entity_by_name("MedKit" .. i), cross = self.scene:find_entity_by_name("MedCross" .. i),
            x = i == 1 and -7 or (i == 2 and 7 or 0), z = i == 3 and 10 or 4})
    end
    self._paused = not input:set_relative_mouse_mode(true)
    Reset(self, false)
    self._camera:set_position(Vec3(0,1.4,-4))
    Position(self._weapon_parts[1],.23,1.18,-3.35)
    Position(self._weapon_parts[2],.23,1.18,-3.08)
    Position(self._weapon_parts[2],0,-30,0)
    gameplay.emit_event("hud_ready", self._text:get_text())
    self._contact_token = physics3d.on_contact(self._body, function(kind, other, normal, point, trigger)
        if kind == "begin" and not trigger and math.abs(normal.z) > 0.5 and not self._wall_contact then
            self._wall_contact = true
            gameplay.emit_event("wall_contact", "3D")
        end
    end)
end

local function UpdateEnemies(self, delta_time, player)
    for i, drone in ipairs(self._drones) do
        if drone.active and drone.hp > 0 then
            local start = kStarts[i]
            drone.x = start[1] + math.sin(self._time*0.6+i)*1.2
            drone.z = start[3] + math.cos(self._time*0.45+i)*1.0
            drone.y = start[2] + math.sin(self._time*1.6+i)*0.18
            MoveDrone(drone)
            drone.cooldown = drone.cooldown-delta_time
            -- A visible warm-up eye grows during the final half second before firing.
            local telegraph = drone.cooldown < 0.55 and 1.65 or 1
            drone.eye:get_transform():set_local_scale(Vec3(.48*telegraph,.14*telegraph,.12))
            if drone.cooldown <= 0 and not drone.bolt then
                local dx, dy, dz = player.x-drone.x, player.y+.55-drone.y, player.z-drone.z
                local length = math.sqrt(dx*dx+dy*dy+dz*dz)
                local wall = physics3d.raycast(self._body, Vec3(drone.x,drone.y,drone.z), Vec3(dx/length,dy/length,dz/length), length, 3, false, true)
                if not wall.hit then
                    drone.bolt = {x=drone.x,y=drone.y,z=drone.z,dx=dx/length,dy=dy/length,dz=dz/length,life=4}
                    gameplay.emit_event("enemy_fired", tostring(i))
                end
                drone.cooldown = 2.3 + i*.12
            end
        end
        local bolt = drone.bolt
        if bolt then
            local step = delta_time*7
            local wall = physics3d.raycast(self._body, Vec3(bolt.x,bolt.y,bolt.z), Vec3(bolt.dx,bolt.dy,bolt.dz), step, 3, false, true)
            bolt.x,bolt.y,bolt.z = bolt.x+bolt.dx*step,bolt.y+bolt.dy*step,bolt.z+bolt.dz*step
            bolt.life = bolt.life-delta_time
            Position(drone.projectile,bolt.x,bolt.y,bolt.z)
            local dx,dy,dz = bolt.x-player.x,bolt.y-player.y-.45,bolt.z-player.z
            if dx*dx+dy*dy+dz*dz < .48 then
                Damage(self, 12)
                bolt.life = 0
            end
            if wall.hit or bolt.life <= 0 then drone.bolt = nil; Position(drone.projectile,0,-30,0) end
        end
    end
end

local function UpdateWeapon(self, angle, pitch, position)
    local fx,fy,fz = Direction(angle,pitch)
    local rx,rz = math.cos(angle),-math.sin(angle)
    local ux,uy,uz = math.sin(angle)*math.sin(pitch),math.cos(pitch),math.cos(angle)*math.sin(pitch)
    local recoil = self._flash > 0 and .08 or 0
    local bob = math.sin(self._time*8)*.008
    local rotation = Quaternion(math.cos(angle*.5)*math.sin(pitch*.5),math.sin(angle*.5)*math.cos(pitch*.5),
        -math.sin(angle*.5)*math.sin(pitch*.5),math.cos(angle*.5)*math.cos(pitch*.5))
    for i, part in ipairs(self._weapon_parts) do
        local depth, up = kWeaponParts[i].depth-recoil, kWeaponParts[i].up-(self._reload > 0 and .16 or 0)
        Position(part,position.x+rx*.23+fx*depth+ux*up,position.y+.65+fy*depth+uy*up+bob,
            position.z+rz*.23+fz*depth+uz*up)
        part:get_transform():set_local_rotation(rotation)
        if i ~= self._weapon then Position(part,0,-30,0) end
    end
    if self._flash > 0 then
        local muzzle_depth=(self._weapon==1 and .8905 or .874)-recoil
        Position(self._muzzle,position.x+rx*.23+fx*muzzle_depth-ux*.15,position.y+.65+fy*muzzle_depth-uy*.15,
            position.z+rz*.23+fz*muzzle_depth-uz*.15)
    else Position(self._muzzle,0,-30,0) end
    Position(self._weapon_light,position.x+rx*.5+fx*.35+ux*.4,position.y+.65+fy*.35+uy*.4,position.z+rz*.5+fz*.35+uz*.4)
end

function script:on_update(delta_time)
    delta_time = math.min(delta_time, 0.1)
    if not self._physics_ready then
        -- A collider handle is valid before the first Jolt synchronization; query readiness without emitting a script failure.
        local ready=pcall(physics3d.get_velocity,self._body)
        if not ready then Observe(self);return end
        self._physics_ready=true
        gameplay.emit_event("physics_ready","synchronized")
    end
    if input:is_pressed("Restart") then
        local paused = self._paused and self._result_state == "playing"
        Reset(self, true)
        SetPaused(self, paused)
    end
    if not self._paused and not input:is_relative_mouse_mode() then SetPaused(self,true) end
    if input:is_pressed("Pause") then SetPaused(self,true) end
    if self._paused and input:is_pressed("Resume") and self._result_state == "playing" then
        if input:set_relative_mouse_mode(true) then self._paused=false;UpdateHud(self) end
    end
    if self._paused then Observe(self);return end
    self._time = self._time+delta_time
    self._cooldown,self._flash = math.max(0,self._cooldown-delta_time),math.max(0,self._flash-delta_time)
    self._feedback_time = math.max(0,self._feedback_time-delta_time)
    if self._feedback_time <= 0 then self._feedback:set_text("");self._crosshair:set_text("+") end
    if self._flash <= 0 then Position(self._impact,0,-30,0) end
    if input:is_pressed("WeaponOne") or input:is_pressed("WeaponTwo") then
        self._weapon = input:is_pressed("WeaponOne") and 1 or 2
        self._reload=0
        gameplay.emit_event("weapon_changed",kWeapons[self._weapon].name)
    end
    if input:is_pressed("Reload") and self._reload <= 0 and self._ammo[self._weapon] < kWeapons[self._weapon].capacity then
        self._reload=kWeapons[self._weapon].reload
        gameplay.emit_event("reload_started",kWeapons[self._weapon].name)
    end
    if self._reload > 0 then
        self._reload=math.max(0,self._reload-delta_time)
        if self._reload == 0 then
            self._ammo[self._weapon]=kWeapons[self._weapon].capacity
            Sound(self,kSwitch,"reload")
            gameplay.emit_event("reload_completed",kWeapons[self._weapon].name)
        end
    end
    self._yaw=self._yaw+input:get_float("LookYaw")*kTurnSpeed*delta_time+input:get_float("LookX")*kMouseSensitivity
    self._pitch=math.max(-85,math.min(85,self._pitch+input:get_float("LookY")*kMouseSensitivity))
    local angle,pitch=self._yaw*math.pi/180,self._pitch*math.pi/180
    local forward,side=input:get_float("MoveForward"),input:get_float("MoveSide")
    local magnitude=math.max(1,math.sqrt(forward*forward+side*side))
    local speed=input:is_down("Sprint") and 5.5 or kSpeed
    local body_transform=self._player:get_transform()
    local body_rotation=body_transform:get_local_rotation()
    if math.abs(body_rotation.x)+math.abs(body_rotation.z)>.002 then
        -- The public rigid-body API has no angular DOF lock; keep the capsule upright without changing position or velocity.
        physics3d.teleport(self._body,body_transform:get_local_position(),Quaternion(0,0,0,1),false)
    end
    local linear_velocity=physics3d.get_velocity(self._body)
    physics3d.set_velocity(self._body,Vec3((forward*math.sin(angle)+side*math.cos(angle))*speed/magnitude,linear_velocity.y,
        (forward*math.cos(angle)-side*math.sin(angle))*speed/magnitude),Vec3(0,0,0))
    local position=self._player:get_transform():get_local_position()
    if position.y > 2.4 and position.x>7 and position.z>4.9 and not self._upper_route then
        local support=physics3d.raycast(self._body,position,Vec3(0,-1,0),1,3,false,true)
        if support.hit and support.point.y>2.05 then
            self._upper_route=true
            gameplay.emit_event("elevation_reached",string.format("east_flank x=%.2f y=%.2f z=%.2f support_y=%.2f",
                position.x,position.y,position.z,support.point.y))
        end
    end
    self._camera:set_position(Vec3(position.x,position.y+.65,position.z))
    self._camera:set_rotation(Quaternion(math.cos(angle*.5)*math.sin(pitch*.5),math.sin(angle*.5)*math.cos(pitch*.5),
        -math.sin(angle*.5)*math.sin(pitch*.5),math.cos(angle*.5)*math.cos(pitch*.5)))
    if input:is_pressed("Interact") and not self._interacted then
        local dx,dy,dz=Direction(angle,pitch)
        local hit=physics3d.raycast(self._body,self._camera:get_position(),Vec3(dx,dy,dz),3,2,false,true)
        if hit.hit and hit.body:is_valid() then
            self._interacted=true
            ActivateWave(self)
            Position(self._indicator,-2,2,-.7)
            Sound(self,kSwitch,"reactor_switch")
            gameplay.emit_event("interaction","wall_switch")
            gameplay.emit_event("wave_started","1")
        end
    end
    if input:is_down("Fire") then Fire(self) end
    if self._interacted then
        self._elapsed=self._elapsed+delta_time
        UpdateEnemies(self,delta_time,position)
        if self._kills >= self._wave*2 then
            if self._wave < 3 then
                self._wave=self._wave+1
                ActivateWave(self)
                self._health=math.min(100,self._health+15)
                self._ammo={24,6}
                Sound(self,kSwitch,"wave")
                gameplay.emit_event("wave_started",tostring(self._wave))
            elseif self._result_state == "playing" then Finish(self,"victory") end
        end
        if self._elapsed >= 150 and self._result_state == "playing" then Finish(self,"defeat") end
    end
    for _,pickup in ipairs(self._pickups) do
        local dx,dy,dz=position.x-pickup.x,position.y-.35,position.z-pickup.z
        if not pickup.used and self._health < 100 and dx*dx+dy*dy+dz*dz < 1.3 then
            pickup.used=true;self._health=math.min(100,self._health+35)
            Position(pickup.box,0,-30,0);Position(pickup.cross,0,-30,0)
            Sound(self,kSwitch,"shield_pickup")
            gameplay.emit_event("shield_pickup",tostring(self._health))
        end
    end
    UpdateWeapon(self,angle,pitch,position)
    UpdateHud(self)
    Observe(self)
end

function script:on_destroy()
    input:set_relative_mouse_mode(false)
    if self._contact_token then physics3d.unsubscribe(self._contact_token) end
end
return script
