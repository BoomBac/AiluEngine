engine.log_info("bootstrap.lua loaded")

local seconds = time.time
bootstrap_loaded = true
bootstrap_last_time = seconds
engine.log_info(string.format("time.time = %.3f", seconds))