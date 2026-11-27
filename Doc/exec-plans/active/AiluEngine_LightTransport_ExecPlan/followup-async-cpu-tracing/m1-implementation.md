# M1 — Jobs、异步发布与实时通知

## Implementation

`CpuTransportJobs` 为 Engine 适配层。同步显式并行 path/receiver API 分 wave 调度并 join 所有已派发 handle；异步 Surfel 使用最多 128 个 lane、每 lane 一次处理最多 256 samples，leaf 结束续排而不等待。sample index/seed 不依赖调度顺序，归约按固定 chunk 顺序。

`SurfelGIFeature::FillReference` 在 owner thread 校验/提取输入并提交，返回值表示请求 accepted。重复请求拒绝；`PollReferenceFill` 只在 ready 时取结果并验证 Scene/point revision，随后事务更新 debug/runtime lighting。Clear/Reset/Feature 销毁取消请求，不等待 CPU 追踪。worker 只保留输入与 job state；完成 callback 排主线程弱 owner/request ID 检查，不持有 Feature。

Inspector 与 RPC 每次创建全局进度 task；worker 更新 completed/total samples，主线程完成回调 Complete/Fail/Cancel。手动/梯度模式总 samples 为 0，属于短暂不定进度，不能冒称追踪采样。RPC fill 返回 accepted/request_id/pending，status 查询终态；旧同步业务脚本相应更新。

## Acceptance Criteria

1. 串行/并行 path radiance 与 receiver irradiance、direct/indirect 分量在混合容差 abs 2e-5 + rel 2e-4 内一致，最终 sample RNG/scatter 一致。
2. 不同 worker 数保持确定性；实际异步结果保持点顺序、ID、geometry hash 和实际 sample count。
3. worker 全被占用时提交仍返回；取消、点集清除、Feature/Scene 销毁和 Scene revision 变化不产生过期发布或悬空访问。
4. 进度单调且不超过总量，到完成时等于实际工作量；完成通知一次，离开 Inspector 不影响任务。
5. 旧串行回归、Feature 场景测试及完整 Debug 编译链接通过。
6. 固定 65,536 samples、三次串并行中位数记录诊断吞吐；不将 Debug 数值解释为生产性能。

## Test / Evidence

证据根：`F:/AiluEngine/TestArtifacts/LightTransport_AsyncCpu_20261127_01/`。具体命令、结果和限制在 progress 更新；原生视觉/双主题/点击验收与业务 RPC 测试分别报告。
