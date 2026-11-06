# M2 — CPU workloads: implementation and observed measurements

2026-11-05，`master` / `49e7139483ac46ed33c111154eeb537bf0cff502`，未提交，保留先前 M0/M1 dirty。

**当前M2状态：PASSED / USER_RELEASED**。用户允许暂不锁频，已补验逐次启动前CPU空闲的完整矩阵，见 `m2-idle-release-report.md`。
**下文保留首次执行的历史BLOCKED判定与证据**，不将旧记录反向补证为CPU空闲。没有进入M3。

## Implementation / scope

- `CpuWorkloadBenchmark.cpp`：生产 Register/TransformSystem、JobSystem、RenderGraph 构建/Compile；不初始化 GPU，不 Execute/submit。
- `CpuBenchmark.py`：接入既有 RunBenchmark / AnalyzeBenchmark / schema v1，原始数据、独立进程、来源指纹、统计和错误分类。
- `CpuBenchmarkTests.py`、manifest、schema、用法和 Test CMake target；未修改生产算法、旧 RHI analyzer/comparator 或冻结值。
- TransformSystem/Transform 未导出 DLL，沿用既有 smoke target 方式编译两份**未改动的生产源文件**。Engine 仍来自当前 checkout 的匹配 DLL。
- 原生缓冲预分配；准备、oracle、导出在工作计时外；native 日志 cwd 在任务 output；只在循环结束后写 CSV/JSON。

Transform：1K/10K/100K；flat 全部 dirty；depth2 十节点森林仅10% parents dirty，全部 descendants 更新。固定 seed17，translation-only oracle；
每次验证所有16个矩阵元素、位置、dirty flags、world version、checksum。初次层级排序/矩阵初始化记 setup，steady update 不包含编辑输入。

Jobs：100/1K/10K，16/256 rounds unsigned64 payload；serial 对照4 workers（Wait 的 caller 可帮助执行）。
每个任务单独验证一次 visit、总完成数和输出；固定256-task batches 规避生产4096池上限，不缩减10K总任务数。
schedule/wait 分开记录，二者为各批墙钟和，并非 worker CPU work 或 engine frame critical path。

Graph：10/100/1000 passes；chain / bounded fan-in8；cold logical graph，每pass一个64-byte逻辑buffer。
construct/build/compile 分离；检查实际pass/edge/resource/version/usage、最新handle和无物理资源。record/execute 均不可用。
fan-in8 不宣称 all-to-all dense。准备名称/输入数组、oracle、EndFrame 和析构不计入 work。

## Evidence / reproducible command

证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/`。

完整 cohort：`runs/20261105-142458-cpu-ef591e65/`，入口 `report.json` / `report.md` / `validation.json` / `environment.json`。
每轮保留 `run.json` / `native/cpu-raw.csv` / `frames.csv` / `summary.json` / `validation.json` / stdout/stderr/process 和30个来源文件快照。

```powershell
$env:AILU_BENCHMARK_ROOT = 'F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/optimized'
cmake --preset benchmark
cmake --build --preset build-benchmark --target CpuWorkloadBenchmark
cmake --build --preset build-debug
pwsh -NoProfile -File Test/RunBenchmark.ps1 -Case cpu.suite `
  -Executable F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/optimized/artifacts/out/test/bin/x64/release/CpuWorkloadBenchmark.exe `
  -BuildDirectory F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/optimized/build `
  -OutputRoot F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/runs -WarmupFrames 120 -SampleFrames 120 -Repeats 3 -Workers 4
```

复跑须使用新的唯一run目录；Runner拒绝覆盖原始CSV。`cpu.suite` 低于120warmup/120sample/3repeat直接拒绝；
单case小样本仅为 smoke，不计入 M2全量门禁。使用Python标准库、PowerShell7；未使用build-develop。

## Validation layers

| Item | Result / scope | Evidence |
| --- | --- | --- |
| CPU-01 | 数据/功能 PASS：2模式×3规模×ON/OFF×3轮 | 全部 world oracle、更新次数、checksum；suite cohort |
| CPU-02 | 数据/功能 PASS：2 payload×serial/parallel×3规模×ON/OFF×3轮 | 每任务visit/完成数；所有迭代串行/并行与ON/OFF checksum相同 |
| CPU-03 | CPU编译功能 PASS：2拓扑×3规模×ON/OFF×3轮 | pass/edge/resource/version/usage oracle，无GPU物理资源 |
| CPU-04 | 开关正确性 PASS；纯采样开销归因 **BLOCKED** | ON/OFF所有输出相同；aggregate差值带噪声，未锁频 |
| CPU-05 | 描述性报告 PASS；严格受控性能验收 **BLOCKED** | 三档规模P50/P95/吞吐/边际成本/比率，环境限制显式保留 |
| CPU parser / Runner regression | PASS：8+11 tests | unit-final-03.log、core-final.log、tests-final.json（core） |
| 最小Debug native / Release adapter | PASS：9类原生与真实Release graph adapter | debug-smoke-02/validation.json；preflight.json/log |
| 完整Debug / 隔离Release | PASS：最终exit0，Release MaxSpeed(/O2)，四重型开关OFF | build-debug-final.json/log；build-benchmark-final.json/log |
| 独立统计/来源/重算 | PASS：162轮、4860源码快照；全部重算字节一致 | independent-audit.py/json/log |
| 工作区/静态 | PASS：11份无关起始dirty文件hash相同、原日志恢复、语法/行宽/diff通过 | workspace-static-validation.json、final-diff-check.log |
| M2 固定CPU频率约束 | **BLOCKED** | environment.json：balanced、5%/100%；frequency_control=NOT_CONTROLLED |

54组配置、162个独立native进程，38,880 raw rows（每轮120warmup+120sample）。有效计时sample9,720条，
另9,720条关闭采样的正确性对照；未删除慢帧/异常值。独立审计从raw重新算median和inclusive P95，
162轮frames/summary/validation离线重算后字节一致。suite exit0只表示数据/功能验证PASS；其 `milestone_gate.status=BLOCKED` 明确保留。

## Observed scaling (not a controlled baseline)

下表为三轮P50的中位数，单位ms，三个规模从小到大。每轮P50/P95和跨轮范围、归一化吞吐、相邻规模边际成本和倍率均在report中，
不把本表当正式回归阈值，不外推整帧收益。

| Workload | Small | Medium | Large |
| --- | ---: | ---: | ---: |
| Transform flat (1K/10K/100K) | 0.06765 | 1.59945 | 19.23540 |
| Transform parent-dirty (1K/10K/100K) | 0.12770 | 2.02190 | 23.98425 |
| Serial short (100/1K/10K) | 0.00340 | 0.04235 | 0.33460 |
| Parallel short (100/1K/10K) | 0.16130 | 1.76660 | 14.97050 |
| Serial medium (100/1K/10K) | 0.06550 | 0.61320 | 5.74710 |
| Parallel medium (100/1K/10K) | 0.16375 | 1.59715 | 14.28325 |
| Graph chain (10/100/1000) | 0.02605 | 0.22960 | 2.55785 |
| Graph fan-in8 (10/100/1000) | 0.04050 | 0.52235 | 6.14300 |

空对照三轮P50中位数为0（时钟分辨率下限），P95为0.0001ms；保留真实0，吞吐留null，未用epsilon制造无限吞吐。
关闭采样时禁用所有每次迭代work/phase clocks；work P50/P95均null，保留功能结果和整段sample loop墙钟。
ON/OFF对比同一loop scope（包含prepare/oracle/正确性存储，不包含导出/setup）的mean，带符号差值范围为
−4.62005～+4.66622ms/iteration。该范围包含运行噪声，**不能**解释为纯计时成本或负开销；未扣减工作样本。
未从三个噪声点拟合线性T0+C*N，固定成本仅报告empty clock floor。此前准备/oracle会触碰缓存，无flush；不是cold-cache对比。

## Environment / remaining gate

i7-8700，12 logical processors，L2=1536KiB / L3=12288KiB（CIM报告）。162轮affinity均4095，suite前后相同balanced plan。
CIM端点均报告3192MHz，它不构成连续运行频率或turbo/温度证据。原电源设置最小5%/最大100%，Runner未设置/验证频率锁。
内存为native完成采样后的process working set/private commit端点，以及实际Transform/Hierarchy struct sizes；不是per-frame或总fixture独占内存。

M2 Architecture Constraints明确要求“固定相同 CPU 频率/电源模式和 affinity 记录”。本轮未改变系统级电源策略、频率或用户进程，
也未用端点频率相同替代锁频证据。故实现完成、数据完整性通过，阶段仍BLOCKED；需要满足该实验条件后复跑，
确认计时/收集差值的噪声和归因，再接受M2，不读取/实施M3。

## Rejected attempts / restoration

build-cpu-debug-01：枚举命名空间错误；02：Dispatch literal匹配了variadic重载；03：未导出Transform链接失败。
按正确生产接口/既有smoke链接做法修复后04/05及最终Debug/Release均通过，旧日志不覆盖。
首次Debug fixture未RegisterComponent，断言中断；本地cdb定位后修正组件注册、Log/TimeMgr生命周期。
该断言追加到checkout日志的两行已单独归档，严格核对原始内容后仅移除本任务追加；之后所有native日志cwd均在独立任务目录。
未改资产、Editor设置、常用preset；无CpuWorkloadBenchmark残留。原M0/M1数据和RHI历史FAIL保持不变。
