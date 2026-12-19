# M7 场景空间感知与视觉反馈验收报告

日期：2026-12-19

## 1. 实现摘要

- 在 M6 基础上扩展 `ailu_bridge.py`，新增 M7 工具：
  - 只读空间/状态：`ailu_get_scene_camera`（支持 `test_boxes` 视锥检测）、`ailu_scene_raycast`、`ailu_physics_query`、`ailu_observe`、`ailu_render_stats`；
  - 相机写工具：`ailu_set_scene_camera`（受 `MCP_AILU_ALLOW_WRITE=1` 与 Editor `safe_write` 门禁）；
  - 异步抓图原语：`ailu_capture_view`、`ailu_capture_view_status`、`ailu_capture_view_read`、`ailu_capture_view_cancel`；
  - 便捷抓图：`ailu_capture_snapshot`（受控轮询、超时取消、可选临时相机并在 finally 恢复）。
- 新增 `MCP_AILU_ALLOW_CAPTURE=1`（`start.ps1 -AllowAiluCapture`）抓图门禁；Editor 需要 `--automation-grant=read_only,safe_write,external_effect`（`render.capture_view` 属 `external_effect`）。
- 桥接层硬限制：默认尺寸 640×360，宽高范围 8..1280 / 8..720；`max_bytes` 默认 1 MiB、硬上限 2 MiB；`include_ui=false`、`format=png`。
- MCP 返回标准 `ImageContent(type="image", mimeType="image/png")` + 脱敏元数据文本块；文本不重复 Base64，不返回本地截图存储路径。
- 不暴露 `render.capture_window` 与 `render.capture_gpu`。

## 2. 本地验收结果（PASS）

命令：

```powershell
.\test_m7.ps1 -Editor F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe
```

报告：`reports/m7-visual-local.json`（`status=PASS`）

- 抓图门禁：`MCP_AILU_ALLOW_CAPTURE=0` 时 `ailu_capture_view` / `ailu_capture_snapshot` 被拒。
- 桥接边界：`width=2560`、`max_bytes=2097153`、`view_kind=camera` 缺少 `camera_guid` 均返回清晰参数错误。
- 空间感知：`ailu_observe`、`ailu_render_stats`、视锥 `box_visibility=true` 通过；raycast 工具可调用并返回结构化校验。
- 抓图契约：PNG 魔数/IHDR 尺寸 640×360、`ImageContent` MIME `image/png`、Base64 可解码、元数据不含路径、文本块不夹带 Base64。
- 修改前后视觉变化：
  - before：39314 bytes，SHA-256 `a00421d9efdb91ed69dae92e0152450bc116593f5a702f8bfe9e253c28babd9c`
  - after：38521 bytes，SHA-256 `eee2710303c05b19cf6f2078e75a38ad95b4a8f11fd03383390659df5c6e3bca`
  - `pixel_mean_abs_diff=0.2109`，Undo 后实体清除。
- 取消/分步/预算：立即 cancel 返回 `cancelled`；`capture_view -> status -> read` 返回 320×180 PNG；`max_bytes=1` 返回明确的 `capture_too_large`。
- 相机与场景恢复：SceneView 相机字段恢复（容差 1e-3）；测试副本场景文件 SHA-256 前后一致。
- 人工视觉复核：查看 `F:\AiluEngine\TestArtifacts\dot-mcp-m7\m7-7e907001\before.png` / `after.png`，before 为网格与坐标轴、after 明确出现黑色球体，视觉内容变化成立。

回归：M3/M5 本地测试在最终代码上 PASS。

## 3. Dot 云端验收结果（PASS）

报告：`reports/m7-visual-dot.json`（`status=PASS`）

- 环境：Linux Python 3.12.16 / MCP SDK 2.3.0 / 协议 2025-11-25；总耗时 17113.471 ms。
- 测试工程副本：`F:\AiluEngine\TestArtifacts\dot-mcp-m7\dot-20261219-130739\project`；Editor 授权 `read_only,safe_write,external_effect`；MCP Server `-EnableAilu -AllowAiluWrite -AllowAiluCapture -MaxBodyBytes 524288`。
- `initialize + tools/list`：42 工具，11 个 M7 工具齐全。
- 空间感知：`ailu_get_scene_camera`（518.139 ms，原始位姿 `[-11.0886, 0.9227, 3.8029]`）、`camera_framing` 设置临时视角（401.769 ms）、`ailu_observe`（385.853 ms）、`ailu_render_stats`（440.738 ms）。
- 变更前后抓图：
  - before：896.49 ms，39314 bytes，SHA-256 `a00421d9efdb91ed69dae92e0152450bc116593f5a702f8bfe9e253c28babd9c`
  - after：628.426 ms，38289 bytes，SHA-256 `9f04917780624b9836682d44df31c3ac9fcec4f09eb1945e0cd51ceebfbc137d`
  - 哈希不同、字节非空，`undo_ok=true`；过期 revision 拒绝通过。
- 分步抓图：`capture_view`（383.071 ms）-> status -> `capture_view_read`（426.6 ms），返回 `ImageContent` PNG 15715 bytes，`png_sha256=41f5df2bb621ac0b32cf97372fcce96681d95c69d500e2743cb2fbf270a1dc3e`，`render_frame=7809`。
- 相机恢复：`camera_restored`（406.965 ms）通过；无凭据/本地路径/Pipe 路径泄露。
- 证据分层：Dot 侧已验证抓图传输、PNG 解码、元数据与内容哈希变化（`capture_transport=completed`）；Dot 侧未声称替代人工画面质量判断，本地已保存并人工复核 before/after PNG。

## 4. 本地验收过程中发现并修复的问题

1. 测试网格 URI 拼写 `engine://Meshes/...` 修正为真实路径 `engine://Meshs/src_res/sphere.alasset`（本地 M7/M8 与 Dot M7 脚本）。
2. 相机恢复断言改为浮点容差 `1e-3`，避免 degree/float 往返误差误判。
3. `ailu_place_mesh` 对瞬时 `editor_not_ready` 增加有限重试；Dot M7 脚本增加相机取景/恢复，且将修改步骤改为必选，避免可选步骤跳过导致假阳性。
4. `ailu_pipe_client.py` 增加 Named Pipe 重连等待（修复连续抓图调用时 `editor_not_connected`）。
5. `EditorApp` 持有 checker 材质强引用，避免 `ailu_place_mesh` 因默认材质快照回收而 `editor_not_ready`。

## 5. 安全与收尾

- 临时 Quick Tunnel 已关闭；`runtime\state.json`、`runtime\auth_token.txt` 已删除；8765 端口无监听。
- 测试 Editor（PID 48492）已停止；无 `dot-mcp-m7` 测试工程进程、MCP Server、cloudflared 或 watchdog 残留。
- Dot 运行后核对测试副本场景文件 SHA-256 仍为
  `11e011e21973e19142ac14cc78c0cc1cc1922e453360ea14ac07c4a9013b34d4`，未发生磁盘场景保存/污染。
- 当前临时 Token 未写入源码、报告或提示词文件。
