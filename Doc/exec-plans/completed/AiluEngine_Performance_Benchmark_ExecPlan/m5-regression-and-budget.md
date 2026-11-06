# M5 — Historical Regression, Budgets & Optimization Decision

**Status: USER_RELEASED / D044。缺失集成数据DEFERRED至下次runner；本次交付收口归档。**

## Purpose

将基准从“一次性跑分”升级为能持续发现退化、验证优化 ROI、并指导性能投入优先级的工具。

## Scope

历史基线快照、同机对比、噪声估计、回归判断、预算报告、开发者使用文档；CPU CI 可选，GPU 测试优先本机手动/定期。

## Non-goals

不建立在线监控服务、不自动修改生产代码、不要求每个提交跑数十分钟 GPU 测试、不发明通用 Unity/UE 排名。

## Architecture Constraints

- 旧 RHI 历史 `performance-comparison.json` 与冻结阈值不得覆盖或“重新归零”；新版本 baseline 另存且必须有显式 freeze 操作。
- 对比仅允许兼容 `case_id/case_version/schema/scene_hash/device/driver/build/resolution/mode`，否则 `INCOMPARABLE`。
- Gate 判断考虑重复运行的实际噪声，不能以单次 p50 波动 1% 就中断 CI。
- 正确性 FAIL、样本 INVALID、环境 BLOCKED 与性能 REGRESSION 四种状态严格分开。

## Baseline

M1–M4 产出的合法重复样本、`CompareRhiPerformance.py` 的旧对比模式、RHI Rebuild 历史性能 FAIL 和新的 CPU/GPU/Editor/Player 统一统计。

## Target Outcome

命令式对比工具/报告，能发现人为注入的可重复退化、拒绝不可比环境和错误计时、对每个工作负载给出目标预算与“是否值得优化”的证据链。

## Relevant Files

`Test/CompareRhiPerformance.py`、M1 Runner & Analyzer、M2–M4 case manifest、`progress.md`；优先新增独立的新版本 comparator，不破坏旧 RHI freezer。

## Milestones

本阶段为首版最后 Milestone。只有 M5 全通过才标记 ExecPlan Completed。

## Current Milestone / Implementation Steps

### T5.1 — 基线冻结与比较边界

- 新增显式的 baseline freeze/import 指令，写入不可变 `baseline_id`、来源 run_id、SHA、场景/配置/硬件指纹和实际测量分布。
- 无 baseline、基线样本有误或设备不同，必须拒绝输出 `PASS`；用户可以明确生成新的硬件基线，但不能混入旧数据。
- 旧 `Test/CompareRhiPerformance.py` 对早期 RHI 冻结上界继续独立运行；新 comparator 只对统一 Schema v1 负责，保留历史旧数据映射。

### T5.2 — 对比算法与噪声报告

- 对每个指标使用逐轮 P50/P95/P99 和三轮或更多重复；同时报告 `delta_ms`、`delta_percent`、重复之间的 min/max/离散程度。
- 初始建议预警值：P50 变慢 5% 或 P95 变慢 10%，且超过同机重复噪声；**此为默认预警参考，不是通用硬门限**。
- 输出 `IMPROVEMENT / REGRESSION / NO_CLEAR_CHANGE / INCOMPARABLE / INVALID`；波动区间与回归幅度重叠时必须选 `NO_CLEAR_CHANGE` 并写理由。
- 当发现退化时建议 A/B/A 交替运行以排除温度/后台/时钟漂移；连续失败不可只靠平均值“冲掉”。

### T5.3 — 不同工作负载预算与瓶颈决策

每个 case 的预算来自目标机器及预期产品，不直接使用泛化 FPS。首版以 1080p/60Hz 的 **16.67ms 帧间隔作为示例**，并将 CPU/GPU 子预算设置为可配置 `TBD`，待真实数据讨论后冻结。

对每个候选问题按下列准则记录：

1. **瓶颈临界路径**：是否真的影响 CPU/GPU frame wall 或 P95，而非仅占局部 profile。
2. **规模异常**：T(N) 对 N 的增长是否出现无法解释的超线性、内存陡增、Queue/等待空洞。
3. **目标差距**：距离明确 CPU/GPU/内存预算还有多少，是否在目标硬件上存在稳定退化。
4. **ROI**：预期最大收益、实现/维护复杂度、测试风险；若局部更快整帧不变，应记录但不优先优化。

输出 `optimization-candidates.md`，每条有证据、复现指令、预期影响与 `OPTIMIZE / INVESTIGATE / DEFER` 决策。未有实测不做推测数值。

### T5.4 — 故障注入与整体验收

- 人为让独立 CPU benchmark 增加稳定可控工作量，验证 comparator 对该用例输出 REGRESSION；撤销改动、复测确保 baseline 不受污染。
- 故意修改显卡/驱动/场景 hash、删帧、引入 NaN、错误 GPU frame_id，验证分别输出 INCOMPARABLE/INVALID。
- 正确性 golden FAIL 必须优先于性能结果，不能被前后耗时改善掩盖。
- 发布一页 `HOWTO.md`：怎么新增 case、怎么运行、怎么冻 baseline、怎么比较、怎么阅读 FAIL 与如何定位 Tracy/PIX；命令取实际工程验证记录。
- 将 CPU-only smoke/analysis 放入适当自动化入口（如已有测试/CTest）；GPU 必须明确需要专用机器，不能作为无 GPU CI 的伪失败。

## Test Cases & Acceptance Criteria

| ID | 证明目标 | 验收 |
| --- | --- | --- |
| REG-01 | 正常重复 | 相同配置稳定测量报告清晰，无虚假 FAIL |
| REG-02 | 人为引入延迟 | 稳定大于噪声的性能下降被检测为 REGRESSION |
| REG-03 | 噪声区域 | 小于统计噪声时输出 NO_CLEAR_CHANGE |
| REG-04 | 设备/构建/场景错配 | 必须 INCOMPARABLE，不输出性能好坏结论 |
| REG-05 | Invalid / golden fail | 必须 INVALID/FAIL，不得被统计成性能变化 |
| REG-06 | 历史 RHI 债务 | 旧冻结上界、历史 FAIL、schema 均完整保留，未被新 baseline 覆盖 |
| REG-07 | 使用指南与决策报告 | 独立照 HOWTO 运行可复现，优化候选至少包含证据或明确 NONE |

全项 PASS、完整数据/恢复/正确性回归通过后，才能将总计划标 `COMPLETED`。

## Validation

离线故障注入 REG-01～07 为必测；额外选择 CPU/RHI/Editor/Player 各一组真实基准完成比较流程，保存不可比/失败/无明显变化/退化实例。用旧 RHI 比较器验证冻结历史规则未改变。

## Progress

- [x] T5.1 不可变freeze/import、完整来源/分布、硬件/驱动/场景/构建可比性及旧RHI保留。
- [x] T5.2 逐轮P50/P95/P99、实际噪声/区间/预警与五类输出；尾部退化优先。
- [x] T5.3 预算TBD、optimization-candidates.md，无未证实生产优化收益。
- [x] T5.4 真实CPU A/B/A九进程、坏数据副本、HOWTO实际CLI、66项GPU-free检查及独立审计。
- [ ] DEFERRED / D044：合法Player完整三轮集成比较，用户明确延期下次runner；旧D043失败保留。
- [x] D044用户放行本次交付，补采清单与Profiler指南完成；不将缺失数据标为PASS。

细节：[m5-validation-report.md](m5-validation-report.md)。证据根F:/AiluEngine/TestArtifacts/performance-benchmark-m5-20261106-001/。

## Decision Log

不把第一批预测阈值当 performance truth；先建立每台硬件每类 case 的实际噪声再讨论硬门限。

## Surprises & Discoveries

真实CPU注入median P50由0.0332ms变为2.1390ms并报REGRESSION，撤销后0.0332ms/NO_CLEAR_CHANGE；空闲失败重试保留。
RHI/Editor自比较仅证明工具流程；Player不足三轮的原始证据必须拒收。

## Known Follow-ups

- 单独对当前 RHI 历史性能 FAIL 开展定位/优化 ExecPlan；此处只提供可靠事实。
- 后续按价值扩展 RTGI/DDGI/体积云/路径追踪/Editor 中型场景性能；非首版门禁。

## Outcomes

实现与REG-01～07独立比较器验证通过，阶段USER_RELEASED；Player集成数据按D044延期，当前交付归档。未修改生产算法、旧冻结值或历史FAIL。

## Resume Protocol

D044明确允许缺失数据延期，取代本次交付必须先补齐数据的结束门禁。未来采样验收规则不变。
下次runner按Test/BenchmarkUsage.md清单补齐动态Editor/Player完整三轮及Player比较数据，再追加回填报告；历史放行、失败及冻结基线保持。
