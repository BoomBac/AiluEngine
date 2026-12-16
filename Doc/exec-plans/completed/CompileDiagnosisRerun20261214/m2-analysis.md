# M2 Analysis

## Validation / Outcome

复用固定 SHA 官方五个分析器与 SDK exporter，pipeline / Verify 均通过。TopHeaders 30 项最大误差 <0.001 秒，JSON 流式验证通过。
已生成完整项目 / TU / header / template / include chain / phase / concurrency / invalidation 结构化产物与源码解释。
交付：Doc/performance/2026/2026-12-15-cpp-build-diagnosis.md 及同目录 2026-12-15-cpp-build-hotspots.md。
没有实施优化；单项收益、完整 ready-time DAG、无 instrumentation 对照、header-touch 增量实验明确列为限制或后续工作。

## Implementation / Acceptance Criteria

在采集停止后复用固定官方 samples 和 exporter，生成结构化附录、链、模板与调度数据并核验。
对应当前实际源码解释根因与任务优先级，明确 Before/After 范围、插桩和工具版本差异。
报告环境、原始证据、Top30、PCH、失效传播、阶段/并行/尾部与局限；失败轨迹只代表实际观察到的前缀。
不实施业务优化、不推算并行累计秒数为墙钟节省。
