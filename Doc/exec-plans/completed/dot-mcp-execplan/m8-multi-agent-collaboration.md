# M8 — 多智能体协作与并发隔离

## 目标
在 M6（场景修改与 Undo）和 M7（空间与视觉反馈）基础上，为本地 MCP Server 增加**多角色权限隔离、显式场景写租约（Write Lease）、Revision Fencing、Undo 归属守卫与角色审计日志**，解决多智能体并发访问同一个 AiluEngine Editor 实例时的写覆盖、状态错乱和 Undo 相互污染问题，并依据 M4 确立的真实性原则验收协作闭环与产品边界。

---

## 前置约束与 M4 历史边界（务必遵守）
根据 `progress.md` 中 M4 实测记录，Dot 云端产品侧当时存在已知限制：`new_independent_task=false`、自动挂载未证实、原生子智能体及独立凭据注入能力未稳定可用。因此本里程碑严格拆分为两层目标：
1. **层 A（本轮核心必达 — 服务端协同机制 + 本地多独立进程真实验证）**：在 `local-mcp-test` 服务端实现完整的并发隔离与多角色鉴权机制，并使用**两个或多个独立的本地客户端进程（各自持有不同角色 Token）**真实并发压测与运行协作剧本。
2. **层 B（条件性验证 — Dot 云端原生子智能体）**：仅当验证时 Dot 官方已实际提供原生子智能体独立 Python 环境及可安全注入不同 Token 的能力时，才在 Dot 云端执行多子智能体协作；若仍不支持，**禁止用单个主智能体串行调用或将 Token 写入共享文件来冒充多智能体隔离**，必须按 M4 先例将云端原生子智能体部分如实记录为产品能力限制（Known Follow-up）。

---

## 核心设计规格

### 1. 多角色与独立 Bearer Token 鉴权
扩展 `server.py` 的 `BearerAuthMiddleware`，保留单 Token 向后兼容（M2–M7 行为不变），并在启用多智能体模式（`MCP_ENABLE_MULTI_AGENT=1`）时支持多身份配置：

- **Token 与身份注入方式（安全原则不变）**：
  - 严禁把任何 Token 写入源码、配置文件、仓库、`library` 或日志。
  - 由 `start.ps1 -EnableMultiAgent` 在运行时生成 3 组独立 256-bit 随机临时 Token，通过子进程环境变量（如 `MCP_AGENT_TOKENS_JSON` 内存传递或 `runtime/agent_tokens.json` 临时运行态文件，并在 `stop.ps1` 中强制删除）注入 `server.py`，且仅在授权会话中按角色分发给对应调用方。
- **角色定义（最小权限原则）**：
  1. `observer`（只读观察/视觉验收员，例如 `agent_id="observer-1"`）：
     - 允许：M2–M3 只读、M5 只读、M6 只读查询工具、M7 只读空间感知与读图工具（以及是否允许 `capture_view` 需受显式开关控制，但**绝对禁止**更改相机长期状态或调用任何 M6 写工具、`acquire_scene_lock`、`ailu_undo`/`ailu_redo`）。
  2. `builder`（场景构建者，例如 `agent_id="builder-1"` / `"builder-2"`）：
     - 允许：只读工具 + 写锁管理（`ailu_acquire_scene_lock` / `renew` / `release`）+ M6 写工具与 Undo（仅限自身持锁期间）+ M7 相机/抓图。
- **不可伪造身份**：
  - 每次 HTTP 请求通过 `hmac.compare_digest` 逐个比对已注册角色 Token 后，在 ASGI `scope`（或 `contextvars.ContextVar`）中绑定当前请求的权威 `(agent_id, role)`。
  - 工具参数中**不信任**客户端自报的 `agent_id` 或 `role`；一切鉴权、抢锁归属、审计记录均以服务端解析出的 Token 身份为准。

### 2. 显式场景写租约（Scene Write Lease）
虽然 Editor 主线程 `EditorAutomationService` 对单个 Pipe 请求是串行执行的，但多个智能体交替发送多步 L0/L1 请求仍会造成逻辑交错与互相覆盖。因此在 `ailu_bridge.py`（或独立 `lease_manager.py`）中实现场景级写租约：

- **租约数据结构**（由 `threading.Lock` / `asyncio.Lock` 保护）：
  - `scene_guid: str`（同一时刻一个 `scene_guid` 至多存在 1 个有效租约）
  - `lease_id: str`（`secrets.token_urlsafe(16)` 随机生成）
  - `holder_agent_id: str`
  - `holder_role: str`
  - `acquired_at_monotonic: float`
  - `expires_at_monotonic: float`
  - `baseline_scene_revision: int`
  - `owned_post_revisions: list[int]`（用于 Undo 归属守卫，见下文第 3 节）
- **新增 4 个租约工具**：
  1. `ailu_acquire_scene_lock(scene_guid: str, ttl_seconds: int = 60)`（仅 `builder` 角色可调用；`ttl_seconds` 钳制 `5..300`，默认 `60`）：
     - 先调 `editor.get_state` 确认 `scene_guid` 确为当前激活场景，并获取当前 `scene_revision`。
     - 若无有效锁或原锁已过期（`now >= expires_at_monotonic`）：清理旧锁记录，授予新 `lease_id`。
     - 若已被**同一个** `holder_agent_id` 持有：幂等续约，更新 `expires_at_monotonic` 并返回原 `lease_id`。
     - 若已被**其他** `holder_agent_id` 持有：拒绝请求，抛出带结构化信息的 `ToolError`，错误码 `lock_held`，附带 `holder_agent_id`、`retry_after_seconds`（向上取整剩余 TTL）。
  2. `ailu_renew_scene_lock(scene_guid: str, lease_id: str, ttl_seconds: int = 60)`（仅当前持有者可调用；`lease_id` 不匹配或已过期返回 `lock_expired` / `lock_mismatch`）。
  3. `ailu_release_scene_lock(scene_guid: str, lease_id: str)`（仅当前持有者可释放；若不存在或已过期返回明确状态/错误）。
  4. `ailu_get_scene_lock_status(scene_guid: str)`（`readOnlyHint=True`，任何角色可查，返回 `locked: bool`、持有者摘要与剩余 TTL，**不返回 `lease_id`** 防止旁路窃取）。
- **写操作强门禁与 Revision Fencing**：
  - 当 `MCP_ENABLE_MULTI_AGENT=1` 时，所有 M6 写工具（L0 写、`ailu_apply_transaction`、`ailu_recipe_apply`、`ailu_undo`、`ailu_redo`）与 M7 `ailu_set_scene_camera` 必须携带有效 `lease_id`（或校验当前 `authenticated_agent_id` 持有该 `scene_guid` 的有效未过期租约，**推荐在多智能体模式下要求显式传入 `lease_id`**）。
  - 未持锁、持他人锁或锁已过期，在请求发往 Named Pipe 前即返回 `lock_required` / `lock_held` / `lock_expired`。
  - 只读查询与 M7 读图不被写锁阻塞；但观察结果建议同时返回当前 `scene_revision` 与 `lock_status`（让 `observer` 知道读取期间是否有写租约活跃）。

### 3. 多智能体下的 Undo 归属守卫（Ownership Guard）
AiluEngine Editor 内部只有一条共享 Undo 栈，若不做隔离，`builder-2` 调用 `ailu_undo` 会把 `builder-1` 之前提交的内容撤掉。M8 在桥接层实现轻量但严格的栈顶归属校验：
1. 每次 `builder` 持有效 `lease_id` 成功执行一次产生新 revision 的写操作（`post_revision > pre_revision`），将 `(pre_revision, post_revision)` 压入当前 `lease` 的 `owned_revisions` 栈；同时如果当前 `post_revision` 已被外部（用户 GUI 或另一租约）推进，后续校验即可察觉。
2. 当同一 `lease_id` 调用 `ailu_undo` 时：
   - 先调 `editor.get_state` 获取当前实际 `current_revision`。
   - 仅当 `lease.owned_revisions` 非空且栈顶 `post_revision == current_revision` 时，才允许向 Editor 发送 `editor.undo`；Undo 成功后弹出栈顶并把 `(pre_revision, post_revision)` 移入 `lease.redone_stack`（供同一 `lease` 的 `ailu_redo` 使用）。
   - 否则返回 `undo_ownership_conflict`（提示当前栈顶变更不属于本租约或已被其他修改覆盖），**绝不允许跨租约撤回他人工作**。
3. 租约释放或过期后，其 `owned_revisions` 自动作废（释放锁即意味着提交交接，不再允许旧租约越权 Undo）。

### 4. 角色审计日志（Audit Trail）
- 新增独立结构化日志 `logs/audit.jsonl`（与 `logs/server.log` 保持同一脱敏纪律）：
  - 每条记录字段：`request_time`、`agent_id`、`role`、`tool`、`action_kind`（`read` / `write` / `lock` / `capture`）、`scene_guid`、`lease_id`（可只记前 6 位摘要或脱敏 ID）、`pre_revision`、`post_revision`、`duration_ms`、`status`、`error_code`。
  - 严禁记录 Bearer Token 原文、完整请求参数原文、Base64 图像原文或本机文件路径。

---

## 实现步骤
1. **实现 `lease_manager.py` 与多角色鉴权**：
   - 在 `server.py` 扩展 `BearerAuthMiddleware` 支持单 Token 兼容模式与 `MCP_ENABLE_MULTI_AGENT=1` 多角色模式，并通过 `contextvars.ContextVar` 向工具中间件及桥接层传递当前 `(agent_id, role)`。
   - 在 `ailu_bridge.py` 接入角色权限检查表（`observer` 禁止一切写与锁获取）、写租约拦截器、Undo 归属守卫及 `audit.jsonl` 写入。
   - 更新 `start.ps1` / `stop.ps1` 支持 `-EnableMultiAgent`、多临时 Token 生成与停服彻底清理（绝不残留 `runtime/agent_tokens.json`）。
2. **本地多进程并发与协作测试（`test_m8.ps1` + `tests/m8_multi_agent_test.py`）**：
   - 用 `subprocess` 启动多个独立 Python 客户端进程，分别注入 `observer`、`builder-1`、`builder-2` 的不同 Bearer Token：
     1. **越权负向**：`observer` 尝试调用 `ailu_acquire_scene_lock`、`ailu_create_entity`、`ailu_undo`、`ailu_apply_transaction` 全部被拒（记录审计错误码），同时 `observer` 并发调用 `ailu_query_entities` / `ailu_get_scene_camera` 全部成功。
     2. **写锁互斥与并发抢占**：`builder-1` 持锁期间，`builder-2` 并发调用 `ailu_acquire_scene_lock` 与 `ailu_apply_transaction`，验证必返 `lock_held` / `lock_required`，且 `builder-1` 持锁内的事务正常推进不受破坏。
     3. **TTL 自动过期恢复**：`builder-1` 申请 `ttl_seconds=5` 后静默不续约，等待 6s 后 `builder-2` 成功抢占新锁并写入；随后 `builder-1` 用旧 `lease_id` 发起写入必返 `lock_expired`。
     4. **Undo 归属守卫**：`builder-1` 持锁建实体 A 并释放锁 → `builder-2` 持锁建实体 B → `builder-2` 调用 `ailu_undo` 成功撤回实体 B → `builder-2` 再次调用 `ailu_undo` 试图撤回实体 A，验证被 `undo_ownership_conflict` 拒绝，实体 A 完好保留。
     5. **双角色协作验收剧本**：
        - `builder-1` 获取租约 → 通过 M6 创建目标场景布局 → 释放租约；
        - `observer-1` 读取场景结构 + 调用 M7 `ailu_capture_snapshot` 抓图验证，产出结构化检验结果（如目标位置/存在性核对 + 图像哈希记录）；
        - `builder-1` 重新获取租约修正目标位置 → 释放租约 → `observer-1` 再次抓图确认变更生效。
     6. **审计日志核对**：解析 `logs/audit.jsonl`，验证每步均有正确的 `agent_id`、`role`、`pre_revision -> post_revision`，且全文件检索无任何 Token 与本地路径泄露。
3. **Dot 云端能力核对与验收（`dot_m8_collab_test.py`）**：
   - 先核查 Dot 当前产品是否实际支持“原生多子智能体 + 独立安全凭据注入”：
     - **若支持**：在用户授权下，两个独立 Dot 子智能体分别注入 `builder` 与 `observer` 临时 Token 运行协作剧本并产出脱敏报告。
     - **若仍不支持（预期沿用 M4 观察结果）**：在 Dot 单云端客户端验证多角色 Token 切换与锁互斥/越权拒绝后，**明确停留在“云端原生子智能体待产品支持（Known Follow-up）”**，不伪造云端多子智能体结果。
   - 收尾：关闭隧道、撤销所有角色 Token、删除 `runtime/` 临时文件、更新 `progress.md` 与 `reports/m8-analysis.md`。

---

## Non-goals
- 不实现实体级/组件级细粒度锁或无锁 CRDT 自动合并（冲突一律以 Scene 级互斥租约 + Revision Fencing 显式拒绝）。
- 不做跨 Editor 重启的持久化租约或数据库队列（租约生命周期绑定当前 MCP Server 进程）。
- 不修改 AiluEngine C++ `EditorCommandManager` 底层 Undo 栈为多用户分支树（在 MCP 桥接层通过租约与栈顶 revision 守卫即可）。
- 不在 Dot 产品能力未就绪时通过把 Token 写入共享文件或提示词硬编码来“模拟”子智能体鉴权。

---

## Acceptance Criteria
- [x] **角色权限强隔离**：`observer` Token 无法调用任何写/锁/Undo 工具；`builder` 与 `observer` 的 Token 绝不依赖客户端自报参数区分身份。
- [x] **互斥锁与 TTL 生效**：两个独立客户端进程并发抢写同一 `scene_guid` 时，非持锁方必被稳定拒绝；短 TTL 超时后可安全接管，旧 `lease_id` 失效。
- [x] **Undo 归属守卫生效**：跨租约/跨智能体的 `ailu_undo` 请求必被 `undo_ownership_conflict` 拒绝，前序智能体的工作不被误撤回。
- [x] **双角色协作剧本通过**：本地两个独立进程真实完成 `Builder 构建 -> Observer 观测与抓图验证 -> Builder 修正 -> Observer 复验` 全链路，且测试结束后场景无脏持久化污染。
- [x] **审计与零泄漏**：`logs/audit.jsonl` 能准确归因每次 `scene_revision` 跃迁到具体 `agent_id` 与 `role`；全量日志与报告零 Token、零本地路径泄露。
- [x] **诚实记录 Dot 产品边界**：Dot 侧若支持原生子智能体则提供真实双子智能体证据；若不支持则明确标为 Known Follow-up，不混淆本地多进程测试与云端多子智能体测试。
