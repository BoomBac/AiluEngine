# Benchmark HOWTO

在仓库根目录执行。产物必须写入 `F:/AiluEngine/TestArtifacts/<新任务目录>`；所有失败保留，重试使用新目录。

## 无 GPU 自动检查

```powershell
python -B Test/RunBenchmarkSmoke.py --artifact-root F:/AiluEngine/TestArtifacts/benchmark-smoke-new
cmake --build --preset build-debug --target CpuWorkloadBenchmark
```

第一条检查 runner、CPU oracle、E2E 离线数据和 M5 比较器，不启动 GPU/Editor/Player。正式 GPU 测量需要专用机器、正确驱动和对应 case 的前台条件。

## 新增 case 与运行

在 `Test/BenchmarkCases.json` 声明稳定 ID、version、adapter、真实固定工作量和正确性 oracle。改变场景、规模、分辨率或图像验收规则必须保留版本/指纹差异。
E2E fixture 定义在 `Test/E2eBenchmarkCases.json`。不可通过缩减工作量、删慢帧或改写旧结果获得通过。
本机 CPU Release 实际验证命令如下（路径指向本轮独立构建；换机器先生成自己的 Release benchmark 构建）：

```powershell
$optimized = 'F:/AiluEngine/TestArtifacts/performance-benchmark-m4-20261106-001/optimized'
python -B Test/RunBenchmark.py --case cpu.jobs.serial.short --size 1000 --executable "$optimized/artifacts/out/test/bin/x64/release/CpuWorkloadBenchmark.exe" --build-directory "$optimized/build" --output-root F:/AiluEngine/TestArtifacts/cpu-new --warmup-frames 120 --sample-frames 120 --repeats 3 --timeout-seconds 120
```

每次 native 启动前必须连续三次 0.5 秒 CPU 忙碌率≤10%；等待20秒仍不满足则 BLOCKED。未锁频的噪声限制继续保留。
`--regression-rounds 1000000` 仅用于独立 CPU 测试的真实额外工作注入；正常测量默认0。它不改变原逻辑工作量/checksum，单独记录 `fault_injection`。
只支持非 graph 的 CPU case；native 会拒绝非法参数。按 A1(0)→B(1000000)→A2(0) 三组三轮验证撤销，不能把 B 冻成正常基线。

## 显式冻结、导入与比较

```powershell
$cohort = 'F:/AiluEngine/TestArtifacts/performance-benchmark-m5-20261106-001/cpu-aba-144417/A1/20261106-144417-4cdd86a6/cpu.jobs.serial.short.1000.on'
$runs = @("$cohort/01", "$cohort/02", "$cohort/03")
python -B Test/CompareBenchmark.py freeze --runs $runs --output F:/AiluEngine/TestArtifacts/baseline-new/cpu.json
python -B Test/CompareBenchmark.py import F:/AiluEngine/TestArtifacts/baseline-new/cpu.json --output F:/AiluEngine/TestArtifacts/baseline-new/cpu-import.json
python -B Test/CompareBenchmark.py compare F:/AiluEngine/TestArtifacts/baseline-new/cpu.json --runs $runs --metric cpu_work_wall_ms --output F:/AiluEngine/TestArtifacts/baseline-new/self.json
```

输出路径必须不存在；冻结不覆盖。快照包含原 run/summary/validation、全部帧、来源文件 SHA、硬件/构建/工作量与逐轮分布，`baseline_id` 校验整个 payload。
导入保留 ID。比较其他候选时仅替换 `--runs`，至少三次独立进程；不按耗时选轮。原 SHA/二进制留在快照，但允许代码版本改变；工作量、编译配置/开关、设备/驱动、分辨率与统计模式必须相同。

## 读结果与定位

- `INVALID`：先查 launch/validation/golden、帧数、整数 ID、Fence、NaN；不会输出性能好坏结论。上游 FAIL/BLOCKED 原因保留，比较器将不可用测量统一拒收。
- `INCOMPARABLE`：设备、驱动、场景、case/version、构建/采样模式不一致；明确另冻新基线，不能重置旧历史债务。
- `NO_CLEAR_CHANGE`：逐轮区间重叠、差值未超过噪声或预警参考；不是性能通过证明。自比较只验证流程，不是独立 A/A 重测。
- `REGRESSION / IMPROVEMENT`：逐轮 P50/P95/P99 的 median 差值同时超过两组 range 和5%/10%/10%参考，且 min/max 区间分离。任何指标退化优先，不能用平均值抵消；使用 A/B/A 复测。

报告包含逐轮分位数、min/max、range、stdev、delta_ms/%和判定理由。`--metric` 可重复指定；不指定则检查所有可用 ms 指标。
产品预算未冻结，默认 `TBD`；`--budgets <JSON>` 可显式传入如 `{ "cpu_work_wall_ms": 预算数值 }`，报告 budget_gap，不把16.67ms示例套给704×384场景。
退出码0表示改善/无明确变化，1表示退化，2表示无效/不可比；冻结/导入失败会非零退出且不会覆盖目标。

发生真实退化后先固定同机/同配置并检查时钟、温度、后台和前台证据，再用 Visual Studio Profiler 定位 CPU 热点/调用路径、PIX 检查实际队列/Pass/等待。
开启 profiler/PIX 的诊断结果单独保存，不混入低扰动正式基线；局部耗时、queue elapsed 和 GPU busy 含义不同，不相加推算整帧收益。
旧 `Test/CompareRhiPerformance.py` 继续负责原冻结上界；RTX5070原始历史数据缺失时仍是 UNKNOWN/INCOMPARABLE，不能据GTX1050新结果关闭历史 FAIL。

## User release and next profiling session

当前交付按D044 USER_RELEASED归档；下一次完整runner优先补动态Editor/Player完整三轮及Player比较数据，清单见Test/BenchmarkUsage.md。
缺失数据/旧失败保留，Player运行期故障未修复。Profiler操作、产物与诊断到Release验证流程见Test/ProfilingUsage.md。
