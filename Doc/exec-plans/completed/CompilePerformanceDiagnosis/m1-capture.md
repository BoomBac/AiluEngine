# M1 采集

定位 VS/MSBuild/compiler/vcperf/CMake cache。快照 commit、dirty 状态、cache、实际命令与环境。
启动唯一 Level3/noadmin session 后 Rebuild Editor，finally 停止本任务 session，保留 raw.etl、binlog、diagnostic log；转换 JSON。

Acceptance：构建 exit=0、预期依赖全部 Rebuild、独立 smoke 未构建、ETL/JSON/binlog 存在且有效、drop counters 已检查。失败保留证据；不伪造缺失数据。

Outcome：通过。1031.524690s，构建/stop/analyze均exit0，4项drop计数均0。12工程闭包；raw.etl约7.93GB、timetrace.json约1.01GB、binlog保留。
