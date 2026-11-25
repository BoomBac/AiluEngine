# S3 · M4 — 统一体验与回归关闭

## Purpose / Scope

补齐实际 Editor 测试脚本与操作文档；B1 Light/Dark、DPI、窗口 resize、资源热重载、连续开关资源编辑器；优化仅限具体编辑器内的明显重复计算，保留性能对比。Asset Browser 收藏/标签/批操作若涉及共享入口，只提交独立设计与集成请求，不扩大写域。

## Non-goals / Architecture Constraints

不修改资源序列化、AssetRegistry、ResourceMgr、渲染核心、共享 AssetEditor 基类、Widget Editor、Asset Browser 全局操作入口、主题或布局框架。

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

- `Editor/Inc/Editors/AssetEditor.h`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Editors/TexturePreviewWidget.h`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Animation/AssetPreviewViewport3D.h`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Render/AssetPreviewGenerator.h`（现有文件默认只读，具体写权限见 README）
- `Editor/Inc/Widgets/AssetEditorRegistry.h`（现有文件默认只读，具体写权限见 README）
- `Doc/architecture/editor-runtime-boundary.md`（现有文件默认只读，具体写权限见 README）
- `Doc/architecture/ui-design-system.md`（现有文件默认只读，具体写权限见 README）
- `Doc/architecture/ui-layout.md`（现有文件默认只读，具体写权限见 README）

## Validation

按 M0 固定 fixture 重跑；逐类截图/数值/保存校验；记录构建与手工操作；无变更的既有编辑器测试通过。

使用全局协议中的构建、隔离、锁与证据规则。若实际测试命令与预期不一致，以源码和现有 runner 为准；必须记下精确可重复命令。对本阶段不适用的检查说明理由。

## Acceptance Criteria

- 每项明确 PASS/FAIL/BLOCKED/USER_SKIPPED；所有实际交互未验收的不能标 PASS；功能矩阵更新，回滚单个编辑器不会影响其他模块。
- 修改范围符合任务 allowlist；无核心/共享文件未授权变更。
- 必需验证均有真实证据，未运行/人工跳过不得标为 PASS。

## Progress / Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes

统一维护在 [progress.md](progress.md)，记录本阶段 Gate、commit、证据、阻塞与变更决策。未 PASS 不进入后续阶段。

## Resume Protocol

读取本文件、任务 README、progress 和全局协议；从最近一个未通过检查恢复，不重复已验收工作。
