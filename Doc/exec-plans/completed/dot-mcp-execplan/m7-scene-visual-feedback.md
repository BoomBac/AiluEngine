# M7 — 场景空间感知与视觉反馈

## 目标
在 M6（场景控制与读写）的基础上，打通 AiluEngine 的**空间感知查询（相机位姿、视锥检测、射线/物理查询）+ 异步视口截图（`ViewCaptureService`）+ 标准 MCP 图像返回（`image/png`）**链路，使 Dot 云端智能体在修改场景前后能够“看懂构图与实际渲染画面”，形成**观察 → 修改 → 视觉复核**闭环。

---

## 参考源码与约束来源（实现前必读）
1. `Editor/Inc/Automation/ViewCaptureService.h` & `Editor/Src/Automation/AutomationCaptureService.cpp`（`render.capture_view`、`render.capture_view_status`、`render.capture_view_read`、`render.capture_view_cancel` 的精确参数、权限和字节上限）
2. `Editor/Src/Automation/AutomationSceneService.cpp`（`editor.get_scene_camera`、`editor.set_scene_camera`、`scene.raycast`、`physics.query`、`editor.observe`）
3. `Tools/AiluMcpServer/McpServer.cs`（参考 `image_base64` 从 JSON 文本中剥离并构造 MCP `image` content block 的标准格式）
4. `.agents/skills/ailu-render-frame-validation/SKILL.md`（参考相机状态保存/恢复原则与“传输完成 vs 视觉验收”分层声明规则）

---

## 核心设计决策与技术规格

### 1. 权限与开关控制（关键踩坑点）
- **引擎侧权限注意**：在 `AutomationCaptureService.cpp` 中：
  - `render.capture_view` 属于 **`EAutomationPermission::kExternalEffect`**（而非 `kReadOnly` 或 `kSafeWrite`）！
  - `render.capture_view_status`、`render.capture_view_read`、`render.capture_view_cancel` 属于 `kReadOnly`。
  - `editor.set_scene_camera` 属于 `kSafeWrite`；`editor.get_scene_camera`、`scene.raycast`、`physics.query`、`editor.observe` 属于 `kReadOnly`。
- **MCP 侧门禁扩展**：
  - 新增 `MCP_AILU_ALLOW_CAPTURE=1`（`start.ps1 -AllowAiluCapture`，默认 `0`）。仅当开启时才允许调用 `ailu_capture_view*` / `ailu_capture_snapshot`。
  - 验收时 Editor 需以 `--automation-grant=read_only,safe_write,external_effect` 启动；若未授予 `external_effect`，桥接层应透传清晰权限错误。
- **高危截图接口不暴露**：禁止向远端暴露 `render.capture_window`（接受任意 `output_directory` 路径）与 `render.capture_gpu`（PIX/RenderDoc 外部驱动）。

### 2. 第一层：零图像带宽的空间与状态感知工具
在抓图前优先用低延迟结构化工具定位，减少公网大图传输：
1. `ailu_get_scene_camera` → `editor.get_scene_camera`（`readOnlyHint=True`）
   - 支持可选参数 `test_boxes: [{"min": [x, y, z], "max": [x, y, z]}]`，由引擎原生判断目标包围盒是否在当前 `SceneView` 视锥内。
2. `ailu_set_scene_camera` → `editor.set_scene_camera`（`readOnlyHint=False`，需 `MCP_AILU_ALLOW_WRITE=1`）
   - 支持 `position`、`pitch_degrees`、`yaw_degrees`、`fov_degrees`（1–179）、`snap`（默认 `true`）、`projection_type`（0 正交 / 1 透视）、`orthographic_size`。
   - **状态恢复约定**：仅用于临时观察拍照时，调用方或组合工具必须先调用 `ailu_get_scene_camera` 记录原位姿，并在结束后恢复。
3. `ailu_scene_raycast` → `scene.raycast`（`readOnlyHint=True`）：用于验证地面贴合、遮挡与射线命中点法线。
4. `ailu_physics_query` → `physics.query`（`readOnlyHint=True`）：只读物理重叠/射线查询。
5. `ailu_observe` → `editor.observe`（`readOnlyHint=True`）：读取编辑器最新事件/错误计数与状态摘要。
6. `ailu_render_stats` → `render.submission_stats` / `render.gpu_timings`（`readOnlyHint=True`）：返回渲染提交计数与滚动平均 Pass 耗时。

### 3. 第二层：异步视口抓图工具与传输预算
`ViewCaptureService` 是跨渲染帧的异步状态机（`kWaitingForRender -> kWaitingCapture -> kCapturing -> kCompleted`），且单次公网 HTTP 超时为 30s，因此**禁止在 Pipe 内部死等过久**，必须提供异步原语并控制图像体积：

#### 底层异步原语（均需 `MCP_AILU_ALLOW_CAPTURE=1`）
1. `ailu_capture_view` → `render.capture_view`（`readOnlyHint=False`）
   - 入参：`view_kind`（`"scene" | "game" | "camera"`）、`camera_guid`（`view_kind == "camera"` 时必填）、`width`、`height`、`run_id`（可选）。
   - **硬性预算钳制（桥接层执行）**：
     - `include_ui` 强制为 `false`，`format` 强制为 `"png"`。
     - 若省略宽高或传入 `0`，由桥接层显式替换为安全默认尺寸 **`640 x 360`**（避免高分屏 4K 默认窗口直接抓出数 MB 大图）。
     - 若传入非零宽高，桥接层限制 **`8 <= width <= 1280`** 且 **`8 <= height <= 720`**（远低于 C++ 端 4095 上限），超限直接拒绝并返回清晰参数错误。
2. `ailu_capture_view_status` → `render.capture_view_status`（`readOnlyHint=True`）
   - 入参：`capture_id`（正整数），返回当前任务状态、尺寸、关联 `scene_guid`、`scene_revision`、`render_frame`。
3. `ailu_capture_view_read` → `render.capture_view_read`（`readOnlyHint=True`）
   - 入参：`capture_id`、`max_bytes`。
   - **字节上限钳制**：C++ 端允许最大 8 MiB，但公网 Tunnel 与 MCP 客户端上下文承受能力有限，桥接层将 `max_bytes` 钳制为默认 **`1048576`（1 MiB）**、硬上限 **`2097152`（2 MiB）**；若实际 PNG 超出预算，返回明确 `capture_too_large` 错误提示缩小分辨率，而不是强行塞入超大 Base64。
   - **MCP 图像响应结构（对齐 `McpServer.cs` 与 MCP SDK）**：
     - 从 Pipe 返回的 `data` 中取出并移除 `image_base64`（不要在文本 JSON 中重复保留 Base64，避免体积翻倍）。
     - 计算 `png_sha256`、`byte_size` 并验证 PNG 魔数（`\x89PNG\r\n\x1a\n`）。
     - 脱敏并移除任何本机磁盘输出路径（`file_path` / `output_directory` 等），仅保留 `capture_id`、`view_kind`、`width`、`height`、`render_frame`、`scene_revision`、`byte_size`、`png_sha256`。
     - 通过 MCP SDK `CallToolResult` / `ImageContent` 返回 `[ImageContent(type="image", data=image_base64, mimeType="image/png"), TextContent(type="text", text=sanitized_meta_json)]`。
4. `ailu_capture_view_cancel` → `render.capture_view_cancel`（`readOnlyHint=True`）
   - 入参：`capture_id`，用于超时/主动放弃时取消任务并让引擎恢复原相机选择。

#### 便捷同步采样包装（推荐供单步视觉检查使用）
5. `ailu_capture_snapshot`（封装上述 4 步，内部使用 `asyncio.sleep(0.15)` 非阻塞轮询）：
   - 可选传入临时目标相机位姿 `camera_pose`（仅当 `MCP_AILU_ALLOW_WRITE=1` 且 `view_kind == "scene"` 时允许）。
   - 执行流程：
     1. 若传了 `camera_pose`，先调 `editor.get_scene_camera` 备份原始相机状态；再调 `editor.set_scene_camera(snap=true)`。
     2. 调 `render.capture_view` 获取 `capture_id`。
     3. 在受控预算内轮询 `render.capture_view_status`（例如总等待上限 **15.0s**，预留足够时间低于 `server.py` 的 30s HTTP 超时）；若超时或异常，立即调 `render.capture_view_cancel(capture_id)`。
     4. 完成后调 `render.capture_view_read(capture_id, max_bytes)`，校验 PNG 头并组装 `ImageContent` + 脱敏元数据。
     5. 在 `try ... finally` 中无条件恢复原始 `SceneView` 相机状态（即使取消或读图失败也必须恢复）。

---

## 实现步骤
1. **核对 `ViewCaptureService` 实际返回字段**：对测试运行中的 Editor 实测一次 `render.capture_view` / `status` / `read` 与 `editor.get_scene_camera`，确认实际 JSON key 名称，确保脱敏过滤器覆盖路径字段。
2. **扩展 `ailu_bridge.py` 与 `start.ps1`**：
   - 新增上述空间查询工具、`ailu_capture_view*` 异步工具及 `ailu_capture_snapshot` 组合工具。
   - 确认 `mcp.server.mcpserver`（MCP SDK 2.3.0）返回多内容块 `[ImageContent, TextContent]` 的精确写法（若 SDK `@server.tool` 返回列表或 `CallToolResult` 有特定要求，先在本地单测中验证 `tools/call` 输出包含 `content[0].type == "image"` 与 `mimeType == "image/png"`）。
   - 在 `start.ps1` 新增 `-AllowAiluCapture` 参数注入 `MCP_AILU_ALLOW_CAPTURE=1`。
3. **本地验证（`test_m7.ps1` + `tests/m7_visual_test.py`）**：
   - **门禁测试**：`MCP_AILU_ALLOW_CAPTURE=0` 时，调用 `ailu_capture_view` / `ailu_capture_snapshot` 必被拒绝；超限尺寸（如 `width=2560`）与超限 `max_bytes` 必被拒绝。
   - **错误与取消测试**：`view_kind="camera"` 缺少 `camera_guid` 报参数错误；发起 `capture_view` 后立即 `capture_view_cancel`，验证状态转为 cancelled 且不阻塞后续抓图。
   - **“改前抓图 → M6 修改 → 改后抓图 → Undo → 恢复相机”闭环测试**：
     1. 记录原始 `SceneView` 相机姿态。
     2. 设置观察视角对准测试对象，调用 `ailu_get_scene_camera(test_boxes=...)` 验证目标在视锥内。
     3. 抓取基线图 `before.png`（保存到测试产物目录 `F:\AiluEngine\TestArtifacts\dot-mcp-m7\`），校验 PNG 魔数、640×360 分辨率、字节数 ≤ 1 MiB。
     4. 通过 M6 `ailu_apply_transaction` 移动目标物体或放置明显 Mesh 物体。
     5. 抓取变更图 `after.png`，计算 `before.png` 与 `after.png` 的 SHA-256 差异及像素绝对差（确认视觉输出确实发生变化，排除抓到静态缓存帧/黑屏帧）。
     6. 调用 `ailu_undo` 撤销场景修改，再在 `finally` 中恢复原 `SceneView` 相机，最后调 `ailu_get_scene_camera` 核对位姿已复原。
4. **Dot 云端验证（`dot_m7_visual_test.py`）**：
   - 经授权启动隧道后，在 Dot 云端调用空间感知（`get_scene_camera` + `scene_raycast`）、抓图（`ailu_capture_snapshot` 或分步 `capture_view` -> `status` -> `read`）、验证接收到的 `ImageContent` Base64 可解码为合法 PNG，并验证一次修改前后的 `png_sha256` 变化。
   - 统计抓图端到端耗时、PNG 字节大小与 Base64 传输耗时；验证输出无本机路径/Token 泄露。
   - 结束后关闭隧道、撤销 Token、归档报告至 `reports/m7-analysis.md` 并更新 `progress.md`。

---

## Non-goals
- 不做连续视频流（WebRTC / MJPEG）或高频逐帧拉流。
- 不传输未压缩 HDR / EXR / DDS 或 4K 原图。
- 不在服务端内置多模态大模型或自动化美术质量评分。
- 不开放 `render.capture_window` 或任意磁盘路径截图导出。

---

## Acceptance Criteria
- [x] **权限与边界**：`MCP_AILU_ALLOW_CAPTURE=0` 时所有抓图工具被拒；分辨率超过 `1280x720` 或 `max_bytes` 超过 `2 MiB` 时在桥接层拦截；无高危磁盘写入工具暴露。
- [x] **MCP 图像契约正确**：`tools/call` 返回标准 MCP `ImageContent`（`type="image"`、`mimeType="image/png"`、合法 PNG Base64），文本块不重复夹带 Base64，且不泄露本地截图存储路径。
- [x] **相机与场景恢复**：临时切相机抓图后，无论成功还是取消/失败，原 `SceneView` 相机位姿必须复原；测试场景变更已 Undo。
- [x] **变更前后图像可区分**：本地与 Dot 云端实测证明修改场景前后的两张抓图均非空且字节/像素存在真实变化。
- [x] **证据分层准确**：报告中明确区分“抓图传输完成（capture transport）”与“视觉内容验收（visual acceptance）”，不以 PNG 传输成功代替画面正确性结论；隧道关闭、Token 撤销、无残留进程。
