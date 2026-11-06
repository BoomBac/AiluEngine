# M1 — Benchmark Core, Runner & Result Contract

**Status: PASSED — 2026-11-05**。M0 Gate 已核实 PASSED；CORE-01～07 与实际优化采集门禁通过。当前停止在 M1，不自动进入 M2。

## Purpose

不重做现有 RHI/Editor 测试，实现统一启动、采样结果格式和统计的最小工具链，让“同一 case 复跑与对比”变成可靠操作。

## Scope

Windows Runner、case 配置、JSON/CSV Schema、分析器/数据验证、运行隔离与退出状态；只适配一两个现成 case 作为证明。

## Non-goals

不在本阶段新增大量 ECS/GPU workload，不做 UI Dashboard，不建立 CI GPU 机器人；不修改旧 RHI 冻结规则。

## Architecture Constraints

- 不强制旧 `RhiValidation` 改 CLI 和 golden 格式；采用 adapter 读取旧报告。
- Runner 只管理自己启动的进程；禁止 `taskkill /IM Editor.exe /F` 之类全局终止。
- 逐帧写缓冲不得污染计时区；原始样本可后处理成统一 Schema。
- 不可用计数器必须记录 `null + reason`，不能写 0 或丢列。
- 构建目录/产物根均可配置，不能硬编码 F 盘。

## Baseline

M0 验收产物 `measurement-contract.md` / `existing-benchmark-inventory.md`；`Test/RunRhiValidation.ps1`、`Test/AnalyzeRhiPerformance.py`、`Tools/Profiling/CaptureEditorProfileBlocks.ps1`。

## Target Outcome

命令式统一入口，自动生成 `run.json` / `frames.csv` / `summary.json` / `validation.json`；合法与非法输入退出码可验证，旧 RHI 用例不失效。

## Relevant Files

`Test/RunRhiValidation.ps1`、`Test/AnalyzeRhiPerformance.py`、`Test/CompareRhiPerformance.py`、`Tools/Profiling/CaptureEditorProfileBlocks.ps1`、`Test/CMakeLists.txt`、`CMakePresets.json`。

## Milestones

M1 只处理基础工具；M2–M4 在此契约上增添工作负载，M5 添加历史对比。

## Current Milestone / Implementation Steps

### T1.1 — CLI 设计和现有入口 Adapter

建议（**是目标接口，不表示目前仓库已存在**）：

```powershell
pwsh -File Test/RunBenchmark.ps1 -Case rhi.compute65 -Seed 17 -WarmupFrames 120 -SampleFrames 300 -Repeats 3 -OutputRoot <artifact_root>
```

- 验证支持本机实际 PowerShell 版本；如果 WinPS5.1 为唯一可用环境，应提供兼容语法或清晰的启动失败。
- 可拆为 `Test/RunBenchmark.ps1`（进程/环境/目录）和 `Test/AnalyzeBenchmark.py`（统计）。避免为脚本建大型 C++ runtime service。
- 将原 RHI 性能脚本与现有 Editor profile-capture 封装为 `case adapter`；名称、参数、实际 test/scene/构建模式都在 case manifest 中声明。
- 每次运行输出实参、PID、run_id、工作目录、超时、退出码、每项 Validation 状态；任何异常都不影响清理/还原。

### T1.2 — Schema v1 与统计聚合

- `run.json` 记录 `schema_version=1`、git SHA/dirty、编译目标和 preset、硬件/驱动/OS、场景 hash、Seed、帧数、尺寸、线程/呈现配置和 measure scopes。
- `frames.csv` 保留 frame_id、warmup、sample、原始有效时间和字段可用性； `summary.json` 每个指标记录 count、invalid_count、mean、min、max、p50、p95、p99、单位与分位数算法。
- 为跨进程/多线程/GPU Query 的样本引入 `source_frame_id` 与采样来源说明，不允许按行下标推断同步。
- 抽取已有 `AnalyzeRhiPerformance.py` 分位数算法作共用时必须保证旧性能结果完全一致；否则宁可写新模块而不更改冻结分析。
- 现有 debug 采集只有固定缓存限制（约 300 sample frames）：需更长样本时另做流式/结束时批量导出，不绕过旧缓存上限导致内存增长。

### T1.3 — 数据完整性和正确性规则

实现状态集：`PASS`、`FAIL`、`SKIPPED`、`BLOCKED`、`INVALID`。失败来源包括：命令启动、非零退出、采样不足、NaN/Inf、负耗时、frame sequence 错、GPU Fence 未完成、golden 校验失败、统计模式不匹配、资产恢复失败。

- `PASS`：数据完整 + 必需正确性校验通过（不代表快过性能阈值）。
- `INVALID`：计时无效/帧无法关联/数据损坏，不进入性能比较。
- `SKIPPED`：在允许范围内因功能/设备不支持主动跳过并附证据。
- `BLOCKED`：环境/构建依赖缺失导致无法实施，不能自动判 PASS。

### T1.4 — 重复运行与保护

- 默认 3 次独立重复，明确 warmup/sample、运行顺序、超时；同机测试期间互斥 GPU Case。
- Editor 资产/窗口/布局/渲染选项改动先备份 hash，退出后还原；区分自身进程和用户原有进程。
- 相邻重复的时间漂移、温度/时钟变化记录为风险；正式归因可以使用 A/B/A，不依赖简单一次 diff。

### T1.5 — 小规模验证与可执行使用文档

用 M0 的一个已确认 RHI case 和一个 Editor case 演示完整调用；离线测试人工构造合法/非法样本，不需要每次运行 GPU 也能检验分析器。

## Test Cases & Acceptance Criteria

| ID | 测试 | 必须满足 |
| --- | --- | --- |
| CORE-01 | 正确小样本 | mean/min/max/P50/P95/P99 与独立 oracle 相符 |
| CORE-02 | 无效样本 | NaN/负耗时/缺列/不足样本/Frame 重复均非 PASS |
| CORE-03 | GPU 未完成 | Fence 未达标时样本 INVALID，不能读作 0ms |
| CORE-04 | 状态与退出码 | 故意让子进程退出非零、超时、缺 golden；Runner 不报 PASS |
| CORE-05 | 历史兼容 | 原 RHI 分析/比较器对已有输入行为不变，冻结 PASS/FAIL 不被迁移抹平 |
| CORE-06 | 工作区恢复 | 超时/成功/异常后任务临时文件与修改配置按预期恢复 |
| CORE-07 | 真实执行 | 一个 RHI + 一个 Editor adapter，各三轮有完整可读证据 |

M1 Gate：CORE-01～07 全 PASS、至少一个实际优化构建可采集稳定指标、脚本退出码可靠、`git diff --check` 通过、测试资产恢复通过。未通过停留 M1。

## Validation

首先运行纯数据完整性/单位/异常注入单测；再执行原 RHI + Editor adapter 的三轮真实用例，比较原分析器结果，复验非零退出码和环境恢复。证据由 Runner 输出到配置的 artifacts 路径。

## Progress

T1.1～T1.5 完成。薄 adapter、Schema v1、原始数据后处理、进程互斥/身份/恢复、11 项离线测试和三组各三轮实测完成。
具体 Gate、失败保留、来源与范围见 `m1-validation-report.md`、`progress.md` 和 F 盘 independent-audit.json。

## Decision Log

优先薄适配层。除非 M0 有确切证据，禁止反复重构旧 RHI test suite。

## Surprises & Discoveries

- 原 RelWithDebInfo 的 Engine 使用 /Od；独立 benchmark preset 明确使用 Release /O2，不改变日常配置。
- 新 Release 隔离 runtime 缺 FBX DLL 导致 loader 失败；adapter 现在显式按配置 staging 并记录其 hash。
- 锁屏阻止前台激活，相关失败保留；用户解锁后继续，未操作 LockApp 或其他用户进程。
- 静止相机插值仍有 dt 相关微小漂移，导致严格 native golden 拒收。wall case v2 仅在测量入口 SnapTo 配置相机并关闭插值；不放宽 golden。

## Known Follow-ups

M2/M3 会增加更多 case；M5 将处理跨 commit 的正式统计和预算，不提前引入自动强制阈值。

## Outcomes

CORE-01～07 PASS；11 项离线测试、Debug/Release 编译、9 轮独立实测、1080 sample/2160 raw rows、独立统计与字节一致重算通过。
优化 wall 三轮 P50 为 8.16735 / 8.00470 / 7.98150ms；仅证明本案例测量入口可用，不代表相对 Debug 加速或旧性能回归关闭。
所有源快照/拒收数据保留，9 个保护文件 hash 恢复一致，无任务 Editor/RhiValidation 残留；修改未提交。

## Resume Protocol

M1 已完成；恢复先读 README / progress。本阶段无需重跑；只有用户指示进入 M2 时再读取其 milestone 文件。
