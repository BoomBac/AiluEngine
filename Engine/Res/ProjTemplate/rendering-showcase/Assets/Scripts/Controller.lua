local script = {}
local kViews = {
    {position={5,3,1.8}, target={0,2.1,7}, title="01 / THE PAVILION", caption="Travertine colonnades / warm stone plinths / brass helix"},
    {position={-7.5,2.6,-2.4}, target={0,2.1,7}, title="02 / THE GOLDEN HELIX", caption="Seventeen rotating brass blades / warm key and cool rim"},
    {position={7.8,3.1,1.2}, target={0,1.8,7}, title="03 / LIGHT AND FORM", caption="Ceramic vessels / louver shadows / architectural rhythm"},
    {position={0,2.5,-7.4}, target={0,1.55,1.1}, title="04 / ROUGHNESS STUDY",
        caption="Identical gold spheres / metallic 1.00 / roughness changes from left to right"},
    {position={0,4.8,5.2}, target={0,1.4,11.6}, title="05 / METALNESS STUDY",
        caption="Identical copper-colored spheres / roughness 0.27 / metalness changes from left to right"},
    {position={-3.5,1.95,-1.25}, target={-3.5,1.6,1.1}, title="06 / REFLECTION DETAIL",
        caption="Polished and satin gold / compare the edge of the reflected softbox"}
}

local function LookAt(self, x, y, z, target)
    local dx,dy,dz=target[1]-x,target[2]-y,target[3]-z
    local length=math.sqrt(dx*dx+dy*dy+dz*dz)
    local yaw,pitch=math.atan(dx,dz),-math.asin(dy/length)
    local cy,sy,cp,sp=math.cos(yaw*.5),math.sin(yaw*.5),math.cos(pitch*.5),math.sin(pitch*.5)
    self._camera:set_position(Vec3(x,y,z))
    self._camera:set_rotation(Quaternion(cy*sp,sy*cp,-sy*sp,cy*cp))
end

local function ShowSculpture(self,visible)
    for i,blade in ipairs(self._blades) do
        blade:get_transform():set_local_position(Vec3(0,visible and 1.15+(i-1)*.14 or -30,7))
    end
    self._pearl:get_transform():set_local_position(Vec3(0,visible and 3.8 or -30,7))
end

local function SetView(self,index)
    self._view=index
    -- Material study cameras retain their common projection; retract the intervening exhibit instead of hiding a sample sphere.
    ShowSculpture(self,index~=4 and index~=5)
    local view=kViews[index]
    local position=view.position
    LookAt(self,position[1],position[2],position[3],view.target)
    self._text:set_text(view.title .. "     Space / Right next   Left previous")
    self._caption:set_text(view.caption)
    self._specimen:set_text("") -- The values are attached individually to the five specimen plinths below.
    for i=1,5 do
        self._rough_labels[i]:set_visible(index==4)
        self._metal_labels[i]:set_visible(index==5)
    end
    gameplay.emit_event("view_changed",tostring(index))
    gameplay.emit_event("comparison_display",(index==4 or index==5) and "sculpture_stowed" or "sculpture_restored")
    if index==4 or index==5 then gameplay.emit_event("material_comparison",index==4 and "roughness=0.08,0.29,0.50,0.71,0.92 metallic=1" or
        "metalness=0,0.25,0.50,0.75,1 roughness=0.27") end
end

function script:on_create()
    if not input:has_action("NextView") then
        input:load_action_asset("project://Input/SampleInput.alasset")
        input:push_context("Gameplay")
    end
    self._camera=self.scene:get_main_camera()
    self._hud=ui.get_scene_hud()
    if not self._camera:is_valid() or not self._hud:is_valid() then error("Pavilion camera/HUD missing") end
    self._hud:set_blocking(false)
    ui.set_reference_resolution(1280,720)
    ui.set_scale_mode("scale_with_screen_size",.5)
    self._text=self._hud:find_text("StatusText")
    self._caption=self._hud:find_text("CaptionText")
    self._specimen=self._hud:find_text("SpecimenText")
    self._detail=self._hud:find_text("DetailText")
    self._rough_labels,self._metal_labels={},{}
    for i=0,4 do
        self._rough_labels[i+1]=self._hud:find_text("RoughLabel"..i)
        self._metal_labels[i+1]=self._hud:find_text("MetalLabel"..i)
    end
    self._blades={}
    for i=0,16 do self._blades[i+1]=self.scene:find_entity_by_name("HelixBlade"..i) end
    self._pearl=self.scene:find_entity_by_name("Helix pearl")
    self._time,self._orbit,self._orbit_time,self._compare=0,false,0,false
    SetView(self,1)
    gameplay.emit_event("hud_ready",self._text:get_text())
end

function script:on_update(delta_time)
    delta_time=math.min(delta_time,.1)
    self._time=self._time+delta_time
    if input:is_pressed("NextView") then self._orbit=false;SetView(self,self._view%#kViews+1) end
    if input:is_pressed("PreviousView") then self._orbit=false;SetView(self,(self._view-2)%#kViews+1) end
    if input:is_pressed("Compare") then
        self._compare=not self._compare
        self._orbit=false
        SetView(self,self._compare and 4 or 5)
    end
    if input:is_pressed("Orbit") then
        self._orbit=not self._orbit
        self._orbit_time=0
        if self._orbit then
            ShowSculpture(self,true)
            for i=1,5 do self._rough_labels[i]:set_visible(false);self._metal_labels[i]:set_visible(false) end
        end
        gameplay.emit_event("orbit_changed",tostring(self._orbit))
        if not self._orbit then SetView(self,self._view) end
    end
    if input:is_pressed("ResetView") then self._orbit=false;self._time=0;SetView(self,1) end
    if self._orbit then
        self._orbit_time=self._orbit_time+delta_time
        local angle=self._orbit_time*.13
        LookAt(self,math.sin(angle)*8,3.4+math.sin(angle*.5)*.5,7-math.cos(angle)*6.5,{0,2.1,7})
        self._text:set_text("ORBIT / THE GOLDEN HELIX     O stop   Space next curated view")
    end
    for i,blade in ipairs(self._blades) do
        local angle=((i-1)*15+self._time*7)*math.pi/180
        blade:get_transform():set_local_rotation(Quaternion(0,math.sin(angle*.5),0,math.cos(angle*.5)))
    end
    self._detail:set_text("O " .. (self._orbit and "stop orbit" or "orbit") .. "   C roughness / metalness comparison   R reset view")
end

function script:on_destroy()
    -- Camera and scene HUD remain scene-owned.
end
return script
