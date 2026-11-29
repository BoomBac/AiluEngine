local script = {}
local acquire_clip = AudioClip("project://Audio/Acquire.alasset")
local cancel_clip = AudioClip("project://Audio/Cancel.alasset")
local telemetry_clip = AudioClip("project://Audio/Telemetry.alasset")

local kTargets = {
    { name = "Europa", code = "01     /     JUPITER II", mission = "Ice fracture survey", instrument = "Ice radar", duration = 4.8,
      brief = "Trace the fractures in Europa's ice.", instruction = "Run the radar pass to log a return.", image = "project://Images/Europa.alasset",
      credit = "NASA / JPL-CALTECH / SETI INSTITUTE", plate = "PIA19048", result = "Ice fracture profile filed." },
    { name = "Io", code = "02     /     JUPITER I", mission = "Volcanic flux survey", instrument = "Thermal imager", duration = 3.6,
      brief = "Map the volcanic deposits on Io.", instruction = "Acquire a thermal pass over the plains.", image = "project://Images/Io.alasset",
      credit = "NASA / JPL / UNIVERSITY OF ARIZONA", plate = "PIA02308", result = "Volcanic flux profile filed." },
    { name = "Ganymede", code = "03     /     JUPITER III", mission = "Ridge network survey", instrument = "Optical mapper", duration = 5.2,
      brief = "Locate the boundary between ancient terrain", instruction = "and younger ridges in the optical record.", image = "project://Images/Ganymede.alasset",
      credit = "NASA / JPL", plate = "PIA00716", result = "Ridge network profile filed." }
}

local function Cue(self, sound)
    local ok = audio.play_one_shot(self._sounds[sound], Vec3(0, 0, 0))
    if gameplay.has_event_sink() then gameplay.emit_event("console_audio", sound .. (ok and ":played" or ":unavailable")) end
end

local function UpdateReadout(self)
    local index = self._selected
    local fraction = self._records[index]
    local count = 0
    for _, value in ipairs(self._records) do if value == 1 then count = count + 1 end end
    local target = kTargets[index]
    local status = "Awaiting uplink"
    if fraction == 1 then status = target.result
    elseif self._scanning then status = "Acquiring  /  " .. target.instrument end
    if count == #kTargets then status = "Atlas complete   /   All three returns filed" end
    self._labels.Archive:set_text(string.format("%d / %d   FILED", count, #kTargets))
    self._labels.StatusText:set_text(status)
    self._labels.Percent:set_text(string.format("%d%%", math.floor(fraction * 100)))
    self._bar:set_value(fraction)
    if self._menu and self._menu:is_valid() then
        self._menu_status:set_text(string.format("%s     /     %02d%%", status, math.floor(fraction * 100)))
    end
end

local function Select(self, index)
    if self._menu and self._menu:is_valid() then return end
    if self._scanning then
        self._records[self._selected] = 0
        self._scanning = false
    end
    self._selected = index
    local target = kTargets[index]
    for name, value in pairs({BodyName=target.name, BodyCode="TARGET  " .. target.code, Mission=target.mission, BriefA=target.brief,
                             BriefB=target.instruction, Band=target.instrument, Pass=string.format("%.1f sec",target.duration),
                             Credit=target.credit, ImageId=target.plate}) do
        self._labels[name]:set_text(value)
    end
    self._image:set_texture(target.image)
    UpdateReadout(self)
    gameplay.emit_event("survey_target", target.name)
end

local function CloseMenu(self)
    if not self._menu or not self._menu:is_valid() then return end
    self._menu:destroy()
    self._menu = nil
    gameplay.emit_event("menu_closed","atlas")
end

local function OpenMenu(self)
    if self._menu and self._menu:is_valid() then return end
    local target = kTargets[self._selected]
    self._menu = ui.create_widget("project://UI/Menu.alasset")
    self._menu:find_text("ModalTitle"):set_text(target.name .. " uplink")
    self._menu_status = self._menu:find_text("MenuStatus")
    self._menu:find_button("ApplyButton"):on_click(function()
        if not self._scanning and self._records[self._selected] < 1 then
            self._scanning = true
            Cue(self,"acquire")
            gameplay.emit_event("scan_started",target.name)
            UpdateReadout(self)
        end
        gameplay.emit_event("button_clicked","acquire")
    end)
    self._menu:find_button("ResetButton"):on_click(function()
        self._scanning = false
        self._records[self._selected] = 0
        Cue(self,"cancel")
        UpdateReadout(self)
        gameplay.emit_event("reset_clicked",target.name)
    end)
    self._menu:find_button("BackButton"):on_click(function() CloseMenu(self) end)
    self._menu:on_cancel(function() CloseMenu(self) end)
    self._menu:focus("ApplyButton")
    UpdateReadout(self)
    gameplay.emit_event("menu_opened",target.name)
end

function script:on_create()
    if not input:has_action("OpenMenu") then
        input:load_action_asset("project://Input/SampleInput.alasset")
        input:push_context("Gameplay")
    end
    self._hud = ui.get_scene_hud()
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280,720)
    ui.set_scale_mode("scale_with_screen_size", 0.5)
    self._labels = {}
    for _, name in ipairs({"BodyName","BodyCode","Mission","BriefA","BriefB","Band","Pass","Credit","ImageId","Archive","StatusText","Percent"}) do
        self._labels[name] = self._hud:find_text(name)
    end
    self._bar = self._hud:find_progress_bar("ValueBar")
    self._image = self._hud:find_image("TargetImage")
    self._records = {0,0,0}
    self._sounds = {acquire=acquire_clip, cancel=cancel_clip, telemetry=telemetry_clip}
    self._bindings = {}
    local function Bind(name, fn)
        local button = self._hud:find_button(name)
        table.insert(self._bindings,{button,button:on_click(fn)})
    end
    Bind("OpenConsole",function() OpenMenu(self) end)
    for i, target in ipairs(kTargets) do Bind(target.name .. "Key",function() Select(self,i) end) end
    Select(self,1)
end

function script:on_update(dt)
    if input:is_pressed("OpenMenu") then OpenMenu(self) end
    for index, target in ipairs(kTargets) do if input:is_pressed(target.name) then Select(self,index) end end
    if input:is_pressed("Probe") then gameplay.emit_event("gameplay_probe","atlas") end
    if not self._scanning then return end
    local index = self._selected
    local previous = self._records[index]
    local value = math.min(1,previous + dt / kTargets[index].duration)
    self._records[index] = value
    if value == 1 then
        self._scanning = false
        Cue(self,"telemetry")
        gameplay.emit_event("survey_filed",kTargets[index].name)
        if self._records[1]+self._records[2]+self._records[3] == 3 then gameplay.emit_event("atlas_complete","3") end
    end
    if math.floor(value*100) ~= math.floor(previous*100) then UpdateReadout(self) end
end

function script:on_destroy()
    CloseMenu(self)
    for _, binding in ipairs(self._bindings or {}) do binding[1]:off(binding[2]) end
end

return script
