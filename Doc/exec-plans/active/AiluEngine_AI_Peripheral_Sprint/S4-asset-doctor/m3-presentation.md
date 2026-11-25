# S4 · M3 — CLI 与 Editor 入口

## Purpose / Scope

CLI list/scan/graph/report；可选 Editor AssetDoctor panel 显示诊断筛选、依赖树、跳转及导出；遵循 Editor UI 规范，耗时扫描后台仅处理快照/文件，回 UI 线程应用结果。共享 menu/注册提交 IntegrationRequest。

## Non-goals / Architecture Constraints

不修改 AssetRegistry/ResourceMgr/BuildAssetGraph、GUID、序列化和依赖规则；默认不写资源，不修复、删除或清理 cache；不将未被 build closure 使用等同于可删除。

严格遵循 [全局并行协议](../PARALLEL_PROTOCOL.md) 和 [任务 README](README.md) 的写域及数据边界。任何共享文件修改均走 integration request。

## Baseline / Entry Gate

M2 已 PASS，证据已写入 progress.md。

开工前确认当前 worktree SHA、现有源码实现及未提交改动。把实际输入、输出 schema、fixtures 和失败基线记入 progress；不得把旧文档当成源码事实。

## Implementation / Target Outcome

1. 按 Scope 核实可复用 API、实际格式与已有功能，写出最小实现清单；新增内容放在任务专有目录。
2. 首先建立本阶段测试/fixture 和可复查 oracle，再实现功能；失败路径、取消、空输入、路径和生命周期按适用范围验证。
3. 按下方 Validation 运行，保存命令、退出码、证据路径与已知局限；不改变测试判定以取得通过。
4. 记录改动文件、公开接口、ownership 和任何集成请求；检查 write allowlist，单独提交本阶段代码和进度。

## Relevant Files

- `Engine/Inc/Assets/AssetRegistry.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Assets/AssetDocument.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/Assets/DerivedDataCache.h`（现有文件默认只读，具体写权限见 README）
- `Engine/Inc/BuildPipeline/BuildAssetGraph.h`（现有文件默认只读，具体写权限见 README）
- `Doc/architecture/asset-system.md`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Widgets/AssetBrowser.h`（现有文件默认只读，具体写权限见 README）

## Validation

CLI 真实 fixture；无项目/取消/切换项目/关闭窗口；如有可用注册验证环境做原生 UI 测试，否则仅独立 UI harness。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- 离线 CLI 完整可用；面板没有跨线程 ECS/ResourceMgr 访问；生产注册待集成明确；维护者文档包含诊断局限和退出码。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。
