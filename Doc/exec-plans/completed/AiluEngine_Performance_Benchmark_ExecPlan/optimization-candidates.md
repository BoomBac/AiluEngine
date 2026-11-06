# M5 Optimization Candidates

2026-11-06。目标 CPU/GPU/内存预算均为 **TBD**；现有704×384 Editor数据不能直接代表1080p/60Hz产品目标。
目前没有具备整帧收益证明的 `OPTIMIZE` 项。以下只记录已测事实及下一步价值，不修改生产算法。

| 候选 | 实测证据与范围 | 决策 / 预期影响 / ROI |
| --- | --- | --- |
| Player 间歇设备移除 | M4 `player-release-no-collector-01/validation.json`：关闭采集器仍0x887A0005；仅DRED开启对照通过 | **INVESTIGATE**。首先恢复正常配置的稳定性和合法三轮数据；尚无可承诺性能收益。涉及GPU lifetime/同步，必须独立定位和正确性回归。 |
| Editor 帧等待 | M4 Release Idle 三轮 frame-wall P50=7.60465/7.78060/7.70580ms；第一轮 MoveToNextFrame call-wall P50=4.76515ms | **INVESTIGATE**。用PIX确认等待与队列临界路径；call wall含bookkeeping，queue elapsed含空洞，不能当GPU busy或直接相加。无预算差距和可靠可消除比例，收益TBD。 |
| 频繁 PSO 切换的成本 | M3 `curves.csv`：10K draw，同PSO三轮GPU queue P50=1.020736/1.020672/1.020704ms；切换PSO=2.783584/3.095952/2.783584ms。CPU native record分别约2.45～2.93与7.60～7.91ms | **INVESTIGATE**。这两个固定工作负载不同，差值不是已证明的优化收益。检查实际场景是否有同规模切换/排序机会；先以独立case和整帧A/B/A验证，避免为了微基准改生产语义。 |
| Idle UI 局部CPU成本 | M4第一轮 ui_prepare_record P50=0.07345ms，frame-wall P50=7.60465ms；scope仅CPU paint/build/upload/submit | **DEFER**。当前证据未证明UI为整帧临界路径；不能据局部profile承诺FPS收益。需真实UI负载和产品预算再排序。 |
| CPU/RenderGraph规模异常 | M2/M3已提供多规模三轮分布；本轮未测得同case稳定产品退化。M3低负载draw首轮GPU queue离散也明显 | **DEFER**。不对三点拟合或跨case差值推断复杂度缺陷；先排查时钟/后台噪声，新增目标规模和内存预算后再评估。 |
| CPU注入验证 | M5独立jobs.serial.short/1000：A1三轮P50=0.0332/0.0333/0.0332ms；B=2.1438/2.1390/2.1346ms；A2均0.0332ms | **NONE（测试工具）**。人为额外1M-round计算被正确识别，撤销后恢复；不属于生产性能问题，不作为优化候选或污染正常baseline。 |

复现和证据入口：

- CPU：按 [HOWTO.md](HOWTO.md) 的实际Release命令运行A/B/A；完整记录在 `F:/AiluEngine/TestArtifacts/performance-benchmark-m5-20261106-001/cpu-aba-145102/`。
- Editor：`F:/AiluEngine/TestArtifacts/performance-benchmark-m4-20261106-001/accepted-selection.json` 列出原始三轮；用HOWTO的freeze/compare替换`--runs`，默认比较所有可用ms指标。相同原始输入自比较仅验证工具流程。
- GPU：`F:/AiluEngine/TestArtifacts/performance-benchmark-m3-20261105-001/optimized-runs/20261105-195633-gpu-suite-e751825b/report.json` 与同根 `curves.csv`；具体run.json保留实际命令、模式、固定规模及oracle。重新运行需按其配置建立专用GPU环境。
- Player：保留M4普通入口与DRED对照两份验证，根目录同上M4；正式重测不得用诊断开关替代原配置。

历史RHI冻结FAIL保持原状；GTX1050上的新快照不覆盖RTX5070历史基线，不关闭原性能债务。
