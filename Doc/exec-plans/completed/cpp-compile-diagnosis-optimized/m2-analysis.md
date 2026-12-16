# M2 Analysis

## Implementation
复用上一轮固定版本官方样本和 SDK exporter，只分析本轮 ETL/binlog。扩充 compile-instances 表，区分同 CPP 的多个目标编译。
Compare-Compile.py 比较两轮已验证采集，流式读取模板，不载入完整大型模板 JSON；输出源输入、编译定义和环境变化。

## Acceptance Criteria / Validation
官方五项分析成功；TopHeaders 30 项时长/计数一致；无丢样、binlog错误、未配对事件或tlog覆盖缺口；JSON完整。
编译实例与源码聚合的FE/BE总量及次数一致，VectorFormat的Math/Engine实例分别出现；静态边界契约通过。
对比不混淆累计、并集、WCTR和墙钟，不把单轮观测当作隔离收益。
