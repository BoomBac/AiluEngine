# Progress

## Current Milestone
M3 完成：优化后完整诊断与前后对比交付。

## Progress
- 核实当前规则、架构索引与编译边界；现有工具可复用。
- 用户已完成组件族、CpuPayloadContext、名字注册表、池管理、顶点布局、反射和 Vector 格式化等隔离；实际收益待采集证明。
- M1 通过：墙钟 525.331132 秒，start/build/stop/analyze 全 0，四项 dropped counter 全 0；raw ETL 4,002,414,592 bytes。
- 输入端点一致：1742 个非 generated、256 个 generated 内容哈希均未变化。
- M2 通过：917 源码路径 / 918 编译实例（FE/BE 每实例各 1），官方 Top30 一致，JSON 1,968,557 事件完整验证，12 工程无错误或配对缺口。
- 前后对比已生成；FE -6.12%、BE -7.98%、模板事件 -16.17%、墙钟 -4.47%，均为两轮单次观测。
- 静态检查 47 条契约通过。新实例统计的同源双目标、区间并集、Windows 路径匹配回归检查通过。
- M3 通过：主报告、完整热点附录、前后对比附录已生成，源码与数字分别独立复核；修正7处帧槽引用和34.85秒阶段合计舍入。
- 最终工具源码快照及SHA-256一致；4张Top30各30项、源码链接、同配置/宏差异、输入稳定性和918个FE/BE配对均核验通过。

## Decision Log
维持 build-debug / Editor / vcperf 2.7 / level3；使用新产物目录和原固定版本分析器。

## Surprises & Discoveries
HEAD 未变但 dirty 工作区已变化，必须按输入哈希而非 commit 对比。
Vector 浮点 helper 已外移，但四 float/precision 的 format 特化仍覆盖 544 源；当前 Quaternion.h:122 保留同形态表达式，需修正旧的泛化归因。

## Validation / Blockers
M1/M2/M3 完整通过，最大 TopHeaders 截断误差 0.0009929 秒；没有权限或组件缺失。

## Next Step
归档；后续优化依报告独立立项验收，不在本阶段改业务源码。

## Outcomes
完成采集、诊断和工具建设。报告：Doc/performance/2026/2026-12-15-optimized-cpp-compile-diagnosis.md。
完整数据：2026-12-15-optimized-cpp-compile-hotspots.md；对照：2026-12-15-optimized-cpp-compile-comparison.md。
原始产物保留在 F:/AiluEngine/TestArtifacts/CompileDiagnosis-20261215-optimized，未覆盖午间基线。
本轮不修改引擎业务源码或编译参数，不运行Editor或额外Smoke；没有隔离A/B、精确TU ready-time DAG、CPU等待原因或触头增量实验。
