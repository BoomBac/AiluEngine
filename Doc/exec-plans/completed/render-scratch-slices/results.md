# Render scratch slices — 本机 A/B 结果（2026-11-30）

## Outcome

M1/M2 已完成。Graph Compile 的 P50/P95 在本轮两种 1000-pass fixture 中降低；实际 prepare.1k 的 CPU 整帧和渲染前端未检出明确变化。chain P99 无明确改善。未推断全引擎帧率收益。

## Experiment

- 机器：BOOMBAC，Ryzen 9 7950X（16C/32T）、RTX 5070，32GB RAM；MSVC 14.52.37025，Python 3.14.7。详细身份见 local-machine.json 及各 run.json。
- HEAD：17ace692e590b3c982005f475f66cbe7621e4f8e，保留现有 dirty changes。Graph A 包含交接之后的 Resource Lifetime 功能；B 仅叠加指定 Scratch 改动。
- 所有新证据：`F:/AiluEngine/TestArtifacts/RenderScratchSlices_Local_20261130/`。原机器数据仅作历史证据，不参加差值。
- Release /O2 + PDB；Tracy、Engine profiler、D3D debug layer、PIX 全 OFF。A/B 使用同一配置和 runner；source-identity.json、source-{a,b}/binaries.json 记录源码和二进制身份。
- chain/fanin8：1000 passes、workers=4；prepare.1k：1000 primitives、1 material、1 geometry、0 visible、1 view，实际 JobSystem workers=6，serialized render、background hidden window。
- 每个 cohort 为 120 warmup、300 samples、3 次独立进程；A/B 均使用本机 A Debug golden。全部 18 次 Release PASS、正常退出，无样本剔除。
- 启动前确认无另一任务的构建/原生负载，保留每次 CPU idle preflight；Scene 期间的离散进程观测也未见并发负载。它们不保证采样窗口内持续恒频或绝对无干扰。

## Repeated distributions

单位 ms。每格为三个独立运行对应分位数；delta 为三次分位数中位数的 B/A 变化，并非合并全部帧。

| Case / metric | Quantile | A runs | B runs | Delta | Decision |
| --- | --- | --- | --- | --- | --- |
| cpu.graph.chain.1000.on / compile_ms | p50 | 0.523700, 0.506100, 0.510600 | 0.387200, 0.372150, 0.368400 | -27.12% | IMPROVEMENT |
| cpu.graph.chain.1000.on / compile_ms | p95 | 0.754675, 0.723240, 0.727870 | 0.608150, 0.429230, 0.420520 | -41.03% | IMPROVEMENT |
| cpu.graph.chain.1000.on / compile_ms | p99 | 0.855647, 0.813260, 0.853234 | 1.028167, 0.457893, 0.481646 | -43.55% | NO_CLEAR_CHANGE |
| cpu.graph.fanin8.1000.on / compile_ms | p50 | 1.483400, 1.455700, 1.477450 | 1.101350, 1.094100, 1.088400 | -25.95% | IMPROVEMENT |
| cpu.graph.fanin8.1000.on / compile_ms | p95 | 1.854070, 1.884610, 1.887380 | 1.239165, 1.232920, 1.225820 | -34.58% | IMPROVEMENT |
| cpu.graph.fanin8.1000.on / compile_ms | p99 | 2.051200, 2.173382, 2.061163 | 1.442725, 1.265346, 1.447255 | -30.00% | IMPROVEMENT |
| render.cpu.prepare.1k / cpu_frame_wall_ms | p50 | 2.125150, 2.119750, 2.074650 | 2.400250, 2.090500, 2.047200 | -1.38% | NO_CLEAR_CHANGE |
| render.cpu.prepare.1k / cpu_frame_wall_ms | p95 | 2.699260, 2.704680, 2.604115 | 2.960120, 2.586640, 2.499075 | -4.17% | NO_CLEAR_CHANGE |
| render.cpu.prepare.1k / cpu_frame_wall_ms | p99 | 3.409755, 2.994037, 3.257054 | 3.764756, 2.933675, 2.623255 | -9.93% | NO_CLEAR_CHANGE |
| render.cpu.prepare.1k / cpu_render_frontend_ms | p50 | 1.759950, 1.753650, 1.719850 | 2.004600, 1.745850, 1.698400 | -0.44% | NO_CLEAR_CHANGE |
| render.cpu.prepare.1k / cpu_render_frontend_ms | p95 | 2.333260, 2.311350, 2.258590 | 2.560570, 2.225295, 2.103125 | -3.72% | NO_CLEAR_CHANGE |
| render.cpu.prepare.1k / cpu_render_frontend_ms | p99 | 3.059427, 2.433237, 2.711304 | 3.297227, 2.494177, 2.280654 | -8.01% | NO_CLEAR_CHANGE |

## Interpretation and limits

CompareBenchmark 的现有规则要求运行区间不重叠、差值超过两侧最大 observed range，并超过 P50 5% / P95、P99 10% advisory，才报告明确变化。未新增预算或放宽门槛。

Graph 仅度量 production Compile，排除 Execute/GPU/physical allocation。chain P99 的 B 第一轮为 1.028167ms，其余两轮较低，保留全部三轮，因此尾部报告 NO_CLEAR_CHANGE。fanin8 P50/P95/P99 均满足改善判据。

prepare.1k 的三次区间重叠且差值未超过噪声，不能据中位数小幅下降宣称帧率提升。其 cpu_render_frontend_ms 包含 native drain、Present 和等待；cpu_frame_wall_ms 也不等于 Prepare 函数独占时间。GPU queue elapsed 未作为 GPU busy 或优化结论。

Scene B 同时增加容量预扫描和完整 future/capture join，不能把差值全部归因于 allocator。专用 arena 保留跨帧高水位页，降低临时通用分配具有保留内存权衡；本次没有导出生产容器逐帧分配次数或 arena 高水位数值，不能宣称实测内存下降。源码与 smoke 验证了 PMR 传播/回收和预留输出生命周期；fixture 不代表复杂 GI、skinned、多材质或可见场景。

## Correctness and tooling

- package-verification.json：5491 个交接包文件大小/SHA256 匹配。
- A/B 均为新本机构建；B Debug 的实际重编日志为 build-debug-b-retry.log，Release 为 build-b.log。首次 B 增量构建因复制文件保留旧时间戳未重编，未算验收，更新时间戳后重编通过。
- Debug Engine/Editor/Player 构建通过；A/B lifetime smoke 各 52177 checks、0 failures。覆盖空图/重复依赖/环路、外层 marker、任务输出顺序、Worker/调用方异常与捕获释放。
- Debug prepare.1k：A debug-reference-a/20261130-212227-e2e-26b9c7be；B debug-reference-b/20261130-212902-e2e-3da53eea，均正常退出 PASS。
- E2E runner 44 项、CPU runner 10 项、比较器 17 项测试通过。
- 修复 CompareBenchmark.Identity 将 render_cpu_runtime.source 的每次证据路径当控制变量的问题；raw run.json 保持原样，线程数、窗口模式等实际设置仍严格比较。新增回归确认差异仍判 INCOMPARABLE。
- 这是自动化计数/图像数值 oracle 验收，没有单独做原生视觉/交互验收，不表示全引擎无泄漏。交接中的历史失败和元数据泄漏记录未删除。

## Evidence and follow-ups

`comparisons/*-baseline.json` 为不可覆盖的冻结 A，`*-comparison.json` 含完整分布、身份、噪声和结论。Graph A/B 目录与 Scene A/B 目录分别见 a-runs/ 和 b-runs/；原始 native.csv、frames.csv、run.json、summary.json、validation.json 均保留。

本轮不扩大全量矩阵。若要证明 Scene Preparation 自身收益，应另行授权更有代表性的规模/负载或独立函数计时；如继续调查 chain 尾部，使用 A/B/A 交替，而非选择当前有利的两次 B。无自动提交或推送。
