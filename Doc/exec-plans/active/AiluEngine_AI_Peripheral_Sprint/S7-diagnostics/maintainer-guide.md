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

## M2 capture / 图像

`dashboard.py capture <S7 immutable-capture.json> --event-type draw --state skipped_pso_not_ready --pass-query <名称> --resource-handle 7 --output <新目录>`。
写出 report.json/report.html/capture.dot，资源节点为 handle+version；资源 ID、usage、subresource 及原始 barrier 位保留。
`dashboard.py image <png或dds> --channel r --pixel 10 10 --output <新目录>`；`replay <capture.json>` 使用同样通道/像素参数。
支持 PNG8 gray/RGB/RGBA（非交错）与单层单mip DDS DX10 R8/R32F/RGBA16F/RGBA32F，其他格式明确拒绝。
PNG 数值是 display 域，DDS 浮点保持 native linear 原值；不做曝光、色彩空间或格式猜测。直方图范围取实际 min..max，固定单值落第一 bin。

`native/CaptureExporter.h` 的 WriteCapture 只借用 `const FrameCapture&` 同步写出 S7 自有 version1 格式，不修改 Engine capture producer/schema。
调用者必须在原 capture owner 合法持有期调用，不留存指针；只读 CPU metadata，无 GPU API/资源所有权或线程切换。
受控 native fixture 用未改动的公共 Writer/Finalizer 生成五个事件、两个 pass、三个访问；它没有 GPU，executed 仅为受控 metadata，不能声称 GPU 已执行。
真实序列回放另使用历史 ImageCapture 文件，二者在测试报告分列。缺失物理 allocation/alias/lifetime 明确 null。

原生构建最小接入：仅私有 build/s7/CMakeCache.txt 设置
`CMAKE_PROJECT_INCLUDE:FILEPATH=<物理worktree>/Tools/DiagnosticsDashboard/native/Targets.cmake`，再经 wrapper Configure/Build target DiagnosticsDashboardNativeFixture。
未编辑共享 CMake/preset bridge。该 target 编译三份未改动的 FrameCapture 源文件加自有 fixture，纯 CPU，不依赖 Engine DLL 或 live session。
移除：清除私有 cache 的此键后重新 Configure，删除 S7 自有 target 文件；不影响任何共享 target。

## M3 PSO / 内存 / 历史

`dashboard.py diagnostics <Benchmark repeat目录> --output <新目录>`：读取已核实 RHI native/frame-metrics.csv 的逐帧 PSO 观测、累计编译计数端点及已有 bytes 指标。
累计 counter 的 observed_delta 只表示所选样本首尾差，排除更早初始化/预热，不把 counter 值相加。
`pso <S7 capture.json>`：原 key/lookup 结果和 captured skipped-Pso 事件；distinct observed keys 不是全局 cache 数量，creation_requested 不是成功编译。
`memory <MemoryDiagnostics run目录>`：只读原 schema v1 memory.json/manifest.json 与 raw engine 文件；MemoryOracleBridge.py 在独立 Python import 空间调用既有 LoadRunBundle/ReconcileRun，避免 S7 analysis.py 与原 analysis 包重名。
原 alias/shared_backing/shares_backing 去重及全部 anomaly 原样保留；S7 不复制原算法、不做跨域加总。缺 resident/physical allocated 字段明确 null。
历史真实 external memory 是 PowerShell 进程，不是 Engine/GPU 采集；原 process、来源、non_atomic、未知 build/SHA 保留。

`history --inputs <目录或文件...> [--build-id <SHA:exehash>] [--capture-id <source身份>] --output <新目录>`。
只访问显式输入；未知 build 不合并，不按日期、父目录或面板 checkout 推断身份。capture_id 是来源路径/哈希集合摘要，frame IDs 原样保留，不能等同。

M3 Python-only，Engine 编译 N/A；新 native target 无变更。真实RHI字段与原 performance-analysis 对照、真实MemoryDiagnostics、alias/不同key负控和CLI历史筛选均有独立证据。

## M4 离线交付

`dashboard.py bundle --inputs <真实Benchmark repeat目录> <真实capture.json> <真实profile.json> --output <全新F盘目录>`。
根 report.html 可导航各类型报告；每份报告同时输出自动主题、Light、Dark 和完整 JSON，源数据文件链接与 SHA256 可直接回溯。
颜色参考 B1 Light/Dark 的语义色，但这是独立浏览器报告，不是 Editor panel；不注册窗口、不使用 Editor/native UI 或其配置。
表格最多展示前500行，原数据完整保存在 report.json；HTML原始JSON预览最多128KiB，明确标出截断，避免大报告DOM膨胀。

所有 CLI 命令支持 `--cancel-file <标记路径>`，在解析/分析/导出阶段边界检查；已有标记返回130且不创建报告。
在写出后收到取消则 report-status.json=CANCELLED，失败=FAIL，全部文件成功写完才 COMPLETE。同步JSON解析期间不创建新线程或强行中断库调用，取消粒度为阶段边界。
报告 COMPLETE 只表示导出完成，不替代 producer 的 PASS/FAIL；bundle 原数据失败会保留且返回非零。

完整回归：`Validate.ps1 -milestone all -output <全新F盘目录> -benchmark <真实benchmark-manifest.json>`，内部先Check，再单次Cpu wrapper执行M0–M4；不重跑GPU producer。
双主题渲染：先取得统一资源预约，然后经 `Invoke -resource Desktop -command_path <物理worktree>/Tools/DiagnosticsDashboard/Render-Themes.ps1`
传 `-report_directory <真实报告子目录> -output <全新F盘目录>`。使用本任务独立Edge profile、离线file://、--disable-gpu和有界自有进程，只操作本任务文件。
浏览器渲染传输、截图数值分析、可读性检查与Editor原生输入是不同证据；此任务无Editor panel，Editor双主题控件/输入不适用。
