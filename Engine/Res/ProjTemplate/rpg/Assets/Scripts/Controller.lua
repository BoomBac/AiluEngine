local script = {}

local dialogue_clip = AudioClip("project://Audio/dialogue.alasset")
local confirm_clip = AudioClip("project://Audio/confirm.alasset")
local collect_clip = AudioClip("project://Audio/collect.alasset")
local reward_clip = AudioClip("project://Audio/reward.alasset")
local step_clip = AudioClip("project://Audio/step.alasset")
local victory_clip = AudioClip("project://Audio/victory.alasset")
local kSounds = {dialogue = dialogue_clip, confirm = confirm_clip, collect = collect_clip, reward = reward_clip, step = step_clip, victory = victory_clip}


local hero_idle = Sprite("project://Sprites/player.alasset")
local hero_walk1 = Sprite("project://Sprites/player_walk1.alasset")
local hero_walk2 = Sprite("project://Sprites/player_walk2.alasset")
local kWalkFrames = {hero_idle, hero_walk1, hero_idle, hero_walk2}

local kPlaces = {
    {name = "Keeper", label = "ELIAS  /  village keeper"},
    {name = "Herbalist", label = "MIRA  /  apothecary"},
    {name = "Guardian", label = "ROWAN  /  shrine archivist"},
    {name = "QuestToken", label = "THE SUN RELIC"},
    {name = "MoonHerb", label = "MOONFLOWER  /  garden"},
    {name = "Dock", label = "RIVERSIDE  /  old ferry landing"}
}
local kObstacles = {{-9.8, 2.9, -6.2, 5.6}, {-4.8, 2.8, -1.2, 5.8}, {5.4, -2.5, 8.6, -1.6}}

local function Sound(name)
    local played = audio.play_one_shot(kSounds[name], Vec3(0.0, 0.0, 0.0))
    gameplay.emit_event("adventure_audio", name .. (played and ":played" or ":unavailable"))
end

local function Objective(self)
    if self._complete then return "DAWN RESTORED  /  Willowmere remembers your kindness." end
    if self._items > 0 then return "Return the Sun Token to Elias at the fountain." end
    if self._accepted then return "Cross the central bridge.  Find the Sun Shrine to the east." end
    return "Find Elias beside the village fountain.  E to talk."
end

local function UpdateHud(self)
    self._status:set_text(Objective(self))
    local side = "OPTIONAL  /  Mira at the western apothecary could use a helping hand."
    if self._charm then side = "NIGHT WATCH TEA  /  Complete.  Willow Charm equipped: faster walking."
    elseif self._herb then side = "NIGHT WATCH TEA  /  Bring the Moonflower back to Mira at the apothecary."
    elseif self._side_accepted then side = "NIGHT WATCH TEA  /  Gather a Moonflower in the garden south of the apothecary." end
    self._side_status:set_text(side)
    local bag = "SATCHEL    Sun Token " .. tostring(self._items) .. "    Moonflower " .. (self._herb and "1" or "0")
    bag = bag .. "    Willow Charm " .. (self._charm and "1" or "0") .. "\n" .. tostring(self._visited) .. "/4 places discovered"
    bag = bag .. "    |    WASD move / E interact / ENTER choose / ESC leave / I close"
    self._inventory:set_text(bag)
    self._inventory:set_visible(self._inventory_open)
    self._side_status:set_visible(self._inventory_open)
    self._inventory_panel:set_visible(self._inventory_open)
end

local function CloseDialogue(self, declined)
    if not self._dialogue or not self._dialogue:is_valid() then return end
    self._accept:off(self._accept_token)
    self._decline:off(self._decline_token)
    self._dialogue:off_cancel(self._cancel_token)
    self._dialogue:destroy()
    self._hud:show(true)
    if declined then gameplay.emit_event("dialogue_declined", "not_now") end
end

local function Dialogue(self, speaker, words, choice, callback, second_choice, second_callback)
    self._hud:show(false)
    self._dialogue = ui.create_widget("project://UI/Dialogue.alasset")
    if not self._dialogue:is_valid() then error("Willowmere dialogue missing") end
    self._accept, self._decline = self._dialogue:find_button("AcceptButton"), self._dialogue:find_button("DeclineButton")
    self._dialogue:find_text("SpeakerText"):set_text(speaker)
    self._dialogue:find_text("DialogueText"):set_text(words)
    self._accept:set_text(choice)
    self._decline:set_text(second_choice or "Not now  /  ESC")
    self._accept_token = self._accept:on_click(function()
        CloseDialogue(self, false)
        callback()
        UpdateHud(self)
        Sound("confirm")
    end)
    self._decline_token = self._decline:on_click(function()
        CloseDialogue(self, true)
        if second_callback then second_callback(); UpdateHud(self) end
    end)
    self._cancel_token = self._dialogue:on_cancel(function() CloseDialogue(self, true) end)
    self._dialogue:focus("AcceptButton")
    Sound("dialogue")
    gameplay.emit_event("dialogue_opened", "visible_and_blocking")
end

local function Interact(self, place)
    if place.name == "Keeper" then
        if self._complete then
            Dialogue(self, "ELIAS  /  VILLAGE KEEPER", "The river shines again. You brought our dawn home.\nWillowmere will remember your kindness.", "Glad I could help", function() end)
        elseif self._items > 0 then
            local kindness = self._charm and "\nAnd Mira's charm! You found time to help a friend, too." or "\nMira at the apothecary could still use a helping hand."
            Dialogue(self, "ELIAS  /  VILLAGE KEEPER", "The Sun Token! Shall we restore the village's morning light?" .. kindness, "Restore the dawn", function()
                self._items, self._complete = 0, true
                self.scene:find_entity_by_name("DawnGlow"):get_sprite():set_visible(true)
                Sound("victory")
                gameplay.emit_event("item_consumed", "SunToken:1")
                gameplay.emit_event("quest_complete", "1")
                gameplay.emit_event("won", self._charm and "kindness" or "dawn")
            end)
        else
            Dialogue(self, "ELIAS  /  VILLAGE KEEPER", "Our morning light has faded. Rowan guards its last ember.\nCross the middle bridge, then follow the path north to the Sun Shrine.", self._accepted and "I will find the shrine" or "I will bring back the light", function()
                if not self._accepted then gameplay.emit_event("quest_accepted", "LastLight") end
                self._accepted = true
            end)
        end
    elseif place.name == "Herbalist" then
        if self._charm then
            Dialogue(self, "MIRA  /  APOTHECARY", "The Moonflower tea is steeping. Your Willow Charm is yours to keep.\nLittle kindnesses are how a village survives the long night.", "Take care, Mira", function() end)
        elseif self._herb then
            Dialogue(self, "MIRA  /  APOTHECARY", "A perfect Moonflower! May I brew it for the night watch?\nI can offer this Willow Charm in return.", "Give flower / take charm", function()
                self._herb, self._charm = false, true
                gameplay.emit_event("item_consumed", "Moonflower:1")
                gameplay.emit_event("item_received", "WillowCharm:1")
                gameplay.emit_event("side_quest_complete", "NightWatchTea")
                Sound("reward")
            end)
        else
            Dialogue(self, "MIRA  /  APOTHECARY", "The night watch is cold. A Moonflower would make warming tea.\nMy garden is south of here, at the end of the little path.", self._side_accepted and "I will check the garden" or "I can gather a flower", function()
                self._side_accepted = true
                gameplay.emit_event("side_quest_accepted", "NightWatchTea")
            end)
        end
    elseif place.name == "Guardian" then
        local words = self._accepted and "Elias sent you? The Sun Token rests on the altar behind me.\nTake only its light. Bring it back to the village, where it belongs." or "This shrine shelters the last light of Willowmere.\nSpeak with Elias in the western plaza; he will tell you why it matters."
        Dialogue(self, "ROWAN  /  SHRINE ARCHIVIST", words, "Tell me about the river", function()
            Dialogue(self, "ROWAN  /  SHRINE ARCHIVIST", "Two bridges cross the river. The southern landing remembers an old ferry.\nIts inscription tells who built the shrine. You may read it on your travels.", "I will remember", function() end)
        end, "Thank you / leave", nil)
    elseif place.name == "QuestToken" then
        if self._items > 0 or self._complete then return end
        if not self._accepted then
            Dialogue(self, "SUN SHRINE", "An amber relic hums on the altar.\nYou should ask the village keeper before disturbing it.", "Leave it safely", function() end)
        else
            Dialogue(self, "THE SUN TOKEN", "The relic is warm, like the first ray of sunrise.\nCarry it back across the river to Elias in the village plaza.", "Take the Sun Token", function()
                self._token:get_sprite():set_visible(false)
                self._items = 1
                Sound("collect")
                gameplay.emit_event("item_received", "SunToken:1")
            end)
        end
    elseif place.name == "MoonHerb" and not self._herb and not self._charm then
        Dialogue(self, "MOONFLOWER GARDEN", "A violet blossom opens in the moonlight.\nMira at the apothecary can use it to warm the night watch.", "Gather one Moonflower", function()
            self._herb = true
            self.scene:find_entity_by_name("MoonHerb"):get_sprite():set_visible(false)
            Sound("collect")
            gameplay.emit_event("item_received", "Moonflower:1")
        end)
    elseif place.name == "Dock" then
        Dialogue(self, "THE OLD FERRY STONE", "'We built no walls between our shores. Only bridges.'\nThe names of Willowmere's founders are carved beneath the moss.", "Remember their words", function()
            self._lore = true
            gameplay.emit_event("lore_discovered", "FoundersBridge")
        end)
    end
end

local function Walkable(x, y)
    if x < -10.6 or x > 10.6 or y < -4.8 or y > 4.8 then return false end
    local stream = 2.2 + math.sin((6.75-y)*40*.014)*0.225
    if math.abs(x-stream) < 1.05 and not (y > -1.52 and y < -0.48) and not (y > -4.52 and y < -3.48) then return false end
    for _, box in ipairs(kObstacles) do if x > box[1] and x < box[3] and y > box[2] and y < box[4] then return false end end
    return true
end

function script:on_create()
    if not input:has_action("Interact") then input:load_action_asset("project://Input/SampleInput.alasset"); input:push_context("Gameplay") end
    self._items, self._complete, self._inventory_open = 0, false, false
    self._accepted, self._side_accepted, self._herb, self._charm, self._lore = false, false, false, false, false
    self._time, self._step_time, self._visited, self._seen = 0.0, 0.0, 0, {}
    self._intro_time, self._walk_frame = 7.0, 0
    self._places = {}
    for _, place in ipairs(kPlaces) do
        local entity = self.scene:find_entity_by_name(place.name)
        if not entity:is_valid() then error("Interaction entity missing: " .. place.name) end
        self._places[#self._places+1] = {name = place.name, label = place.label, entity = entity}
    end
    self._player = self.scene:find_entity_by_name("Player")
    self._keeper, self._token = self.scene:find_entity_by_name("Keeper"), self.scene:find_entity_by_name("QuestToken")
    self._hud = ui.get_scene_hud()
    if not self._hud:is_valid() then error("Willowmere HUD missing") end
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280.0, 720.0)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._status, self._inventory = self._hud:find_text("StatusText"), self._hud:find_text("InventoryText")
    self._context, self._area = self._hud:find_text("ContextText"), self._hud:find_text("AreaText")
    self._side_status = self._hud:find_text("SideQuestText")
    self._inventory_panel = self._hud:find_image("InventoryPanel")
    self._context_panel = self._hud:find_image("ContextPanel")
    self._trees, self._ripples, self._leaves = {}, {}, {}
    for index = 1, 23 do
        local entity = self.scene:find_entity_by_name("WillowTree" .. tostring(index))
        self._trees[index] = {entity = entity, position = entity:get_transform():get_local_position()}
    end
    for index = 1, 17 do
        local entity = self.scene:find_entity_by_name("RiverRipple" .. tostring(index))
        self._ripples[index] = {entity = entity, position = entity:get_transform():get_local_position()}
    end
    for index = 1, 8 do
        local entity = self.scene:find_entity_by_name("WindLeaf" .. tostring(index))
        self._leaves[index] = {entity = entity, position = entity:get_transform():get_local_position()}
    end
    self._hero_ring = self.scene:find_entity_by_name("HeroRing")
    UpdateHud(self)
    gameplay.emit_event("hud_ready", "Willowmere")
end

function script:on_update(delta_time)
    local dt = math.min(delta_time, 0.05)
    self._time, self._step_time = self._time + dt, self._step_time - dt
    self._intro_time = math.max(0.0, self._intro_time-dt)
    for index, tree in ipairs(self._trees) do
        local sway = math.sin(self._time*1.4+index*.7)*0.012
        tree.entity:get_transform():set_local_scale(Vec3(2.4+sway*3.0, 2.4-sway, 1.0))
    end
    for index, wave in ipairs(self._ripples) do
        local y = wave.position.y - (self._time*.32+index*.19)%0.7
        local x = 2.2+math.sin((6.75-y)*40*.014)*0.225 + math.sin(self._time+index)*.10
        wave.entity:get_transform():set_local_position(Vec3(x,y,-.01))
        wave.entity:get_sprite():set_visible(not (y > -1.7 and y < -.3) and not (y > -4.7 and y < -3.3))
    end
    for index, leaf in ipairs(self._leaves) do
        local x = -11.0+(leaf.position.x+11.0+self._time*.45)%22.0
        leaf.entity:get_transform():set_local_position(Vec3(x,leaf.position.y+math.sin(self._time*1.5+index)*.28,-.1))
    end
    local transform = self._player:get_transform()
    local position = transform:get_local_position()
    if not self._dialogue or not self._dialogue:is_valid() then
        local dx, dy = input:get_float("MoveX"), input:get_float("MoveY")
        local magnitude = math.sqrt(dx*dx + dy*dy)
        if magnitude > 1.0 then dx, dy = dx/magnitude, dy/magnitude end
        local speed = self._charm and 3.5 or 3.0
        if Walkable(position.x+dx*dt*speed, position.y) then position.x = position.x+dx*dt*speed end
        if Walkable(position.x, position.y+dy*dt*speed) then position.y = position.y+dy*dt*speed end
        transform:set_local_position(position)
        if math.abs(dx) > 0.1 then self._player:get_sprite():set_flip_x(dx < 0.0) end
        local bob = magnitude > 0.1 and math.sin(self._time*15.0)*0.035 or 0.0
        transform:set_local_scale(Vec3(1.0, 1.0+bob, 1.0))
        self._player:get_sprite():set_order(20-math.floor(position.y*2))
        local frame = magnitude > 0.1 and math.floor(self._time*9.0)%4+1 or 1
        if frame ~= self._walk_frame then self._player:get_sprite():set_sprite(kWalkFrames[frame]); self._walk_frame = frame end
        if magnitude > 0.1 and self._step_time <= 0.0 then self._step_time = 0.35; Sound("step") end
    end
    self._hero_ring:get_transform():set_local_position(Vec3(position.x, position.y-.50, -.02))
    local nearest, distance = nil, 1.25
    for _, place in ipairs(self._places) do
        local available = not (place.name == "QuestToken" and (self._items > 0 or self._complete))
            and not (place.name == "MoonHerb" and (self._herb or self._charm))
        local place_position = place.entity:get_transform():get_local_position()
        local current = math.sqrt((position.x-place_position.x)^2 + (position.y-place_position.y)^2)
        if available and current < distance then nearest, distance = place, current end
    end
    local hint = nearest and ("E   " .. nearest.label) or (self._intro_time > 0.0 and "WASD move   E interact   I satchel" or "")
    self._context:set_text(hint)
    self._context_panel:set_visible(hint ~= "")
    local area = position.x > 3.5 and (position.y > 0.5 and "SUN SHRINE" or "EASTERN BANK")
        or (position.y < -3.0 and "MOONFLOWER GARDEN" or (position.x < -6.0 and "APOTHECARY" or "VILLAGE PLAZA"))
    self._area:set_text("WILLOWMERE    /    " .. area)
    if (area == "SUN SHRINE" or area == "APOTHECARY" or area == "VILLAGE PLAZA" or area == "MOONFLOWER GARDEN") and not self._seen[area] then
        self._seen[area], self._visited = true, self._visited + 1
        gameplay.emit_event("location_discovered", area)
        UpdateHud(self)
    end
    if input:is_pressed("Interact") and nearest and (not self._dialogue or not self._dialogue:is_valid()) then Interact(self, nearest) end
    if input:is_pressed("Inventory") then
        self._inventory_open = not self._inventory_open
        UpdateHud(self)
        if self._inventory_open then gameplay.emit_event("inventory_opened", tostring(self._items)) end
    end
end

function script:on_destroy() CloseDialogue(self, false) end
return script
