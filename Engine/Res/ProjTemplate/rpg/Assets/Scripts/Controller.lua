local script = {}

local function UpdateHud(self)
    self._status:set_text(self._complete and "Quest complete! The keeper thanks you. Session only." or "WASD move / E talk / I inventory / Enter choose / Esc decline")
    self._inventory:set_text(self._inventory_open and ("Inventory: Sun Token x " .. tostring(self._items)) or "Inventory closed")
end

local function CloseDialogue(self, declined)
    if not self._dialogue or not self._dialogue:is_valid() then return end
    self._accept:off(self._accept_token)
    self._decline:off(self._decline_token)
    self._dialogue:off_cancel(self._cancel_token)
    if not self._dialogue:destroy() then error("Dialogue teardown failed") end
    if declined then gameplay.emit_event("dialogue_declined", "not_now") end
end

local function Talk(self)
    if self._dialogue and self._dialogue:is_valid() then return end
    local position = self._player:get_transform():get_local_position()
    local npc_position = self._keeper:get_transform():get_local_position()
    if math.abs(position.x - npc_position.x) + math.abs(position.y - npc_position.y) > 3.0 then
        self._status:set_text("Move closer to the orange keeper, then press E.")
        return
    end
    self._dialogue = ui.create_widget("project://UI/Dialogue.alasset")
    if not self._dialogue:is_valid() or not self._dialogue:is_visible() then error("Dialogue missing") end
    self._accept = self._dialogue:find_button("AcceptButton")
    self._decline = self._dialogue:find_button("DeclineButton")
    local text = self._dialogue:find_text("DialogueText")
    if not self._accept:is_valid() or not self._decline:is_valid() or not text:is_valid() then error("Dialogue controls missing") end
    if self._complete then
        text:set_text("Keeper: Thank you. Our small quest is complete.")
        self._accept:set_text("Goodbye")
    elseif self._items == 0 then
        text:set_text("Keeper: Take this sun token, then bring it back.")
        self._accept:set_text("Take token")
    else
        text:set_text("Keeper: Return the sun token to complete the quest?")
        self._accept:set_text("Return token")
    end
    self._accept_token = self._accept:on_click(function()
        if not self._complete and self._items == 0 then
            if not self._token:is_valid() then error("World quest token missing") end
            self._token:destroy()
            self._items = 1
            gameplay.emit_event("item_received", "SunToken:1")
        elseif not self._complete then
            self._items = 0
            self._complete = true
            gameplay.emit_event("item_consumed", "SunToken:1")
            gameplay.emit_event("quest_complete", "1")
        end
        UpdateHud(self)
        CloseDialogue(self, false)
    end)
    self._decline_token = self._decline:on_click(function() CloseDialogue(self, true) end)
    self._cancel_token = self._dialogue:on_cancel(function() CloseDialogue(self, true) end)
    if not self._dialogue:focus("AcceptButton") then error("Dialogue focus missing") end
    gameplay.emit_event("dialogue_opened", "visible_and_blocking")
end

function script:on_create()
    if not input:has_action("Interact") then
        input:load_action_asset("project://Input/SampleInput.alasset")
        input:push_context("Gameplay")
    end
    self._items, self._complete, self._inventory_open = 0, false, false
    self._player = self.scene:find_entity_by_name("Player")
    self._keeper = self.scene:find_entity_by_name("Keeper")
    self._token = self.scene:find_entity_by_name("QuestToken")
    if not self._player:is_valid() or not self._keeper:is_valid() or not self._token:is_valid() then error("RPG room missing") end
    self._hud = ui.get_scene_hud()
    if not self._hud:is_valid() then error("RPG HUD missing") end
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280.0, 720.0)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._status = self._hud:find_text("StatusText")
    self._inventory = self._hud:find_text("InventoryText")
    if not self._status:is_valid() or not self._inventory:is_valid() then error("RPG text missing") end
    UpdateHud(self)
end

function script:on_update(delta_time)
    local transform = self._player:get_transform()
    local position = transform:get_local_position()
    position.x = math.max(-4.0, math.min(4.0, position.x + input:get_float("MoveX") * delta_time * 2.0))
    position.y = math.max(-2.0, math.min(2.0, position.y + input:get_float("MoveY") * delta_time * 2.0))
    transform:set_local_position(position)
    if input:is_pressed("Interact") then Talk(self) end
    if input:is_pressed("Inventory") then
        self._inventory_open = not self._inventory_open
        UpdateHud(self)
        if self._inventory_open and self._inventory:is_visible() then gameplay.emit_event("inventory_opened", tostring(self._items)) end
    end
end

function script:on_destroy()
    CloseDialogue(self, false)
    -- The scene owns its HUD lifetime.
end
return script

