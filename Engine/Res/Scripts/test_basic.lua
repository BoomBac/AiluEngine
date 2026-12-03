-- T00 Regression: Basic Lua execution test
-- Validates: engine.log, engine.time, engine.delta_time bindings,
--            RunFile table return, Entity handle APIs.
-- Instance state is mirrored to globals (keyed by entity name) for C++ verification.

engine.log_info("test_basic.lua loaded")

-- Global-level binding checks
test_basic_time = time.time
test_basic_delta_time = time.delta_time
test_basic_fixed_dt = time.fixed_delta_time
test_basic_render_alpha = time.render_alpha
test_basic_loaded = true

local TestBasic = {}

function TestBasic:on_create()
    engine.log_info("TestBasic:on_create called")
    self.init_called = true

    if self.entity then
        local name = self.entity:get_name()
        _G["reg_ent_init_" .. name] = true
        _G["reg_ent_valid_" .. name] = self.entity:is_valid()

        local pos = self.entity:get_transform():get_local_position()
        _G["reg_ent_pos_x_" .. name] = pos.x
        _G["reg_ent_pos_y_" .. name] = pos.y
        _G["reg_ent_pos_z_" .. name] = pos.z
    end
end

function TestBasic:on_update(dt)
    engine.log_info("TestBasic:on_update called, dt=" .. tostring(dt))
    self.update_called = true
    self.last_dt = dt

    if self.entity then
        local name = self.entity:get_name()
        _G["reg_ent_update_" .. name] = true
        _G["reg_ent_last_dt_" .. name] = dt
    end
end

return TestBasic
