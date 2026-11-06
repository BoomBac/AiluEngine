# AiluEngine Performance Benchmark — Progress

> 唯一动态进度文件。2026-11-05：**M0 PASSED；M1 PASSED；M2 PASSED / USER_RELEASED；M3 PASSED**。
> 2026-11-06 / D044：本次交付CLOSED / USER_RELEASED；M4/M5用户放行，缺失动态Editor/Player三轮及集成比较数据留待下次runner补齐。

## Purpose / Scope

统一可信的测量入口、数据格式、正确性和重复运行保护。本轮执行 M5 / T5.1–T5.4，保持 M0–M4 原始数据和历史 FAIL。
不开展引擎算法优化，不覆盖旧冻结基线；未验收的Player数据不计性能通过。

## Architecture Constraints

遵循 README：raw/rolling、queue elapsed/busy、CPU wall/work、Debug/Release 分开；缺失指标保留 null/reason；
源 frame/Fence 身份显式记录。采样热路径有界预分配，结束后导出。Runner 只管理任务自建进程，保留原有 dirty 与保护文件。

## Baseline / Provenance

- 实际 master HEAD `49e7139483ac46ed33c111154eeb537bf0cff502`；本轮未提交。M1开始时保留 M0 未提交代码/计划。
- Windows10 Enterprise19045 / i7-8700 / GTX1050 driver31.0.15.5161，实际 LUID `0x000000000000CC02`。
- CMake4.2.0 / MSVC19.50.35727.0 / SDK10.0.26100.0 / PowerShell7.6.4 / Python标准库。
- Debug仍启用原有 profiler/Tracy；独立 benchmark Release关闭 Tracy/Profiler/DebugLayer/PIX，不改日常配置。
- 电源/频率/温度/后台负载未受控；仅端点观察。M4 校验逐帧起止前台状态和 runner 时间线，不声称无间隙连续监测。
- 历史 RTX5070 冻结 JSON/最终原始矩阵本机缺失，UNKNOWN/INCOMPARABLE；最新历史113 PASS/25 FAIL保持不变。

## Milestones

| ID | Status | Gate / evidence |
| --- | --- | --- |
| M0 | PASSED — audit / selected Debug replay | M0-01..05；8轮、960 sample/1920 raw rows；m0-validation-report.md |
| M1 | **PASSED — benchmark core** | CORE-01..07、实际优化采集、11 tests、Debug/Release builds、9轮/1080 sample；m1-validation-report.md |
| M2 | **PASSED / USER_RELEASED** | 用户允许暂不锁频；54组/162轮逐次CPU空闲检查、全量数据及独立重算通过；m2-idle-release-report.md |
| M3 | **PASSED** | GPU-01～06、43 tests、Debug/Release、246 轮/59,040 raw rows、独立重算审计通过 |
| M4 | **USER_RELEASED — D040** | Debug 三参照 + Release Idle 三轮及独立审计通过；图像规则按D040放宽；Player 间歇 DEVICE_REMOVED 仍拒收，未伪称全三轮通过 |
| M5 | **USER_RELEASED / D044** | REG-01～07工具验证、真实CPU A/B/A、66 tests完成；缺失Player集成数据延期下次runner，不改写旧失败 |

## Current Milestone / Progress

**当前交付：CLOSED / USER_RELEASED（D044）。原始集成数据缺口为DEFERRED，不是PASSED。**

- 用户已明确“可以放行，缺失的数据下次跑runner时补齐即可”；本次结束交付并移入completed，不继续当前采样。
- 动态Editor/Player完整三轮与Player比较数据列入Test/BenchmarkUsage.md补采清单；下一次runner按原规则新目录执行。
- 放行记录见[user-release.md](user-release.md)，Profiler操作见Test/ProfilingUsage.md。下方执行结果和拒收账本作为历史保留。

- 用户D040明确授权进入M5；M4为USER_RELEASED，图像新规则为R11G11B10每通道≤1 ULP（case version2），旧结果不改写。
- 完成不可变freeze/import、可比性与raw完整性检查、逐轮P50/P95/P99噪声判断、预算TBD与优化候选决策。
- CPU真实A/B/A：九进程/2160raw/1080sample。A1 P50中位数0.0332ms，B 2.1390ms（REGRESSION），A2 0.0332ms（NO_CLEAR_CHANGE）。
- smoke-final共66项GPU-free测试通过；默认Debug与独立Release CpuWorkloadBenchmark target构建exit0。
- acceptance-final-02独立核对原始分位数、空闲窗口、源码hash、注入checksum、CLI退出码及故障副本拒收；原RHI Analyze/Compare工具hash与M0一致。
- CPU/RHI/Editor各真实三轮完成显式冻结和自比较（NO_CLEAR_CHANGE）；这是工具流程验证，不宣称新的RHI/Editor A/A或优化。
- Player现有合法数据不足三轮，比较器正确报INVALID；普通入口间歇DEVICE_REMOVED未定位，未以DRED诊断替代正式配置。
- 入口：[m5-validation-report.md](m5-validation-report.md)、[HOWTO.md](HOWTO.md)、[optimization-candidates.md](optimization-candidates.md)。
- 证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m5-20261106-001/`；正式real-flows-02、acceptance-final-02、cpu-aba-145102。
- 保留初次CPU空闲BLOCKED和早期审计库存引用错误；新目录完整重试，不选择性删除数据。全部保护与diff最终核对见closure.json。

### Release Player重试 / D043（历史运行期阻塞，D044允许数据延期）

- 用户“重试release player”解除此前采样暂缓；使用新目录及相同15秒准备静置，全部原生二进制/采样源码一致。
- 首轮CPU空闲PASS、原生Player获得前台，但以0xC0000409异常退出，未导出native.csv；accepted raw/sample均0。
- 同时间Display4101、Application Error/BEX64和LiveKernelEvent141已保存；本轮Player用户态minidump及Report.wer复制保留，根因未定位。
- 三轮组停止，候选组未启动，不拼接旧单轮、不生成基线或比较结论。9项保护文件、采样源码及tracked diff保持，任务进程0。
- 当前入口：[m5-player-retry-report.md](m5-player-retry-report.md)；证据`F:/AiluEngine/TestArtifacts/p5r-1106-153321/validation.json`。
- 下一步先诊断运行期崩溃/驱动恢复，诊断配置不能替代正式采样。M5与总计划仍未完整验收。

### Player续跑 / 用户暂缓采样（2026-11-06）

- 本轮新Debug Player exit3，无完整CSV；同期Windows记录Display4101/LiveKernelEvent141，未验收该轮。
- 已核对旧合法Debug参照与当前原生二进制/源码一致，记录复用依据；Release正常配置的三个单轮通过独立审计（1260raw/900sample）。
- 三次Release尝试分别在第1/3/2轮被原CPU空闲门禁拦下；第三次仅增加门禁之前的15秒静置，阈值不变。
- 未完成组不合并，尚无完整三轮基线/候选或性能比较结论。用户选择“先保留证据，稍后再采样”，已停止后续启动。
- 证据：`F:/AiluEngine/TestArtifacts/p5-1106-150806/validation.json`、individual-audit.json、driver-events.json、processes-final.json。
- [本轮报告](m5-player-continuation-report.md)；原9份保护文件、采样源码和tracked diff保持，旧M5/RHI基线不动。

### M4 historical evidence / D040 supersedes advancement gate

原strict门禁报告及失败保持；旧M4文档的BLOCKED是D040之前状态。最终Debug三参照与Release Idle三轮独立审计通过，
动态/Player完整采样因旧strict图像不同拒收，Player另有普通入口设备移除。D040仅明确数值规则与用户推进授权，未将这些旧结果改成PASS。
新规则补测Debug Idle/Dynamic通过，Player因前台拒收；未补齐Release动态/Player三轮。完整账本与数值见M4原报告及M5报告。

### M3 accepted evidence (retained)

**M3 — GPU, RHI & RenderGraph Scaling Benchmarks，PASSED / T3.1–T3.5 完成。**

- 证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m3-20261105-001/`。
  总验收入口：`validation.json`、`M3Report.md`；曲线点：`curves.csv`；完整矩阵报告与原始数据见下表。
- 实现：Test 专用有界异步 Query ring，实际 context frame counter / DIRECT submission Fence / query pair 关联；
  仅 Fence 完成后读取，采样帧不强制 WaitForGpu，不使用旧 timer rolling 值。
- Draw：same/pso/material/instanced 各 1K/5K/10K；alternate PSO 由不同 VS 字节码和逐 Draw bind 断言验证。
  生产 base_vertices 不等于实例总顶点数；复用同一 draw packet generator 在采样外重放，用 GPU IA vertices/primitives 独立验证几何量。
- Pixel/Compute：720p/1080p/1440p，Raster 与 low/high 算术密度；逐帧 token/readback 和最终完整 RGBA32F 输出由 Python 独立验证。
- RenderGraph：chain/fanin4/reuse2/imported/parallel.chain，各 10/50/100/200 pass；固定 DAG/resource/edge 与输出 oracle。
  build/compile/record/submit、worker replay sum/span、join wall/help 各自记录；不支持的 warm incremental compile 保留 null/reason。
- 生产改动仅包含 Release 工具借用已有 native queue 接缝查询频率，以及 RunSync 补齐既有 join observer；调度/资源/渲染算法不变。
  immediate replay 使用测试局部 callback 时钟，不能把未累计的 worker counter 0 当成 0ms。架构文档已同步。

| Gate / 检查 | Result | Evidence（相对证据根） |
| --- | --- | --- |
| GPU-01 Query/Fence/frame | PASS | `query-debug-final/20261105-192521-query-07497c39`、`query-release-final/20261105-192539-query-7fee5cb7`；各三轮/共1440 raw，1～8 queue深度，每帧实测拒绝未完成Fence读取，GPU copy-marker吻合 |
| GPU-02 Draw/State/Instancing | PASS | 正式矩阵四子case各三档、ON/OFF各三轮；native计数、完整输出及采样外GPU几何oracle通过 |
| GPU-03 Pixel/Compute | PASS | 正式矩阵三子case各三档；实际像素/Dispatch、输出、queue/pass时间与归一化指标通过 |
| GPU-04 RenderGraph | PASS | 正式矩阵五子case各四档；DAG/资源/输出及并行worker/join数据通过 |
| GPU-05 原strict回归 | PASS | `legacy-regression-final`：Compute/Resize各3ON+1OFF，共8进程/1920raw；旧AnalyzeRhiPerformance.py严格golden/Fence通过，冻结比较器及历史FAIL不变 |
| GPU-06 环境/来源 | PASS | 隔离Release /O2、重型开关OFF、硬件/驱动/运行模式/逐次CPU空闲证据完整；未锁频限制保留 |
| Debug+GBV | PASS | `debug-correctness-final-02`：12 case + parallel/high OFF，共14进程/70raw；完整GBV报告errors=0 |
| 单元/坏数据回归 | PASS | GPU12 + Query10 + M1 core11 + M2 core10 =43；`unit-geometry-final.log`、`query-unit-final.log`、`core-final.log`、`cpu-core-final.log` |
| 构建 | PASS | 默认完整`build-debug-final.json`、三目标`build-debug-targets-final.json`、独立`build-release-final.json`均exit0；最终目标增量及新增oracle测试见`geometry-final.json` |
| 独立审计 | PASS | `independent-audit.json`：246轮/6150源码快照、实际uint64身份与Fence、全部启动空闲窗口、median/inclusive P95独立复核；738份normalized文件重算字节一致 |
| 工作区/静态 | PASS | `workspace-source-final.json`、`static-final-02.json`；六处既有tracked dirty差异原样保留，M2 Engine hash不变，任务GPU进程退出 |

- 正式矩阵：`optimized-runs/20261105-195633-gpu-suite-e751825b/`，`report.json` / `report.md`。
  41规模配置 × timing ON/OFF × 3独立进程 =82 cohorts/246轮；每轮120 warmup +120 sample。
  共59,040 raw rows，14,760 timed samples +14,760 timing-off controls；没有慢帧剔除。
- 每次正式native启动前按D022验证连续3×0.5秒CPU忙碌率≤10%。1次空闲BLOCKED未启动记录保留，整组在新目录重做；
  不按耗时选样本。Debug+GBV和私有gate时序测试仅验正确性，不作性能数据。
- ON/OFF整段sample-loop mean带符号差值−0.674676～+1.813023ms/次，含pacing、生产计数器和噪声；
  OFF不伪造逐帧时间，不解释为纯Query开销或负开销。未锁频/连续负载未受控，M5显著性与回归阈值未评价。
- 旧timer slot/身份缺口仍保留；初次Rect类型编译错误、隔离项目GUID缺失、仅1次PSO绑定、reuse2资源重名、
  实例base vertex误当总几何导致的INVALID及早期空闲BLOCKED日志均保留；未重写原失败证据。
- 本轮未提交，HEAD不变；本轮执行期间出现的无关FSR文件变化保留且未纳入M3成果。M4未实施。

### M2 accepted evidence (retained)

- 当前M2放行证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m2-idle-20261105-001/`。
- 首轮证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m2-20261105-001/`；原BLOCKED判定、initial-status/files/diff与原始数据保留。
- CPU adapter 延用 M1 schema/Runner/独立原生进程；真实 TransformSystem、JobSystem、RenderGraph Compile，无 GPU 初始化。
- Transform：1K/10K/100K，flat100% dirty / 两层十节点组10% parent dirty；每次验证所有矩阵/位置/version。
- Jobs：100/1K/10K、16/256 rounds、serial/4-worker；生产池上限4096，固定256-task batch，全量完成不缩减。
- Graph：10/100/1000，chain/fanin8，cold construct/build/compile 分离；不 Execute/分配物理资源，record 留空。
- 最终10项CPU测试+11项Runner回归测试PASS；本轮完整Debug exit0；Release/O2原生测量实现未改动，复用前轮匹配产物并校验来源。
- 当前完整矩阵：`continued/20261105-171323-cpu-dc890dd1`，54组ON/OFF配置、162轮，每轮120warmup/120sample。
- 38,880 raw rows，9,720 timed sample + 9,720 sampling-off control sample；全部源码/二进制/affinity指纹一致，所有逐迭代checksum一致。
- independent-audit.json：162轮独立median/inclusive P95、4860份源码快照校验，全部重算三文件字节一致；162份空闲窗口/启动时序独立核算。
- 每次启动前3×0.5秒总CPU忙碌率均≤10%，最大接受值9.895833%；最长成功等待19.028425秒。检查不在工作计时内。
- 首个新suite完成5组三轮后因CPU繁忙被阻塞；续跑复用全部5组完整配置，其余49组完成，另6次cohort空闲失败保留。
  continuation.json / ContinueIdleSuite.py记录路径和选择规则：仅复用完整三轮，未完成cohort在新目录重做，不按耗时选样本。
- CPU-01～05和用户调整后的环境门禁通过；data status=PASS、milestone_gate=PASS。原固定频率阻塞由D022明确变更。
- 当前开关sample-loop mean带符号差值−3.732018～+0.572917ms/次，含prepare/oracle与噪声，不宣称纯采样开销或负开销。
- 当前细节/复跑命令/证据见m2-idle-release-report.md；首轮记录见m2-validation-report.md，下方T1/Validation表为M1历史结果。

- [x] T1.1：RunBenchmark.ps1/Python薄 adapter，实际命令/PID/退出码/构建/环境/源快照；PowerShell7明确要求。
- [x] T1.2：Schema v1 / JSON+CSV，17项metric、availability/reason、显式来源、精确uint64、warmup和线性分位数。
- [x] T1.3：PASS/FAIL/INVALID/BLOCKED/SKIPPED，缺数据/golden、NaN/Inf/负数、重复帧、未完成Fence、模式/恢复错误均拒收。
- [x] T1.4：独立3轮、每checkout GPU mutex、自建进程身份核对/超时/保护恢复、温度时钟端点与风险。
- [x] T1.5：11项GPU-free测试；RHI/Debug Editor各3轮；Release wall v2另3轮；独立统计与离线重算字节一致。
- [x] 默认完整 build-debug、RhiValidation target、隔离 build-benchmark / Release /O2；最终均exit0，未使用build-develop。
- [x] 有界 --benchmark-frame-capture、原生golden、固定配置相机；所有保护文件恢复、无任务Editor/RhiValidation残留、diff检查通过。

## Relevant Files / Evidence

源码：Test/RunBenchmark.ps1、RunBenchmark.py、BenchmarkCases.json、BenchmarkSchema.json、BenchmarkData.py、AnalyzeBenchmark.py、
BenchmarkCoreTests.py、BenchmarkUsage.md；两份原生wrapper；EditorMain.cpp / BenchmarkFrameCapture.h；CMakePresets.json。
旧 AnalyzeRhiPerformance.py / CompareRhiPerformance.py 不变；架构同步 editor-runtime-boundary.md。M0微秒兼容字段继续保留。

M1证据根：`F:/AiluEngine/TestArtifacts/performance-benchmark-m1-20261105-001/`。
入口：validation.json、independent-audit.json、workspace-integrity-final.json、core-final-07.log/json、各build日志/退出码。
完整解释与拒收路径：m1-validation-report.md；用法：Test/BenchmarkUsage.md。

## Validation — M1 historical evidence

| Item | Result | Evidence |
| --- | --- | --- |
| CORE-01～06 | PASS | core-final-07：11 tests；oracle/坏数据/Fence/状态/旧冻结比较/保护与mutex |
| CORE-07 RHI3轮 | PASS | runs/20261105-114509-27b59a7e/rhi.compute65，native+legacy+normalized exit0 |
| CORE-07 Editor3轮 | PASS | runs/20261105-114712-9e4bdd94/editor.empty，native+legacy+normalized exit0，前台截图 |
| 优化采集3轮 | PASS | runs/20261105-121849-802e783f/editor.empty.wall v2，native+normalized exit0，严格Debug golden |
| Debug编译/链接 | PASS | build-debug-camera-final.log/json；RhiValidation见build-rhi-final.log/json |
| 隔离Release编译/链接 | PASS | build-benchmark-03.log/json；Engine/Editor Release MaxSpeed(/O2)，重型开关OFF |
| 独立审计/重算 | PASS | independent-audit.json；9轮/2160 raw/1080 sample、ID/Fence/source/quantile，normalized三文件字节一致 |
| 工作区/清理 | PASS | workspace-integrity-final.json：9/9 hash一致，日常preset不变，无Editor/RhiValidation残留 |
| 静态/diff | PASS | final-static.log/json；Python AST、JSON、PowerShell语法、代码行宽/空白、git diff --check |
| 性能回归阈值 | NOT EVALUATED | M1只验证测量体系；历史阈值和FAIL保留 |
| 历史跨机冻结比较 | INCOMPARABLE | RTX5070原始输入缺失，不作GTX1050跨机PASS |

三轮P50(ms)：RHI Debug probe 34.41405/34.94125/34.74795；Editor Debug probe 30.54765/27.10245/25.16955；
Release wall 8.16735/8.00470/7.98150（P50标准差0.10127）。范围不同，不据此计算收益或GPU busy。
每轮120 warmup/120 sample，无慢帧过滤；Editor704×384、Compute320×180/65dispatch、seed17。

## Decision Log

- D001–D006 / M0：复用原工具/golden/Fence；rolling只诊断；准确_us别名兼容旧误名_ms；历史冻结值不重建、25FAIL不关闭。
- D007–D010 / M0：使用规定Debug验证；复测两组均120warmup，旧Compute30warmup定义不静默迁移；
  PS5.1 BOM首轮失败保留，改PS7新目录；原始历史缺失按UNKNOWN完成审计门禁，M0限定范围PASSED。
- D011 / M1：Python标准库后处理与薄wrapper，保持旧分析/比较/golden规则；所有不可用指标保留列与reason。
- D012：原Engine RelWithDebInfo /Od，明确新增隔离Release benchmark preset /O2，不改变日常配置，不使用build-develop。
- D013：显式本地空DB创建诊断仅允许case声明+精确路径/签名+最终空DB，逐条保留，其余错误仍拒收；原拒收结果不重算成PASS。
- D014：新增bounded wall入口与legacy Debug probe分开命名；结束后golden，GPU时间不可用；无通用全局runtime service。
- D015：Loader依赖缺失显式staging；隐藏metadata子进程固定UTF8。所有失败保留，新目录重试。
- D016：锁屏前台失败后由用户解锁；未操作LockApp。壁钟v1静止相机插值漂移，v2固定配置pose/插值0，严格golden不放宽。
- D017：验收完整三轮cohort，不按耗时选择；独立审计与最终检查完成，M1 PASSED，停止、不实施M2。
- D018 / M2：CPU-only目标使用生产Register/TransformSystem、JobSystem、RenderGraph build/Compile；未改生产算法。
  未导出TransformSystem/Transform直接编译原生产源；256-task固定批次完成10K任务，避免4096池上限。
- D019：sample-off禁用全部逐迭代计时，仅保留正确性和整段sample-loop墙钟；其work P50/P95为空，不伪造逐样本统计。
  空对照真实clock floor可为0，其吞吐留null；不扣减工作样本、不对三点强行线性拟合。
- D020：同一套case所有三档、三轮、ON/OFF均执行，源/构建/affinity一致且checksum全量相同；无慢样本剔除。
- D021：本机balanced 5%/100%不构成锁频，CIM3192MHz端点相同也不证明连续固定频率；不修改系统级策略/用户进程。
  数据与实现通过，但固定频率约束及采样开销归因未验收，M2 BLOCKED，不晋级M3。
- D022 / 用户2026-11-05明确放行条件：“暂时不用锁频，测试前确认cpu空闲即可，可以放行”。
  旧记录中的Get-Process CPU为累计秒数，不能证明当时空闲；不反向补证旧162轮，保留原始BLOCKED报告。
  新增每次native启动前GetSystemTimes差值检查：连续3×0.5秒总忙碌率≤10%，最多等待20秒，否则不启动并记BLOCKED。
  空闲确认后的完整矩阵用于M2放行；噪声/未锁频继续记录，不作为本轮阻塞或纯采样开销结论。只放行M2，不实施M3。
- D023：按D022完成54组/162轮和全部逐次空闲证据；复用首个新suite的5组完整三轮、续跑其余49组。
  初始1次和续跑6次空闲失败保留，不反向变为PASS；未完成cohort全部新目录重做，接受矩阵来源指纹一致。
  10+11 tests、Debug编译及独立统计/空闲/来源/重算通过，M2 PASSED / USER_RELEASED，停止在M2。
- D024 / M3：2026-11-05 用户授权开始 M3。只读取 README/progress/M3；保留原 dirty、M0/M1/M2 与历史 FAIL。
  采用 Test 专用 Query ring，不修生产旧 timer 算法；旧 native GetValidationQueue 借用接口兼容提供给 Release 工具查询频率，未改变提交路径。
- D025：T3.1 用私有 queue gate 强制真实未完成状态，1～8 深度、同 list copy-marker 与原始 ticks 同时取证；受控延迟时长不作为性能结果。
  GPU 工作负载使用生产 DIRECT queue 和实际 submission Fence；offscreen 不 Present，不宣称前台 Editor/刷新率结果。
- D026：启动 CPU 空闲门禁用于正式 Release 性能采样。Debug+GBV 用途仅为正确性，不依赖空闲且不接受为生产性能数据；
  此前多次 Debug 空闲拒启动记录保留。M2 的既有用户放行条件和全部证据不变。
- D027：明确拒绝“交替 pass 名称即等于切换 PSO”和“immediate 路径的 worker counter 0 即 0ms”两种推断。
  增加 native bind/vertex 断言、测试局部 replay 时钟；RunSync 补齐已有 join observer，架构文档同步其真实边界。
- D028：生产 VertexNum 不作为实例总顶点数；用采样后的相同命令生成器重放并读取 GPU pipeline statistics 独立证明几何量。
  [Microsoft pipeline-statistics 定义](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_query_data_pipeline_statistics)。
  此 oracle 与最终图像 readback 都在采样区外；timestamp OFF 仍保留这些正确性检查，不声称关闭全部生产计数器。

- D029 / M3：GPU-01～06、全部构建/43 tests、246轮正式矩阵、Debug+GBV与旧strict回归及独立审计通过，M3 PASSED。
  接受数据源指纹一致且全量输出/几何正确；保留1次正式启动空闲BLOCKED及所有早期失败。停止M3，不实施M4或关闭历史性能债务。
- D030 / M4：2026-11-06 用户授权开始 M4。仅读取 README/progress/M4；M3 原 validation.json 确认 PASSED，保留原 dirty/历史债务。
  Player 采用显式 loose_compat 包布局与独立 userDataRoot；不冒充 cooked/manifest strict Player 验收。
- D031：场景真实性按序列化实体数 + 源码明确创建的一个 SceneRoot 校验；逻辑/GPU frame ID 与实际 Fence 分列，uint64 不经 float。
- D032：正式结果为呈现窗口、VSync OFF、串行主线程/原生录制固定 case；逻辑、frontend、native recording、MoveToNextFrame wait 各自报告，不求和。
  GPU marker interval 使用实际 DIRECT queue 和工具独立 Fence；生产 pass/busy 无可信来源则 null/reason，不复用旧 rolling timer。
- D033：保留早期前台/计数 INVALID 与编译失败；源布局测试写回经结构差异核对和初始 hash 精确恢复，不覆盖任何既有 dirty。
  用 EditorApp 现有 owner 的 startup-only 路径取代源布局写回，不为 benchmark 引入全局配置或 Editor→Engine 反向依赖。
- D034：焦点时间线证明多次采样中前台切回 ChatGPT.exe；最终 HWND/PID readiness handshake 与逐帧边界前台校验保留。
  2026-11-06 用户明确选择“保持前台基准；我在采样时手动切回并保持 Editor/Player 前台”，未放宽门禁、未改为后台 case；此后初步三 case 完整通过。
- D035：最终数据兼容 M1 shared Schema，不另外发布同名 schema_version 的不兼容私有格式。早期 probes 不覆盖/改写；最终验证与矩阵用新目录。
  Workload fingerprint 覆盖固定输入/资产 hash，重复运行的资产、实际 LUID、源码与构建必须一致；生产 per-pass/busy 仍 unavailable。

- D036 / M4：用户解锁后保留完整最终格式 Debug 参照，仅在 source/binary hash 不变时复用；Debug300sample不能当 Release 性能证据。
  原长目录启动 FileWatchService::Snapshot last_write_time 异常/清理 AV、QQ 前台失败和单次 Player DEVICE_HUNG 均保留。
  缩短任务目录后动态正确性通过，路径限制只是待核实诱因，不将其提升为已证实根因；不修改生产 lifetime/文件监听算法。
  三项最终 Debug 参照及独立审计通过后，正式 Release 两次因 CPU 空闲门禁拒启动，继续严格采用 D022。

- D037 / M4：用户处理前台/CPU干扰后，正式 Idle 三轮及其独立审计通过；GPU queue elapsed/UI record/CPU wait 各自报告，不相加或推断GPU busy。
- D038：动态与Player完整原生采样仍因严格 Debug golden 差异拒收。保留bit-exact门禁，记录原始HDR/PNG差异与已确认的Shader编译模式差别；不将疑似舍入当作已证实正确性。
- D039：Player间歇设备移除也在关闭采集器的普通Release入口复现；DRED开启对照通过不能证明原配置已修复。M4按必需Player门禁BLOCKED，不进入M5。

- D040 / 用户2026-11-06授权“可以放宽，运行进入m5”：M4图像门禁由bit-exact改为R11G11B10每通道最多1 ULP；尺寸/格式/有限值不变。
  旧结果不改写，新case version2记录显式policy。设备丢失、Fence、前台、CPU空闲等错误仍拒收；Player间歇设备移除作为未关闭限制随M5交付。
  用户明确允许推进M5；M4以USER_RELEASED记录，不将未完成的三轮组伪称为PASSED。新容差29项测试通过，补采样与M5执行继续。

- D041 / M5：用户处理后台后cpu-aba-145102完整A/B/A九进程通过，B真实注入回归被检出，A2恢复且baseline文件/ID保持。
  完成66项离线测试、REG-01～07工具验证与独立审计；CPU/RHI/Editor真实输入自比较完成，Player不足三轮正确拒收。
  M5实现及独立验证通过，Player合法三轮集成待验收；不据此标总计划COMPLETED。产品预算TBD，原RHI冻结及历史FAIL保持。

- D042 / M5 Player续跑：新Debug中止同期有显示驱动恢复；旧合法参照的原生二进制/源码一致，可保留复用依据。
  Release02两轮、Release03一轮单独PASS且独立审计通过，但完整组被CPU空闲门禁阻塞，不拼接为正式三轮组。
  用户明确“先保留证据，稍后再采样”；停止后续采样，M5仍待Player完整三轮集成比较验收。

- D043 / Release Player重试：用户明确恢复采样；首轮通过CPU空闲后异常退出0xC0000409，同期Windows记录NVIDIA驱动恢复及LiveKernelEvent141。
  原始日志、事件和本轮Player minidump已保存；原生/源码身份不变，未将运行期失败误归为空闲门禁，未拼接旧组或冻结基线。
  当前为Player运行期故障阻塞，覆盖D042的采样暂停状态；比较器已有独立验收结果不变。

- D044 / 用户明确放行当前交付，缺失数据下次runner补齐。M5为USER_RELEASED，总交付CLOSED / USER_RELEASED并归档。
  动态Editor/Player完整三轮与Player集成比较为DEFERRED；旧INVALID、Player崩溃与历史RHI冻结FAIL不改为PASS。
  补采清单写入Test/BenchmarkUsage.md，诊断到Release验证的Profiler操作写入Test/ProfilingUsage.md；不新增自动采样任务。

## Surprises & Discoveries / Rejected Evidence

- 最初零样本失败报告缺完整metric列、Release缺显式include；已修复，red日志保留。
- RHI首次新validator拒绝空DB启动日志；源码审计后加入窄诊断声明，未覆盖首轮拒收结果。
- 首次Release缺FBX DLL：0xC0000135/无样本；adapter现在明确拷贝并记录hash，Debug原DLL字节一致。
- 优化首组2PASS+第三轮前台失败，另一组首轮前台失败：foreground-blocker.json证明LockApp；用户解锁后重试。
- 隐藏环境探测本地编码失败发生于native启动前；日志保留，UTF8 bytes JSON修复。
- 解锁后v1第二轮golden INVALID：相机Y3→2.9999、962像素不同。v2仅benchmark固定相机后完整3轮严格一致。
- M0遗留：旧D3DGPUTimer slot偏移/身份不足、NoStatistics范围有限、初始BOM失败cleanup AV、Type allocator warnings；本轮不修生产算法/泄漏。

## M0 historical outcome

M0审计+选定Debug复跑通过：四组旧工具与RHI债务审计、measurement-contract/inventory/debt、准确微秒兼容字段、5tests、完整Debug与RhiValidation构建；
Compute/EmptyEditor各3ON+1OFF，共8轮960sample；原生golden/Fence/恢复通过。首轮Editor BOM/cleanup AV零样本拒收保留。
M0原证据根 `F:/AiluEngine/TestArtifacts/performance-benchmark-m0-20261105-001/`，细节以m0-validation-report.md及原validation.json为准，未覆盖。

## Deferred Data / Known Follow-ups

- 下次完整runner优先补动态Editor version2与Player version2的完整Release三轮、合法Player数据freeze/import/比较；不拼接旧不完整组。
- Player运行期故障未修复；发生0xC0000409/驱动恢复时保留失败并先诊断，不作性能比较。用户放行交付不等于放行无效样本。
- M2按D022暂不锁频，仅逐次启动CPU空闲；持续温度/后台/频率未控制。产品预算TBD，噪声边界保留。
- RTX5070原始基线缺失，原冻结FAIL与113 PASS/25 FAIL债务保持；旧Timer/初始化cleanup/allocator等问题为独立后续。

## Outcomes / Resume Protocol

本计划按D044以CLOSED / USER_RELEASED结束当前交付，归档到completed；不是全部原数据门禁PASSED。
工具实现、测量/比较验证和文档交付完成，缺失集成数据明确延期。下次跑完整runner前读取Test/BenchmarkUsage.md的补采清单，
按新目录/同条件完整cohort补齐后追加结果，不改历史失败或冻结baseline。需要Profiler时读取Test/ProfilingUsage.md，先诊断再验证收益。
