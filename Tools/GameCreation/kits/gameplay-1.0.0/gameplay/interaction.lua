local interaction = {}
interaction.__index = interaction

function interaction.new(options)
    options = options or {}
    local self = setmetatable({}, interaction)
    self._distance = options.distance or 2
    self._emit = options.emit
    assert(self._distance >= 0 and self._distance < math.huge, "invalid interaction distance")
    return self
end

local function MakeResult(self, ok, reason, target)
    local value = {ok = ok, reason = reason, target = target}
    if self._emit then
        pcall(self._emit, ok and "interaction_success" or "interaction_failed", value)
    end
    return value
end

-- Call only on the action edge. A query function can supply raycast candidates.
function interaction:perform(actor, candidates, callback)
    if not actor or not actor:is_valid() then
        return MakeResult(self, false, "invalid_actor")
    end
    if type(callback) ~= "function" then
        return MakeResult(self, false, "missing_callback")
    end
    if type(candidates) == "function" then
        local ok, found = pcall(candidates, actor, self._distance)
        if not ok then
            return MakeResult(self, false, "query_failed")
        end
        candidates = found
    end
    if type(candidates) ~= "table" then
        return MakeResult(self, false, "invalid_candidates")
    end
    local origin = actor:get_transform():get_position()
    local nearest, best, best_guid = nil, self._distance*self._distance, nil
    for _, entity in ipairs(candidates) do
        if entity and entity:is_valid() then
            local pos = entity:get_transform():get_position()
            local d = (pos.x-origin.x)^2 + (pos.y-origin.y)^2 + (pos.z-origin.z)^2
            local guid = entity:get_guid()
            if guid and guid ~= "" and guid ~= actor:get_guid() and (d < best or (d == best and (not best_guid or guid < best_guid))) then
                nearest, best, best_guid = entity, d, guid
            end
        end
    end
    if not nearest or not nearest:is_valid() then
        return MakeResult(self, false, "no_target")
    end
    local ok, accepted = pcall(callback, nearest)
    if not ok or accepted ~= true then
        return MakeResult(self, false, "callback_failed", nearest)
    end
    return MakeResult(self, true, "interacted", nearest)
end

return interaction
