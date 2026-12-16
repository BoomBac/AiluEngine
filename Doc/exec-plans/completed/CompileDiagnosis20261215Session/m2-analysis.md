# M2 — Analysis

## Implementation

优先使用未修改 Microsoft samples；补充 SDK TSV、binlog JSONL、include chains、PCH、跟踪依赖失效预测。将 Top30、累计量、union 和 WCTR 与源码证据结合；区分可观察门槛与无法证明的精确调度关键路径。

## Validation / Acceptance Criteria

官方头表与自研统计匹配，TU/phase/instance 汇总一致，无缺失父活动；trace JSON 可解析。报告覆盖用户九项分析与根因/成本/收益/风险排序。脚本可复跑；不实施优化。
