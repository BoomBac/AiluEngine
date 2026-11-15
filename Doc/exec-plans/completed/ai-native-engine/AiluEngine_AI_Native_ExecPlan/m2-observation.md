# M2 — Agent-Readable Observation

## Purpose

使 Agent 不只知道“工具执行成功”，还能可靠看到实际 Scene/GameView、日志和有限的运行状态。

## Scope

- 增加统一的 `editor.observe`、`render.capture_view`（拟定名）等语义化接口。
- 在现有 ImageCaptureService 上新增 SceneView/GameView/Camera 选择和异步捕获状态。
- 通过 MCP 返回图像内容或稳定可读取资源，配套尺寸/帧号/场景修订等元数据。
- 返回有上限、可增量查询的结构化场景摘要和 Log/Error 事件。

## Non-goals

不重复实现 RenderGraph 捕获、不做 GPU 跨驱动确定性、不用视觉模型代替数值断言、不建设高频视频流服务。

## Architecture Constraints

- 捕获后台执行，不阻塞 Editor 主线程等待 GPU readback；异步状态可取消。
- 截图与返回数据设置分辨率、字节数、并发会话、文件输出目录和查询上限。
- File I/O 路径必须遵守 M0 的可信策略，不开放随意绝对路径写出。
- 跨平台与 MCP 图片兼容性需探测；不能假设所有 Agent Host 能直接解码 Base64 图片。

## Baseline

已存在 `render.capture_window`、`render.capture_pass`、`render.capture_status` 与 `ImageCaptureService`；`editor.get_state` 可返回 scene GUID、revision、entity count、selection；Debug `editor.chrome` 暴露 UI 几何。尚未确认通用游戏视图截图到外部 Agent 的完整数据通路。

## Target Outcome

Agent 通过一组小而稳定的方法拿到当前 GameView 实际画面、对应 scene/frame/camera metadata、错误日志和有限的 Scene 概览；失败捕获返回结构化错误，不依赖 RenderGraph Pass 内部名字。

## Relevant Files

`Editor/Src/Automation/{AutomationCaptureService,AutomationSceneService,AutomationService}.cpp`、`Engine/Inc/Render/ImageCapture/*`、`Engine/Inc/Render/RenderGraph/*`、`Editor/Src/EditorApp.cpp`、`Tools/AiluMcpServer/{McpServer,ToolCatalog}.cs`、`Editor` 日志服务相关文件。

## Implementation Steps

1. 增加 `render.capture_view`：`view_kind = scene/game/camera`、`camera_guid`（可选）、`width/height`、`format`、`include_ui`、`run_id`；返回 capture job ID，另用 status/read 获取结果。
2. 重用已有 GPU→CPU ImageCapture，不以 Pass 名称作为高层 API 的稳定主键；避免每个请求都触发整窗口截图。
3. 通过 MCP `content: image/png`（主机支持时）或 `resource`/`artifact` URI（兼容降级时）传递图片。保留结构化元数据，不在每次工具结果里塞超大数组。
4. `editor.observe` 聚合：scene/camera/selection、revision、最多 N 个实体摘要、最近错误、可选 screenshot 引用；支持 `since_revision` 与 `since_log_id`。
5. 对 `editor.observe` 和 capture 做最大对象数/日志数、最大截图大小和退化行为测试；保证编辑器关闭/重连后会话清理。
6. 建立 View Capture Smoke：给定静态场景，捕获后检查 PNG 有效、非全黑、目标物体可见；与渲染 Pass Capture 的目的分离。

## Acceptance Criteria

- [x] Agent 能实际读取/解码捕获的 GameView 图片，非仅收到文件路径。
- [x] SceneView/GameView/指定 Camera 的选择清晰，帧号与图像内容对应。
- [x] 失败/超时/窗口关闭有结构化状态；取消后不泄漏 selector 和文件句柄。
- [x] bounded observe 返回合理的实体和错误摘要，不因大型场景导致无限输出。
- [x] 原有 `render.capture_pass` 验收仍通过，Debug 构建通过。

## Validation

静态测试场景 PNG 检查、日志/增量 Revision 测试、MCP 图片兼容性测试；`F:\AiluEngine\TestArtifacts\ai-native-engine\m2\`。

结果（2026-11-14）：Debug 全量构建 exit=0；Editor batch `M2.*` 6/6 passed（observe bounds/incremental、scene/game/
camera capture、cancel、invalid-contract/read-limit）；live MCP `render.capture_view` + `render.capture_view_read` 返回
`image/png` content，实际 PNG 21386 bytes、320x180；`editor.observe` 有界返回；`render.capture_pass` offscreen
回归 1/1 passed；M0/M1 回归无失败。

## Decision Log

- **D-014**：view capture 在 `_before_render` 临时切换 `Camera::sCurrent`/输出尺寸，下一帧对 `RenderPipeline::GetTarget(0)`
  发起 ImageCapture；不把 RenderGraph pass 名称作为高层 API。恢复 camera 在 readback 命令提交后立即执行。
- **D-015**：MCP 成功读取时返回 `content: image/png`，text content 保留去掉 `image_base64` 的元数据/files；
  超过 8 MiB 或 Host 不支持图片时仍可读 files。
- **D-016**：`editor.observe` 保持 read-only 且有界；截图由独立 external-effect `render.capture_view` 触发。
- `include_ui=true` 暂不实现（会变成整窗口/编辑器 UI 截图）；使用现有 `render.capture_window`，view capture 只返回
  view target 的真实画面。

## Surprises & Discoveries

- 已有 GPU Capture 很完善，但游戏级观察语义与模型可消费的传输仍需单独设计。
- SceneView/GameView 都使用 `RenderPipeline::GetTarget(0)`，最终 camera 由各自 Update 设置；必须在 `_before_render`
  覆盖 camera，才能让 capture frame 与选择一致。
- `--automation-grant` 需要同时支持 `--automation-grant=all` 和空格分隔形式，M2 脚本依赖该兼容。
- 8 MiB read 上限用于给 named-pipe 16 MiB framing 留 JSON 余量；base64 后约 10.7 MiB。

## Known Follow-ups

- 固定步进后的目标帧截图绑定 `run_id` 留给 M3；更高级的视觉差分留给 M6。
- 多并发 view capture、gameplay UI 合成截图、视频流未实现。
- 真实 capture timeout 长时间等待未作为自动化测试执行；cancel/shutdown/非法输入路径已覆盖。

## Outcomes

M2 完成并通过验收。新增 `ViewCaptureService`、`render.capture_view`/`status`/`read`/`cancel`、有界 `editor.observe`、
camera/frame/scene metadata、MCP PNG content 与 files 降级。证据与状态见 `progress.md` 和
`F:\AiluEngine\TestArtifacts\ai-native-engine\m2\`。

## Resume Protocol

M1 `passed` 后读取本文件；从现有 ImageCapture 与 MCP 内容类型验证起步，先实现静态场景闭环。
