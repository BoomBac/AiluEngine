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

M1 — Performance Dashboard 与 CPU Profile Analyzer · NOT_STARTED

## Milestones / Progress

| M | Gate | Commit | Evidence |
|---|---|---|---|
| M0 | PASS | 02d16b3a + 本次补充提交 | m0-20261126-02/validation.json |
| M1 | NOT_STARTED | — | — |
| M2 | NOT_STARTED | — | — |
| M3 | NOT_STARTED | — | — |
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

M0 无阻塞。FrameDebugger 离线导出缺口在 M2 按公开 immutable API 评估，不对 capability 伪造可用。

## Known Follow-ups

按 M1 原 Gate 开发；公共注册由集成者处理。阶段进度与最终集成分别记录。

## Next Step

读取 m1-benchmark.md，复用既有 CompareBenchmark oracle，分析真实 legacy profile。

## Outcomes

M0 已交付只读 versioned adapter。初版 8 项、协调复核补充后 10 项实际回归通过（m0-20261126-02/validation.json）。测试产物、环境 bridge 均不进入提交。

## Resume Protocol

读 AGENTS、PARALLEL_PROTOCOL、README、本 progress、当前 milestone 和对应源码；必需 Gate 通过后再进入下一阶段。

协调复核补充：保留 hardware.driver；ReadJson bounded read；ConvertUnit 保留 source_value/source_unit，验证 us→ms、ms→s、bytes→MiB 与不兼容维度拒绝。

