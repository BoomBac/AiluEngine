# M3 — GPU, RHI & RenderGraph Scaling Benchmarks

**Status: PASSED — 2026-11-05，T3.1–T3.5 / GPU-01～06 全部通过；本轮停止在 M3，M4 未开始**。

## Purpose

在固定 GPU 与实际 DX12 后端测量 GPU Pass、CPU Draw Submission、RenderGraph 规模扩展，区分驱动/引擎提交成本与 GPU 执行耗时。

## Scope

可信 Timestamp 数据、Raster Draw 提交、Compute/分辨率放大、RenderGraph Build/Compile/Execute；保留已有 RHI 65-pass Compute/Resize 测试。

## Non-goals

不为了跑分重构 RHI 接口、不修改 RenderGraph 算法、不强制引入全局 per-pass profiler；不做跨 GPU FPS 排名。

## Architecture Constraints

- 保留旧 RHI 性能测试计时字段的含义；新 GPU timer 若需要更严格帧对齐，使用 bench-only 封装或兼容扩展。
- 对真正 `gpu_pass_elapsed_ms`：Begin/End Query 与 Frame/Queue/Pass/Submit ID 绑定，Resolve/Readback 依赖 Fence 完成；GPU 未完成不能交付非零/零假样本。
- 测量 queue elapsed 与 busy 不同概念；不同 Queue 时间段可能重叠，不可求和当总 GPU 帧耗时。
- 预热至 PSO/Shader 完成，禁止在计时区内同步截图、DRED 捕获或强制 `WaitForGpu()` 每帧（除非该 case 明确测同步成本）。
- 保证结果由 GPU 实际计算/着色/写入，校验 readback/golden；不能因没有真实 Draw/Dispatch 而制造超高吞吐。

## Baseline

`D3DValidationFrame.h` / `RhiPerformanceValidation.h` 提供已有 DX12 性能负载；`D3DGPUTimer.cpp` 提供 Query/Readback 实现；`RenderingStates` 提供 Draw/Dispatch/Descriptor/PSO 统计；`RenderGraphCompileStats` 提供规模元数据。

## Target Outcome

三组以上真实 GPU/RHI 基准，可生成 `draw_count/pass_count/pixels -> cpu/gpu frame/per-pass time` 曲线；有效性校验严格，帧对齐可复核。

## Relevant Files

`Engine/Inc/RHI/DX12/D3DValidationFrame.h`、`Engine/Src/RHI/DX12/D3DGPUTimer.cpp`、`Engine/Inc/Render/RenderingStates.h`、`Engine/Src/Render/RenderGraph/RenderGraph.cpp`、`Test/RhiPerformanceValidation.h`、`Test/CMakeLists.txt`、M1 Runner。

## Milestones

总计划 M3；M4 依赖 M3 的正确 GPU/CPU 计时。

## Current Milestone / Implementation Steps

### T3.1 — GPU 计时契约实现与验证

- 先检查旧实现是否已按 Fence 安全读取、多 Buffer frame slot 是否正确、Timer ID 是否复用、同名 Pass 是否聚合丢身份。只有证据显示缺口时才加轻量 bench-only Query wrapper。
- 记录 `frame_id, gpu_frame_id, queue_type, pass_id, query_pair, fence_value, readback_ready`；抽样 120+ 连续帧并随机插入额外 CPU 延迟/不同 GPU queue 深度，证明不发生错帧。
- 同一段 GPU 工作与单 Pass query 比较时，需明确起止在同一 Queue；跨 queue 不宣称可比。
- 单元测试构造缺失 Query、End<Start、FENCE 未就绪、重复 ID、GPU Device Removed，必须被标 INVALID/FAIL。

### T3.2 — GPU-DRAW-SUBMISSION

- 1K / 5K / 10K / 50K Draw（上限可按资源能力调整，但记录实际档位），固定几何/Shader/像素覆盖并设置验证计数。
- 子 case：`same_pso_and_material`、`alternate_pso`、`different_material`、`instanced_equivalent_geometry`。
- 分别测 `cpu_build_ms`、`cpu_record_ms`、`cpu_submit_ms`、`gpu_frame_ms`、`draws/s`，并输出 PSO bind/cache、descriptor copy/bind 次数。
- 保持有效的几何/像素输出；避免 VSync 限制和 GPU fillrate 混淆 CPU 提交曲线。

### T3.3 — GPU-PIXEL-SCALE / GPU-COMPUTE-SCALE

- Raster / full-screen pass：固定 Shader、固定几何，改变 720p/1080p/1440p（若 GPU 能力不足或不足以放大数据，允许记录实际尺寸）。
- Compute：固定输出算法，逐步扩大线程组或分辨率；至少覆盖低算术密度和较高算术密度两档。
- 按像素/Dispatch/指令工作量对齐，输出 `ms/Mpix`、`us/dispatch`（如有效）与 GPU busy/queue elapsed；记录实际纹理格式、采样数、输出哈希。
- 不将不同 GPU 架构上的差异归因于引擎 RHI。

### T3.4 — RG-SCALING

- 用现有 `RenderGraphCompileStats` 固定 Pass 10 / 50 / 100 / 200，资源版本数、依赖密度、Transient 资源数量分别受控。
- 划分 Cold Build+Compile、Warm/Recompile、Execute CPU、Execute GPU；若没有增量编译，记录 `not_supported`，不可写 0ms。
- 核验 DAG、编译 Pass 数、ResourceState/Barrier、Graph 输出 Readback；避免测一个未执行完整 Pass 的空图。
- 在并行录制模式下额外记录 worker wall 与 wait，不能把各 worker CPU Zone 相加当帧耗时。

### T3.5 — 正确性与基准扰动对照

- Debug/GBV 小规模复跑用于验证 RHI 结果；优化构建用于正式性能采样。两者分开建档。
- 先做 3 次真实重复与 statistics-off 对照；固定 GPU 设备/驱动/窗口前台/刷新率，保证无 PIX 截图干扰。
- 对既有 RHI 65-pass case，验证原 `AnalyzeRhiPerformance.py` 的 strict golden/Fence 仍可通过；历史性能 FAIL 保留。

## Test Cases & Acceptance Criteria

| ID | 用例 | Gate |
| --- | --- | --- |
| GPU-01 | Timestamp/Fence/frame 关联 | 未完成、重复、错误 Query 识别；frame_id 无错配，Query 读数非伪造 |
| GPU-02 | Draw/State/Instancing | >=3 档规模、正确 GPU 输出、Draw/Bind/PSO 计数吻合、三轮可复跑 |
| GPU-03 | 分辨率和 Compute scale | >=3 档规模、读回正确；明确 queue_elapsed 与 per-pass 含义 |
| GPU-04 | RenderGraph scale | Pass/resource/edge 数正确，Build/Compile/Execute 分离，GPU 校验过 |
| GPU-05 | 原 RHI 基准回归 | 原 Strict golden/Fence 检查可运行；历史 FAIL 原样保留 |
| GPU-06 | 性能环境可比 | 优化构建 + hardware/driver + VSync/frame limit + 统计模式完整标注 |

验收要求：全部 PASS、DX12 Debug/GBV correctness 适用用例 PASS、优化构建 GPU 样本有效；无 GPU 则 BLOCKED。当前门禁已通过，M4 待后续用户授权。

## Validation

证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m3-20261105-001/`。
总入口 `validation.json` / `M3Report.md`，详细门禁路径与范围见 `progress.md` 当前 M3 表。

| Gate | Result | 实测证据 |
| --- | --- | --- |
| GPU-01 | PASS | Debug+GBV/Release私有Query队列各3轮，共1440raw；1～8实际深度、每帧未完成Fence拒读、GPU marker身份匹配；10项坏数据测试 |
| GPU-02 | PASS | same/pso/material/instanced，1K/5K/10K各ON/OFF三轮；Draw/PSO/bind与输出校验，采样外GPU几何oracle |
| GPU-03 | PASS | raster/compute.low/compute.high，720p/1080p/1440p；完整像素独立oracle、实际Dispatch及queue/pass归一化 |
| GPU-04 | PASS | chain/fanin4/reuse2/imported/parallel.chain，各10/50/100/200pass；DAG/resource/输出与worker/join scope通过 |
| GPU-05 | PASS | `legacy-regression-final`：旧Compute/Resize各3ON+1OFF共8进程/1920raw；原strict golden/Fence通过，未改历史比较器/债务 |
| GPU-06 | PASS | 隔离Release/O2、关闭重型开关；实际binary/source/hardware/driver配置与逐次CPU空闲证据；未锁频限制明确 |

正式矩阵 `optimized-runs/20261105-195633-gpu-suite-e751825b`：41规模 × ON/OFF × 三轮，共246独立native进程、
59,040raw，14,760 timed sample +14,760 OFF control sample；每轮120warmup/120sample，无慢帧剔除。
`report.json` / `report.md` 保存统计及曲线点，证据根 `curves.csv` 提供可导出的尺度数据。

另有14进程Debug+GBV correctness（12case +parallel/high OFF），完整报告errors=0；总43项GPU/Query/M1/M2测试通过。
默认完整build-debug及最终GPU专用目标Debug/Release构建exit0，未使用build-develop；Engine/目标Release实际/O2已验证。
`independent-audit.json`复核246轮、6150源码快照、全部空闲窗口、精确身份/Fence和独立分位数；738份normalized文件重算字节一致。
`workspace-source-final.json` / `static-final-02.json`通过，M2 Engine hash及六处原tracked dirty差异保持；任务GPU进程退出。

## Progress

- [x] T3.1：Test专用有界异步Query ring，独立frame/queue/query/submit Fence身份、真实未完成拒读与坏数据测试。
- [x] T3.2：生产CommandBuffer/Material/GraphicsContext路径；三档四类Draw/PSO/material/instancing、完整输出及真实几何oracle。
- [x] T3.3：三档分辨率Raster及低/高算术Compute，读回/像素/Dispatch正确性、queue/pass计时与单位成本。
- [x] T3.4：五类生产RenderGraph、四档规模，build/compile/record/submit与worker/join分开；不支持的增量编译留null/reason。
- [x] T3.5：Debug+GBV、完整Release三轮/ON-OFF、原strict回归、构建、独立审计及工作区检查全部通过。

生产仅补齐已有RunSync join观察和借用native queue接缝的Release可用性；没有调度、资源或渲染算法优化。
全部采样使用实际context frame counter及实际DIRECT submission Fence；采样帧不强制WaitForGpu或同步完整纹理读回。
几何pipeline statistics重放与最终完整输出readback在采样区外，timing OFF仍执行正确性及既有生产计数器。

## Decision Log

- 将“队列经历时间”视为 queue elapsed 而非 GPU busy；每项结果必须表达测量范围。
- 生产base_vertices/legacy_triangles只作原scope计数；实例总几何由采样后的GPU IA vertices/primitives独立核验。
- 沿用D022用户允许的未锁频、正式启动前CPU空闲条件；Debug/私有gate只验正确性，不作性能对比。
- 1次正式空闲BLOCKED未启动记录保留，整组新目录重做；所有早期失败保留，不按耗时选样本。
- GPU-01～06及总体验收通过后标记M3 PASSED；不自动实施M4，不关闭历史RHI性能债务。

## Surprises & Discoveries

- 旧D3DGPUTimer计算slot offset后仍从映射基址复制且缺少逐帧Fence身份；新工具不用其rolling数据，旧算法未改。
- immediate replay不累计worker recording counter；测试局部callback量测其wall，不能把旧0当0ms。
- 仅交替pass名字/光栅状态未造成不同PSO；改为不同VS字节码并断言实际bind。
- reuse2重复资源名被识别为同一logical resource；修复测试命名后通过，未改生产图算法。
- 生产VertexNum不乘instance count；原instanced INVALID保留，新增采样外GPU几何oracle后重新通过。

## Known Follow-ups

- 本机GTX1050/DIRECT/offscreen，仅提供该受控工作量范围数据；不代表Editor/Player整帧、用户视觉或无泄漏验收。
- 未锁频，持续后台负载未受控；ON/OFF整段loop mean差值−0.674676～+1.813023ms/次含pacing/生产计数器/噪声，不是纯Query开销。
- 历史RTX5070原始基线缺失/冻结FAIL不变；M5噪声与回归阈值尚未评价，不作优化收益或显著性结论。
- 大场景异常只记录，优化另立任务；旧timer与初始化失败cleanup等历史问题仍独立处理。

## Outcomes

M3 PASSED。交付可复现的GPU/RHI/RenderGraph尺度矩阵、逐帧原始样本、统计/曲线、正确性和独立重算审计；未提交，停在M3。

## Resume Protocol

先只读README.md/progress.md确认状态；本轮已停止M3。用户授权后才读取对应M4文件，核对来源/实际工作树及环境后开始下一阶段；GPU时序校验不通过时禁止生成性能排名。
