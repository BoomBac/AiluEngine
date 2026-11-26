# S7 · Progress

## Purpose / Scope

只读诊断消费工具。唯一恢复入口；写域与分阶段 Gate 见 README 和 PARALLEL_PROTOCOL。

## Non-goals / Architecture Constraints

不修改核心、公共 schema、producer、oracle、采样或阈值。冻结公共源码 b1fc386c，不访问实时 LightTransport M6。
LT-001 保持 Open / M5 user-released with known defect，M5 放行不豁免 M6/M7。

## Baseline

- 实际源码 SHA：`b1fc386c34d97d5f3a5db327aa6b3ac4a8182526`。
- Branch：`codex/ai-peripheral/ai-peripheral-wave2-b1fc386c/s7`。
- Worktree：`F:\AiluEngine\Parallel\ai-peripheral-wave2-b1fc386c\worktrees\s7`。
- 初始业务 dirty：无；环境生成 CMakePresets bridge/CMakeUserPresets 不提交。
- build/artifacts：suite 的 build/s7、artifacts/s7；测试根 `F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-wave2-b1fc386c\s7`。
- 真实只读输入：surfel_reliability/m3/resume_20261110_01/geometry_cpu/analysis/profile.json；
  RenderArchitecture_M4_20261124/baseline-valid/captures/ToneMapping/session_3/capture.json。结果保存输入 SHA256。
- Benchmark 真实历史 v1 run 在当前 TestArtifacts 未找到。人工最小 fixture 只检验 adapter 分支，不作为性能测量证据。

## Target Outcome / Relevant Files

Tools/DiagnosticsDashboard/adapters.py、Validate.ps1；Test/DiagnosticsDashboard/test_adapters.py；其余见 README。

## Current Milestone

M4 — 独立 UI、报告与集成 · NOT_STARTED

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | 02d16b3a + 本次补充提交 | m0-20261126-04/validation.json |
| M1 | PASS | 793447c7 | m1-final-20261126-01/validation.json；m1-rhi-producer-20261126-01 |
| M2 | PASS | c74fdc66 | m2-20261127-02/validation.json |
| M3 | PASS | 本阶段提交 | m3-20261127-02/validation.json |
| M4 | NOT_STARTED | — | — |

## Decision Log

| ID | Date | Decision | Reason / Approval |
|---|---|---|---|
| D001 | 2026-11-26 | 单独 Python 标准库离线工具 | 无 C++/引擎改动；Engine build-debug N/A |
| D002 | 2026-11-26 | adapter 自有版本=1，legacy producer 不加版本 | 兼容原格式；未知显式版本拒绝 |
| D003 | 2026-11-26 | measured_git_sha 只消费输入，缺失 null | dashboard checkout 不是被测版本 |

## Surprises & Discoveries

FrameCaptureWriter 是内存 chunk writer，非磁盘 exporter；ImageCapture capture.json 无事件/RenderGraph/PSO。
DiagSessionProfiler 输出也无 schema_version、测量 SHA/构建/驱动。adapter 仅接受已核实 legacy 形状，不推定缺失身份。
wrapper cwd 是任务 runtime，脚本必须传绝对路径；首次相对脚本启动 exit 2，改正后测试通过。

## Validation

| Date | M | Command / oracle | Result | Evidence |
|---|---|---|---|---|
| 2026-11-26 | M0 | PeripheralWorkspace Check | PASS | wrapper records |
| 2026-11-26 | M0 | Cpu Invoke python -B 绝对路径 test_adapters.py --output m0-20261126-01 --profile 上述历史 profile --capture 上述历史 capture | PASS，8 tests | m0-20261126-01/validation.json |

重现入口：`Tools/DiagnosticsDashboard/Validate.ps1 -milestone m0 -output <全新证据目录>`；此入口同时 Check 与 Cpu Invoke。
未知 schema、截断、NaN、空对象、缺必需字段、未知单位、目录越界及确定性均已验证。无时间单位隐式换算；原生单位原样保留。
源码检查/独立自动测试通过；Engine Debug build N/A（纯 Python）；GPU/capture transport/数值图像/视觉/Editor 集成均 NOT_RUN。

## Blockers

M1 必需真实 Benchmark 已通过原注册的 rhi.compute65 三轮数据满足。CPU 专项两次 CheckCpuIdle BLOCKED 原样保留，native 未启动，绝不改称 CPU 通过。M2 无阻塞；native build-debug/7项回归通过。

## Known Follow-ups

按 M1 原 Gate 开发；公共注册由集成者处理。阶段进度与最终集成分别记录。

## Next Step

读取 M4，完成独立 UI/交付，分别记录模块与共享/Editor 集成验收。

## Outcomes

M0 已交付只读 versioned adapter。初版 8 项、协调复核补充后 10 项实际回归通过（m0-20261126-04/validation.json）。测试产物、环境 bridge 均不进入提交。

## Resume Protocol

读 AGENTS、PARALLEL_PROTOCOL、README、本 progress、当前 milestone 和对应源码；必需 Gate 通过后再进入下一阶段。

协调复核补充：保留 hardware.driver；ReadJson bounded read；ConvertUnit 保留 source_value/source_unit，验证 us→ms、ms→s、bytes→MiB 与不兼容维度拒绝。


M1 编译：Configure + wrapper Build --targets CpuWorkloadBenchmark，build-debug PASS；Engine_d.dll/CpuWorkloadBenchmark 在本任务 artifacts。M1 部分回归 7 PASS + 1 必需真实检查 BLOCKED，整体 exit 3；不等于 M1 PASS。

M1 索引复核：明确 output/run_id/rhi.compute65/repeats.json 层级；0/多份、缺文件、越界、不完整或原 LoadCohort 不接受的证据均拒绝。--index-existing 只重建索引，无需重占 GPU。

M1 最终证据：m1-rhi-producer-20261126-01/20261126-235211-57952deb/rhi.compute65/01..03，原 RunBenchmark/RunRhiValidation/AnalyzeRhiPerformance/BenchmarkData 各轮 PASS，原 LoadCohort PASS；Gpu wrapper exit 0 后已归还 S6。
M1 完整回归：Validate.ps1 -milestone m1 -output <证据根>/m1-final-20261126-01 -benchmark <证据根>/m1-rhi-producer-20261126-01/benchmark-manifest.json，8 tests/0 failures/0 skips，PASS。
原 Freeze/Compare 对真实原始分布交叉核对精确一致，同一三轮与自身对比为 NO_CLEAR_CHANGE；此处不作优化/退化收益主张。
基线源码为 b1fc386c；本次测量 producer run 的 git_sha 为 aac3f109 所属提交（完整值与二进制/驱动见各 run.json 和 build-provenance.json），与之后 dashboard 提交身份分离。
首编 RhiValidation 的 C1083 及已批准的进程局部 SDK include 补充见 integration-request.md IR-S7-002。Debug 只验工具消费/正确性，不作 Release 证明。

M2：native immutable exporter + FrameCaptureSession/Writer/Finalizer 受控 fixture，纯 CPU，五事件/两个 pass/三个访问；source/binary hash 保存在 m2-20261127-02/native-provenance.json。
M2 原生 Configure/Build wrapper build-debug target DiagnosticsDashboardNativeFixture PASS；只修改私有 CMakeCache 的 CMAKE_PROJECT_INCLUDE 注入自有 Targets.cmake，协调者已批准，未改共享文件/preset bridge。
M2 Validate.ps1 -milestone m2 -output <证据根>/m2-20261127-02：7 tests/0 failures，PASS。原生事件状态/ID+版本/DOT边/缺字段/parent环、CLI筛选、HDR/R8独立数值oracle及896×512三帧历史真实PNG回放均通过。
M2 不声称生产 GPU FrameDebugger 事件已现场验收；实际历史回放是 ImageCapture，受控 writer fixture 和真实文件证据分列。无 GPU/Editor 新运行。

M3：Validate.ps1 -milestone m3 -output <证据根>/m3-20261127-02 -benchmark <真实RHI索引>，6 tests/0 failures，PASS。
RHI 60个sample frame的PSO累计值与原 native/performance-analysis.json 对照，GPU local-segment usage/budget 与process bytes域原样保留。
真实历史 external memory（MemoryDiagnostics/M7_20261125/cold_agent_e2e/live_l3_self）只读消费，PowerShell进程，private_commit=71983104 B，未知被测build/SHA原样不可用，Engine reconciliation unavailable。
人工alias/重复pool fixture通过原 MemoryDiagnostics oracle核验：shared backing去重65536 B而非131072 B，shares_backing子视图不重复加容量；缺resident为null。
不同PSO key/creation_requested与skip、多个frame ID、未知build分离和CLI历史筛选通过。global PSO count/编译耗时/physical resident 等缺可靠采样，按M3原标准deferred，最小只读请求见FR-S7-002。
M3无C++变更，Engine构建N/A；未新增runtime telemetry、session或GPU运行。
