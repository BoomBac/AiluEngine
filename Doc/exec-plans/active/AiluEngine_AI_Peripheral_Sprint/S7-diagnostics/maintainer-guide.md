# S7 维护者指南

## Public API

`python -B Tools/DiagnosticsDashboard/dashboard.py inspect <输入目录或JSON> --output <全新目录>`。
`profile <profile.json> --view self|inclusive|file --query <关键词> --module <模块名> --minimum-samples 10 --minimum-share 0.01 --output <全新目录>`。
`freeze --runs <3个以上独立repeat目录> --output <新baseline.json>`；`compare --baseline <baseline.json> --runs <repeat目录...> --metrics <指标...> --budgets <可选JSON> --output <全新目录>`。
每次写出 report.json/report.html；inspect 保留原 metric 统计，不隐式更改单位。`ConvertUnit` 仅转换展示值，保留 source_value/source_unit。
Compare 的预算是原 oracle 参数；原回归百分比/噪声 Gate 不提供覆盖入口。退出码 0=有效结果、1=REGRESSION、2=INVALID/INCOMPARABLE/输入输出错误。

## Ownership

Python 值对象由调用方持有；只读外部文件，记录绝对路径和 SHA256。不持有 Engine、Scene、GPU 或 Editor 指针。
producer、Benchmark schema、CompareBenchmark oracle 均由原模块拥有，S7 不复制或修改原判定。

## Lifecycle

同步单次运行，读取→适配/分析→创建新目录→输出。拒绝已有输出目录，不覆盖历史证据。无后台服务和全局状态。

## Threading

单线程离线分析。真实 CPU 数据准备仅通过 `PeripheralWorkspace.ps1 -action Invoke -resource Cpu` 调用本目录 CollectDebugBenchmark.py。
该辅助入口保留公开 RunCpu 的独立进程、checksum oracle、每轮 CheckCpuIdle；失败返回原退出码，不自动重试或终止其他进程。

## Data Flow

Benchmark(run+summary)→version1 adapter；Profile legacy 输出→self/inclusive/file 筛选及原调用链；ImageCapture manifest→索引与文件状态。
Compare→动态加载冻结仓库 `Test/CompareBenchmark.py`→原 Freeze/Compare→原结果加 S7 外层版本。源 profile 的 Top 表可能已截断，筛选只作用于已有行。
原链不等于完整调用树，热点行的 thread 集合也不能恢复逐线程热点。缺少被测 SHA、build、machine、driver 明确 null/unavailable。

## Dependencies

Python 标准库；性能对比依赖同仓库现有 Test/CompareBenchmark.py。无需网络、Node、Editor 或新 SDK。
CollectDebugBenchmark.py 另需已构建的独立 Debug CpuWorkloadBenchmark、Engine DLL、CMakeCache、Windows PowerShell 环境查询能力。
原 RunCpu 的最后完整性检查固定读取 Engine.dll，Debug 实际加载 Engine_d.dll；辅助入口仅在任务私有 binary 目录建立字节相同的校验别名，记录两个 hash，不替换原加载模块。

## Failure Behavior

拒绝未知 schema、NaN/Infinity、截断、未知单位、无效覆盖率和 payload 路径逃逸。ReadJson 限制 64 MiB，最多读取 cap+1。
未知/缺失身份不得用当前 dashboard checkout 代填。INVALID/INCOMPARABLE 阻止回归结论；REGRESSION 原样保留。
CPU sum/span、inclusive、frame wall 和 GPU queue elapsed 不可相加；CPU 采样估计不是 wall time，queue elapsed 不是 GPU busy。
HTML 转义全部外部字段，CSP 禁用脚本和外部资源；报告只展示离线数据，不创建执行链接。

## Removal

删除 Tools/DiagnosticsDashboard、Test/DiagnosticsDashboard 及自有计划改动即可；无共享注册/glue，回滚对应 S7 commits。不删除冻结证据或其他任务文件。

## Validation

`Validate.ps1 -milestone m0|m1 -output <全新F盘目录> [-benchmark <真实benchmark-manifest.json>]` 同时执行 Check 与 Cpu wrapper。
实际证据和 Gate 见 progress.md。Debug 仅验收正确性/消费能力，不作 Release 性能证明；Editor/GPU/视觉集成单独验收。

RHI 已注册 producer：CollectRhiBenchmark.py 原样调用 RunBenchmark.Main 的 rhi.compute65，三轮、30 warmup、60 sample、seed17。
必须经 Gpu wrapper 且提前取得协调者预约，不依赖外部真实项目。保留 RunRhiValidation/AnalyzeRhiPerformance/BenchmarkData/CompareBenchmark 全部原始检查。
结果索引严格按 output/run_id/rhi.compute65/repeats.json 解析，并调用原 LoadCohort 校验；已有完整结果可用
`CollectRhiBenchmark.py --index-existing --output <原证据根>` 离线重建索引，无需重复 GPU。
RhiValidation 的本次隔离 include 环境补充及最小集成请求见 integration-request.md IR-S7-002。
