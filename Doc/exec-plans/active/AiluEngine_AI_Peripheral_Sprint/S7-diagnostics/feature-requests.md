# S7 公共接口缺口

## FR-S7-001：完整 CPU 调用树与分线程热点

现有 API：Tools/DiagSessionProfiler/ReportBuilder.cs:493 的 WriteJson 写出 Top self/inclusive、chain 和聚合 threads，
不写完整 caller/callee 树和逐线程热点分布，也不写 measured SHA/build/driver。
最小复现：导入历史真实 profile.json，查看 chains、self_by_function、threads；三者不能互相恢复缺失的栈拓扑和采样分组。

需求：如需完整树、逐线程/区间筛选，应由原 profiler owner 扩展可选的版本化导出（保留旧字段），附 target process、interval 和符号身份。
建议仅增加可选栈聚合及 provenance 字段，不改变原百分比分母、采样或符号校验契约。
影响：离线值数据，不需要 Engine ownership/GPU lifetime/threading 变化；输出大小及隐私需原 owner 评审。
当前降级：保留 self/inclusive 与原链，明确不可还原完整调用树；模块/名称/样本数/占比筛选只作用于原 Top 行。
审批：原 DiagSessionProfiler owner/维护者；S7 当前不修改 producer。

## FR-S7-002：捕获未提供的 PSO/物理显存指标（deferred）

现有证据：FrameCaptureTypes::PsoLookupCapture 仅记录 lookup/bind/dirty 与 key；D3DValidationFrame 的 RHI CSV 有逐帧 lookup/hit/miss 和累计 compiles/failures。
这些数据不提供全局唯一 PSO cache 数量或每 key 编译耗时；creation_requested 不能当作成功编译。
FrameCapture 资源访问含 handle/version/subresource，但没有可靠物理 allocation/alias/lifetime/residency 字段。
RHI Benchmark 的 gpu_usage_bytes 是 DXGI local-segment process usage，不能改名为 allocated/resident，也不能与 Engine logical bytes 相加。

最小只读请求：如未来必需，优先由原 owner 提供已有 cache stats/MemoryTelemetry 快照的按需只读导出，含明确 snapshot/frame 边界、availability、单位与口径。
不新增高频热路径 telemetry、不改变 resource owner/fence/threading；跨线程导出必须由原 owner 在既有 snapshot 同步点完成。
S7 当前降级：显示已有观测与原 memory oracle，缺全局 PSO 数量/编译耗时/物理显存等明确 deferred/null。
审批：PSO/MemoryTelemetry/FrameCapture 原 owner 和维护者；本阶段无核心修改。
