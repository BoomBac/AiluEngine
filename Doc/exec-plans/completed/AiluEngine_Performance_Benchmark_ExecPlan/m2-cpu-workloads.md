# M2 — CPU Workload Scaling Benchmarks

**Status: PASSED / USER_RELEASED**。2026-11-05用户明确放宽条件：“暂时不用锁频，测试前确认cpu空闲即可，可以放行”。
已完成每次启动前CPU空闲检查的完整矩阵及独立审计；见m2-idle-release-report.md。旧BLOCKED证据保留，不进入M3。

## Purpose

建立能辨识固定开销、单位工作量成本与规模退化点的 CPU 受控基准，而不被 GPU/Present/Profiler 误导。

## Scope

ECS Transform、JobSystem 小任务调度、CPU 侧 Command/RenderGraph 准备（选可纯 CPU 执行的路径）；三种工作负载每种至少三个规模。

## Non-goals

不更改 ECS/JobSystem/RenderGraph 算法；不以伪造无操作任务替代真实功能；GPU 提交与显卡驱动成本留待 M3。

## Architecture Constraints

- 测试应使用真正生产接口、有效输入，并校验输出与计数；不要只测函数指针调用或空 lambda。
- 计时范围只覆盖被测工作，不包括构造工作负载、CPU/GPU 资源加载、日志、校验/导出。
- 用户2026-11-05放行口径：暂不要求锁频；每次native启动前确认CPU空闲，保留电源模式、频率端点和affinity记录。
  Runner使用GetSystemTimes差值，连续3×0.5秒总CPU忙碌率均≤10%才启动；最多等待20秒，否则BLOCKED。
  不把未锁频或带噪声开销差值作为本阶段阻塞，不将差值解释为纯采样开销；不同线程数/单线程模式仍作为不同case。
- 对有资源全局依赖的子系统，确实不能无设备运行时将其移至 M3 GPU fixture，不写假 mock 结果。

## Baseline

M1 已提供 Runner/Schema/有效性检测；`Engine/Src/Scene/TransformSystem.cpp`、`Engine/Inc/Framework/Common/ThreadPool.h`、`Engine/Src/Render/CommandBuffer.cpp`、`Engine/Src/Render/RenderGraph/RenderGraph.cpp` 已有 Profile Block/实现入口，执行时按 HEAD 核查。

## Target Outcome

至少三条通过校验的 CPU 性能扩展曲线：`N→P50/P95`、固定成本估计、每秒吞吐、总工作量与缓存/内存背景信息。

## Relevant Files

`Engine/Src/Scene/TransformSystem.cpp`、`Engine/Src/Scene/Scene.cpp`、`Engine/Inc/Framework/Common/ThreadPool.h`、`Engine/Src/Render/CommandBuffer.cpp`、`Engine/Src/Render/RenderGraph/RenderGraph.cpp`、`Test/CMakeLists.txt`、M1 Runner。

## Milestones

总计划 M2；完成后 M3 开展 GPU/RHI。

## Current Milestone / Implementation Steps

### T2.1 — CPU-ECS-TRANSFORM

- 构造 1K / 10K / 100K（如机器不足可配置，数量不能静默缩减）个可更新 Transform；使用固定 seed/层级深度/脏节点比例。
- 至少两种模式：flat 100% dirty；hierarchy 10% parents dirty（子节点必须传播更新）。单独标注构建/上传初始成本，不计入 steady update。
- 断言最终世界矩阵/位置与独立小规模 oracle 一致；每轮累积 checksum 防止优化编译移除工作。
- 输出 `entities_updated` / `ms` / `entities_per_sec` / `bytes`（如可测）；相同输入重复测量。

### T2.2 — CPU-JOBS-DISPATCH

- 比较顺序执行与多线程 JobSystem；任务数量 100 / 1K / 10K，payload 取短/中两种确定性运算。
- 每轮 wait 到所有任务正确完成，验证处理次数/原子计数/输出 checksum，无任务丢失、死锁或数据竞争。
- 将 `schedule_ms`、`wait_ms`、`wall_ms` 分离，检查小任务是否调度开销超过实际计算收益。
- 任务内计算需要可防消除，但不能用 sleep 模拟计算成本；线程数作为 case 参数。

### T2.3 — CPU-COMMAND-BUILD / CPU-RG-PREPARE

- 优先用现有 `CommandBuffer` 的 CPU 命令构建和 `RenderGraph` 构建/编译，不立即触及真实 DX12 submit；如生产路径必须创建设备，转移为 M3 但保证第三个 CPU case 使用等价真实 CPU 接口。
- 命令/Pass 数 10 / 100 / 1000；分别考察“相同 material/state”和“频繁 state change”；RG 可考察稀疏/密集依赖与资源版本数。
- 拆分 `construct/build`、`compile`、`record`，避免把帧间缓存命中与 cold compile 混在一起；输出实际 command/pass/edge/resource 数和校验。
- 确保不将初始化、绘制或 GPU Fence wait 纳入 CPU microbenchmark。

### T2.4 — 开销对照、尺度分析、报告

- 添加同等 Harness 下的 empty-control / disabled-statistics 对照；估计计时/收集开销。
- 对连续相邻规模做边际成本 `(T2-T1)/(N2-N1)`、归一化吞吐、倍增比；仅在数据足够且合理时拟合 `T(N)=T0+C*N`，不要把拟合当性能标准。
- 每个 case 至少三次独立运行；P95 应按逐样本计算，并呈现跨重复范围，而不是只输出一个平均 FPS。
- 报告使用真实机器实测数字，不写“预计达到 X M/s”作为验收门槛。

## Test Cases & Acceptance Criteria

| ID | 用例 | Gate |
| --- | --- | --- |
| CPU-01 | Transform flat/parent dirty | 结果 oracle 正确，数量/层级/dirty 数匹配；三档规模三轮有效 |
| CPU-02 | JobSystem short/medium payload | 总任务完成、无丢失/死锁；串行/并行标签清楚；schedule/wait 分离 |
| CPU-03 | Command/Graph CPU case | 真实生产 API、确定性 command/pass 数与输出，三档规模 |
| CPU-04 | 计时开关对照 | 禁用采样功能同等；报告开关差值/噪声，无逐事件日志热点；用户放行不要求隔离纯开销 |
| CPU-05 | 完整分析报告 | 规模曲线 + P50/P95 + 归一化吞吐 + 数据指纹 + 可重复命令 |

全部 PASS、优化构建运行无正确性错误，才进入 M3。

## Validation

使用优化构建对 CPU-01～05 分别执行三次独立运行，保存固定 seed、校验 checksum、规模/线程数、原始时间样本和统计关闭对照。任何空执行或样本数量变化都不得标 PASS。

## Progress

T2.1–T2.4完成，三档规模/三轮/ON-OFF全量数据、报告和逐次启动前CPU空闲证据通过。
54组、162轮/38,880 raw rows，9,720 timed samples；162份空闲检查、10+11 tests、Debug构建和独立重算通过。
复用未改动的Release/O2原生实现；未锁频/开销噪声按用户条件保留为限制，M2 PASSED / USER_RELEASED。详见 `progress.md`。

## Decision Log

CPU 微基准先覆盖高价值/稳定路径；GPU 依赖不可消除的 workload 通过证据转交 M3，不打假桩凑数。

## Surprises & Discoveries

待测。

## Known Follow-ups

M5 可能依据真实规模曲线单独建议 ECS/Job 调度优化，不在 M2 改生产实现。

## Outcomes

实现、数据完整性和逐次CPU空闲门禁通过；M2 PASSED / USER_RELEASED，未进入M3。

## Resume Protocol

M1 Gate 确认 → 完成 T2.1–T2.4 → 逐项 CPU-01～05 验收 → 更新 progress；无证据不得前进。
