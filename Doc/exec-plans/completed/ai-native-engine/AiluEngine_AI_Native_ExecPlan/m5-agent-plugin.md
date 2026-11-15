# M5 — Optional AiluAgentPlugin

## Purpose

实现独立的 Editor AI 交互入口，同时保证 Agent 编排与模型 Provider 可替换，Engine/Editor Core 不依赖插件。

## Scope

- 创建 `AiluAgentPlugin` Editor 插件与 Manifest。
- 提供轻量 AI Dock：会话、任务步骤、授权审批、状态、日志、截图/差分结果。
- 连接外部 Agent Orchestrator/MCP；支持无 AI 插件的纯外部 Agent 工作流。
- 插件卸载和重新加载的资源生命周期验收。

## Non-goals

不在 DLL 中实现模型推理，不存放模型密钥于场景资产/Engine 配置，不做完整 Agent Framework，不复制一套 Automation Registry。

## Architecture Constraints

- Engine 与 Player 对插件零依赖；Editor 未加载插件时所有基础 Automation/Gameplay 仍可用。
- AI Dock 仅负责 UX、审批和状态显示；所有业务操作通过受控 Automation Gateway。
- Agent 进程/服务失败、网络错误、取消与 Editor 关闭必须独立恢复。
- 如新增 Editor UI，必须遵守 `ui-design-system.md`、`ui-layout.md`、Light/Dark 主题、输入/布局可视验收。
- 不允许插件卸载后残留 Timer/Delegate/Subscription/Callback、线程或 Dock Window 指针。

## Baseline

已有 `PluginManager`、`DemoAIProvider` 原型和现有 MCP Sidecar。M1 完成后应有可注册的 Editor Extension Points；M2–M4 提供实际观察/运行/构建能力。

## Target Outcome

用户可选择启用 `AiluAgentPlugin`，在 Dock 中委托或观察外部 Agent 任务，批准高风险修改，查看截图与测试反馈；禁用插件后 Engine/Editor/Player 不受影响。

## Relevant Files

`Plugins/*`、`Engine/Inc/Framework/Plugin/*`、`Editor/Src/EditorApp.cpp`、`Editor/Src/Automation/AIAssistant.cpp`（决定保留演示还是下线）、`Doc/architecture/{plugin-system,editor-runtime-boundary,ui-design-system,ui-layout}.md`、`Tools/AiluMcpServer/*`。

## Implementation Steps

1. 建立 `Plugins/AiluAgentPlugin/`、`plugin.json`、CMake Target；依赖 M1 的受控 Editor Host Service。
2. 定义最小会话状态（`idle/running/needs_approval/completed/failed/cancelled`）与任务步结果展示，不在 Editor 保存无限对话历史。
3. 实现“接入外部 Agent”路径：MCP 提供工具，Orchestrator 由外部应用运行；Editor 插件通过轻量 IPC/会话状态订阅观察任务。首期不强制内置模型 Provider。
4. 为 M0 的可信写授权提供明确的确认界面，包含操作、目标、差异、影响范围和可撤销性；默认不自动授权批量删除。
5. 展示 M2 截图、M3 Gameplay 报告、M4 Recipe 差异与错误；文本/图片与状态都来自同一任务记录。
6. 处理插件启停、多 Editor 会话、任务取消、Agent 崩溃、无网络、Editor 退出；无挂起回调与窗口。
7. 比较“插件可用”与“插件关闭”两个环境的 Editor 启动、常规场景操作、MCP 与 Player 行为。

## Acceptance Criteria

- [x] AI Dock 正常加载/卸载，所有注册和 UI 句柄安全释放。
- [x] 能展示一次外部 Agent 的自动化任务状态、操作差异、截图与测试报告。
- [x] 高风险写操作需要 M0 可信审批；拒绝后状态明确且无更改。
- [x] 插件进程内故障和外部 Agent 断线不会令 Editor/Player 失效。
- [x] 关闭插件后 Editor/Player/MCP 核心能力仍可用，Debug 构建与 UI Light/Dark 验收通过。

## Validation

插件启停 / Agent IPC 断连 / 授权审批 / UI 布局 / 双主题视觉测试；`F:\AiluEngine\TestArtifacts\ai-native-engine\m5\`。

结果（2026-11-14）：Debug 全量构建 exit=0；`M5.AgentLifecycle` / `M5.AgentApproval` / `M5.Isolation`
3/3 passed；live MCP `agent.session.begin/plan/state → Agent Dock → Dark/Light capture → unload/reload → core tools`
PASS；M0–M4 回归无失败。Dock 在 Dark/Light 下均显示真实 session、步骤、权限、审批提示、截图 artifact 与预览图。

## Decision Log

- **D-026 Dock 所有权**：AI Dock 是 Editor core-owned UX（`AgentDockWindow`/`AgentDockService`）；插件只通过
  `agent.session.*` 提供有界 JSON 状态，不让 Editor UI 指针跨 DLL。
- **D-027 Session 协议**：状态 `idle/running/needs_approval/completed/failed/cancelled`；最多 8 sessions、每 session
  32 steps/results；不持久化无限对话历史，插件卸载即清空。
- **D-028 审批边界**：`AgentSessionClient` 通过 Automation Gateway 执行已批准 plan；destructive/external step 必须显式
  勾选允许，默认拒绝（`approval_required`）；Reject/Cancel 只更新插件状态，不修改场景。
- **D-029 插件管理**：`plugin.list` read-only；`plugin.load`/`plugin.unload` 为 destructive，按 discovered plugin id
  操作；Dock 随 `agent.session.state` 注册/注销自动出现/移除。
- **D-030 DemoAIProvider**：保留为内置 Demo/Test fixture，不作为通用模型 Provider；M5 不引入模型推理。

## Surprises & Discoveries

- 已有 `DemoAIProvider` 适合作为 Demo/Test Fixture，不应将其误认为通用 LLM 代理层。
- `AddDock` 单独创建的空 float node 在真实 Editor 中显示为空白宿主；core dock 需要 `OpenInWorkspace` 才能稳定进入
  可见的主 Workspace 并参与主题绘制。
- 动态创建的 `UI::Button` 需要显式 `SetStyleId("Editor.ToolbarButton")` 才能获得与 Editor 工具栏一致的
  Light/Dark 视觉；否则显示为无主题白块。
- 运行时 setenv 需要 `_putenv_s` 才能让插件 DLL 的 `std::getenv` 看到失败注入；`SetEnvironmentVariableW` 不更新
  CRT 的环境副本。

## Known Follow-ups

- 多个模型 Provider、长程云端任务、共享协作、持久会话数据库等不纳入首版。
- 审批 diff 目前展示 operation/target/summary/permission/undoable；逐属性 before/after diff 仍为后续增强。
- Agent Dock 的 hover/pressed/focus 原生输入状态未纳入本次双主题验收；本次只验证 pending 布局与默认控件外观。

## Outcomes

M5 完成并通过验收。新增 `Plugins/AiluAgentPlugin`（bounded session store + `agent.session.*` side-interface methods）、
Editor core `AgentSessionClient`/`AgentDockWindow`/`AgentDockService`、`plugin.list/load/unload`、M5 batch 测试与
live MCP + Dark/Light capture 证据。证据见 `progress.md` 和 `F:\AiluEngine\TestArtifacts\ai-native-engine\m5\`。

## Resume Protocol

M4 `passed` 后才实施；优先功能最小 Dock + 外部 Agent 连接，再开发视觉外观细节。
