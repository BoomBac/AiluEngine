# M8 多智能体协作与并发隔离验收报告

日期：2026-12-19

## 1. 实现摘要

- 新增 `lease_manager.py`：实现场景级写租约（`scene_guid` 互斥、随机 `lease_id`、`ttl_seconds` 5..300 钳制、持有者幂等续约、过期接管）、Revision Fencing、Undo/Redo 归属栈守卫（`owned_revisions` / `redone_stack`）与角色上下文。
- 扩展 `server.py`：保留单 Token 向后兼容；`MCP_ENABLE_MULTI_AGENT=1` 时通过 `runtime/agent_tokens.json` 路由三个角色临时 Token（`observer-1`、`builder-1`、`builder-2`），使用 `hmac.compare_digest` 比较并在请求上下文绑定不可伪造的 `(agent_id, role)`；`stop.ps1` 强制删除临时角色 Token 文件。
- 扩展 `ailu_bridge.py`：角色权限检查表（observer 禁止写/锁/Undo，builder 写操作需有效 `lease_id`）、Revision Fencing、Undo 归属守卫、`logs/audit.jsonl` 结构化脱敏审计、M7 `ailu_capture_snapshot` 角色/租约集成。
- 新增租约工具：`ailu_acquire_scene_lock`、`ailu_renew_scene_lock`、`ailu_release_scene_lock`、`ailu_get_scene_lock_status`（状态不返回 `lease_id`）。
- `start.ps1` 支持 `-EnableMultiAgent`，运行时生成 3 个独立 256-bit 临时 Token 并以受限 ACL 文件传递，未写入源码或版本库。

## 2. 本地验收结果（PASS）

命令：

```powershell
.\test_m8.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe
```

报告：`reports/m8-multi-agent-local.json`（`status=PASS`）

- 使用三个独立 Python 客户端进程分别持有 observer-1、builder-1、builder-2 Token。
- observer 越权：`ailu_acquire_scene_lock`、`ailu_create_entity`、`ailu_undo`、`ailu_apply_transaction` 全部返回 `permission_denied`；只读查询与相机读取成功。
- 写锁互斥：builder-1 持锁时 builder-2 获取锁 `lock_held`、无租约事务 `lock_required`、伪造他人 lease 写入 `lock_held`；锁状态显示 `holder_agent_id` 且不返回 `lease_id`。
- TTL：builder-1 `ttl_seconds=5` 过期后 builder-2 接管成功，旧 lease 写入返回 `lock_expired`，新 lease 写入成功。
- Undo 归属守卫：builder-1 建 A 并撤销/重做后释放锁；builder-2 建 B 并撤销成功，再次撤销 A 被 `undo_ownership_conflict` 拒绝，实体 A 完好保留。
- 双角色协作剧本：builder-1 持锁创建 `M8_CollabTarget`、设置观察相机并释放锁；observer 查询并抓图；builder-1 重新持锁把目标从 `[0,1,0]` 移到 `[1,1,0]`；observer 复抓，before/after `png_sha256` 不同（`328681...` -> `22962e...`），`capture_changed=true`、`scene_saved=false`。
- 审计：`logs/audit.jsonl` 共 44 条记录，字段完整（`request_time`、`agent_id`、`role`、`tool`、`action_kind`、`scene_guid`、`lease_id`、`pre_revision`、`post_revision`、`duration_ms`、`status`、`error_code`），归因 builder-1 revision 跃迁与 observer `permission_denied` 正确；全文件无角色 Token、本机路径、Pipe 路径、Base64、Authorization 泄露。
- 清理：`stop.ps1` 后 `runtime\state.json`、`auth_token.txt`、`agent_tokens.json` 均删除；测试副本场景文件 SHA-256 前后均为
  `11e011e21973e19142ac14cc78c0cc1cc1922e453360ea14ac07c4a9013b34d4`。

## 3. Dot 云端验收结果（PASS，按 M4 产品边界）

报告：`reports/m8-collab-dot.json`（`status=PASS`）

- 环境：Linux Python 3.12.16 / MCP SDK 2.3.0 / 协议 2025-11-25；总耗时 122405.315 ms。
- 测试工程副本：`F:\AiluEngine\TestArtifacts\dot-mcp-m8\dot-20261219-131316\project`；Editor 授权 `read_only,safe_write,external_effect`；MCP Server `-EnableAilu -AllowAiluWrite -AllowAiluCapture -EnableMultiAgent -MaxBodyBytes 524288`。
- 验证范围（如实记录）：**单个 Dot 云端客户端切换三个角色 Token**，不代表云端原生独立子智能体进程。
- observer 角色：`ailu_acquire_scene_lock` 返回 `permission_denied`，`ailu_create_entity` 返回 `permission_denied`。
- builder-1 获取租约后：builder-2 抢锁返回 `lock_held`，无租约写入返回 `lock_required`。
- builder-1 持 lease 创建实体 `d07de03d-a26d-417f-a9b7-504c01cf85a9`；observer 查询锁状态 `locked=true` 且不含 `lease_id`；builder-1 Undo 成功并释放锁，`unlocked_after_release=true`，`state_revision=2`。
- 产品边界：`native_subagents_verified=false`；Dot 原生独立子智能体及独立安全 Token 注入仍按 M4 先例记录为 Known Follow-up，未用单客户端串行调用或共享文件冒充多智能体隔离。
- 无凭据/本机路径/Pipe 路径泄露。

## 4. 本地验收过程中发现并修复的问题

1. Editor 默认 checker 材质仅由弱引用持有，导致 `ailu_place_mesh` 在 M8 协作前可能出现 `editor_not_ready`；`EditorApp` 增加 `_checker_material` 强引用并重建 Debug Editor。
2. Named Pipe 连续请求存在实例重建竞态；`ailu_pipe_client.py` 增加连接预算内重试。
3. M8 本地协作抓图前 Builder 通过持锁 `ailu_set_scene_camera` 设置观察视角，确保 Observer 抓图能观察到位移修正；测试网格 URI 修正为 `engine://Meshs/src_res/sphere.alasset`。
4. M6/M7/M8 本地测试 `--exit-after-frames` 超限修正为 100000；M6 工具集断言同步当前 42 个工具。

## 5. 安全与收尾

- 临时 Quick Tunnel 已关闭；`runtime\state.json`、`runtime\auth_token.txt`、`runtime\agent_tokens.json` 全部删除，8765 端口无监听。
- 测试 Editor（PID 51564）已停止；无 `dot-mcp-m8` 测试工程进程、MCP Server、cloudflared 或 watchdog 残留。
- Dot 运行后核对测试副本场景文件 SHA-256 仍为
  `11e011e21973e19142ac14cc78c0cc1cc1922e453360ea14ac07c4a9013b34d4`，未发生磁盘场景保存/污染。
- 三个角色临时 Token 未写入源码、报告或提示词文件。
