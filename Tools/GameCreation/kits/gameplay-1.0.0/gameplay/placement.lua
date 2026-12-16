local placement = {}
placement.__index = placement

local function IsInteger(value)
    return type(value) == "number" and value == value and value % 1 == 0
end

function placement.new(options)
    assert(options and options.wallet, "wallet required")
    assert(IsInteger(options.width) and options.width > 0 and options.width <= 1024
        and IsInteger(options.height) and options.height > 0 and options.height <= 1024, "invalid grid")
    return setmetatable({_wallet = options.wallet, _width = options.width, _height = options.height, _cells = {},
        _emit = options.emit, _busy = false, _preview = nil}, placement)
end

local function CellKey(self, x, z)
    if not IsInteger(x) or not IsInteger(z) or x < 0 or z < 0 or x >= self._width or z >= self._height then
        return nil
    end
    return z*self._width + x + 1
end

local function MakeResult(self, ok, reason, entity)
    local value = {ok = ok, reason = reason, entity = entity}
    if self._emit then
        pcall(self._emit, ok and "placement_success" or "placement_failed", value)
    end
    return value
end

-- Preview does not reserve a cell or charge the wallet.
function placement:preview(x, z)
    local index = CellKey(self, x, z)
    self._preview = index and {x = x, z = z, valid = self._cells[index] == nil} or nil
    return self._preview
end

function placement:cancel()
    self._preview = nil
end

function placement:confirm(x, z, price, spawn)
    if self._busy then
        return {ok = false, reason = "busy"}
    end
    local index = CellKey(self, x, z)
    if not index then
        return MakeResult(self, false, "outside_grid")
    end
    if self._cells[index] then
        return MakeResult(self, false, "occupied")
    end
    if type(spawn) ~= "function" then
        return MakeResult(self, false, "missing_spawn")
    end
    self._busy = true
    local purchase = self._wallet:purchase(price, function()
        local entity = spawn(x, z)
        if entity and entity:is_valid() then
            return entity
        end
        return nil
    end)
    if purchase.ok then
        self._cells[index] = purchase.value
        self._preview = nil
    end
    self._busy = false
    return MakeResult(self, purchase.ok, purchase.reason, purchase.value)
end

-- Removal releases occupancy only after the caller confirms destruction. No refund is issued.
function placement:remove(x, z, destroy)
    if self._busy then
        return {ok = false, reason = "busy"}
    end
    local index = CellKey(self, x, z)
    local entity = index and self._cells[index] or nil
    if not entity then
        return MakeResult(self, false, "empty")
    end
    if type(destroy) ~= "function" then
        return MakeResult(self, false, "missing_destroy")
    end
    self._busy = true
    local ok, removed = pcall(destroy, entity)
    if ok and removed == true then
        self._cells[index] = nil
    end
    self._busy = false
    if not ok or removed ~= true then
        return MakeResult(self, false, "destroy_failed")
    end
    return MakeResult(self, true, "removed", entity)
end

-- The scene owner destroys its entities. Clear only when that scene stops.
function placement:clear()
    if self._busy then
        return false
    end
    self._cells, self._preview = {}, nil
    return true
end

return placement
