-- T00 Regression: Script lifecycle test
-- Records on_create, on_fixed_update, on_update, on_late_update, on_destroy
-- call order as simple strings in the global lifecycle_record table.
-- C++ side reads lifecycle_record via RunString/GetGlobalInt.

lifecycle_record = {}

local TestLifecycle = {}

function TestLifecycle:on_create()
    table.insert(lifecycle_record, "on_create")
end

function TestLifecycle:on_fixed_update(dt)
    table.insert(lifecycle_record, "on_fixed_update")
end

function TestLifecycle:on_update(dt)
    table.insert(lifecycle_record, "on_update")
end

function TestLifecycle:on_late_update(dt, alpha)
    table.insert(lifecycle_record, "on_late_update")
end

function TestLifecycle:on_destroy()
    table.insert(lifecycle_record, "on_destroy")
end

return TestLifecycle
