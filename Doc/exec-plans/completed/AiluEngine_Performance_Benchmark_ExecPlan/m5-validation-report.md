# M5 Validation Report

**当前交付状态：CLOSED / USER_RELEASED（D044）。实现及独立比较器验证通过；缺失Player集成数据延期下次runner，以下历史结果不改写。**

用户2026-11-06授权“可以放宽，运行进入m5”。D040将M4图像规则明确为R11G11B10每通道≤1 ULP，新case version2；旧失败不改写。
M4为USER_RELEASED，完整三轮动态Editor/Player未补齐。设备移除、Fence、前台、CPU空闲仍拒收。

## 实现

`Test/CompareBenchmark.py` 提供显式freeze/import/compare。冻结文件以排他创建防覆盖，保留来源目录、run/validation/summary、全部帧和来源SHA；baseline_id校验payload。
逐轮重算P50/P95/P99并检查原统计、整数连续帧号、实际Fence完成及独立PID；case/version、工作量、设备/驱动、编译配置/开关、采样/图像规则必须兼容。
M1 RHI的submit_id仅对旧rhi/editor adapter映射为实际submitted Fence；E2E ordinal不套用此映射。
代码SHA/二进制可跨版本变化，原证据保留；同一候选组三轮二进制必须一致。

每项比较输出逐轮分位数的median/min/max/range/stdev及delta_ms/%。区间重叠或变化未超过噪声/5%与10%预警参考则NO_CLEAR_CHANGE。
任一指标尾部退化优先于其他改善；预算默认TBD。当前统计方法是保守操作规则，不是显著性检验或已冻结产品性能门限。

CPU独立测试增加默认关闭的 `--regression-rounds`，在原计时跨度中执行真实noinline计算并输出volatile checksum，原逻辑oracle不变；没有生产算法修改。
新增GPU-free自动化入口 `Test/RunBenchmarkSmoke.py`，以及HOWTO与优化候选报告。

## 验证

证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m5-20261106-001/`。

| 项目 | 结果 | 证据 |
| --- | --- | --- |
| REG-01 / REG-03 正常与噪声 | PASS | smoke-final：16项comparator tests；A2真实撤销重测NO_CLEAR_CHANGE；重叠区间不报改善/退化 |
| REG-02 真实故障注入 | PASS | cpu-aba-145102：A1/B/A2各三进程；B的P50/P95/P99均REGRESSION，A2均NO_CLEAR_CHANGE |
| REG-04 错配 | PASS | acceptance-final-02：设备/驱动/场景/构建副本均INCOMPARABLE；所有副本显式标simulated |
| REG-05 无效数据/正确性 | PASS | 删帧、NaN、错误GPU ID、未完成Fence、golden失败均INVALID；缺基线与不足三轮拒收；尾部退化不被P50改善掩盖 |
| REG-06 历史RHI | PASS（保留契约） | 原Analyze/CompareRhiPerformance两文件hash与M0库存一致；Core冻结比较器测试通过；缺失的RTX5070输入仍UNKNOWN/INCOMPARABLE，原FAIL未关闭 |
| REG-07 指南/预算/决策 | PASS | HOWTO中的CLI freeze/import/self/regression/restored流程实际执行；optimization-candidates.md；产品预算TBD |
| GPU-free自动化 | PASS | smoke-final：16 comparator +10 CPU +11 Core +29 E2E，共66 tests |
| 默认Debug / 独立Release CPU目标 | PASS | build-debug.json / build-release.json，均exit0；本轮仅构建必要CPU target |
| 真实CPU/RHI/Editor输入流程 | PASS（工具流程） | real-flows-02：各三轮显式freeze/self-compare均NO_CLEAR_CHANGE；RHI为Debug probe，不冒充生产Release收益 |
| 真实Player合法三轮比较 | **PENDING** | real-flows-02/player-invalid.json：当时实际Player证据不足三轮，正确拒收；本次续跑仍缺完整同条件组，见m5-player-continuation-report.md。不能据此宣称Player性能通过 |
| 独立审计 | PASS | acceptance-final-02/validation.json：9进程/2160raw/1080sample、实际空闲窗口、源码hash、原始分位数、独立注入checksum及CLI退出码 |

A1 P50=0.0332/0.0333/0.0332ms；B=2.1438/2.1390/2.1346ms，median差+2.1058ms；A2=0.0332/0.0332/0.0332ms。
这是独立CPU负载的故障注入，不是引擎整帧或生产优化收益。`cpu-aba-145102/comparison/integrity.json` 证明baseline/import ID一致且原文件hash未变。

## 保留的失败和限制

- cpu-aba-144417完成A1但B空闲BLOCKED；cpu-aba-144843首轮空闲BLOCKED。用户使后台闲置后，新目录cpu-aba-145102完整九进程通过，未按耗时挑选轮次。
- acceptance-01脚本误引用未含旧工具的M0库存，断言失败；修正库存引用后acceptance-02及acceptance-final-02通过。早期快照为开发阶段证据，正式入口为real-flows-02/acceptance-final-02。
- M4新增1 ULP规则后补测：a-1106-143200中的Debug Idle/Dynamic通过，Debug Player丢前台而拒收，未执行该组Release；没有改写旧strict失败。
- Player普通入口间歇DEVICE_REMOVED未定位；DRED诊断通过不等于正常配置修复。M5没有伪造合法三轮Player或将INVALID图像当性能样本。
- 未锁频、未持续控制全程温度/后台；快照的硬件信息并非稳定物理host ID。GPU pass/busy未采集部分保持unavailable。
- 无明确产品预算时不承诺16.67ms目标；本轮不关闭历史RHI性能FAIL，不宣称全引擎视觉/无泄漏验收。

## 恢复

当前M5实现和可独立执行验证已完成。只读取README/progress/M5，保留本报告及旧M4结果。
若要关闭总计划，需在正常低扰动配置下取得合法Player三轮（以及明确M4未补齐数据的最终验收范围），再用当前比较器完成流程；不可复制一轮凑三轮或使用DRED对照替代。

## Player续跑更新（2026-11-06 / D042）

已保存三个单独通过的Release Player运行与独立审计，但所在三轮组均被CPU空闲门禁中断；未合并、不冻结、不作比较。
新Debug失败同期有驱动恢复事件，设备移除限制仍未关闭。用户明确要求先保留证据、稍后采样，后续采样已停止。
本轮完整结果、隔离与恢复条件见[m5-player-continuation-report.md](m5-player-continuation-report.md)，证据根F:/AiluEngine/TestArtifacts/p5-1106-150806/。

## Release Player再次重试（2026-11-06 / D043，覆盖采样暂停状态）

用户明确要求重试，使用新目录和相同准备流程；CPU空闲PASS后Player首轮异常退出0xC0000409，未导出CSV。
同期Windows记录NVIDIA驱动恢复、Application Error/BEX64及LiveKernelEvent141。本轮Player用户态minidump、Report.wer和事件均保留；根因未定位。
完整组与候选组未完成，不生成基线/性能比较；保护文件、源码与tracked diff保持，测试进程0。
当前报告：[m5-player-retry-report.md](m5-player-retry-report.md)，证据根F:/AiluEngine/TestArtifacts/p5r-1106-153321/。

## Final acceptance / D044

用户明确“可以放行，缺失的数据下次跑runner时补齐即可”。当前交付按USER_RELEASED收口归档，动态Editor/Player完整三轮与Player比较证据为DEFERRED。
这取代了先补齐数据才能结束本次交付的要求，不把旧INVALID、设备故障、缺失数据或历史RHI失败改成PASS。
详见[user-release.md](user-release.md)；补采见Test/BenchmarkUsage.md，Profiler操作见Test/ProfilingUsage.md。
