# S7 · M1 — Performance Dashboard 与 CPU Profile Analyzer

## Purpose / Scope

展示 CPU/GPU 时间分布、percentile、draw/dispatch、cache（真实存在的字段）、基线 diff；仅比较机器、build config、case、scale、measurement flags 相容样本；不兼容时阻止结论或醒目标记；CPU 调用树保留 inclusive/exclusive 语义，支持热点筛选。

## Non-goals / Architecture Constraints

不修改现有 Benchmark oracle、采样契约、计时点、FrameCapture schema、RHI/RenderGraph/PSO、现有 FrameDebuggerWindow/RenderGraphTextureWindow；不依据报告自动修改引擎性能。

严格遵循 [全局并行协议](../PARALLEL_PROTOCOL.md) 和 [任务 README](README.md) 的写域及数据边界。任何共享文件修改均走 integration request。

## Baseline / Entry Gate

M0 已 PASS，证据已写入 progress.md。

开工前确认当前 worktree SHA、现有源码实现及未提交改动。把实际输入、输出 schema、fixtures 和失败基线记入 progress；不得把旧文档当成源码事实。

## Implementation / Target Outcome

1. 按 Scope 核实可复用 API、实际格式与已有功能，写出最小实现清单；新增内容放在任务专有目录。
2. 首先建立本阶段测试/fixture 和可复查 oracle，再实现功能；失败路径、取消、空输入、路径和生命周期按适用范围验证。
3. 按下方 Validation 运行，保存命令、退出码、证据路径与已知局限；不改变测试判定以取得通过。
4. 记录改动文件、公开接口、ownership 和任何集成请求；检查 write allowlist，单独提交本阶段代码和进度。

## Relevant Files

- `Test/BenchmarkUsage.md`（现有文件默认只读，具体写权限见 README）
- `Test/BenchmarkMeasurementContract.py`（现有文件默认只读，具体写权限见 README）
- `Test/BenchmarkSchema.json`（现有文件默认只读，具体写权限见 README）
- `Tools/DiagSessionProfiler/README.md`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Render/FrameDebugger/FrameCaptureWriter.h`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Widgets/FrameDebuggerWindow.h`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Widgets/RenderGraphTextureWindow.h`（现有文件默认只读，具体写权限见 README）

## Validation

已知样本 percentile/单位/差异、缺数据、不相容配置、真实 Benchmark 结果；报告与现有 CompareBenchmark 输出交叉核对。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- 数值可复算；不把 inclusive sum 当帧时间；不把不同环境数据标性能回归；阈值显式可配置。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。
