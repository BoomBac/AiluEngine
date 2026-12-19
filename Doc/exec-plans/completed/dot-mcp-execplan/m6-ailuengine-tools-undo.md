# M6 — 接入 AiluEngine L0/L1/L2 工具与 Undo

## 目标
在不破坏既有 `local-mcp-test` 四测试工具与 M5 Blender 只读开关的前提下，将 AiluEngine Editor 现有的 Automation 能力通过 Windows Named Pipe 桥接到本地 HTTP MCP Server（`server.py`），分 **L0 原子操作、L1 批量事务与 Undo、L2 语义 Recipe** 三层安全暴露给 Dot 云端，并在独立测试副本工程上完成完整闭环验证。

> 核心原则：**复用引擎现有 Automation 底座，不在 Python 侧或 C++ 侧重写第二套 ECS/Transaction/Undo 系统。**

---

## 参考源码与现有基础设施（实现前必读）
在开始编码前，必须先核对仓库内现有实现与协议，不得凭空猜测字段名：
1. **AiluEngine 架构与自动化契约**：
   - `Doc/architecture/content-authoring.md`（`game.recipe.preview/apply`、`editor.preview_transaction/apply_transaction`、权限分级、错误与回滚诊断）
   - `Editor/Inc/Automation/AutomationTypes.h`（`EAutomationPermission`：`kReadOnly` / `kSafeWrite` / `kDestructiveWrite` / `kExternalEffect`）
   - `Editor/Inc/Automation/AutomationPipeServer.h`、`AutomationService.h`、`AutomationTransaction.h`
2. **既有 C# stdio MCP 参考实现（直接对照协议与错误处理）**：
   - `Tools/AiluMcpServer/SessionLocator.cs`（`.ailu/editor_session.json` 查找逻辑）
   - `Tools/AiluMcpServer/EditorConnection.cs`（Named Pipe 帧格式、请求/响应 JSON 结构）
   - `Tools/AiluMcpServer/ToolCatalog.cs`（`automation.list_methods` 到 JSON Schema / `annotations` 映射）
   - `Tools/AiluMcpServer/McpServer.cs`（`structuredContent.error` 与 `request_id` 透传）
3. **既有 HTTP MCP 基础设施**：
   - `local-mcp-test/server.py`、`blender_bridge.py`、`start.ps1`、`stop.ps1`、`mcpctl.py`

---

## 架构与协议规格

### 1. 进程拓扑与桥接模块划分
```text
Dot 云端 MCP Client (HTTPS + Bearer)
        ↓
Cloudflare Quick Tunnel (HTTP/2, JSON response)
        ↓
local-mcp-test/server.py (127.0.0.1:8765, 鉴权/并发/超时/脱敏)
        ↓  (MCP_ENABLE_AILU=1 时注册)
local-mcp-test/ailu_bridge.py (白名单映射、写开关门禁、Revision Guard、路径脱敏)
        ↓
local-mcp-test/ailu_pipe_client.py (Session 定位 + Named Pipe 长度前缀通信)
        ↓  (\\.\pipe\...)
AiluEngine Editor.exe (AutomationPipeServer -> EditorAutomationService 主线程 Tick)
```

- 新增文件建议：`local-mcp-test/ailu_pipe_client.py`、`local-mcp-test/ailu_bridge.py`、`local-mcp-test/tests/m6_ailu_test.py`、`local-mcp-test/test_m6.ps1`、`local-mcp-test/dot_m6_ailu_test.py`。
- **禁止**在默认启动模式下改变 M2/M3 四测试工具或 M5 Blender 工具的注册行为。

### 2. Editor Session 发现与安全绑定
参考 `Tools/AiluMcpServer/SessionLocator.cs` 实现：
1. 必须通过显式配置指定目标工程路径（环境变量 `MCP_AILU_PROJECT`，对应 `start.ps1` 参数 `-AiluProject <path>`）；接受工程目录或 `.ailuproject` 文件路径。
2. 从指定工程路径向上逐级查找 `.ailu/editor_session.json`，读取：`pid`、`session_id`、`pipe_name`、`project_path`、`editor_version`。
3. **强一致性校验**：
   - 校验 `pid` 对应进程在 Windows 上仍然存活（避免连到已崩溃残留的旧 session 文件）。
   - 校验 `session["project_path"]` 与配置的 `MCP_AILU_PROJECT` 规范化后一致，防止误连到用户正在工作的其他 Editor 实例。
   - **测试工程隔离约束**：验收脚本严禁直接对用户开发主工程执行写测试，必须先将测试 fixture 工程复制到受控临时目录（如 `F:\AiluEngine\TestArtifacts\dot-mcp-m6\<run_id>\`）再启动或连接 Editor。

### 3. Named Pipe 线缆协议（与 `EditorConnection.cs` 严格一致）
- **Pipe 路径**：使用 `editor_session.json` 中的 `pipe_name`（通常形如 `\\.\pipe\ailu_automation_...`）。
- **帧格式**：`4 字节 little-endian uint32`（载荷 UTF-8 字节长度 `struct.pack("<I", len(body))`）紧跟 `UTF-8 JSON` 载荷。读取时必须循环读满 4 字节长度头，再循环读满 `length` 字节消息体。
- **并发与锁**：`AutomationPipeServer` 每次仅处理一个管道连接（或按请求串行）；`ailu_pipe_client.py` 必须用进程内互斥锁（`threading.Lock` + `asyncio.to_thread`）串行化 Pipe 收发，防止多线程交错写入损坏帧边界。
- **请求体格式**：
  ```json
  {
    "request_id": 1,
    "method": "editor.get_state",
    "arguments": {},
    "context": {
      "caller": "mcp",
      "interactive": false
    }
  }
  ```
- **响应体格式**：
  - 成功：`{"request_id": 1, "success": true, "data": {...}}`
  - 失败：`{"request_id": 1, "success": false, "error": {"code": "...", "message": "...", "details": {...}}}`
- **超时与禁止自动重试**：
  - 单个 Pipe 调用超时必须小于 HTTP 层 30s 超时（建议设为 `20.0s`）。
  - 如果读/写 Pipe 发生断开或超时，对**写操作**禁止自动重连并重发请求；必须直接返回 `ToolError`（标注 `transport_error` / `request_timeout`），提示调用方先执行只读 `ailu_get_state` 核对现场 `scene_revision` 是否已变更。

---

## 运行时开关、权限双门禁与传输预算

### 1. 环境变量与启动参数
在 `server.py` 与 `start.ps1` 中增加以下运行时配置（**严禁写入源码或版本库配置**）：
- `MCP_ENABLE_AILU=1`（`start.ps1 -EnableAilu`）：启用 AiluEngine 桥接工具；默认 `0`。
- `MCP_AILU_PROJECT=<path>`（`start.ps1 -AiluProject <path>`）：启用时必填，指向测试工程目录或 `.ailuproject`。
- `MCP_AILU_ALLOW_WRITE=1`（`start.ps1 -AllowAiluWrite`）：**默认 `0`（纯只读模式）**。当为 `0` 时，即使 Editor 侧授予了 `safe_write`，MCP 桥接层也必须注册或拦截写工具，在调用任何写方法前直接抛出 `ToolError("Write access is disabled (MCP_AILU_ALLOW_WRITE!=1)")`。
- `MCP_MAX_BODY_BYTES`：可选，默认保持 `65536`（64 KiB）；在 M6 启用 Ailu L1/L2 较长事务或 Recipe 时，允许启动脚本显式设为不超过 `524288`（512 KiB），超限仍由 ASGI 返回 `413`。

### 2. 宿主机权威权限（Host Grant）
- AiluEngine Editor 启动时需显式携带 `--automation-grant=read_only,safe_write`（纯只读测试时仅 `--automation-grant=read_only`）。
- 客户端任何参数字段均不能提升权限；Editor 返回 `permission_denied` 时必须如实透传为 `ToolError`。

### 3. 输出脱敏
- Pipe 返回的 `data` 或 `error.details` 若包含本机绝对路径（例如工程路径、用户目录、Pipe 路径），`ailu_bridge.py` 必须在序列化返回前替换为 `<project>` / `<redacted_path>`；错误日志仍保持 M2 规则，不记录完整 payload 与敏感信息。

---

## 工具分层设计与白名单（M6 首期契约）

为避免一次性暴露 Editor 全部 100+ 方法导致 `tools/list` 膨胀，M6 采用**显式白名单**暴露以下三层核心工具（均需声明 Pydantic 输入/输出模型或严格 JSON Schema，以及准确的 `ToolAnnotations`）：

### A. 只读感知工具（`readOnlyHint=True, destructiveHint=False, openWorldHint=False`）
1. `ailu_ping` → `automation.ping`：连通性与 Editor 存活确认。
2. `ailu_get_state` → `editor.get_state`：获取当前编辑器模式（Edit/Play）、激活 `scene_guid`、`scene_revision`、选中实体列表。
3. `ailu_list_methods` → `automation.list_methods`：查询 Editor 实际注册的方法与版本（支持按前缀过滤如 `scene.` / `editor.`，避免响应体过大）。
4. `ailu_get_type_schema` → `reflection.get_type_schema`：参数 `type_name`（如 `Ailu.ECS.StaticMeshComponent`、`Ailu.ECS.CCamera`），返回公开属性路径、类型、枚举与可编辑性。
5. `ailu_query_entities` → `scene.query_entities`：按名称、必需组件、层级路径查询当前场景实体（强制支持/限制分页或最大返回数，防止大场景响应截断）。
6. `ailu_inspect_entity` → `scene.inspect_entity`：参数 `entity_guid`（及可选是否包含组件属性值），返回结构、父子关系与组件数据。
7. `ailu_asset_query` → `asset.query`：按条件/前缀查询已登记资产 GUID 与类型。
8. `ailu_asset_inspect` → `asset.inspect`：参数 `asset_guid` 或 `asset_path`，返回只读资产元数据与 `revision`。

### B. L0 原子写工具（`readOnlyHint=False, destructiveHint=False, openWorldHint=False`，需 `MCP_AILU_ALLOW_WRITE=1`）
9. `ailu_create_entity` → `scene.create_entity`（`name`, `position`, `rotation`, `scale`, `select_created`）
10. `ailu_delete_entity` → `scene.delete_entity`（`entity_guid`）
11. `ailu_rename_entity` → `scene.rename_entity`（`entity_guid`, `new_name`）
12. `ailu_reparent_entity` → `scene.reparent_entity`（`entity_guid`, `new_parent_guid` 可选）
13. `ailu_add_component` → `scene.add_component`（`entity_guid`, `component_type`）
14. `ailu_remove_component` → `scene.remove_component`（`entity_guid`, `component_type`）
15. `ailu_set_property` → `scene.set_property`（`entity_guid`, `component_type`, `property_path`, `value`, **强制 `expected_scene_revision`**）
16. `ailu_place_mesh` → `scene.place_mesh`（**强制 `scene_guid`、`expected_scene_revision`**，网格 GUID/URI，局部变换）
17. `ailu_instantiate_prefab` → `scene.instantiate_prefab`（**强制 `scene_guid`、`expected_scene_revision`**，`prefab_guid` 等）

> 注意：具体目标参数字段名（例如 `scene.set_property` 的 target 字段结构）在实现前务必调用一次 `automation.list_methods` 或核对 `Editor/Src/Automation/AutomationWriteService.cpp` 进行精确对齐，不得猜字段名。

### C. L1 批量事务与 Undo（`preview` 为只读，其余需 `MCP_AILU_ALLOW_WRITE=1`）
18. `ailu_preview_transaction` → `editor.preview_transaction`（`readOnlyHint=True`）：传入 `expected_scene_guid`、`expected_scene_revision`、`operations`（支持 `$temp_id` 引用前序步骤创建的实体 GUID），执行 dry-run 校验而不提交修改。
19. `ailu_apply_transaction` → `editor.apply_transaction`：
    - **桥接层强制约束**：虽然 C++ schema 中 `expected_scene_guid` 与 `expected_scene_revision` 为兼容旧客户端设为 optional，**M6 MCP 工具 Schema 中必须将二者设为必填（required）**，杜绝并发或切换场景后的盲写。
    - 单事务提交为一个原子 Undo 单元；若中间某步失败，透传引擎返回的 `failed_operation_index`、`failed_stage`、`state_restored`、`rollback_failures`。
20. `ailu_undo` → `editor.undo`：撤销栈顶操作，返回撤销后新的 `scene_revision` 与状态。
21. `ailu_redo` → `editor.redo`：重做栈顶操作，返回重做后新的 `scene_revision` 与状态。

### D. L2 语义工具（`preview` 为只读，`apply` 需 `MCP_AILU_ALLOW_WRITE=1`）
22. `ailu_recipe_preview` → `game.recipe.preview`：解析结构化 `GameRecipe`（沿用引擎既有上限：最多 64 assets / 256 entities），返回 dry-run diff 与潜在冲突（`script_content_conflict`、`entity_name_conflict`）。
23. `ailu_recipe_apply` → `game.recipe.apply`：
    - **桥接层强制约束**：必填 `expected_scene_guid`、`expected_scene_revision`；若存在已创建资产但实体事务失败的局部回滚，完整透传 `asset_rollback_failures` 与 `state_restored`。
    - 说明边界：实体部分可随 `ailu_undo` 撤销，但已落盘创建的资产文件不属于 Undo 撤销范围（与 `content-authoring.md` 一致）。

---

## 实现步骤
1. **核对引擎接口**：启动临时测试 Editor（或静态检查 `AutomationWriteService.cpp` / `AutomationSceneService.cpp`），导出一次 `automation.list_methods` 作为字段参考，确认所有白名单工具的精确入参名与必填项。
2. **实现 `ailu_pipe_client.py`**：实现 `.ailu/editor_session.json` 解析、PID/工程路径强校验、Win32 Named Pipe 长度前缀收发、串行锁、超时控制与断线禁止自动重发语义。
3. **实现 `ailu_bridge.py` 与接入 `server.py`**：
   - 实现上述 23 个工具的 Pydantic 输入模型、`ToolAnnotations`、权限门禁（`MCP_AILU_ALLOW_WRITE`）、`expected_scene_guid` / `expected_scene_revision` 必填校验、错误详情与路径脱敏。
   - 在 `server.py` 增加 `maybeRegisterAiluTools()` 与可配置 `MCP_MAX_BODY_BYTES`（有硬上限 `524288`）。
   - 更新 `start.ps1` 增加 `-EnableAilu`、`-AiluProject`、`-AllowAiluWrite`、`-MaxBodyBytes`，确保环境变量仅传入子进程并在结束/异常后恢复。
4. **本地自动化验证（`test_m6.ps1` + `tests/m6_ailu_test.py`）**：
   - 复制最小测试工程到 `F:\AiluEngine\TestArtifacts\dot-mcp-m6\local\` 并记录场景文件初始 SHA-256。
   - **只读模式测试**（`MCP_AILU_ALLOW_WRITE=0`）：`tools/list` 校验、`ailu_get_state`、`ailu_query_entities`、`ailu_get_type_schema` 成功；调用 `ailu_create_entity` / `ailu_apply_transaction` 被拒绝且场景 revision 不变。
   - **L0 + Undo 测试**（`MCP_AILU_ALLOW_WRITE=1`）：`create_entity -> rename_entity -> set_property -> inspect_entity -> undo (x3) -> redo` 验证名称/位置/revision 精确往返。
   - **L1 事务 + `$temp_id` + 失败回滚测试**：
     - 正向：单个事务内创建空实体 `$root`、子实体 `$child`、挂载组件并设置属性，验证整批成为 **1 个 Undo 步**，`ailu_undo` 一次即全部撤销。
     - 负向回滚：第 1 步创建实体，第 2 步故意设置非法组件名/非法属性，验证事务失败、`failed_operation_index == 1`、`state_restored == true`、`scene_revision` 保持不变、场景中无残留实体。
   - **乐观锁冲突负向测试**：传入 `expected_scene_revision - 1` 或错误 `expected_scene_guid`，验证 `apply_transaction` 与 `set_property` 必被拒绝。
   - **L2 Recipe 测试**：`ailu_recipe_preview` 后执行最小合法 `ailu_recipe_apply`（仅创建纯实体或最小测试资产，不覆盖已有脚本），验证实体生成与实体侧 `undo` 行为。
   - 校验测试结束未执行 `scene.save`，磁盘场景原文件 SHA-256 不变；`stop.ps1` 后无残留 MCP Server，日志与输出无 Token/敏感路径泄露。
5. **Dot 云端验证（`dot_m6_ailu_test.py`）**：
   - 经用户授权启动临时 Quick Tunnel（启用测试副本工程 + `-EnableAilu -AllowAiluWrite`），在 Dot 云端跑通只读查询、L1 `$temp_id` 事务创建、`inspect`、过期 revision 拒绝、以及 `ailu_undo` 验证。
   - 结束后关闭隧道、撤销临时 Token、更新 `progress.md` 与 `reports/m6-analysis.md`。

---

## Non-goals
- 不开放 `asset.write_script`、`asset.delete`、`scene.open`、`scene.save`、`editor.workspace` 等 `destructive_write` 或破坏性磁盘持久化工具（除非后续明确立项）。
- 不接入视口渲染截图与相机控制（属于 M7）。
- 不处理多客户端/多智能体写锁与并发归属隔离（属于 M8）。
- 不在测试中修改用户真实开发工程目录或自动保存脏场景。
- 不将 C# `Tools/AiluMcpServer` 与 Python `local-mcp-test` 合并重构为单一可执行体。

---

## Acceptance Criteria
- [x] **回归安全**：未设置 `MCP_ENABLE_AILU=1` 时，`test_m3.ps1` 与 `test_m5.ps1` 全部维持 PASS。
- [x] **权限双门禁**：`MCP_AILU_ALLOW_WRITE=0` 时所有 L0/L1/L2 写工具在桥接层被拦截；Editor 未授 `safe_write` 时返回规范 `permission_denied`。
- [x] **L0/L1/L2 与 Undo 实测通过**：L0 原子操作、L1 `$temp_id` 事务与整批单步 Undo/Redo、L1 中途失败回滚、L2 `game.recipe.preview/apply` 均有本地实测证据。
- [x] **防盲写与断线保护**：过期 `expected_scene_revision`、错误 `expected_scene_guid` 必被拒绝；写操作通信异常不触发自动重试。
- [x] **安全与脱敏**：`reports/m6-*.json`、服务端日志、MCP 错误输出中均不包含 Bearer Token、Pipe 路径或本机用户目录绝对路径；测试副本原始场景磁盘文件未被意外改写。
- [x] **Dot 云端验证通过**：经用户授权在 Dot 云端真实完成读写/事务/Undo/负向冲突测试，生成脱敏报告并完成隧道与凭据收尾。
