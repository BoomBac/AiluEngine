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
