# RHI final M15 performance benchmark — 2026-11-03

## Purpose

按恢复的 M0 冻结口径测量当前 M15 性能，报告实际 PASS/FAIL。任务是采样与比较，不是优化实现。

## Scope

空 Editor、9 Cube、65-pass Compute、Resize/Churn；每组3次统计开启及1次关闭，共16轮串行采样。
收集 CPU/GPU queue、native/RG/submit/descriptor、PSO、内存、状态及Fence指标，核对原生黄金图与恢复。

## Non-goals

不修改生产代码、性能阈值、驱动、电源策略或用户后台程序；不执行Release/develop，不将队列耗时冒充GPU busy或普通Editor FPS。

## Architecture Constraints

沿用原registry/recording owner/Fence协议。Debug profiler保持ON，统计关闭仅使用运行时NoStatistics。
测试串行，产物全部位于F盘任务目录，保留用户dirty与Editor布局/配置。D036不等于性能实测通过。

## Baseline

`F:/AiluEngine/TestArtifacts/RHI_Rebuild/M0/2026-10-31/remaining/performance-summary.json`。
冻结规则为三轮p50中位数不超过M0的max+(max-min)，内存/计数scope沿用原JSON。
Editor预热120帧，Compute/Resize预热30帧，均采样120帧。RTX5070，driver32.0.16.1742，Debug，profiler ON。

## Target Outcome

16轮原始结果、合法性/黄金图/恢复检查、不可放宽的M0比较JSON/CSV和可阅读报告。
测量任务完成不要求性能阈值全通过；发现FAIL必须照实保留，优化另立任务。

## Relevant Files

- `Test/RunRhiEditorBaseline.ps1`、`Test/RunRhiValidation.ps1`
- `Test/AnalyzeRhiPerformance.py`、`Test/CompareRhiPerformance.py`
- `Test/RhiPerformanceValidation.h`、`RHI/DX12/D3DValidationFrame.h`
- 归档RHI计划的`performance_report.md`及`progress.md`冻结基线

## Milestones

单阶段M0：确认环境/版本 → 16轮采样 → 独立分析/冻结比较 → 报告与归档。
验收标准是测量证据完整、条件/限制明确、真实保留性能FAIL，而不是把FAIL改成PASS。

## Current Milestone

M0 COMPLETE：16轮采样及合法性/黄金图/恢复通过；独立审查109/109 PASS；冻结比较113 PASS / 25 FAIL。
本阶段以有效测量及真实报告为验收目标，性能FAIL另行优化，未重标性能PASS。

## Progress

- [x] 核对现有脚本、冻结阈值与Profiler配置；冻结本次二进制/缓存。
- [x] 空Editor三次统计开启：有效样本/黄金图/恢复PASS；CPU中位数14.54575ms，descriptor CPU中位数0.1285ms。
- [x] 空Editor OFF与9 Cube首轮：有效性/黄金图/恢复PASS。
- [x] 4组×4轮采样、1920个有效样本；各轮合法性/原生图像/Fence/恢复PASS，3120条含预热正式矩阵行。
- [x] Debug默认与RhiValidation target构建；Compute ON/Resize OFF小样本PASS；Engine/Editor SHA不变。
- [x] 109项独立审查PASS；138项冻结比较113 PASS/25 FAIL；原始失败及独立报告齐全。

## Decision Log

- P001：本轮只进行性能测试；不重开已通过的M15正确性阶段，不调整D036或原门限。
- P002：固定同一运行时与Editor缓存种子；每组按01/02/03/off顺序串行，记录固定顺序和后台负载限制。
- P003：Compute首轮在采样前报Another debug message capture is active。只修改Test/RhiValidation.cpp与RhiPerformanceValidation.h：
  外层捕获Finish/reset后由逐帧probe独占，结束后WaitForGpu/ErrorCount断言；不修改计时、oracle、门限或Engine。
  性能result完整进程消息证据保持false，仅证明逐帧范围，初始化/Shader准备/退出不具有完整全进程消息证据；旧/新测试EXE分目录冻结。

## Surprises & Discoveries

空Editor单轮完整运行约178秒，主要时间在启动，不能据此推算运行时FPS。三轮descriptor CPU均超过原0.08825ms上限。
首轮退出allocator警告32条/12240bytes，与原M0空Editor的数量、大小和来源一致；保留历史问题，不当作新增泄漏结论。
9 Cube第二轮首次尝试exit0、黄金图匹配、文件恢复通过，但ForegroundVerified/Screenshot均false；分析保留3项前台/截图失败。
拒收目录为`failed-attempts/perf-3d-02-foreground-01`，原suite状态为`suite-attempt-01.json`；未按性能快慢筛选，不放宽检查，重新采样。
相同脚本重试仍拒收，第二次保留`failed-attempts/perf-3d-02-foreground-02`/`suite-attempt-02.json`。
只读前台探针确认Windows安全中心（PickerHost / Shell_SystemDialog / hwnd528586），输入桌面可访问；不修改激活脚本或操作用户安全对话框。

## Blockers

无当前阻塞。Windows安全中心已由用户处理，捕获冲突已修复并通过完整剩余采样；3次拒收证据完整保留。

## Validation

产物根：`F:/AiluEngine/TestArtifacts/RHI_Rebuild/Performance/2026-11-03/final-m15-01/`。
每轮检查samples/warmup、统计模式、PSO稳定、验证错误、黄金图与配置恢复，然后运行原CompareRhiPerformance冻结比较。

## Known Follow-ups

性能比较保留25项FAIL：空/3D descriptor CPU、四组private commit、3D native record、Compute/Resize GPU local usage及部分状态/PSO计数。
冷启动/PSO等待仍未建立受控新基准；本次短窗口及进程内存差异不能直接证明或排除长期资源泄漏。

## Outcomes

测量完成，无生产代码变更；只修改两个Test文件共9行以修正消息捕获所有权与最终错误断言。

|场景|CPU p50中位数ms|GPU队列p50中位数ms|
|---|---:|---:|
|空Editor|14.545750|14.709360|
|9 Cube|15.905650|16.093184|
|Compute|18.534400|18.661216|
|Resize/Churn|20.357100|20.474432|

精确值及全部25项失败见相邻`AiluEngine_RHI_Rebuild_ExecPlan/performance_report.md`和F盘原始JSON/CSV。
原配置/布局/材质6个文件SHA恢复，1514个原编译输入不变、2个Test输入改动按before/after SHA审查。

## Resume Protocol

读本文件 → F盘`preflight.json`/`suite-progress.json` → 已完成各轮`performance-analysis.json`。
本计划已完成并归档。新测量需fresh目录；后续优化另立任务，继续保留冻结阈值、原始失败、版本/环境限制及D036边界。

## Next Step

按独立报告调查descriptor/private commit及其他失败；本轮未开始优化。
