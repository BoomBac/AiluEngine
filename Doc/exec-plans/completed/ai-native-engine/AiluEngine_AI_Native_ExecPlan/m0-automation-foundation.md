# M0 — Automation Foundation & Security

## Purpose

使已有的 Editor Automation / MCP 能力成为可信、可测试的 Agent 执行入口，为后续插件扩展、运行控制、资源写入和外部模型调用建立统一基础。

## Scope

- 核查所有 Automation 调用路径与权限策略。
- 统一 Editor 侧调用鉴权；写入/删除/外部副作用采用最小授权。
- 完善方法 Schema、错误结果和能力发现的最低可用契约。
- 验证既有 Transaction/Undo/Redo 在外部 Agent 调用下不退化。
- 对当前接口实施向后兼容策略，并补充自动化回归。

## Non-goals

不扩展 Plugin API，不实现 Gameplay Runner，不开发 AI Dock，不重构整个 Command 系统，不改动场景/资源持久化格式。

## Architecture Constraints

- 不能相信 IPC 消息中的 `caller`、`allow_write`、`allow_destructive` 自声明字段。
- Named Pipe 的当前用户 ACL 只是 OS 访问限制，不等于针对 Agent 行为的操作授权。
- **所有**外部及内置 AI 调用必须经过同一受控执行路径；不能允许 `_registry.Invoke()` 绕过权限。
- 正常 Editor 操作仍复用 Command/Undo；无许可不得通过 Console/Bridge 等替代路径完成同一操作。
- 需要明确每类 Method 的 `ReadOnly`、`SafeWrite`、`DestructiveWrite`、`ExternalEffect` 属性。
- 避免在 Editor 主线程阻塞等待模型、IPC 或用户确认。

## Baseline

- `EditorAutomationService::Execute()` 会检查请求上下文的 `allow_write` 和 `allow_destructive`。
- `AutomationJson::ReadRequest()` 会从请求 JSON 中解析这两个可控字段。
- `Tools/AiluMcpServer/EditorConnection.cs` 当前将这两项请求字段全部设为 `true`。
- `AIAssistantService::ExecuteAction()` 直接调用 Registry，需核查实际入口的安全契约。
- ToolCatalog 根据 `automation.list_methods` 动态构造 Schema，但嵌套结构支持有限。
- `scene.set_property`、`editor.apply_transaction`、`editor.undo`、`scene.save` 等方法已经存在。

## Target Outcome

任何受控调用者仅能执行可信 Editor Policy 允许的方法。Agent 未获授权时可读取允许范围内的数据，但无法修改场景、执行删除、写入任意文件或触发高风险操作。拒绝返回结构化错误，既有可撤销编辑能力仍然可用。

## Relevant Files

- `Editor/Src/Automation/{AutomationService,AutomationJson,AutomationRegistry,AutomationPipeServer,AutomationConsoleBridge,AIAssistant,AutomationWriteService,AutomationDestructiveService,AutomationTransaction}.cpp`
- `Editor/Inc/Automation/{AutomationTypes,AutomationService,AutomationRegistry}.h`
- `Tools/AiluMcpServer/{EditorConnection,McpServer,ToolCatalog}.cs`
- `Editor/Src/EditorApp.cpp`
- `Test/AutomationConsoleBridgeSmoke.cpp`、`Test/ConsoleCommandRegistrySmoke.cpp`，以及现有 Automation/Transaction 测试。
- `Doc/architecture/editor-runtime-boundary.md`、`runtime-lifecycle.md`、`threading.md`。

## Implementation Steps

### M0.1 — 入口与方法清点（先产出报告）

1. 查清 MCP、内置 AI、Terminal/Console、BatchRunner 与本地其他入口的 Request → Service → Registry 调用链。
2. 列出全部已注册 Method 的参数、读写权限、持久化影响、文件 IO/渲染副作用、Editor/Play 模式约束。
3. 记录是否可以绕过服务鉴权：尤其是直接 Registry 调用、Debug 命令、内部脚本接口。
4. 画出权限边界：OS Pipe ACL、可信 Editor 会话、MCP Client、Agent 决策层。明确 `caller` 仅用于审计。
5. 输出最小静态审计报告到测试产物目录，不放在架构文件中堆日志。

### M0.2 — 可信授权机制

1. 实现 Editor/Host 所拥有的可信调用者 Policy，默认只读；高风险操作需明确宿主授予的短期授权或交互批准。
2. 服务端根据可信 Session/Connection Policy 计算有效权限；客户端提交的布尔值不得提升权限。
3. 为进程内 AI、MCP、Console/Batch 建立清晰的权限映射。对于受信任的自动化测试，采用明确的测试配置/能力令牌，不使用通用“全开”默认值。
4. 将权限判定放到唯一执行汇合点或等价受控 Invocation Gateway；避免 Registry 暴露无需鉴权的公共执行捷径。
5. 将 `ExternalEffect` 与 `DestructiveWrite` 区别处理：文件写出、场景保存、删除资源等根据影响域分类；不得将“普通捕获”无限制写入任意磁盘路径。
6. 定义 Editor 关闭、Agent 断连、授权过期时的取消、拒绝及审计记录。

### M0.3 — Schema 与 Tool Contract

1. 增加可查询能力清单：方法名、稳定版本、输入/输出 Schema、影响类型、运行模式要求、权限等级。
2. 完善复杂输入的 JSON Schema 表达（nested object/array item/enum/range），优先从真实 `AutomationSchema` 生成，不维护第二套手写工具定义。
3. 先保留当前 MCP 调用惯用名；若 Schema 升级不兼容，以版本号/Capability 协商兼容。
4. 统一错误：`permission_denied`、`invalid_argument`、`scene_revision_conflict`、`editor_not_ready`、`timeout`、`cancelled`；错误应包括可追踪 request_id 与目标上下文，但不泄漏密钥或内部地址。
5. MCP `tools/list` 如仍缓存，应至少在连接/会话重新建立时重建；后续 M1 再实现动态变更通知。

### M0.4 — 实现验证及防回归

1. 补充授权矩阵测试（外部/进程内/受信任测试；未授权/安全写/破坏性）。
2. 验证拒绝时场景 revision、dirty flag、资源状态不发生变化。
3. 验证授权后的 create/rename/set_property/transaction/undo/redo，测试预期 revision 与冲突路径。
4. 验证恶意或错误输入：大型数组、不合法 GUID、缺省参数、伪造权限上下文、断线与编辑器退出。
5. 验证旧测试、合法编辑器操作、Named Pipe 连接和 MCP Tool Discovery 不回归。
6. 更新 `Doc/architecture/editor-runtime-boundary.md`、相关 Automation 文档，记录实际接口行为。

## Acceptance Criteria（必须全部满足）

- [x] 未授权的 MCP 请求即使传入 `allow_destructive=true` 也不能执行删除/保存/任意文件写入。
- [x] 内置 AI/Console/其他受控入口不能绕过同一权限规则。
- [x] 已授权的场景修改可事务提交与 Undo/Redo；失败无半提交副作用。
- [x] Tool Discovery 可从同一注册信息生成，至少一个复杂嵌套输入有完整 Schema 和错误路径测试。
- [x] 超时、关闭、非法输入均返回可诊断错误；服务主线程没有死锁。
- [x] 相关最小 Smoke Test 与 `cmake --build --preset build-debug` 均通过。
- [x] 保存测试证据、架构变更、`progress.md` 的 M0 结果；未达标不得开始 M1。

## Validation

- 首选：已有 Automation/MCP Smoke + 新增 Permission Matrix/Transaction Smoke。
- 编译：`cmake --build --preset build-debug`。
- 证据：`F:\AiluEngine\TestArtifacts\ai-native-engine\m0\`。
- 结果（2026-11-14）：Debug 全量构建 exit=0；`Test --automation-security-tests`（core 11、transport 7、command 6、AI 3）、
  `AutomationConsoleBridgeSmoke`、Editor batch `M0.*`（3/3）与既有 `Automation.*`（3/3）、MCP sidecar 构建均通过。
  详见 `progress.md` 的 Validation 表与 `m0/static-audit.md`。

## Decision Log

- 可信授权归属：`EditorApp`/host 在启动时构造 `AutomationPermissionSet`；外部 pipe 默认 read-only，显式
  `--automation-grant=...` 才授予 safe/destructive/external。
- 交互批准 UX：当前 M0 仅把内置 AI 的 Preview/Apply 作为批准点，未新增独立权限弹窗；宿主启动授权与 AI 预览分别覆盖
  “可信本地会话”和“AI 写操作确认”。
- 受信任本地测试许可：`BatchRunner` 默认 read-only，仅对显式 capture/M0 测试提交 `AutomationPermissionSet::All()`。
- Schema 版本策略：`schema_version=2`，新增字段为 additive；旧客户端可忽略，MCP ToolCatalog 从同一注册源递归生成。
- 执行汇合点：`EditorAutomationRegistry::Invoke` 统一完成权限与 Schema 校验；null policy 回落 read-only。

## Surprises & Discoveries

- 现有 Named Pipe 已实施当前登录会话 ACL，可复用，不应误认为完全没有访问控制。
- 当前 bool 权限字段来自客户端请求，存在信任边界问题；已改为 host-issued policy，旧字段忽略。
- 独立 Test target 原先因 `EditorAutomationService` 直接引用 Editor UI 方法而无法链接；已拆出 `AutomationEditorService`。
- 严格校验 scalar array item 类型会破坏既有 Console 调用；仅 arrays of object、enum、range 逐项校验，保持兼容。

## Known Follow-ups

- 动态插件卸载通知与 Tool List 缓存刷新留给 M1（当前每次 `tools/list` 重建）。
- 图像内容传输留给 M2；Gameplay 会话与长任务留给 M3。
- 长期 capability token、交互式权限批准和 external-effect 全局路径 sandbox 未在 M0 实现。

## Outcomes

M0 完成并通过验收。证据：`F:\AiluEngine\TestArtifacts\ai-native-engine\m0\`（静态审计、Debug 全量构建、自动化单元/传输测试、
Console smoke、Editor batch 权限拒绝/事务回滚/Undo-Redo）。详见 `progress.md`。

## Resume Protocol

读取 `README.md`、`progress.md`、本文件；从 `progress.md` 的 M0 Checklist 未完成项开始，按最小变更与测试推进；验收成功后才切到 M1。
