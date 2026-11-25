# S1 · M1 — 独立 Runner 与环境隔离

## Purpose / Scope

实现 Python 标准库 runner：list/run、tag 过滤、dry-run、分组、超时、子进程退出、stdout/stderr、env 白名单与结果 JSON；支持显式 build/executable/project/artifact 路径。默认不构建、不安装依赖；仅在声明的能力缺失时 SKIP；串行化 GPU/Editor，CPU 并发可配置。

## Non-goals / Architecture Constraints

不重写测试判定、Benchmark 测量契约、现有渲染测试脚本；不创建另一套 Editor Automation；不为测试通过而改生产代码。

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

- `Test/CMakeLists.txt`（现有文件默认只读，具体写权限见 README）
- `Test/BenchmarkUsage.md`（现有文件默认只读，具体写权限见 README）
- `Test/RunBenchmark.py`（现有文件默认只读，具体写权限见 README）
- `Test/RunEditorPanelAcceptance.ps1`（现有文件默认只读，具体写权限见 README）
- `Test/RunE2EGameMcpSmoke.ps1`（现有文件默认只读，具体写权限见 README）
- `Doc/architecture/e2e-game-acceptance.md`（现有文件默认只读，具体写权限见 README）

## Validation

用 fixture 子进程覆盖成功、失败、timeout、缺 SDK、异常退出及进程树清理；执行至少 3 个实际 CPU smoke（选可用 target）；验证并发输出不覆盖。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- 原 exit code 与 oracle 保留；FAIL/TIMEOUT 不降级为 SKIP；不遗留进程；两次运行目录独立。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。
