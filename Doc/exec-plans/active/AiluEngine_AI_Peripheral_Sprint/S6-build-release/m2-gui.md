# S6 · M2 — M4 GUI 行为与取消验证

## Purpose / Scope

完善 BuildWindow/AiluBuildUI 已有控制、路径选择、构建日志与历史链接；复用 TaskService、CLI 事件和已有 cancellation；按独立项目运行 Build、Build & Run、dirty-state 选择和 cancel。若缺公开取消 API，提出审批，不模拟成功。

## Non-goals / Architecture Constraints

不修改 Engine/BuildPipeline、Player、AiluBuild.cpp CLI 协议、PackageManifest、共享 TaskService/ProgressService、Scripts/setup_ext.ps1 或原计划 progress；不上传、联网安装或收集用户数据。

严格遵循 [全局并行协议](../PARALLEL_PROTOCOL.md) 和 [任务 README](README.md) 的写域及数据边界。任何共享文件修改均走 integration request。

## Baseline / Entry Gate

M1 已 PASS，证据已写入 progress.md。

开工前确认当前 worktree SHA、现有源码实现及未提交改动。把实际输入、输出 schema、fixtures 和失败基线记入 progress；不得把旧文档当成源码事实。

## Implementation / Target Outcome

1. 按 Scope 核实可复用 API、实际格式与已有功能，写出最小实现清单；新增内容放在任务专有目录。
2. 首先建立本阶段测试/fixture 和可复查 oracle，再实现功能；失败路径、取消、空输入、路径和生命周期按适用范围验证。
3. 按下方 Validation 运行，保存命令、退出码、证据路径与已知局限；不改变测试判定以取得通过。
4. 记录改动文件、公开接口、ownership 和任何集成请求；检查 write allowlist，单独提交本阶段代码和进度。

## Relevant Files

- `Engine/Inc/BuildPipeline/BuildPipeline.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/BuildPipeline/PackageManifest.h`（现有文件默认只读，具体写权限见 README）
- `Tools/AiluBuild.cpp`（现有文件默认只读，具体写权限见 README）
- `Tools/AiluBuildUI/README.md`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Widgets/BuildWindow.h`（现有文件默认只读，具体写权限见 README）
- `Doc/exec-plans/active/AiluEngine_BuildPipeline_ExecPlan/progress.md`（现有文件默认只读，具体写权限见 README）
- `Test/BuildCliSmoke.cpp`（现有文件默认只读，具体写权限见 README）
- `Test/PackageBuilderSmoke.cpp`（现有文件默认只读，具体写权限见 README）
- `Scripts/setup_ext.ps1`（现有文件默认只读，具体写权限见 README）

## Validation

CLI 与 GUI 同 profile 输出比较；实际取消和 exit code；dirty Save/Discard/Cancel（仅已有语义）；失败报告、重新运行；两主题窗口。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- CLI/GUI 输出与参数一致；取消不留半成品或明确既有问题；人工未测不写 PASS；无共享 service 变更。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。
