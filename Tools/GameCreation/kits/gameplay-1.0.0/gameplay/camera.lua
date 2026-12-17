local camera_module = {}
camera_module.__index = camera_module

local function IsFinite(value)
    return type(value) == "number" and value == value and math.abs(value) < math.huge
end

function camera_module.new(options, camera_handle)
    options = options or {}
    local self = setmetatable({}, camera_module)
    self._camera = camera_handle
    self._mode = options.mode or "follow"
    self._distance = options.distance or 8
    self._min_distance = options.min_distance or 1
    self._max_distance = options.max_distance or 30
    self._yaw = options.yaw or 0
    self._pitch = options.pitch or 0.5
    self._pan_x, self._pan_z = 0, 0
    assert(IsFinite(self._distance) and IsFinite(self._min_distance) and IsFinite(self._max_distance)
        and IsFinite(self._yaw) and IsFinite(self._pitch), "invalid camera parameters")
    assert(self._mode == "follow" or self._mode == "orbit", "invalid camera mode")
    assert(self._min_distance > 0 and self._max_distance >= self._min_distance, "invalid distance range")
    self._distance = math.max(self._min_distance, math.min(self._max_distance, self._distance))
    return self
end

-- Deltas are radians, meters and world X/Z meters respectively.
function camera_module:update(target, controls)
    local handle = self._camera or camera
    if not handle or not handle:is_valid() or not target then
        return false
    end
    controls = controls or {}
    if type(controls) ~= "table" or not IsFinite(target.x) or not IsFinite(target.y) or not IsFinite(target.z) then
        return false
    end
    for _, name in ipairs({"yaw_delta", "pitch_delta", "zoom_delta", "pan_x", "pan_z"}) do
        if controls[name] ~= nil and not IsFinite(controls[name]) then
            return false
        end
    end
    self._yaw = self._yaw + (controls.yaw_delta or 0)
    self._pitch = math.max(-1.45, math.min(1.45, self._pitch + (controls.pitch_delta or 0)))
    self._distance = math.max(self._min_distance, math.min(self._max_distance, self._distance + (controls.zoom_delta or 0)))
    if self._mode == "orbit" then
        self._pan_x = self._pan_x + (controls.pan_x or 0)
        self._pan_z = self._pan_z + (controls.pan_z or 0)
    end
    local yaw, pitch = self._yaw, self._pitch
    local dx, dy, dz = math.sin(yaw)*math.cos(pitch), -math.sin(pitch), math.cos(yaw)*math.cos(pitch)
    handle:set_position(Vec3(target.x + self._pan_x - dx*self._distance, target.y - dy*self._distance,
        target.z + self._pan_z - dz*self._distance))
    local cy, sy, cp, sp = math.cos(yaw*.5), math.sin(yaw*.5), math.cos(pitch*.5), math.sin(pitch*.5)
    handle:set_rotation(Quaternion(cy*sp, sy*cp, -sy*sp, cy*cp))
    return true
end

function camera_module:reset_pan()
    self._pan_x, self._pan_z = 0, 0
end

return camera_module
