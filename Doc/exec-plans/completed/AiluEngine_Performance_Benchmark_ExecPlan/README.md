# AiluEngine Performance Benchmark — ExecPlan

> **任务类型：大型、跨 subsystem，拆分式 ExecPlan。** 本计划只建立可信、可复现的测量与比较体系；**不直接开展引擎性能优化**。
>
> **源码审阅快照**：`BoomBac/AiluEngine` / `master` / `be86f556865240422c22eaa58d38a9a778cd8eac`（2026-11-05 核对）。这不是执行者本地 HEAD；运行前必须核对实际工作树。
>
> **恢复入口**：每次只读 `README.md` + `progress.md` + `Current Milestone` 对应的 `mX-*.md`。不要一次性把所有里程碑文档加载进上下文。

## Purpose

让 AiluEngine 能持续、可靠地回答：
1. 当前 CPU / GPU / Editor / RenderGraph 的性能表现是什么？
2. 单位工作量的成本和规模扩展曲线是否合理？
3. 某次修改是否引入性能回归，局部加速是否真正改善整帧？
4. 相对于明确产品目标的预算，哪些瓶颈值得优先优化？

## Scope

- 审计并复用已有 RHI 性能验证、GPU timestamp、Profiler、RenderingStates、Editor Automation 与 Windows 启动/测试设施。
- 统一测量契约、数据字段、硬件/构建/场景指纹、统计方法和错误状态。
- 自动化 CPU 微基准、RHI / RenderGraph / GPU 尺度基准、Editor / Player 端到端场景基准。
- 产出原始逐帧样本、分布统计、重复运行结果与历史比较报告；建立可配置的回归预警。
- 将“是否优化”的判定与瓶颈临界路径、性能预算和优化 ROI 联系起来。

## Non-goals

- **不**修改 ECS、RHI、RenderGraph、JobSystem、UI 等生产算法以“顺手提速”；发现问题先记录证据，另立优化任务。
- **不**做完整 Performance Dashboard、在线监控平台、远程基准服务器或 GPU 集群 CI。
- **不**重新实现 Tracy / PIX，也**不**另造第二套 RHI correctness / golden 比较框架。
- **不**声称跨机器、跨 GPU、跨后端的 FPS 可直接比较；不凭理论数字伪造性能目标。
- **不**因新系统上线而覆盖 RHI 重构计划已有的历史失败、性能阈值和 golden 数据。

## Architecture Constraints

1. **正确性先于计时**：Render Output/GPU Readback/Shader/Barrier/Fence 校验不通过时，测量标记 `INVALID`，不能被报告为性能 PASS。
2. **时间定义不可混淆**：`cpu_frame_wall_ms`、`cpu_main_work_ms`、`cpu_render_work_ms`、`cpu_wait_ms`、`gpu_queue_elapsed_ms`、`gpu_pass_elapsed_ms` 都是不同量。GPU queue elapsed（可能包含队列空隙）不是 GPU busy sum；各线程 CPU Zone 不相加当帧时长。
3. **真实 GPU 时间关联**：GPU 时间戳必须对应明确的 frame / queue / pass / submit ID；仅在 Fence 确认可读后接受。旧 `render.gpu_timings` rolling average 仅作诊断值，不作为正式逐帧证据。
4. **优化构建正式跑分**：新增 `RelWithDebInfo`/Release 兼容的基准配置，关闭 Tracy、内置重型 Profiler、D3D Debug Layer、GBV、PIX Capture 等测量扰动；Debug/GBV 单独做正确性验收。不得因为使用固定配置修改开发者日常默认选项。
5. **采样与测量开销**：采样热路径使用预分配缓冲/线程本地记录；不能每帧执行文件 IO、JSON 序列化、截图或同步 GPU Readback。采样开关及开销要测。
6. **固定工作负载**：固定场景资产、相机轨迹、Seed、分辨率、画质、线程模式、Draw/Pass/实体数；每个 case 必须验证确实完成预期工作，不能测空循环。
7. **可比性**：比较必须记录 GPU 型号和 LUID、驱动、CPU、OS、电源/时钟状态、编译器、配置、VSync/限帧、窗口是否前台、渲染尺寸、场景和 Shader 版本。硬件或定义不一致输出 `INCOMPARABLE`，不能强行给出 PASS。
8. **实验隔离**：互斥执行 GPU case；不与构建、截图/PIX、其他压力任务并行。仅操作任务自建进程/文件；所有可更改的 workspace / Editor 设置必须备份并恢复。
9. **与 RHI 重构解耦**：当前源码已完成近期 RHI 大重构，原计划已归档。仅通过已有接口和测试接缝增量开发，不为 benchmark 新增广泛公共 RHI API 或更改 Descriptor/ResourceState 生命周期。
10. **逐阶段门禁**：某个 Milestone 未通过，不进入下一个；缺 Windows/DX12 设备记 `BLOCKED` 或带原因的单项 `SKIPPED`，不能冒充 PASS。
11. **风格**：C++ 变量 `lower_snake_case`、成员 `_lower_snake_case`、静态变量 `s_...`、常量 `kCamelCase`、类型/函数 `CamelCase`；单行不超过 160 列；Python/PowerShell 同样尽量清晰一致。禁止无关重命名/批量格式化。

## Baseline

### 已由仓库源码确认、可直接复用

| 现有文件/入口 | 现状 | 新计划的处理 |
| --- | --- | --- |
| `Engine/Inc/Framework/Common/Profiler.h` / `Engine/Src/Framework/Common/Profiler.cpp` | 内置 CPU/GPU Profile Block、历史帧和 Tracy 适配 | 复用诊断，不能把滚动均值当作逐帧基准 |
| `Engine/Src/RHI/DX12/D3DGPUTimer.cpp` | DX12 Timestamp Query + Readback，结果存在跨帧延迟 | M0 审计契约；M3 如有需要增加明确帧关联的基准读数 |
| `Engine/Inc/RHI/DX12/D3DValidationFrame.h` | RHI 验证场景计时/计数入口 | 优先扩展或封装，勿重建同类工具 |
| `Test/RhiPerformanceValidation.h` | 现有 EmptyEditor、Raster3D、65-pass Compute / Resize 等工作负载 | 作为首批现成受控 case；目前部分依赖 Debug 专用入口 |
| `Test/AnalyzeRhiPerformance.py` | 校验 CPU/GPU/内存样本、Golden、Fence 等 | 保留严格正确性；可以复用统计函数但不得破坏旧格式 |
| `Test/CompareRhiPerformance.py` | 以已有冻结上界比较三轮重复与 statistics-off 对照 | 保留原有冻结阈值和失败记录，不对旧输入做静默迁移 |
| `Engine/Inc/Render/RenderingStates.h` | Draw/Dispatch/PSO/Descriptor/Command Recording 等指标 | 统一单位、帧归属与数据定义；尽量不新增重复计数器 |
| `Engine/Inc/Render/RenderGraph/RenderGraph.h` | `RenderGraphCompileStats`：pass/resource/version/dependency 等规模 | M2/M3 作为控制变量与扩展曲线维度 |
| `Editor/Src/Automation/AutomationCaptureService.cpp` | `render.gpu_timings`、`render.submission_stats` | Editor 端到端测试的观察接口；注意滚动平均限制 |
| `Tools/Profiling/CaptureEditorProfileBlocks.ps1` | `--profile-capture`、Warmup/Sample、CSV、P50/P95 | 复用诊断，分离 Debug 捕获与正式跑分 |
| `CMakePresets.json` | `develop` = RelWithDebInfo 但 Tracy ON；`debug` = Debug/Profiler ON；Windows 输出目录包含固定 F 盘路径 | 执行时核对本机可用路径；新增隔离 perf preset（若必要），不把旧配置误当低扰动基准 |

### 已知历史限制（不可抹去）

- `Doc/exec-plans/completed/AiluEngine_RHI_Rebuild_ExecPlan/progress.md` 记录了 **M0 性能冻结基线以及 M1–M10 被延期的多项性能 FAIL**。新计划必须先收集并对齐其定义、工作负载、真实测量结果、冻结阈值和未关闭原因；**不可把 RHI 功能测试通过等同于性能基准通过**。
- `Test/AnalyzeRhiPerformance.py` 注明 GPU 数据包含 queue elapsed 而不是 GPU busy sum，且现有历史证据主要为 Debug。不能直接作为生产发行版或 shader-pass busy-time 评价。
- `AutomationCaptureService.cpp` 返回 `cpu_render_recording_ms` 时，源码将毫秒先乘 1000 再转整数；这是已发现的**单位契约风险**，M0 必须通过断言/文档澄清并决定最小兼容修复。
- Editor UI 旧优化记录曾出现“UI Record CPU 减少、Draw Call 减少，但整帧 P95 变差”的单次观测。故任何优化建议必须对照端到端帧结果，而不是仅看局部指标。
- **计划初建时只审阅 GitHub；本机实际构建/复跑及证据边界现由 progress.md 记录。**

## Target Outcome

1. 一条可靠、可自动化执行的 benchmark 命令和可恢复的工作负载配置。
2. CPU/GPU/帧耗时有明确单位、生命周期和验证状态；不可用值不伪造为 0。
3. 至少三个 CPU 微基准、三个 GPU/RG 规模基准、两个端到端场景能产生重复性统计。
4. 任一结果均可回溯 Git SHA、环境、参数、工作负载、校验产物与原始样本。
5. 对比历史时可输出 `IMPROVEMENT / REGRESSION / NO_CLEAR_CHANGE / INCOMPARABLE / INVALID`，提供原因与证据。
6. 一份基于实际数据的优化候选清单及 `优化 / 继续测量 / 暂不优化` 判定；没有有效证据时不强行给建议。

## Relevant Files

- `CMakePresets.json`、`Test/CMakeLists.txt`、`Test/RunRhiValidation.ps1`（执行时核对实际路径/参数）、`Test/RhiPerformanceValidation.h`
- `Test/AnalyzeRhiPerformance.py`、`Test/CompareRhiPerformance.py`、`Engine/Inc/RHI/DX12/D3DValidationFrame.h`
- `Engine/Inc/Framework/Common/Profiler.h`、`Engine/Src/Framework/Common/Profiler.cpp`
- `Engine/Src/RHI/DX12/D3DGPUTimer.cpp`、`Engine/Inc/Framework/Common/TimeMgr.h`
- `Engine/Inc/Render/RenderingStates.h`、`Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/Framework/Common/Application.cpp`、`Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Editor/Src/EditorMain.cpp`、`Editor/Src/Automation/AutomationCaptureService.cpp`、`Editor/Src/Automation/AutomationSceneService.cpp`
- `Player/Src/PlayerApp.cpp`、`Tools/Profiling/CaptureEditorProfileBlocks.ps1`
- `Doc/exec-plans/completed/AiluEngine_RHI_Rebuild_ExecPlan/{README.md,progress.md,m0-baseline-tests.md}`

## Milestones / Milestone Overview

| Milestone | 唯一主目标 | 独立验收门禁 | 文件 |
| --- | --- | --- | --- |
| M0 — Audit & Measurement Contract | 现有基准审计、单位/帧对齐、历史 RHI FAIL 清单与首批真实复测 | 契约表 + 复测/Blocker + 单位验证与证据 | `m0-audit-and-contract.md` |
| M1 — Benchmark Core | 统一 Runner、结果 Schema、重复运行和数据完整性 | 旧 RHI case 可经新入口执行，报告可重算且退出码可信 | `m1-runner-and-data.md` |
| M2 — CPU Workloads | ECS、JobSystem、CPU command/graph 等扩展性基准 | 三种 CPU 工作负载 + 规模曲线 + 空操作/统计开销对照 | `m2-cpu-workloads.md` |
| M3 — GPU & RenderGraph | Draw/Pass/像素/计算规模，可信 per-frame GPU 时间 | 三种 GPU/RG case 与 GPU 数据有效性、图像/计算正确性 | `m3-gpu-and-rendergraph.md` |
| M4 — End-to-end Scenarios | Editor/Player 稳态与动态路径 | 两种以上真实场景可独立复现，CPU/GPU/帧耗时齐全 | `m4-editor-player-scenarios.md` |
| M5 — Regression & Budgets | 历史对比、噪声阈值、预算、优化决策 | 明确检测人为注入回归，报告正确区分无效/不可比 | `m5-regression-and-budget.md` |

## Current Milestone

**本次交付已结束：CLOSED / USER_RELEASED（D044 / 2026-11-06）**。
用户明确放行，动态Editor/Player缺失数据与Player集成比较延至下次完整runner补齐；详见[user-release.md](user-release.md)。
M0～M3原验收结果保留，M4/M5以用户放行交付，不冒充全部原始数据PASS。旧失败、Player崩溃和历史RHI债务不改写。
目录已归档至completed。下次补采入口：Test/BenchmarkUsage.md；Profiler操作：Test/ProfilingUsage.md。
以下原始验收门禁作为历史计划保留；D044明确允许本次交付在缺失集成数据延期的范围内收口，未来采样的正确性/空闲/前台/Fence规则不变。

## Global Execution Rules

1. `git status --short`、`git rev-parse HEAD`，记录分支和工作树脏文件；只碰授权范围文件，严禁覆盖用户未提交变更。
2. 一个 Milestone 内按 T0.1 → T0.2 → … 的顺序实施，每步完成后立刻执行其对应小测试，再做总体验收。
3. `progress.md` 是唯一动态进度真相；本次/后续测量值、路径、commit、退出码、FAIL 均以事实记录，不得填示例数字。
4. **正确性测试与性能门限分开**：功能 PASS、性能 FAIL 时分别报告；只有该 Milestone 所要求的测试全部通过才标记 `PASSED`。
5. 采样至少三次独立运行；预热/样本数和排除规则固定。正式性能比较还需按 M5 统计噪声；任何一次异常不能私自删帧。
6. 高风险 GPU case 必须设置明确超时、进程所有权、设备丢失失败分类和状态恢复。若构建失败属于既有环境问题，保留原始日志并停在当前阶段。
7. 使用固定测量单位 `ms`、`bytes`、`count`、`count/s`；每个 metric 需记录 `scope`、`unit`、`availability` 和 `source`。历史字段只做兼容映射，不静默更改既有意义。
8. 对不同进程/渲染队列重叠，报告 wall time 与 work time 各自含义；**不**将 CPU Main + Render + GPU 相加。
9. 各阶段完成时提交：`validation.json`、实现差异摘要、可复现命令、样本路径、pass/fail/blocked 原因；运行结束后确认环境和资产恢复。
10. 验收未通过时停留当前 Milestone；确实无法继续的设备/环境问题以 `BLOCKED` 结束当前轮次，禁止虚假晋级。

## Shared Result Contract（由 M0 定义、M1 落地）

建议输出根：`<configured_artifact_root>/benchmark/<run_id>/<case_id>/<repeat_id>/`；允许位于独立磁盘以免污染 checkout。

```text
run.json          # schema_version, git_sha, dirty, build, hardware/driver, config/seed, validation mode
frames.csv        # 保留原始逐帧样本；每条记录明确 frame_id、stage、有效性、单位
summary.json      # mean/min/max/p50/p95/p99, repeat statistics, sample counts, warnings
validation.json   # PASS/FAIL/SKIPPED/BLOCKED/INVALID、正确性证据与错误
stdout.log        # 原始启动/退出/诊断日志（可选更多 native capture/golden）
```

- 标准阶段：`warmup`、`sample`；`frame_id` 以独立来源捕获，并记录 `gpu_frame_id` 与查询完成状态，不以采样数组下标冒充 GPU 帧。
- 基础字段：case/version/seed/workload/entity_count/draw_count/pass_count/render_width/render_height/vsync/frame_limit/worker_mode/visible_or_offscreen。
- 统计分位数定义必须在 `summary.json` 中指定并用单元测试覆盖。无效样本应计入 `invalid_count` 并保留原因，不可直接丢弃后装作完整。
- 本契约为建议目标，M0 可因现有文件格式提出小幅调整；**旧 RHI schema 必须保留向后兼容读取**。

## Progress

由 `progress.md` 维护；README 不复制动态结果。

## Decision Log

- 2026-11-05：采用分拆式计划，避免执行者一次加载跨 subsystem 的所有内容。
- 2026-11-05：优先复用 `D3DValidationFrame` 和 RHI 既有比较器，而不是新造 GPU 验证框架。
- 2026-11-05：性能确认与优化实现解耦；旧 RHI 性能 FAIL 原样保留，待有效复测后另做分析。

## Surprises & Discoveries

- 本机执行确认 RHI 旧计划已归档到 completed；四组工具和历史 FAIL 已审计，实际门禁与证据入口见 progress.md。

## Validation

最初文档来自 GitHub 静态审阅；本机执行、构建、运行及证据边界由 `progress.md` 维护。

## Known Follow-ups

- 定量优化 RHI 性能历史 FAIL，需要在 M5 结束后单独制定针对性的优化任务，不属于本计划。
- 真正 CPU/GPU 同步分析、PIX Timing Capture、D3D12 Debug Layer 性能污染评估，必要时另开诊断任务。
- 后续跨后端（DX11/Vulkan/GL）以及多机 GPU 基准，仅在相应后端可运行、具有可比场景后扩展。

## Outcomes

目标状态：一个小型、可信的引擎性能基准工具链，而非一次性跑分报告。各阶段实际实现与验收状态见 `progress.md`。

## Resume Protocol

执行者重新进入时：
1. 只读 `README.md` 和 `progress.md`，找到 `Current Milestone`；再只读对应 `mX-*.md`。
2. 对照现有源码确认关键 API/文件是否改变，核对 RHI Rebuild 计划当前历史性能门限，必要时记录差异。
3. 用 `Next Step` 指定的最小命令继续；先复验上次 FAIL/BLOCKED 原因，不跳过门禁。
4. 结束时更新 `progress.md` 的 `Progress/Decision Log/Surprises & Discoveries/Validation/Outcomes/Next Step`。
