# 性能测试与分析统一入口

## Purpose / Scope / Non-goals

本页汇总 AiluEngine 已有的性能测试方式、适用场景和操作文档。先按问题选择工具，再进入对应指南执行。
覆盖 CPU、GPU/RHI、Renderer CPU、Editor/Player、UI、内存、基线比较及离线报告；具体参数和判定规则由各工具维护，
本页不复制完整命令、不定义新的性能阈值，也不代表这些测试已在当前机器全部通过。

## 按问题选择测试方式

| 要回答的问题 | 测试方式 / 入口 | 适用范围与结果 | 对应文档 |
| --- | --- | --- | --- |
| 当前项目哪里慢，Editor/UI 是否反复重绘或上传？ | `Tools/Profiling/CaptureEditorProfileBlocks.ps1` | 按帧/线程的 block 事件、UI draw/upload/cache 和 widget 统计；Debug 诊断，最多 300 个采样帧 | [Profiling workflow](ProfilingUsage.md) |
| 哪些 C++ 函数、调用链或线程占用 CPU？ | Visual Studio CPU Usage；必要时单独使用 Instrumentation | CPU Usage 定位活跃计算热点；Instrumentation 调查调用次数、elapsed time 和等待；需要匹配的二进制/PDB | [VS 采集与分析流程](ProfilingUsage.md) |
| 如何自动采集当前 Editor/CPU 进程并生成分析报告？ | `Tools/Profiling/CaptureVsCpuProfile.ps1` | VSDiagnostics CPU Usage；支持启动独立可见/隐藏目标或附加现有 PID，产出 `.diagsession` 和解析报告 | [VS 采集与分析流程](ProfilingUsage.md) |
| 如何把已有 VS 采集结果转成可分析的数据？ | `Tools/DiagSessionProfiler/Analyze-DiagSession.ps1` | `.diagsession` → 热点、源码位置、调用链、时间线及 `report.md` / `profile.json` | [DiagSessionProfiler](../Tools/DiagSessionProfiler/README.md) |
| Transform、JobSystem 或 Graph 构建随规模如何变化？ | `RunBenchmark.py --case cpu.*` | 无 GPU 设备的 CPU 微基准；真实生产算法、独立结果校验、规模曲线及统计 ON/OFF 对照 | [CPU workloads](BenchmarkUsage.md#cpu-workloads-m2) |
| Draw、PSO/材质切换、Instancing、像素/Compute 或 Graph 负载有多贵？ | `RunBenchmark.py --case gpu.*` | 离屏 GPU 工作负载与 CPU 录制/提交等分项；不包含 Present | [GPU/RHI Benchmark 指南](BenchmarkUsage.md) |
| 需要复查 RHI Compute 性能/正确性基线？ | `RunBenchmark.py --case rhi.compute65`；`CompareBenchmark.py` | 保留 Debug probe、golden/Fence；新比较使用标准化报告和独立重复，不将历史数据视为整引擎 Release 帧率 | [Benchmark 指南](BenchmarkUsage.md)、[历史比较边界](../Doc/exec-plans/completed/AiluEngine_Performance_Benchmark_ExecPlan/HOWTO.md) |
| Scene Preparation、Culling、Draw Submission、多 View 的 CPU 成本如何？ | `RunBenchmark.py --case render.cpu.*` | 正常 Editor Renderer + DX12；按 Primitive 数、脏比例、可见比例、状态分布和 View 数控制变量 | [Renderer CPU scenarios](BenchmarkUsage.md#renderer-cpu-scenarios-m1) |
| Editor/Player 运行整个场景时的帧耗时和等待如何？ | `editor.idle`、`editor.scene_dynamic`、`player.raster` | 真实窗口 E2E；整帧、逻辑/录制/UI/等待等各自口径，独立 Debug 正确性参考 | [Editor/Player scenarios](BenchmarkUsage.md#editorplayer-scenarios-m4) |
| 空 Editor 的低扰动帧间隔是多少？ | `editor.empty.wall`；Debug 参考 `editor.empty` | 连续帧边界的 wall interval，包含 Present/等待；不是纯 CPU 工作时间 | [Isolated optimized collection](BenchmarkUsage.md#isolated-optimized-collection) |
| GPU Pass、队列空隙或 Present/Fence 在哪里等待？ | PIX，单独诊断采集 | 队列/Pass/同步关系；记录采集配置，与正式 Benchmark 分开 | [GPU 分析与正确性流程](ProfilingUsage.md) |
| 内存由谁占用，场景重载/Resize/长时间运行后是否持续增长？ | `Tools/MemoryDiagnostics/memory_diag.py`；`memory.*` Benchmark | Working Set、Private Commit、可选 VMMap 与 Engine/GPU inventory；diff、growth、top 和循环场景 | [MemoryDiagnostics](../Tools/MemoryDiagnostics/README.md)、[支持与验证边界](../Tools/MemoryDiagnostics/VALIDATION.md) |
| 修改后到底改善还是退化？ | `CompareBenchmark.py freeze / import / compare` | 冻结独立重复结果，校验可比性，比较 P50/P95/P99 与重复运行噪声 | [冻结与比较 HOWTO](../Doc/exec-plans/completed/AiluEngine_Performance_Benchmark_ExecPlan/HOWTO.md) |
| 如何汇总 Renderer CPU 的规模和控制变量曲线？ | `RenderCpuBenchmarkReport.py` | 从 E2E `report.json` 汇总 `report.md`、`report.json`、`curves.csv`；未跑项保留 `NOT_RUN` | [Renderer CPU 报告](BenchmarkUsage.md#renderer-cpu-scenarios-m1) |
| 如何查看已有 Benchmark、调用栈、图像和内存报告？ | `Tools/DiagnosticsDashboard/dashboard.py` | 离线 inspect/profile/compare/bundle 等；保留源数据单位、口径与缺失原因，生成 HTML/JSON | [DiagnosticsDashboard](../Tools/DiagnosticsDashboard/README.md) |
| 如何先检查 Runner/分析器本身是否工作？ | `RunBenchmarkSmoke.py` | 无 GPU、无 Editor/Player 的离线数据与比较器检查；不产生原生性能结论 | [无 GPU 自动检查](../Doc/exec-plans/completed/AiluEngine_Performance_Benchmark_ExecPlan/HOWTO.md) |

## 建议执行顺序 / Architecture Constraints

1. **固定问题和工作量。** 记录 checkout/SHA/dirty、目标 exe 和 Engine DLL、项目/场景、相机、分辨率、VSync、线程及窗口模式。
   小型固定 fixture 只能说明该 workload；实际游戏场景的收益需要匹配的 case 和正确性校验。
2. **先定位。** CPU/UI 先看 Profile Block 或 VS；GPU 看 PIX；内存先用低开销 L0/L1 和趋势分析。
   Profile Block 脚本使用正常 Editor 初始化/保存路径，不具备 E2E Runner 的配置隔离，先保存工作并固定启动配置。
3. **做相关正确性检查。** 默认编译验证使用 `cmake --build --preset build-debug`。
   渲染变化的图像/时序验证按 [render-frame-validation 技能](../.agents/skills/ailu-render-frame-validation/SKILL.md) 执行。
4. **正式测量使用对应 Release 工作流。** [独立 benchmark preset](BenchmarkUsage.md#isolated-optimized-collection) 使用隔离构建，
   关闭 Tracy、Engine Profiler、D3D debug layer 和 PIX markers；不以 Debug 或 `develop` 数字代替优化构建结论。
5. **完整采样后比较。** CPU/GPU 微基准通常为 120 warmup、120 samples、3 个独立进程；
   Editor/Player/Renderer CPU 正式场景至少为 120 warmup、300 samples、3 个独立进程，并匹配独立 Debug reference。
   内存循环/时长由对应 case 定义，不套用帧时间的采样规则。
6. **保留全部证据。** 使用新的 `F:/AiluEngine/TestArtifacts/<任务目录>/`；保留失败、慢帧和原始数据。
   正式采样期间不要同时构建、附加 Profiler 或运行其他 GPU 测试；遵循 Runner 的互斥、CPU idle 和对应窗口模式门禁。
7. **解释结果再决定优化。** 用同机、同 case/version、相同构建开关/工作量/设备配置的数据冻结与比较；
   收益不稳定或出现退化时做 A/B/A，不挑选有利轮次。产品性能预算需要单独明确。

Renderer CPU 支持 `--background` 隐藏窗口采样，匹配的 Debug reference 也必须采用相同模式；
前台与后台数据单独分组。该选项不能泛用于其他 E2E case，具体限制见对应指南。

## 结果怎么读

| 输出 | 用途 |
| --- | --- |
| Benchmark `run.json` / `native/` | 测量身份、构建/硬件/配置、实际命令及原始证据 |
| Benchmark `frames.csv` | 逐帧指标、有效性、缺失/不可用原因；不删除失败行或慢帧 |
| Benchmark `summary.json` / `validation.json` | 单位、口径、有效数量、P50/P95/P99 及采样/正确性判定 |
| Profile Block 的 `profile-block-*.csv` / `ui-*-summary.csv` | 初步定位 block、线程、UI 绘制与上传成本 |
| DiagSessionProfiler `report.md` / `profile.json` | CPU 采样热点、调用链及符号解析可信度 |
| MemoryDiagnostics `manifest.json` / `memory.json` / `summary.md` | 内存采集身份、分域观测、归因和可用性；格式不同于 Benchmark |
| 比较器 / Renderer 报告 / Dashboard | 回归判定、规模曲线或展示；以原 producer 的验证状态和数据定义为准 |

Benchmark `PASS` 表示采样完整性及要求的正确性通过，不表示性能更快或达到产品预算。
`FAIL`、`INVALID`、`BLOCKED`、`SKIPPED` 的含义见 [Output and schema](BenchmarkUsage.md#output-and-schema)；
工具之间的退出码并不统一，内存等独立 CLI 应读各自指南。

CPU block 嵌套时间、worker work sum/span、frame wall 和等待可能重叠，不能相加推导整帧。
GPU queue elapsed 包含队列空隙，不等于 GPU busy；无可信来源的逐 Pass 或 busy 指标继续保留 unavailable。
Profile Block 与 Runner 的分位数算法不同，诊断采集还有额外扰动，不能直接拿两者毫秒数计算加速比。

## Relevant Files / 文档与配置索引

- 日常操作：[BenchmarkUsage](BenchmarkUsage.md)、[ProfilingUsage](ProfilingUsage.md)、[Freeze/Compare HOWTO](../Doc/exec-plans/completed/AiluEngine_Performance_Benchmark_ExecPlan/HOWTO.md)。
- Case 定义：[BenchmarkCases.json](BenchmarkCases.json)、[E2eBenchmarkCases.json](E2eBenchmarkCases.json)、[MemoryBenchmarkCases.json](MemoryBenchmarkCases.json)。
- 数据契约：[BenchmarkSchema.json](BenchmarkSchema.json)；内存、Dashboard 的契约由各自 README 维护。
- Renderer CPU 设计、验收范围与扩展：[归档执行计划](../Doc/exec-plans/completed/AiluEngine_CPU_Rendering_Benchmark_ExecPlan.md)。
- Dashboard 详细参数和生命周期：[维护者指南](../Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint/S7-diagnostics/maintainer-guide.md)。
- 通用测试调度：[Test Platform](../Tools/TestPlatform/README.md)。其注册状态/执行时长不等于性能验收，Benchmark 的工作量和判定仍由原 Runner 拥有。
- 原生图像验证：[render-frame-validation](../.agents/skills/ailu-render-frame-validation/SKILL.md)；性能分析工作流：[performance-profiling](../.agents/skills/ailu-performance-profiling/SKILL.md)。

## 维护与验收记录

| 项目 | 说明 |
| --- | --- |
| Baseline | 2026-11-27 核对现有使用指南、Case manifest 和 CLI 参数；历史报告路径仅作来源线索，不保证当前机器存在。 |
| Target Outcome | 从本页可按问题选工具，并跳转到对应命令、数据定义和判定规则。 |
| Milestones / Current Milestone | 单一文档整理阶段：导航、回链及静态检查；不建立多阶段测试或实现任务。 |
| Progress / Outcomes | 已汇总测试方式、场景、输出和限制；仓库 README 及两份主要指南提供回链。 |
| Decision Log | 保留原操作文档为命令与规则的维护位置，本页仅集中导航和共用流程。 |
| Surprises & Discoveries | 文档分散在 Test、Tools 和归档计划中；工具可用、采集成功、正确性通过与性能改善是不同结论。 |
| Validation | 核查本次新增/修改文档的相对文件链接、锚点和差异；不启动引擎、编译或性能采样。 |
| Known Follow-ups | 动态 Editor/Player 的历史补采与 Player 异常记录见 [Next full runner backfill](BenchmarkUsage.md#next-full-runner-backfill)；不是本次已验证的运行状态。 |
| Resume Protocol | 新增/更名工具或 case 时，先核对源码/CLI，再更新所属使用指南及本页链接；复跑使用新证据目录，不覆盖历史结果。 |
