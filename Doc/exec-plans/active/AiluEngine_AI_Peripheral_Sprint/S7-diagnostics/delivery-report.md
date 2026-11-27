# S7 独立交付验收报告

冻结源码：b1fc386c34d97d5f3a5db327aa6b3ac4a8182526。工具分支：codex/ai-peripheral/ai-peripheral-wave2-b1fc386c/s7。
证据根：F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/。

| Gate | 结果 | 证据 |
|---|---|---|
| M0 只读适配 | PASS | [m0-20261126-04/validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m0-20261126-04/validation.json)，10项 |
| M1 性能/CPU分析 | PASS | [m1-final-20261126-01/validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m1-final-20261126-01/validation.json)，8项；真实RHI三轮 |
| M2 帧/图像回放 | PASS | [m2-20261127-02/validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m2-20261127-02/validation.json)，7项 |
| M3 PSO/显存/历史 | PASS | [m3-20261127-02/validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m3-20261127-02/validation.json)，6项 |
| M4 离线完整链路 | PASS | [final-cpu-20261127-03/m4/validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/final-cpu-20261127-03/m4/validation.json)，7项 |
| 最终全部CPU回归 | PASS | [final-cpu-20261127-03/validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/final-cpu-20261127-03/validation.json)，38项 |
| 双主题浏览器渲染/可读性 | PASS | [render-validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m4-themes-20261127-02/render-validation.json)、[pixel-validation.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m4-themes-20261127-02/pixel-validation.json)、[visual-review.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m4-themes-20261127-02/visual-review.json) |
| 共享/Editor集成 | NOT_RUN | 本任务无Editor panel/共享glue |

最终38项分解：M0=10、M1=8、M2=7、M3=6、M4=7。

真实报告入口：[final-cpu-20261127-03/m4/real-delivery-report/report.html](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/final-cpu-20261127-03/m4/real-delivery-report/report.html)，含Benchmark、ImageCapture回放和CPU profile。
真实GPU Benchmark：m1-rhi-producer-20261126-01/20261126-235211-57952deb/rhi.compute65/01..03；各轮原producer、图像、BenchmarkData和LoadCohort通过。
完整测量SHA/driver/build/exe/Engine hash只取各run.json，[build-provenance.json](F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-wave2-b1fc386c/s7/m1-rhi-producer-20261126-01/build-provenance.json)记录环境补充；测量身份不使用后续dashboard提交代填。
原CompareBenchmark对同三轮自身比较结果NO_CLEAR_CHANGE，消费结果精确一致；不作Release性能优化主张。

图像回放是真实历史ImageCapture三帧PNG；原生FrameCapture事件图是公共Writer/Finalizer受控CPU fixture，明确无GPU执行观察。
HDR/R8、alias/重复资源、不同PSO key、大报告/取消等人工fixture只验证消费功能，不冒充运行性能或产品场景。
MemoryDiagnostics真实历史外部样本是PowerShell进程；其构建身份缺失保持unavailable，不能视为Engine内存测量。
全局PSO数量/每key编译耗时/实际resource residency/物理lifetime等缺可靠数据明确deferred，见[feature-requests.md](feature-requests.md)。

保留的失败：两次CPU Debug producer均未通过原CheckCpuIdle，native未启动，仍BLOCKED；RhiValidation首编C1083通过已批准进程局部只读SDK include补充后PASS。
LT-001仍Open/M5 user-released with known defect；没有修改或评估实时LightTransport M6。
所有实现只在S7 allowlist；托管presets、SDK、producer、公共schema/oracle和测试产物不提交。回滚按各milestone commits；维护/接口/生命周期/移除见[maintainer-guide.md](maintainer-guide.md)。

第一轮主题截图保留原问题：传输成功但状态/单位/长数字拆行。修复只影响HTML格式（8位有效数字/完整title与JSON/nowrap/横向滚动），修后重新生成报告并预约重拍，未用旧截图替代新验收。
38项最终回归和新两主题可读性均PASS。独立功能交付完成；Editor panel为可选且未实现，共享集成仍NOT_RUN，维护者另行集成/归档。
