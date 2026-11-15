# AiluEngine AI-Native 演化执行计划

> 状态：**M0/M1/M2/M3/M4/M5/M6 已通过** · 基线日期：2026-11-13 · 目标仓库：`BoomBac/AiluEngine` · 目标落点：`Doc/exec-plans/completed/ai-native-engine/`
>
> 这是**大型、跨 subsystem、跨 Milestone**的执行计划，必须使用拆分式目录。`README.md` 是稳定总纲，`progress.md` 是唯一阶段状态入口。执行 Agent 在正常情况下只读二者以及**当前 Milestone**文件。

## Purpose

让 AiluEngine 从“AI 可操作编辑器”演化为“AI 可构建、运行、观察、验证并迭代游戏”的 **AI-Native Game Engine**，以少量自然语言需求创建可玩的游戏原型为最终验证目标；不以引擎内置大模型为目标。

## Scope

1. 在现有 Editor Automation 与 MCP 基础上补齐可信授权、结构化 Schema、能力发现及插件注册机制。
2. 建立 AI 可消费的场景/运行日志/视觉观察接口。
3. 建立与实时 GUI 解耦的可控 Gameplay Run、固定步进、输入重放、状态快照、行为断言与产物报告。
4. 补齐 2D 内容从文本/结构化描述到真实 Asset、Entity、Component、Script、Prefab 的可重复构建链。
5. 将 AI 交互层作为**可选 Editor 插件**，Agent 编排优先由独立进程或现有 Codex/Claude 等外部 Agent 承担。
6. 通过端到端 2D 游戏生成与失败修复验证闭环。

## Non-goals

- 不把模型 SDK、Prompt/LLM 依赖塞入 `Engine`、`Scene`、`Renderer`、`ResourceMgr` 或 `Application`。
- 不实现自研大模型推理平台、多 Agent 调度平台、云端 SaaS 或模型训练。
- 不重写 ECS、RHI、RenderGraph、现有反射、序列化、Editor Command、AssetRegistry、MCP 协议栈。
- 不把 UI 自动化当作游戏输入自动化；不依赖鼠标宏来驱动玩法测试。
- 不保证不同显卡、驱动和浮点环境的 GPU 像素级完全确定性。
- 不以 3D 大型游戏生成、自动美术资产生产或复杂美术质量评分作为首期目标。
- 不默认将所有插件能力和 Debug 渲染接口都开放给 Agent。

## Architecture Constraints

### 核心部署边界

```text
                     ┌───────────────────────────┐
                     │ External Agent / LLM Host │
                     │ Codex / Claude / future   │
                     └─────────────┬─────────────┘
                                   │ MCP
                     ┌─────────────▼─────────────┐
                     │ AiluMcpServer (sidecar)   │
                     └─────────────┬─────────────┘
                                   │ local IPC
┌──────────────────────────────────▼───────────────────────────────────┐
│ AiluEditor                                                          │
│ ┌───────────────────────────────────────────────────────────────────┐ │
│ │ Editor Automation Core (always available)                         │ │
│ │ Registry / trusted permission / Command / Transaction / Observers │ │
│ └───────────────────────────────────────────────────────────────────┘ │
│        ▲                       │                          ▲          │
│        │             ┌─────────▼─────────┐                │          │
│ AiluAgentPlugin      │ Gameplay Test     │          Editor tools     │
│ (optional AI Dock)   │ adapter / capture │          human / CLI     │
│        │             └─────────┬─────────┘                           │
└────────┼───────────────────────┼─────────────────────────────────────┘
         │                       ▼
         │         Engine Runtime capabilities
         │    Scene / Asset / Lua / Input / Simulation / Render
         ▼
  optional external Agent Orchestrator (separate process)
```

- `Editor / Player -> Engine`；Engine 不得 include Editor 具体实现。
- Agent 插件卸载后，Editor Automation Core、MCP 基础工具和 Player 仍然可用。
- 与运行时相关的固定时间步、输入重放、状态快照等能力应在 Engine 层提供**无 AI 语义**的能力；Editor 提供控制适配器。
- 主线程拥有 Scene/ECS/Editor 对象修改；Transport/Agent 线程只能提交请求、等待结果，不得直接读取可变对象。
- 所有持久化场景/资产修改复用 Command/Transaction、GUID、Revision、Dirty/Undo，而不是旁路字段写入。
- 插件 ABI 不跨越未约定的 C++ 对象生命周期；注册需要带 Owner Token、卸载前停止请求并注销回调。
- 取消、超时、失败、Editor 退出、插件卸载都需要可靠收尾和可诊断错误。
- 异步工具以 `run_id / status / cancel / artifact` 模型为主，禁止持有 Editor 主线程阻塞等待自己推进。
- 安全策略在可信 Editor/Host 层实施，`caller` 与请求中的 `allow_write` 等自声明字段不得构成授权依据。

## Baseline（已检查代码，非运行验证）

| 既有能力 | 已观察到的实现 | 主要缺口 |
| --- | --- | --- |
| 外部 MCP | `Tools/AiluMcpServer/*.cs`，Named Pipe + 动态 ToolCatalog | Tool 缓存刷新、富媒体返回、权限模型 |
| Automation | `Editor/Src/Automation/*`，`EditorAutomationService` 注册多类方法 | 无统一 Gameplay Run、权限边界需加固 |
| 场景修改 | `AutomationSceneService/WriteService/Transaction`，GUID/Revision/Undo | 资源创建/脚本绑定/2D 全链尚未证明贯通 |
| 渲染捕获 | `render.capture_window`、`render.capture_pass/status` | 缺少直接面向 Agent 的 View Capture / 图像资源读取 |
| 批处理 | `AutomationBatchRunner`、`EditorMain.cpp --batch` | 主要是引擎 smoke；非 Gameplay 行为重放 |
| 插件系统 | `PluginManager`、ABI v1、Manifest、Owner Registration | Editor 服务扩展点/可注销回调/加载顺序 |
| 内置 AI 原型 | `AIAssistantService` 使用 `DemoAIProvider` | 关键词演示，非通用 Agent |
| Runtime | `Scene`、`InputSystem`、Lua `ScriptSystem`、Sprite、Physics2D、Player | Agent 可操作层与运行测试闭环缺失 |

**已识别的具体风险：** `EditorConnection.cs` 当前构造请求时将 `allow_write` 和 `allow_destructive` 设为 `true`；`AutomationJson::ReadRequest` 接收客户端传入的上下文；部分进程内 Registry 调用可能绕过 `EditorAutomationService::Execute` 的权限门。当前 `EditorApp.cpp` 的 Plugin autoload 在 Automation 注册之前。`EditorAutomationRegistry` 当前注册 Handler，但无动态注销接口。以上为源码静态观察，执行 M0 时须在最新 checkout 中核实。

## Target Outcome

输入一段完整的 2D 游戏自然语言需求，Agent 在无需人类手动摆场景/配置脚本的情况下：

1. 查询现有能力并选择受控操作；
2. 创建/更新场景、Asset、Component、Lua 玩法；
3. 运行固定步进输入序列，获取行为状态和日志；
4. 捕获可直接读取的游戏画面，评价结构/行为/基础视觉；
5. 修复一个故意植入的错误，重新运行并通过独立验收；
6. 关闭或卸载 `AiluAgentPlugin` 后普通 Editor/Player 运行不受影响。

## Relevant Files

**源码入口（先按实际 checkout 核验）：**

- `AGENTS.md`、`Doc/architecture/index.md`。
- `Doc/architecture/plugin-system.md`、`editor-runtime-boundary.md`、`runtime-lifecycle.md`、`threading.md`、`scene-ecs.md`、`asset-system.md`、`reflection-codegen.md`。
- `Engine/Inc/Framework/Plugin/{PluginApi,PluginManager,PluginRegistration}.h`，对应 `Engine/Src`。
- `Editor/Inc/Automation/*`、`Editor/Src/Automation/*`、`Editor/{Inc,Src}/EditorApp.*`。
- `Tools/AiluMcpServer/{EditorConnection,McpServer,ToolCatalog,SessionLocator}.cs`。
- `Engine/Inc/Framework/Common/Application.h`、`Engine/Inc/Input/*`、`Engine/Inc/Framework/Script/*`、`Engine/Inc/Scene/*`。
- `Engine/Inc/Render/ImageCapture/*`、`Editor/Src/Automation/AutomationCaptureService.cpp`、`Editor/Src/Automation/AutomationBatchRunner.cpp`。
- `Player/Src/*`、`Test/`、`Plugins/`。

## Milestone Overview

| Milestone | 文件 | 最终交付 | 阶段闸门 |
| --- | --- | --- | --- |
| M0 权限与 Automation 基线 | `m0-automation-foundation.md` | 安全的 Agent 访问基础 | 读/写/破坏性操作授权与拒绝测试全通过 |
| M1 插件扩展点 | `m1-plugin-extension.md` | 可加载/注销的 Agent 插件宿主接口 | 插件方法注册、MCP 可见、卸载无悬挂回调 |
| M2 可观测性 | `m2-observation.md` | 结构化观察 + GameView 截图 | Agent 能查询并读取指定画面和错误 |
| M3 Gameplay Harness | `m3-gameplay-harness.md` | 固定步进、注入输入、重放、断言 | 同输入可重复验证，隔离状态且安全退出 |
| M4 内容构建 | `m4-content-authoring.md` | 2D 内容从描述到场景/脚本/资产 | 空场景构建一个可玩的最小原型 |
| M5 可选 Agent 插件 | `m5-agent-plugin.md` | AI Dock、任务审批、状态与外部 Agent 连接 | 禁用/卸载插件不影响核心与 Player |
| M6 端到端验收 | `m6-e2e-game.md` | 2D 太空射击闭环基准 | 生成→运行→观察→发现问题→修复全链通过 |

**严格顺序**：M0 → M1 → M2 → M3 → M4 → M5 → M6。每阶段需明确证据和状态 `passed` 才能进入下一阶段。M5 仅提供 AI UX，M6 可以先使用外部 Agent 驱动验证，避免把插件 UI 作为可靠性的前提。

## Global Rules

1. 以源码为最终事实。阅读 `AGENTS.md` → Architecture Index → 当前领域 1～2 份架构文档 → 入口源码 → 本 Milestone；不能把历史 `Doc/*Plan.md` 当成已实现事实。
2. 仅实施当前 Milestone，未通过验收不提前进入后续阶段；后续细节可以增量细化，但不能提前修改其业务代码。
3. 尽量局部修改；不要顺手重构 `ResourceMgr`、`Scene`、`Renderer`、RHI 或 RenderGraph。
4. C++ 命名遵守仓库/用户规范：普通变量 `snake_case`，成员 `_snake_case`，静态 `s` 前缀，常量 `kCamelCase`，类/函数使用驼峰风格；新改代码以 160 列为目标；不全仓库格式化。
5. 默认构建命令为 `cmake --build --preset build-debug`，不可使用 `build-develop`；先运行与修改最相关的最小测试，再跑 Debug 构建。
6. 渲染相关结果采用 `.agents/skills/ailu-render-frame-validation/SKILL.md` 规定的验证分级，明确区分编译、传输、图像分析、实际视觉验收。
7. 测试输出统一放置在 `F:\AiluEngine\TestArtifacts\ai-native-engine\mX\`；不要将 capture、临时日志或测试产物提交源码树。
8. 禁止覆盖无关 dirty changes；检查 git diff、Reflection generated code、资源版本与旧资产兼容性。
9. 若修改长期架构，更新 `Doc/architecture/` 的相关文档；每个 Milestone 完成后更新 `progress.md` 的决策、证据、问题、下一步。
10. 不在本任务引入云端密钥存储、不可审计的自动部署、任意命令执行或未经授权的外部网络访问。

## Decision Log（初始架构决策）

- **D-001 已采纳（规划）**：采用 Engine Core + Editor Automation Core + 可选 `AiluAgentPlugin` + MCP Sidecar 的混合架构。
- **D-002 已采纳（规划）**：Agent Orchestrator 首选外部进程；不把模型 SDK 放入 Engine。
- **D-003 已采纳（规划）**：可控 Gameplay Run 属于跨 Editor/Player 的可复用 Runtime 能力，Editor 负责桥接。
- **D-004 待 M1 决策**：插件 API 采用兼容性 Side Interface 还是正式 ABI v2；依据真实卸载/兼容测试决定。
- **D-005 待 M3 决策**：首期 deterministic contract 的精度边界、场景复制/隔离和停止后的恢复机制。

## Surprises & Discoveries

- 仓库已经有 MCP、Automation、事务、Render Capture、BatchRunner、插件注册范围，不能重复造轮子。
- 当前 Plugin autoload 顺序在 Automation Service 注册之前，需要明确两者初始化契约。
- MCP ToolCatalog 使用 `automation.list_methods`，适合共享 Schema，但缓存与嵌套 Schema 仍需升级。
- 当前内置 `DemoAIProvider` 是演示关键词系统，不是可复用的 Agent 编排能力。

## Validation（全局）

阶段验证记录必须包含：commit/branch、执行命令、运行环境、测试断言、结果、日志/截图/报告路径、问题与复测结果。禁止把“命令发送成功”等同于“画面/行为通过”。所有尚未实际执行的项目记为 `not_run`。

## Known Follow-ups

- 插件依赖与兼容性版本管理、复杂多 Agent 协作、多设备分布式测试、图像模型自动美术生成、3D Level Recipe、性能/玩法质量评分属于本计划外后续议题。
- MCP 新协议特性的兼容性必须在实施时验证客户端支持，不预设所有 Host 支持动态 Tool List 或图片内容。
- 若插件 UI 实际开发需要新增控件，先阅读 `Doc/architecture/ui-design-system.md`、`ui-layout.md` 并完成 Light/Dark 双主题验收。

## Outcomes

M0 已实施并通过独立验收：host-issued 权限策略、默认只读外部 pipe、Registry 单一执行 gateway、v2 capability schema、
MCP ToolCatalog 递归 Schema/重建，以及拒绝/回滚/Undo-Redo/重连/超时测试。

M1 已通过：additive v1 automation side interface、owner/handle 注册、卸载前注销、registry revision、`agent_probe.echo`
demo plugin、100 次生命周期 smoke、Editor batch live test 和真实 MCP `tools/list`/`tools/call`。

M2 已通过：有界 `editor.observe`、Scene/Game/Camera 异步 view capture、PNG status/read/cancel、camera/frame/scene
metadata、MCP `image/png` content 与 files 降级。

M3 已通过：固定步 GameplayRunSession、InputAction 注入、Play-mode clone/restore、3 次 determinism、120/600 steps、
bounded snapshot/hash/events、assertions、cancel、`gameplay.capture` run/step 关联和 live MCP 验证。

M4 已通过：`asset.create` / `asset.write_script`、`game.recipe.preview/apply`、Sprite/Script/RigidBody2D/Collider2D
descriptors、asset DB 持久化与中途失败回滚、Lua 2D fixture 的 save/reload、M3 固定步输入/断言和 M2 capture 联动。

M5 已通过：可选 `AiluAgentPlugin`、有界 agent session、core Agent Dock 审批/拒绝、artifact 截图预览、
`plugin.list/load/unload`、失败 OnLoad/启停隔离和 Dark/Light 视觉证据。证据与状态见 `progress.md` 和
`F:\AiluEngine\TestArtifacts\ai-native-engine\m0\` 到 `...\m6\`。

M6 已通过：固定 prompt/fixture、初始 CC0 纹理与 InputActionAsset、空场景 recipe 构建与保存、通用 Lua
`gameplay.emit_event`、固定步 replay（step 25/60/110/180）与客观断言/PNG、`kPickup` 缺陷注入/诊断/修复/复测、
新进程 reload 同 replay、普通 Editor Play mode（A/D、Space/左键）、无插件 MCP 全链、fixture hash 防篡改和
`M6.*` 报告归档。

## Resume Protocol

1. 读取 `README.md` 与 `progress.md`，确定 `Current Milestone`。
2. **仅打开**当前 `mX-*.md`；除非明确依赖，不读取其他 Milestone 文档。
3. 核查 `git status`、HEAD、相关架构文档和本阶段源码，避免根据过时计划直接改代码。
4. 从 `progress.md` 的 `Next Step` 恢复，执行最小改动及本阶段测试，存证后更新状态。
5. 本阶段验收未满足时只修本阶段；通过后在 `progress.md` 记录 `passed`，才将 `Current Milestone` 切到下一个。
6. 全部完成后，将计划移入 `Doc/exec-plans/completed/ai-native-engine/`，将稳定事实整理到 `Doc/architecture/`。
