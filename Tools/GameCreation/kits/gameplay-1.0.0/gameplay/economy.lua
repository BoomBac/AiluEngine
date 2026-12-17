local economy = {}
economy.__index = economy
local kMaxAmount = 1000000000

local function IsValidAmount(amount)
    return type(amount) == "number" and amount >= 0 and amount <= kMaxAmount and amount % 1 == 0
end

function economy.new(options)
    options = options or {}
    local balance = options.balance or 0
    assert(IsValidAmount(balance), "invalid initial balance")
    return setmetatable({_balance = balance, _earned = 0, _spent = 0, _busy = false, _emit = options.emit}, economy)
end

function economy:summary()
    return {balance = self._balance, earned = self._earned, spent = self._spent}
end

local function MakeResult(self, ok, reason, value)
    return {ok = ok, reason = reason, value = value, balance = self._balance}
end

function economy:credit(amount)
    if self._busy then
        return MakeResult(self, false, "busy")
    end
    if not IsValidAmount(amount) or not IsValidAmount(self._balance + amount) or not IsValidAmount(self._earned + amount) then
        return MakeResult(self, false, "invalid_amount")
    end
    self._busy = true
    self._balance, self._earned = self._balance + amount, self._earned + amount
    if self._emit then
        pcall(self._emit, "balance_changed", self:summary())
    end
    self._busy = false
    return MakeResult(self, true, "credited")
end

-- The callback must return a truthy value only after successful creation.
function economy:purchase(amount, create)
    if self._busy then
        return MakeResult(self, false, "busy")
    end
    if not IsValidAmount(amount) or not IsValidAmount(self._spent + amount) then
        return MakeResult(self, false, "invalid_amount")
    end
    if self._balance < amount then
        return MakeResult(self, false, "insufficient_funds")
    end
    if type(create) ~= "function" then
        return MakeResult(self, false, "missing_callback")
    end
    self._busy = true
    local ok, value = pcall(create)
    if not ok or not value then
        self._busy = false
        return MakeResult(self, false, "creation_failed")
    end
    self._balance, self._spent = self._balance - amount, self._spent + amount
    if self._emit then
        pcall(self._emit, "balance_changed", self:summary())
    end
    self._busy = false
    return MakeResult(self, true, "purchased", value)
end

return economy
