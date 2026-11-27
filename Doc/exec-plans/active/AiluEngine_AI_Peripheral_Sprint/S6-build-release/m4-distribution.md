# S6 · M4 — 安装、归档与 Crash Reporter

## Purpose / Scope

实现独立 portable zip/安装 staging、依赖检查、卸载仅限 owner-marked 安装目录、项目导出清单；Crash Reporter 先做离线打包已有日志/minidump/环境版本并脱敏，用户确认后才可手工分享；不注入 crash handler、不开网络。

## Non-goals / Architecture Constraints

不修改 Engine/BuildPipeline、Player、AiluBuild.cpp CLI 协议、PackageManifest、共享 TaskService/ProgressService、Scripts/setup_ext.ps1 或原计划 progress；不上传、联网安装或收集用户数据。

严格遵循 [全局并行协议](../PARALLEL_PROTOCOL.md) 和 [任务 README](README.md) 的写域及数据边界。任何共享文件修改均走 integration request。

## Baseline / Entry Gate

M3 已 PASS，证据已写入 progress.md。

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

隔离目录安装/升级/卸载、路径空格、失败回滚、用户文件保留；模拟 crash bundle 与敏感字段检查；缺依赖提示准确。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- 发布工具可删除而不影响 Player；不修改系统注册表/系统环境（若需要另行审批）；输出验证与运维说明；原 M4/M5 后续状态变更由集成者处理。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。

## Final Implementation / Evidence

- 独立ReleaseTools命令与owner生命周期：Distribution.cs；权威验证复用PackageChecks/AiluBuild verify。
- 安装/卸载共用Local路径Mutex；fresh stage与SHA256 owner清单；冲突保留用户修改，未修改管理文件可卸载；previous树显式留存。
- zip、项目清单、offline crash输入/脱敏边界详见maintainer-guide。默认不包含原dump，显式opt-in不声称已清洗二进制。
- 最终m4-distribution-04：35项真实执行/独立oracle PASS；序列化回归38项+7CLI PASS，delivery两ZIP与staged help0。
- 历史m4-distribution-01失败保留；交互USER_SKIPPED。以progress与delivery-report为最终状态；本阶段提交不改变原核心执行计划。
