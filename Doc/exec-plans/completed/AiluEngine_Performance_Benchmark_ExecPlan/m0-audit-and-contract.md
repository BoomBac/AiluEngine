# M0 — Audit & Measurement Contract

**执行结果见 `progress.md` / `m0-validation-report.md`；本轮已执行 M0**。唯一入口：`README.md` + `progress.md` + 本文件。**本阶段不开发完整 Benchmark Runner，不修改生产算法。**

## Purpose

先判断“现有测量是否可信”，并将已有 RHI/Editor 性能基准变成新体系的可靠输入。避免重复造轮子或错误地将 Debug、rolling GPU time 当作优化依据。

## Scope

现有四组 RHI 性能样本、GPU/CPU 计时契约、基础环境/实验控制、Editor 采样口径、历史失败迁移清单。仅允许与单位或数据正确性直接相关的最小修复。

## Non-goals

不优化 RHI、Profiler 或 GPU Timer 性能；不改全部 Editor Automation API；不建立生产版 GPU per-pass 系统（留到 M3）。

## Architecture Constraints

- `D3DValidationFrame` 的 GPU 时间可能是队列间隔，必须按代码验证，**不可无证据重命名为 GPU busy**。
- 保持 `Test/AnalyzeRhiPerformance.py` 和 `Test/CompareRhiPerformance.py` 的旧数据/严格 golden/Fence 检查可运行。
- 任何修改现有字段单位须有旧字段兼容策略、测试和调用方扫描；优先新增准确字段再弃用不准确旧字段。
- Debug/GBV 用于正确性；测量帧时长时仅在相同优化构建、相同环境下比较。

## Baseline

已确认文件：`Test/RhiPerformanceValidation.h`（包含 EmptyEditor / Raster3D / Compute 65-pass / Resize 工作负载）、`Test/AnalyzeRhiPerformance.py`、`Test/CompareRhiPerformance.py`、`Engine/Inc/RHI/DX12/D3DValidationFrame.h`、`Tools/Profiling/CaptureEditorProfileBlocks.ps1`。原 RHI 计划 M0 已建冻结基线，后续阶段多次记录性能 FAIL 或延期。执行时必须取最新本地 `progress.md`。

## Target Outcome

`measurement-contract.md`、`existing-benchmark-inventory.md`、`rhi-performance-debt.md`、首批运行报告，明确每一指标的值来源/单位/有效性/可比条件，并证明一个已知 case 可以在当前代码上重跑。

## Relevant Files

- `CMakePresets.json`、`Test/CMakeLists.txt`、`Test/RunRhiValidation.ps1`、`Test/RhiPerformanceValidation.h`
- `Test/AnalyzeRhiPerformance.py`、`Test/CompareRhiPerformance.py`
- `Engine/Inc/RHI/DX12/D3DValidationFrame.h`、`Engine/Src/RHI/DX12/D3DGPUTimer.cpp`
- `Engine/Src/Framework/Common/Profiler.cpp`、`Engine/Inc/Framework/Common/TimeMgr.h`
- `Editor/Src/Automation/AutomationCaptureService.cpp`、`Tools/Profiling/CaptureEditorProfileBlocks.ps1`
- `Doc/exec-plans/completed/AiluEngine_RHI_Rebuild_ExecPlan/{README.md,progress.md,m0-baseline-tests.md}`

## Milestones

本阶段是总计划 M0；后续 M1 负责标准 Runner，不得提前修改其目标文件。

## Current Milestone / Implementation Steps

### T0.1 — 冻结工作树、环境与入口

1. 执行 `git rev-parse HEAD`、`git status --short`、`cmake --list-presets`；列出真实可用目标/脚本与构建命令，记录 SDK / 编译器 / Windows / CPU / GPU / driver。
2. 定位 `Test/RunRhiValidation.ps1` 的真实参数、可执行文件、现有 `RhiValidation` 目标；不要从本文示例凭空执行不存在的 CLI 参数。
3. 记录目标机 VSync、窗口前台/离屏、刷新率、后台负载和测试产物目录。构建与测试都只操作当前任务拥有的路径。
4. 给当前工作树一个不破坏 dirty 文件的状态快照；需要更改 Editor 项目设置时，先备份并最终核对原始 hash。

**T0.1 结束条件**：`inventory/environment.json` 与 `inventory/commands.md` 含真实命令、实际版本、退出码、运行限制。

### T0.2 — 审计现有 4 组 RHI 基准与历史 FAIL

1. 从 RHI Rebuild `progress.md` 提取全部历史性能 FAIL、D036 等延期决策、原冻结上界、报告路径、样本数、测试构建与图像/golden 约束；**不修改原报告**。
2. 将旧结果归为 `BASELINE_PASS` / `HISTORICAL_REGRESSION` / `BLOCKED` / `NOT_REPRODUCED`，每条附原始来源、日期、commit、指标和阈值。
3. 审查 `CompareRhiPerformance.py` 对三轮重复、`statistics-off`、golden、图像和前台校验的实际假设；不得把它当通用 Release 比较器。
4. 审查 `AnalyzeRhiPerformance.py` 内 percentile 算法、分母与异常帧过滤；写出现有解析器如何判断错误样本。

**T0.2 结束条件**：`rhi-performance-debt.md` 逐项列举冻结阈值与未关闭失败；真实数据缺失则明确 `UNKNOWN`，不可补造数值。

### T0.3 — 计时语义与数据有效性测试

制作字段契约表，至少覆盖：

| 字段 | 单位 | 要验证的真实语义 |
| --- | --- | --- |
| CPU frame wall | ms | 一帧真实墙钟跨度、是否含 Present/Wait |
| CPU main/render work | ms | 线程范围，是否为 inclusive/exclusive |
| CPU waits | ms | 线程等待 GPU/Render/Present 的区分 |
| GPU queue elapsed | ms | 哪个 Queue 起止 timestamp，是否含空隙 |
| GPU pass elapsed | ms | Pass Begin/End Query，来自哪一帧，Fence 是否完成 |
| Draw/Dispatch/Binds | count | 每帧何时 Reset/Publish，是否跨线程丢计数 |
| Working set / VRAM | bytes | 进程内存与 GPU budget/usage 不能互相冒充 |

- 检查 `D3DGPUTimer::EndFrame`、`Stop`、`GetElapsedMS` 读取的是哪一轮 Query、是否复用 timer ID、是否可能读取未完成或无效样本；如不能保证，标为 `diagnostic_only`。
- `Profiler` 的 `PROFILE_BLOCK_CPU`/Tracy 是否修改线程调度和 CPU 负载；验证采样开/关对照方法。
- `AutomationCaptureService` 的 `cpu_render_recording_ms` 是否确实为微秒数值；若是，设计兼容字段 `cpu_render_recording_us` 并测试单位，旧名称标为 `legacy_ambiguous`；任何修复不得破坏旧客户端。
- 编写至少 4 个无 GPU 解析器/契约测试：毫秒/微秒转换、无效 NaN/负耗时拒绝、frame/warmup 序列错误拒绝、不同构建/驱动不可比。

**T0.3 结束条件**：`measurement-contract.md` 描述每字段 `unit/scope/frame_id/collection/availability`；解析器测试有红/绿证据。

### T0.4 — 运行现有基准复测（非优化）

1. 先原样构建原目标（具体命令由 T0.1 发现），运行现有四个 RHI case 中至少一个合法 GPU case 和一个 Editor case；尽量使用旧脚本和旧参数。
2. 正确性校验（Fence/golden/资产）必须 PASS 才能接受计时。每次 `warmup >= 120`、`samples >= 120`，重复至少 3 次；若旧工具固定样本配置则按原口径记录，不偷偷改变旧基线。
3. 记录 CPU/GPU/RHI 统计、GPU 机型与驱动、执行时是否 Debug/GBV、优化构建是否可用；**Debug 基线只能标记为 Debug**。
4. 运行 `statistics-off` 对照（如果现有 CLI 支持），记录测量开销、统计模式对渲染结果及计数可用性的影响。
5. 如果旧冻结比较得到 FAIL，保存真实 FAIL 及数字，不能删除、修改阈值或更改 golden 制造 PASS。

**T0.4 结束条件**：至少一个 RHI 和一个 Editor 流程具备真实 `command+exit code+raw samples+summary+validation`；GPU 不可用则 `BLOCKED` 并停在 M0。

### T0.5 — 产出契约与 M1 输入

- 形成 case 清单：已有 vs 缺失、CPU-only vs GPU、Debug 诊断 vs 正式优化构建、可比性条件。
- 列出本阶段确认的最小数据缺口和 M1 必须增加的 Runner/Schema 接口；优先适配脚本，不更改核心引擎。
- 更新 `progress.md` 的 Decision Log、Surprises、Validation、Next Step；保存 `git diff --check` 和现有关键 RHI/Editor smoke 结果。

## Acceptance Criteria

- [x] M0-01：真实本机仓库 SHA/dirty/构建/硬件/驱动与命令均记录，不使用假定 F 盘路径。
- [x] M0-02：四组既有 RHI 场景、性能历史 FAIL/冻结规则和 data schema 完整建档，无改写。
- [x] M0-03：计时字段单位、作用域、frame/fence 与 raw/rolling 边界清晰，四项契约测试通过。
- [x] M0-04：至少一次 RHI + 一次 Editor 真实复测可重复，原始日志/结果校验可追溯，至少三轮样本或理由明确的 BLOCKED。
- [x] M0-05：正确性检测未回归，受保护设置与文件 hash 恢复，`git diff --check` 通过。
- [x] **以上全部通过**后 M0 才为 PASSED；环境缺失则留在 M0，不能进入 M1。

M0-02 的审计通过按 T0.2 允许缺失数据标 UNKNOWN；本机缺少历史原始冻结 JSON，不代表旧比较或历史 FAIL 通过。详细证据见 `m0-validation-report.md`。

## Validation

验证命令必须来自 T0.1 在工作树确认的入口；保存优化/Debug 构建日志、RHI/Editor 原始输出、analysis/golden/Fence 校验与 workspace hash 恢复结果。无设备证据时判 BLOCKED，不得直接勾选测量 PASS。

## Progress

本轮已执行；动态进度与验收以 `progress.md` 为准。

## Decision Log

默认选择最小修复和兼容适配；其他新决策须填入 `progress.md`。

## Surprises & Discoveries

预计重点核查历史 RHI Debug 计时与正式 RelWithDebInfo 的定义差异；无实测结论。

## Known Follow-ups

M1 为契约实现 Runner；M3 为正式 GPU per-frame/per-pass 时间戳；M5 才制定性能回归判定与预算。

## Outcomes

实际 M0 门禁、限制和证据见 `progress.md` / `m0-validation-report.md`。

## Resume Protocol

从 `progress.md` 的第一个未完成 T0.x 继续；执行前重核工作树和保护文件；失败保留原始证据，修正后重新跑该小步与 M0 总门禁。
