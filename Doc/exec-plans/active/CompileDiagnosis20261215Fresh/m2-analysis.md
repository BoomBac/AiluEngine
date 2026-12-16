# M2 — 分析与交付

## Implementation

优先微软 TopHeaders、RecursiveTemplateInspector、BottleneckCompileFinder、LongCodeGenFinder、FunctionBottlenecks。
补充 SDK 活动导出、binlog replay、PCH/tlog 失效传播与当前源码 include 分析。生成中文主报告、完整热点附录及复跑命令。

## Validation / Acceptance Criteria

官方与补充头统计一致、FE/BE 和 TU/实例守恒、trace JSON 合法、无 binlog errors/unmatched events、依赖覆盖匹配。
逐项覆盖用户九项分析要求。关键路径以实际依赖门槛/时序说明，不能把 WCTR 或累计时间当可节省墙钟。
报告解释设计机制、证据等级、方案收益/风险/成本排序及限制；原始证据完整保留。检查 diff 后归档计划。

## Outcome

通过。五官方样例和SDK exporter/binlog/tlog分析完成；Verify-Compile通过；完整Top30和原始证据保留。
主报告及两数据附录/时间轴生成，源码与度量交叉复核完成；补充工具真实产物运行、Python语法/格式与链接/XML检查通过。
