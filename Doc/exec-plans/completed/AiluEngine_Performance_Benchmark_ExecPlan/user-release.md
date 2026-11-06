# Final user release — D044 / 2026-11-06

**Delivery status: CLOSED / USER_RELEASED. Data status: incomplete integration evidence explicitly deferred.**

用户明确决定：“可以放行，缺失的数据下次跑runner时补齐即可；之后再进行profiler时，要如何操作呢”。
当前基准工具链交付按此决定收口归档。此前要求补齐数据才能结束的门禁，在本次交付范围内由用户明确放行；不将缺失数据或旧失败改成PASS。

## Accepted delivery

- M0/M1/M2/M3既有验收结果保留，M2沿用用户同意的启动前CPU空闲策略。
- M4按D040采用每通道≤1 ULP图像规则并USER_RELEASED；已有Debug、Release Idle和独立审计保留。
- M5比较器、不可变freeze/import、噪声/无效/不可比处理、真实CPU A/B/A、66项离线测试及使用文档完成；阶段交付USER_RELEASED。
- 正常Release Player最后一次在CPU空闲通过后以0xC0000409退出，同期显示驱动恢复；日志、事件、用户态minidump与原始INVALID状态均保留。设备故障未修复。

## Deferred to next full runner session

1. 动态Editor `editor.scene_dynamic` version2完整Release三轮，必要时先更新独立Debug参照。
2. Player `player.raster` version2完整Release三轮及合法数据的freeze/import/比较流程；崩溃复现时先诊断，失败运行不作性能证据。
3. 追加完整数据、独立审计与比较结果；不拼接此前不完整组，不覆盖旧基线或失败，也不把诊断开关运行当正式Release结果。

每轮保持既定120 warmup/300 sample及CPU空闲、前台、图像、Frame/Fence、正常退出规则。
补采入口已登记到 `Test/BenchmarkUsage.md` 的Next full runner backfill；本次不启动新的采样，也不新增自动后台任务。

预算仍为TBD；旧RHI冻结FAIL、RTX5070历史输入缺失和其他生产Timer/初始化问题保留为独立后续，未纳入“已修复”。
Profiler操作见 `Test/ProfilingUsage.md`：先用诊断采集定位，再用同case正常Release runner验证整帧收益；两类数据分开。

该目录从active移至completed以标识本次交付结束。后续补采只追加独立结果记录，历史验收和用户放行决定保持不变。
