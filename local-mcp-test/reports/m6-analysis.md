# M6 AiluEngine L0/L1/L2 工具与 Undo 验收报告

日期：2026-12-19

## 1. 实现摘要

- 在 `local-mcp-test` 中新增 Named Pipe 客户端 `ailu_pipe_client.py`，复用 `Editor/Src/Automation` 现有 Automation 底座，不重写 ECS/Transaction/Undo 系统。
- 新增 `ailu_bridge.py`，通过 `MCP_ENABLE_AILU=1` 显式启用 AiluEngine 工具；默认不改变既有四测试工具与 Blender 只读工具。
- 暴露 M6 白名单 23 个工具（只读感知、L0 原子写、L1 事务/Undo/Redo、L2 Recipe preview/apply），全部声明输入/输出 Schema 与 ToolAnnotations；写工具受桥接层 `MCP_AILU_ALLOW_WRITE=1` 与 Editor 宿主机 `--automation-grant` 双门禁控制。
- `ailu_apply_transaction` 与 `ailu_recipe_apply` 强制校验 `expected_scene_guid` / `expected_scene_revision`；返回结果合并最新状态摘要并提供 `scene_revision`。
- 写操作超时/断线不自动重试；错误详情透传并脱敏本机路径、用户目录和 Pipe 路径。

## 2. 本地验收结果（PASS）

命令：

```powershell
.\test_m6.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe
```

报告：`reports/m6-ailu-local.json`（`status=PASS`）

- `initialize + tools/list`：42 个工具（4 个基础工具 + 38 个 Ailu 工具，含 M7/M8 扩展）；M6 23 个工具的 Schema、annotations、`openWorldHint=false` 与写工具 mandatory scene guards 校验通过。
- 只读门禁：`MCP_AILU_ALLOW_WRITE=0` 时 `ailu_create_entity`、`ailu_apply_transaction` 被拒，revision 不变。
- L0：`create_entity -> rename_entity -> set_property -> inspect_entity -> undo x3 -> redo` 全部通过。
- L1 正向：4 步事务使用 `$temp_id` 引用，整批单步 Undo 清除 `M6_TxRoot`/`M6_TxChild`。
- L1 负向：第 2 步失败返回 `failed_operation_index=1`、`state_restored=true`，revision 与场景实体无残留。
- 乐观锁冲突：过期 `expected_scene_revision` 与错误 `expected_scene_guid` 均返回 `scene_revision_conflict`。
- L2：`game.recipe.preview` / `game.recipe.apply` / Undo 最小合法 Recipe 通过。
- 完整性与清理：测试副本 `Assets/Scenes/Main.almap` SHA-256 前后均为
  `11e011e21973e19142ac14cc78c0cc1cc1922e453360ea14ac07c4a9013b34d4`；日志与报告无 Token、Bearer、Pipe 路径、本机路径泄露；`stop.ps1` 清理 runtime 状态。

回归：`test_m3.ps1` 与 `test_m5.ps1 -BlenderExe D:\blender5.0\blender.exe` 在最终代码上均 PASS。

## 3. Dot 云端验收结果（PASS）

报告：`reports/m6-ailu-dot.json`（`status=PASS`）

- 环境：Linux Python 3.12.16 / MCP SDK 2.3.0 / 协议 2025-11-25；总耗时 16279.763 ms。
- 测试工程副本：`F:\AiluEngine\TestArtifacts\dot-mcp-m6\dot-20261219-130033\project`；Editor 授权 `--automation-grant=read_only,safe_write`；MCP Server 参数 `-EnableAilu -AllowAiluWrite -MaxBodyBytes 524288`。
- `initialize + tools/list`：42 工具；协议 2025-11-25。
- `ailu_get_state`（764.79 ms）：`editor_mode=edit`，`scene_revision=1`。
- `ailu_preview_transaction`（388.346 ms）：4 操作 dry-run 通过。
- `ailu_apply_transaction`（395.219 ms）：`$temp_id` 事务提交成功，`scene_revision=2`。
- `ailu_query_entities` / `ailu_inspect_entity`（384.612 ms / 393.92 ms）：根实体存在，组件包含 `Ailu.ECS.CCamera`、`CHierarchy`、`PersistentIdComponent`、`TagComponent`、`TransformComponent`。
- 过期 revision 拒绝（607.218 ms）：`scene_revision_conflict`。
- `ailu_undo`（404.241 ms）：返回 `scene_revision=4`，事务创建实体全部移除。
- 无凭据/本地路径/Pipe 路径泄露（`no_credential_or_path_leak=true`）。

## 4. 本地验收过程中发现并修复的问题

1. M6/M7/M8 本地测试 Editor 参数 `--exit-after-frames 1000000` 超过 Engine 上限 100000，已改为 `100000`。
2. M6 本地测试工具集断言过期（服务端已同时注册 M7/M8 扩展工具），已更新为校验完整工具集并保留 M6 23 个工具校验。
3. `ailu_apply_transaction` / `ailu_recipe_apply` 成功响应缺少 `scene_revision`，桥接层已合并状态摘要。
4. `ailu_pipe_client.py` 连续调用重连时存在 Named Pipe 实例瞬时不存在竞态，已在连接预算内循环等待重试。
5. `Editor/Inc/EditorApp.h` + `Editor/Src/EditorApp.cpp` 的默认 checker 材质 `Material::s_checker` 原仅持有 `weak_ptr`，材质快照回收后导致 `ailu_place_mesh` 间歇性 `editor_not_ready`；已增加 `_checker_material` 强引用并重建 Debug Editor。

## 5. 安全与收尾

- 临时 Quick Tunnel 已关闭，临时 Bearer Token 对应的 `runtime\state.json`、`runtime\auth_token.txt` 已删除，8765 端口无监听。
- 测试 Editor（PID 36568）已停止，无 `dot-mcp-m6` 测试工程进程、MCP Server、cloudflared 或 watchdog 残留。
- Dot 运行后再次核对测试副本场景文件 SHA-256 仍为
  `11e011e21973e19142ac14cc78c0cc1cc1922e453360ea14ac07c4a9013b34d4`，未发生磁盘场景改写。
- 当前临时 Token 未写入源码、报告或提示词文件。
