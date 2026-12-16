local movement = {}
movement.__index = movement

function movement.new(options)
    options = options or {}
    local self = setmetatable({}, movement)
    self._speed = options.speed or 3
    self._plane = options.plane or "xz"
    self._x_action = options.x_action or "MoveX"
    self._y_action = options.y_action or "MoveY"
    self._move = options.move
    assert(self._speed >= 0 and self._speed < math.huge, "invalid speed")
    assert(self._plane == "xz" or self._plane == "xy", "invalid movement plane")
    return self
end

function movement:step(entity, x, y, dt)
    if not entity or not entity:is_valid() then
        return false, "invalid_entity"
    end
    if type(x) ~= "number" or type(y) ~= "number" or type(dt) ~= "number" then
        return false, "invalid_input"
    end
    if not (x == x and y == y and dt == dt and math.abs(x) < math.huge and math.abs(y) < math.huge and dt >= 0 and dt < math.huge) then
        return false, "invalid_input"
    end
    local length = math.sqrt(x*x + y*y)
    if length > 1 then
        x, y = x/length, y/length
    end
    local scale = self._speed * dt
    local delta = self._plane == "xz" and Vec3(x*scale, 0, y*scale) or Vec3(x*scale, y*scale, 0)
    if self._move then
        return self._move(entity, delta, dt) == true
    end
    if entity:has_component("Ailu.ECS.CRigidBody") or entity:has_component("Ailu.ECS.CCharacterController3D")
        or entity:has_component("Ailu.ECS.RigidBody2DComponent") then
        return false, "physics_move_required"
    end
    local transform = entity:get_transform()
    if not transform:is_valid() then
        return false, "invalid_transform"
    end
    local pos = transform:get_position()
    transform:set_position(Vec3(pos.x + delta.x, pos.y + delta.y, pos.z + delta.z))
    return true
end

function movement:update(entity, dt)
    return self:step(entity, input:get_float(self._x_action), input:get_float(self._y_action), dt)
end

return movement
