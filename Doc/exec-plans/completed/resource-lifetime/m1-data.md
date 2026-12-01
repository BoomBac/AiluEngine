# M1 — snapshot / logical demand

## Implementation
在 compiler 原有 lifetime 分析点完整记录每版本 first/last，快照按底层 graph resource id 聚合；描述覆盖 buffer/texture。
保持访问记录完整 handle version；公开只读 DTO，Editor 不保留 RenderGraph/ResourceNode/GpuResource 指针。
内存为描述符 payload estimate，未知值明确标注，alignment/allocation 无遥测保持 unknown。
按需采集，capture memory accounting 覆盖新增 DTO。模型建立资源访问索引和 per-pass inclusive logical memory。

## Acceptance Criteria
手工小图 first/last、write-only/imported、跨版本、export 分类、Read/Write/RW、峰值统计正确。
Imported 不计 transient，versions 不重复；1000 resources / 200 passes 可处理；旧/未采集快照不伪造数据。

## Validation
PASS：Debug build；ResourceLifetimeCompilerSmoke 2035 checks、ResourceLifetimeModelSmoke 33 checks。
真实 compiler fixture 手算总量112 B / 峰值96 B。1000×200链、200000条model access、版本去重、未知大小、过滤排序、快照持有均通过。
新增采集gate关闭只有atomic load/branch；资源vector保持空，不进行资源遍历或DTO分配（源码检查）。
测试产物见 progress.md。M1 Accepted，允许进入 M2。
